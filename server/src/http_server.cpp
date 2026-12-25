// http_server.cpp — see http_server.hpp.
//
// uWebSockets runs one event loop on one thread and nothing of it may be touched from another,
// except Loop::defer. So the loop reads a request, a worker runs it, and the answer goes back
// through defer. A connection may be gone by then: `Exchange::res` is then null.
#include "http_server.hpp"

#include <App.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

namespace wtng::server {
namespace {

using Clock = std::chrono::steady_clock;
using Response = uWS::HttpResponse<false>;

// Fixed worker threads with a bounded queue.
class Workers {
public:
    Workers(unsigned threads, std::size_t max_waiting) : max_waiting_(max_waiting) {
        for (unsigned i = 0; i < threads; ++i) threads_.emplace_back([this] { run(); });
    }
    ~Workers() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            closing_ = true;
            queue_.clear();
        }
        wake_.notify_all();
        for (auto& t : threads_) t.join();
    }
    bool post(std::function<void()> work) {
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (closing_ || queue_.size() >= max_waiting_) return false;
            queue_.push_back(std::move(work));
        }
        wake_.notify_one();
        return true;
    }

private:
    void run() {
        for (;;) {
            std::function<void()> work;
            {
                std::unique_lock<std::mutex> lock(mu_);
                wake_.wait(lock, [this] { return closing_ || !queue_.empty(); });
                if (closing_) return;
                work = std::move(queue_.front());
                queue_.pop_front();
            }
            work();
        }
    }
    const std::size_t max_waiting_;
    std::mutex mu_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> queue_;
    bool closing_ = false;
    std::vector<std::thread> threads_;
};

const char* status_line(int status) {
    switch (status) {
        case 200: return "200 OK";
        case 202: return "202 Accepted";
        case 400: return "400 Bad Request";
        case 401: return "401 Unauthorized";
        case 403: return "403 Forbidden";
        case 404: return "404 Not Found";
        case 405: return "405 Method Not Allowed";
        case 409: return "409 Conflict";
        case 413: return "413 Payload Too Large";
        case 429: return "429 Too Many Requests";
        case 503: return "503 Service Unavailable";
        default: return "500 Internal Server Error";
    }
}

// Takes the same time wherever the texts differ.
bool same_secret(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    unsigned char difference = 0;
    for (std::size_t i = 0; i < a.size(); ++i) difference = static_cast<unsigned char>(difference | (a[i] ^ b[i]));
    return difference == 0;
}

struct Answer {
    int status = 200;
    std::string body;
};

Answer answer(const ApiError& e) { return {e.status, to_text(e.to_json())}; }

// One request. Used on the loop thread; a worker only reads the request part.
struct Exchange {
    Response* res = nullptr;   // null once answered or gone
    std::string method, path, query, body;
    bool events = false;       // the client takes an event stream
    bool streaming = false;    // and gets one: the head is sent
};

struct Client {};

} // namespace

bool is_loopback_host(std::string_view host) noexcept {
    std::string_view port;
    if (host.starts_with('[')) {
        const auto end = host.find(']');
        if (end == std::string_view::npos) return false;
        port = host.substr(end + 1);
        host = host.substr(0, end + 1);
    } else if (const auto colon = host.find(':'); colon != std::string_view::npos) {
        port = host.substr(colon);
        host = host.substr(0, colon);
    }
    if (!port.empty()) {
        if (port.size() < 2 || port.size() > 6 || port[0] != ':') return false;
        if (port.find_first_not_of("0123456789", 1) != std::string_view::npos) return false;
    }
    constexpr std::string_view kName = "localhost";
    bool named = host.size() == kName.size();
    for (std::size_t i = 0; named && i < host.size(); ++i) {
        const char c = host[i] >= 'A' && host[i] <= 'Z' ? static_cast<char>(host[i] + 32) : host[i];
        named = c == kName[i];
    }
    return named || host == "127.0.0.1" || host == "[::1]";
}

bool is_loopback_origin(std::string_view origin) noexcept {
    for (std::string_view scheme : {"http://", "https://"}) {
        if (origin.starts_with(scheme)) return is_loopback_host(origin.substr(scheme.size()));
    }
    return false;   // "null" too: a sandboxed page or a local file
}

struct HttpServer::Impl {
    const Registry& registry;
    const HttpOptions options;
    std::string health, openapi;

    std::thread thread;
    int port = 0;
    std::mutex loop_mu;                    // guards `loop` and `app` against use after the end
    uWS::Loop* loop = nullptr;
    uWS::App* app = nullptr;
    std::unique_ptr<Workers> workers;

    std::atomic<int> active{0};            // requests not yet answered
    std::atomic<int> clients{0};           // WebSocket connections
    std::atomic<Clock::rep> last_use{Clock::now().time_since_epoch().count()};

    Impl(const Registry& r, HttpOptions o) : registry(r), options(std::move(o)) {
        if (options.token.empty()) throw std::logic_error("the server needs a token");
        health = to_text({{"ok", true}, {"server", "wtng"}, {"version", options.version}});
        openapi = to_text(registry.openapi(options.version));
    }

    void touch() { last_use = Clock::now().time_since_epoch().count(); }

    bool defer(uWS::MoveOnlyFunction<void()>&& work) {
        std::lock_guard<std::mutex> lock(loop_mu);
        if (!loop) return false;
        loop->defer(std::move(work));
        return true;
    }

    // What every request must pass before it is looked at. Empty if it may go on.
    std::optional<ApiError> refuse(uWS::HttpRequest* req, bool needs_token, std::string_view url_token = {}) const {
        if (!is_loopback_host(req->getHeader("host"))) {
            return ApiError(403, "bad_host", "The Host header must name the loopback address.");
        }
        const std::string_view origin = req->getHeader("origin");
        if (!origin.empty() && !is_loopback_origin(origin)) {
            return ApiError(403, "bad_origin", "Requests from web pages are not accepted.");
        }
        if (!needs_token) return {};
        std::string_view given = req->getHeader("authorization");
        if (given.starts_with("Bearer ")) given.remove_prefix(7);
        else given = url_token;
        if (!same_secret(given, options.token)) {
            return ApiError(401, "unauthorized", "A valid token is required.",
                            "Send 'Authorization: Bearer <token>' with the token from the server's instance file.");
        }
        return {};
    }

    // Loop thread.
    static void send(Response* res, const Answer& a) {
        res->cork([res, &a] {
            res->writeStatus(status_line(a.status))
                ->writeHeader("Content-Type", "application/json")
                ->writeHeader("Cache-Control", "no-store")
                ->writeHeader("X-Content-Type-Options", "nosniff")
                ->end(a.body);
        });
    }

    static std::string event(const std::string& data) { return "event: message\ndata: " + data + "\n\n"; }

    // Turns the answer into an event stream with its first event, or adds one.
    static void stream(const std::shared_ptr<Exchange>& x, const std::string& data) {
        if (!x->res) return;
        x->res->cork([&] {
            if (!std::exchange(x->streaming, true)) {
                x->res->writeStatus("200 OK")->writeHeader("Content-Type", "text/event-stream")->writeHeader("Cache-Control", "no-store");
            }
            x->res->write(event(data));
        });
    }

    void finish(const std::shared_ptr<Exchange>& x, const Answer& a) {
        if (!x->res) return;
        Response* res = std::exchange(x->res, nullptr);
        if (x->streaming) res->cork([&] { res->end(event(a.body)); });
        else send(res, a);
        --active;
        touch();
    }

    void dispatch(const std::shared_ptr<Exchange>& x) {
        const bool queued = workers->post([this, x] {
            Answer a;
            try {
                if (options.mcp && x->path == "/mcp") {
                    if (x->method != "POST") throw ApiError(405, "method_not_allowed", "/mcp takes POST only.");
                    // An answer becomes a stream only when there is progress to tell.
                    std::function<void(const std::string&)> notify;
                    if (x->events) notify = [this, x](const std::string& m) { defer([x, m] { stream(x, m); }); };
                    Mcp::Reply reply = options.mcp->handle(x->body, notify);
                    a = {reply.status, std::move(reply.body)};
                } else {
                    a.body = to_text(registry.request(x->method, x->path, x->query, x->body));
                }
            } catch (const ApiError& e) {
                a = answer(e);
            } catch (const std::exception& e) {
                a = answer(ApiError(500, "internal", e.what()));
            }
            defer([this, x, a = std::move(a)] { finish(x, a); });
        });
        if (!queued) finish(x, answer(ApiError(503, "busy", "Too many requests are waiting.", "Try again shortly.")));
    }

    void on_request(Response* res, uWS::HttpRequest* req) {
        touch();
        const std::string_view path = req->getUrl();
        if (const auto refusal = refuse(req, path != "/health")) {
            // The body, if any, is not read; closing keeps it from being taken for a request.
            res->cork([&] {
                res->writeStatus(status_line(refusal->status))->writeHeader("Content-Type", "application/json")
                    ->end(to_text(refusal->to_json()), true);
            });
            return;
        }
        auto x = std::make_shared<Exchange>();
        x->res = res;
        x->method = req->getMethod();
        for (char& c : x->method) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
        x->path = path;
        x->query = req->getQuery();
        x->events = req->getHeader("accept").find("text/event-stream") != std::string_view::npos;
        ++active;
        res->onAborted([this, x] {
            if (std::exchange(x->res, nullptr)) { --active; touch(); }
        });
        res->onData([this, x](std::string_view chunk, bool last) {
            if (!x->res) return;
            if (x->body.size() + chunk.size() > options.max_body) {
                Response* gone = std::exchange(x->res, nullptr);
                --active;
                gone->cork([&] {
                    gone->writeStatus(status_line(413))->writeHeader("Content-Type", "application/json")
                        ->end(to_text(ApiError(413, "too_large", "The request body is too large.").to_json()), true);
                });
                return;
            }
            x->body.append(chunk);
            if (!last) return;
            if (x->method == "GET" && x->path == "/health") finish(x, {200, health});
            else if (x->method == "GET" && x->path == "/openapi.json") finish(x, {200, openapi});
            else dispatch(x);
        });
    }

    void run(std::promise<bool>& started) {
        {
            uWS::App server;
            us_listen_socket_t* listening = nullptr;
            server.any("/*", [this](auto* res, auto* req) { on_request(res, req); });
            uWS::App::WebSocketBehavior<Client> ws;
            ws.compression = uWS::DISABLED;
            ws.maxPayloadLength = 4096;
            ws.maxBackpressure = 1024 * 1024;   // a client that does not read loses events
            ws.idleTimeout = 60;
            ws.sendPingsAutomatically = true;
            ws.upgrade = [this](Response* res, uWS::HttpRequest* req, us_socket_context_t* context) {
                touch();
                // Browsers' WebSocket and some clients cannot set headers, hence ?token=.
                if (const auto refusal = refuse(req, true, req->getQuery("token"))) {
                    res->writeStatus(status_line(refusal->status))->writeHeader("Content-Type", "application/json")
                        ->end(to_text(refusal->to_json()), true);
                    return;
                }
                res->template upgrade<Client>({}, req->getHeader("sec-websocket-key"), req->getHeader("sec-websocket-protocol"),
                                              req->getHeader("sec-websocket-extensions"), context);
            };
            ws.open = [this](auto* socket) { ++clients; touch(); socket->subscribe("events"); };
            ws.close = [this](auto*, int, std::string_view) { --clients; touch(); };
            server.ws<Client>("/ws", std::move(ws));
            server.listen("127.0.0.1", options.port, LIBUS_LISTEN_EXCLUSIVE_PORT, [&](auto* socket) { listening = socket; });
            if (!listening) {
                started.set_value(false);
                return;
            }
            port = us_socket_local_port(0, reinterpret_cast<us_socket_t*>(listening));
            workers = std::make_unique<Workers>(options.workers, options.max_waiting);
            {
                std::lock_guard<std::mutex> lock(loop_mu);
                loop = uWS::Loop::get();
                app = &server;
            }
            started.set_value(true);
            server.run();
            workers.reset();   // joins: nothing defers to the loop after this
            std::lock_guard<std::mutex> lock(loop_mu);
            loop = nullptr;
            app = nullptr;
        }
    }
};

HttpServer::HttpServer(const Registry& registry, HttpOptions options)
    : impl_(std::make_unique<Impl>(registry, std::move(options))) {}

HttpServer::~HttpServer() { stop(); }

bool HttpServer::start() {
    std::promise<bool> started;
    auto result = started.get_future();
    impl_->thread = std::thread([this, &started] { impl_->run(started); });
    if (result.get()) return true;
    impl_->thread.join();
    return false;
}

int HttpServer::port() const noexcept { return impl_->port; }

void HttpServer::stop() {
    if (!impl_->thread.joinable()) return;
    impl_->defer([this] { impl_->app->close(); });   // the loop ends when its last socket is gone
    impl_->thread.join();
}

void HttpServer::publish(const json& event) {
    if (impl_->clients == 0) return;
    impl_->defer([this, text = to_text(event)] { impl_->app->publish("events", text, uWS::OpCode::TEXT); });
}

bool HttpServer::idle_for(std::chrono::milliseconds time) const {
    const Clock::time_point last{Clock::duration(impl_->last_use.load())};
    return impl_->active == 0 && impl_->clients == 0 && Clock::now() - last >= time;
}

} // namespace wtng::server
