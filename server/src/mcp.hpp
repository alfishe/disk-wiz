// mcp.hpp — the Model Context Protocol over the registry: two tools, `search` finds an
// operation and `invoke` runs it (doc 18 §4). Stateless; knows nothing about HTTP.
#pragma once

#include "registry.hpp"

#include <functional>
#include <string>
#include <string_view>

namespace wtng::server {

class Mcp {
public:
    Mcp(const Registry& registry, std::string version) : registry_(registry), version_(std::move(version)) {}

    struct Reply {
        int status = 200;    // HTTP
        std::string body;    // one JSON-RPC message, or empty for a notification
    };
    // `notify` gets whole JSON-RPC notifications while the call runs; only calls that carry a
    // progressToken produce any. It may be empty.
    Reply handle(std::string_view body, const std::function<void(const std::string& message)>& notify = {}) const;

    // Operations that match, best first; all of them for an empty query.
    json search(std::string_view query, std::size_t limit) const;

private:
    json call_tool(const json& params, const Progress& progress) const;
    json invoke(const std::string& operation, const json& params, const Progress& progress) const;

    const Registry& registry_;
    const std::string version_;
};

} // namespace wtng::server
