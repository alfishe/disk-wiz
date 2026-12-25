// registry.hpp — the operations the server offers (doc 18 §3). Routes, argument checking and
// openapi.json all come from here, so they cannot disagree. Knows nothing about sockets.
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace wtng::server {

using json = nlohmann::ordered_json;

// Thrown by handlers and argument checks; becomes {code, message, hint} with this HTTP status.
struct ApiError : std::runtime_error {
    ApiError(int http_status, std::string error_code, const std::string& message, std::string what_next = "")
        : std::runtime_error(message), status(http_status), code(std::move(error_code)), hint(std::move(what_next)) {}
    json to_json() const;

    int status;
    std::string code;   // stable, for programs
    std::string hint;   // what to call or change next
};

enum class ParamType { String, Integer, Boolean };

// Told how far a long operation is: entries read so far, and a line for people.
using Progress = std::function<void(std::uint64_t done, const std::string& message)>;

struct Param {
    std::string name{};
    ParamType type = ParamType::String;
    std::string description{};
    bool required = false;
    json fallback = nullptr;                 // the value when absent; null: the handler sees none
    std::optional<std::int64_t> min{}, max{};  // Integer only
    std::vector<std::string> choices{};      // String only
    json example = nullptr;                  // for the example call that `search` shows
};

struct Operation {
    std::string id;                          // "getSummary"
    std::string method;                      // GET, POST or DELETE
    std::string path;                        // "/api/v1/scans/{id}"
    std::string summary;                     // one line
    std::string description{};
    std::vector<std::string> keywords{};     // words an agent may use that the text does not have
    std::vector<Param> params{};             // those named in the path too
    json result = json::object();            // JSON schema of the answer
    std::function<json(const json& args, const Progress& progress)> run;   // progress may be empty
};

class Registry {
public:
    // Throws std::logic_error if the operation is incomplete or clashes with another one.
    void add(Operation op);

    const std::vector<Operation>& operations() const noexcept { return ops_; }
    const Operation* find(std::string_view id) const noexcept;

    // The operation for a request, with the path parameters as text. Throws 404 or 405.
    struct Route {
        const Operation* op;
        std::vector<std::pair<std::string, std::string>> path_args;
    };
    Route route(std::string_view method, std::string_view path) const;

    // Checks the arguments, fills in defaults and runs the operation.
    json call(const Operation& op, const json& args, const Progress& progress = {}) const;

    // A whole request: route, read the arguments from the path, the query string and (POST) a
    // JSON body, call. Throws ApiError.
    json request(std::string_view method, std::string_view path, std::string_view query, std::string_view body) const;

    json openapi(const std::string& version) const;
    static json schema(const Param& p);      // type, limits, default, choices

private:
    json check(const Operation& op, const json& args) const;
    std::vector<Operation> ops_;
};

// %XX and, in a query, '+'. Throws 400 if malformed or not UTF-8.
std::string percent_decode(std::string_view text, bool plus_is_space);
bool is_utf8(std::string_view text) noexcept;

// JSON text for the wire. Names that are not UTF-8 get replacement characters.
std::string to_text(const json& value);

} // namespace wtng::server
