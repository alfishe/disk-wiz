// bridge.cpp — see bridge.hpp.
#include "bridge.hpp"

#include "instance.hpp"
#include "launcher.hpp"

#include <nlohmann/json.hpp>

#include <istream>
#include <thread>

namespace wtng::bridge {

namespace {

std::string url_of(const Endpoint& e) { return "http://" + e.host + ":" + std::to_string(e.port) + e.path; }

// Progress notifications have a method and no id; the answer is the other way round.
bool is_answer(const std::string& message) {
    const auto m = nlohmann::json::parse(message, nullptr, false);
    return m.is_object() && m.contains("id") && !m.contains("method");
}

} // namespace

Bridge::Bridge(Options options, std::function<void(const std::string&)> write)
    : options_(std::move(options)), write_(std::move(write)) {}

void Bridge::write(const std::string& text) {
    std::string line = text;
    // Outside of strings JSON may contain line ends, inside it cannot: the meaning stays.
    for (char& c : line) if (c == '\n' || c == '\r') c = ' ';
    std::lock_guard<std::mutex> lock(write_mu_);
    write_(line);
}

// The server that the instance file names, if it answers.
std::optional<Endpoint> Bridge::running() const {
    const auto info = server::read_instance(options_.state_dir);
    if (!info) return {};
    Endpoint e;
    e.port = info->port;
    e.token = info->token;
    // The port may belong to another program by now. That one must not get the token.
    Endpoint anonymous = e;
    anonymous.token.clear();
    const Response r = request(anonymous, "GET", "/health", "", {}, 5);
    if (r.outcome != Outcome::Ok || r.status != 200) return {};
    const auto health = nlohmann::json::parse(r.body, nullptr, false);
    if (!health.is_object() || health.value("server", nlohmann::json()) != "wtng") return {};
    return e;
}

std::optional<Endpoint> Bridge::server(bool renew, Problem& problem) {
    if (options_.fixed) return options_.fixed;
    std::lock_guard<std::mutex> lock(server_mu_);
    if (known_ && !renew) return known_;
    if ((known_ = running())) return known_;
    if (options_.program.empty()) {
        problem = {"unreachable", "no server is running and wtng-cli was not found to start one (set WTNG_CLI)", ""};
        return {};
    }
    std::string why;
    auto started = Launched::start(options_.program, why);
    if (!started) {
        problem = {"unreachable", "cannot start " + options_.program.string() + ": " + why, ""};
        return {};
    }
    // Other bridges may do the same now. The servers settle it among themselves: all but one
    // exit with 3, and the instance file names the one that stays.
    constexpr int kAnotherHasTheLock = 3;
    bool ended = false;
    int code = 0;
    const auto deadline = std::chrono::steady_clock::now() + options_.start_limit;
    while (std::chrono::steady_clock::now() < deadline) {
        if ((known_ = running())) return known_;
        if (!ended) {
            if (const auto now = started->exit_code()) {
                ended = true;
                code = *now;
            }
        }
        if (ended && code != kAnotherHasTheLock) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    problem = {"unreachable", "the server " + options_.program.string() +
                              (ended ? " ended with code " + std::to_string(code) : " does not answer") + " after its start", ""};
    return {};
}

void Bridge::fail(const std::string& line, const Problem& problem) {
    const auto request = nlohmann::json::parse(line, nullptr, false);
    nlohmann::json id;                       // null for what cannot be read, as JSON-RPC says
    if (request.is_object()) {
        if (!request.contains("id")) return;     // a notification is never answered
        id = request["id"];
    }
    nlohmann::json data = {{"bridge", problem.kind}};
    if (!problem.url.empty()) data["url"] = problem.url;
    write(nlohmann::json{{"jsonrpc", "2.0"}, {"id", id},
                         {"error", {{"code", -32603}, {"message", "wtng-mcp-bridge: " + problem.message}, {"data", data}}}}
              .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
}

void Bridge::forward(const std::string& line) {
    Problem problem;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto to = server(attempt > 0, problem);
        if (!to) break;
        bool answered = false;
        const Response r = request(*to, "POST", to->path, line, [&](const std::string& e) {
                                       answered = answered || is_answer(e);
                                       write(e);
                                   },
                                   options_.answer_limit_seconds);
        problem = {r.outcome == Outcome::Lost ? "connection_lost" : "unreachable",
                   r.outcome == Outcome::Lost ? "the connection to the server broke while it was working: " + r.problem +
                                                    ". It is not known whether the call was carried out."
                                              : "no server answers: " + r.problem,
                   url_of(*to)};
        // A call that may have been carried out is never repeated. One that found no server,
        // or a newer server with another token, was not.
        if (answered) return;                             // broke after the answer: nothing is missing
        if (r.outcome == Outcome::Lost) break;
        if (r.outcome == Outcome::Unreachable) continue;
        if (r.status == 401) {
            problem = {"unauthorized", "the server does not accept the token", url_of(*to)};
            continue;
        }
        if (answered || r.status == 202) return;          // it came as an event, or none is due
        if (r.stream) {
            problem.kind = "connection_lost";
            problem.message = "the server ended the stream without an answer";
            break;
        }
        const auto answer = nlohmann::json::parse(r.body, nullptr, false);
        if (answer.is_object() && answer.contains("jsonrpc")) {
            write(r.body);
            return;
        }
        problem = {"bad_answer", "the server answered with HTTP " + std::to_string(r.status) + " and no JSON-RPC message", url_of(*to)};
        break;
    }
    fail(line, problem);
}

void Bridge::run(std::istream& in) {
    const auto count = std::make_shared<Count>();
    std::string line;
    while (std::getline(in, line)) {
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        {
            std::unique_lock<std::mutex> lock(count->mu);
            count->less.wait(lock, [&] { return count->calls < options_.max_in_flight; });
            ++count->calls;
        }
        std::thread([this, line, count] {
            forward(line);
            std::lock_guard<std::mutex> lock(count->mu);
            --count->calls;
            count->less.notify_all();
        }).detach();
    }
    std::unique_lock<std::mutex> lock(count->mu);
    count->less.wait(lock, [&] { return count->calls == 0; });
}

} // namespace wtng::bridge
