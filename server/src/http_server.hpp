// http_server.hpp — HTTP and WebSocket in front of a Registry, on the loopback address only
// (doc 18 §2.2, §6).
#pragma once

#include "mcp.hpp"
#include "registry.hpp"

#include <chrono>
#include <memory>
#include <string>

namespace wtng::server {

struct HttpOptions {
    int port = 0;                         // 0: any free one
    std::string token;                    // required on everything but /health; must not be empty
    std::string version;
    const Mcp* mcp = nullptr;             // answers POST /mcp; outlives the server
    std::size_t max_body = 1024 * 1024;
    unsigned workers = 8;
    std::size_t max_waiting = 64;         // requests queued for a worker; more get 503
};

class HttpServer {
public:
    HttpServer(const Registry& registry, HttpOptions options);
    ~HttpServer();                        // stops
    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    bool start();                         // false: the port is taken
    int port() const noexcept;
    void stop();                          // closes every connection; a handler that runs is waited for

    void publish(const json& event);      // to every WebSocket client; from any thread
    bool idle_for(std::chrono::milliseconds time) const;   // no request running, no client on /ws

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Whether a Host or Origin header names this machine's loopback address. `host` may have a port.
bool is_loopback_host(std::string_view host) noexcept;
bool is_loopback_origin(std::string_view origin) noexcept;

} // namespace wtng::server
