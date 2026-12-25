// serve.cpp — see serve.hpp.
#include "serve.hpp"

#include "http_server.hpp"
#include "instance.hpp"
#include "mcp.hpp"
#include "service.hpp"

#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <ctime>
#include <thread>

namespace wtng::server {
namespace {

constexpr int kDefaultPort = 8095;
constexpr std::chrono::seconds kDefaultIdle = std::chrono::minutes(30);

volatile std::sig_atomic_t g_stop = 0;
extern "C" void on_signal(int) { g_stop = 1; }

void usage() {
    std::printf("usage: wtng-cli serve [--port N] [--idle-exit TIME]\n"
                "\n"
                "Answers questions about disk usage over HTTP and WebSocket on 127.0.0.1.\n"
                "\n"
                "  --port N             listen here or fail (default: %d, or any free port)\n"
                "  --idle-exit TIME     exit when unused for so many minutes, or seconds as in 90s\n"
                "                       (default %d minutes, 0 = never)\n"
                "\n"
                "The port and the access token are in server.json in\n"
                "%s\n", kDefaultPort, static_cast<int>(kDefaultIdle.count() / 60), state_dir().string().c_str());
}

bool number(const std::string& text, int max, int& out) {
    const char* end = text.data() + text.size();
    const auto r = std::from_chars(text.data(), end, out);
    return r.ec == std::errc{} && r.ptr == end && out >= 0 && out <= max;
}

bool duration(std::string text, std::chrono::seconds& out) {
    const bool seconds = text.ends_with('s');
    if (seconds) text.pop_back();
    int n = 0;
    if (!number(text, 1'000'000, n)) return false;
    out = std::chrono::seconds(seconds ? n : n * 60);
    return true;
}

} // namespace

int serve(const std::vector<std::string>& args) {
    int port = -1;
    std::chrono::seconds idle = kDefaultIdle;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const bool more = i + 1 < args.size();
        if (args[i] == "--port" && more && number(args[i + 1], 65535, port)) ++i;
        else if (args[i] == "--idle-exit" && more && duration(args[i + 1], idle)) ++i;
        else if (args[i] == "-h" || args[i] == "--help") { usage(); return 0; }
        else {
            std::fprintf(stderr, "serve: wrong argument '%s' (see --help)\n", args[i].c_str());
            return 2;
        }
    }

    const auto dir = state_dir();
    const auto instance = Instance::acquire(dir);
    if (!instance) {
        if (const auto other = read_instance(dir)) {
            std::fprintf(stderr, "serve: already running, pid %lld on port %d\n", static_cast<long long>(other->pid), other->port);
            return 3;
        }
        std::fprintf(stderr, "serve: another server is starting, or %s is not writable\n", dir.string().c_str());
        return 3;
    }

    // Before the threads exist, so that they never see the default action.
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
#if !defined(_WIN32)
    std::signal(SIGHUP, SIG_IGN);    // outlives the terminal it was started from
    std::signal(SIGPIPE, SIG_IGN);
#endif

    // The jobs of the service publish through the server, so the pointer is set once there is one.
    std::unique_ptr<HttpServer> http;   // before the service: its jobs publish until it is gone
    std::atomic<HttpServer*> events{nullptr};
    Service service([&events](const json& e) { if (HttpServer* s = events) s->publish(e); }, {}, history_dir());
    Registry registry;
    service.register_operations(registry);
    const Mcp mcp(registry, WTNG_VERSION);

    InstanceInfo info{0, current_pid(), random_token(), WTNG_VERSION, std::time(nullptr)};
    const auto listen = [&](int on) {
        HttpOptions options;
        options.port = on;
        options.token = info.token;
        options.version = WTNG_VERSION;
        options.mcp = &mcp;
        http = std::make_unique<HttpServer>(registry, options);
        return http->start();
    };
    if (!listen(port >= 0 ? port : kDefaultPort) && (port >= 0 || !listen(0))) {
        std::fprintf(stderr, "serve: cannot listen on 127.0.0.1 port %d\n", port >= 0 ? port : kDefaultPort);
        return 1;
    }
    events = http.get();
    info.port = http->port();
    int result = 0;
    if (instance->publish(info)) {
        std::printf("listening on http://127.0.0.1:%d\n", info.port);
        std::fflush(stdout);
        while (!g_stop && (idle.count() == 0 || service.busy() || !http->idle_for(idle))) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    } else {
        std::fprintf(stderr, "serve: cannot write to %s\n", dir.string().c_str());
        result = 1;
    }
    service.shut_down();   // first: requests that wait for a scan must end before the workers can
    http->stop();
    return result;
}

} // namespace wtng::server
