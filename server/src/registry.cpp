// registry.cpp — see registry.hpp.
#include "registry.hpp"

#include <algorithm>
#include <charconv>

namespace wtng::server {
namespace {

std::vector<std::string_view> split(std::string_view text, char by) {
    std::vector<std::string_view> parts;
    for (;;) {
        const auto at = text.find(by);
        parts.push_back(text.substr(0, at));
        if (at == std::string_view::npos) return parts;
        text.remove_prefix(at + 1);
    }
}

// "{id}" -> "id", anything else -> nothing.
std::string_view placeholder(std::string_view segment) {
    if (segment.size() < 3 || segment.front() != '{' || segment.back() != '}') return {};
    return segment.substr(1, segment.size() - 2);
}

const char* type_name(ParamType t) {
    switch (t) {
        case ParamType::Integer: return "integer";
        case ParamType::Boolean: return "boolean";
        case ParamType::String: break;
    }
    return "string";
}

const Param* find_param(const Operation& op, std::string_view name) {
    const auto it = std::find_if(op.params.begin(), op.params.end(), [&](const Param& p) { return p.name == name; });
    return it == op.params.end() ? nullptr : &*it;
}

std::string names_of(const Operation& op) {
    if (op.params.empty()) return "This operation takes no parameters.";
    std::string s = "Parameters:";
    for (const Param& p : op.params) s += (&p == &op.params.front() ? " " : ", ") + p.name;
    return s + ".";
}

[[noreturn]] void bad_argument(const Operation& op, const std::string& message) {
    throw ApiError(400, "invalid_argument", message, names_of(op));
}

// Text from a URL as the type the parameter has. Text that does not fit stays text, and
// check() then says what was expected.
json from_text(const Param& p, const std::string& text) {
    if (p.type == ParamType::Integer) {
        std::int64_t value = 0;
        const char* end = text.data() + text.size();
        const auto r = std::from_chars(text.data(), end, value);
        if (r.ec == std::errc{} && r.ptr == end) return value;
    } else if (p.type == ParamType::Boolean) {
        if (text == "true" || text == "1") return true;
        if (text == "false" || text == "0") return false;
    }
    return text;
}

void put(const Operation& op, json& args, const std::string& name, json value) {
    if (args.contains(name)) bad_argument(op, "Parameter '" + name + "' is given twice.");
    args[name] = std::move(value);
}

} // namespace

json ApiError::to_json() const {
    json e;
    e["code"] = code;
    e["message"] = what();
    if (!hint.empty()) e["hint"] = hint;
    return json{{"error", std::move(e)}};
}

bool is_utf8(std::string_view s) noexcept {
    for (std::size_t i = 0; i < s.size();) {
        const auto byte = [&](std::size_t at) { return static_cast<unsigned char>(s[at]); };
        const unsigned char c = byte(i);
        std::size_t more = 0;
        std::uint32_t code = 0, least = 0;
        if (c < 0x80) { ++i; continue; }
        if ((c & 0xE0) == 0xC0) { more = 1; code = c & 0x1Fu; least = 0x80; }
        else if ((c & 0xF0) == 0xE0) { more = 2; code = c & 0x0Fu; least = 0x800; }
        else if ((c & 0xF8) == 0xF0) { more = 3; code = c & 0x07u; least = 0x10000; }
        else return false;
        if (s.size() - i <= more) return false;
        for (std::size_t k = 1; k <= more; ++k) {
            if ((byte(i + k) & 0xC0) != 0x80) return false;
            code = (code << 6) | (byte(i + k) & 0x3Fu);
        }
        if (code < least || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return false;
        i += more + 1;
    }
    return true;
}

std::string percent_decode(std::string_view text, bool plus_is_space) {
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '+' && plus_is_space) {
            out += ' ';
        } else if (text[i] == '%') {
            const int high = i + 1 < text.size() ? digit(text[i + 1]) : -1;
            const int low = i + 2 < text.size() ? digit(text[i + 2]) : -1;
            if (high < 0 || low < 0) {
                throw ApiError(400, "invalid_argument", "Malformed %-escape in the URL.", "Write a literal % as %25.");
            }
            out += static_cast<char>(high * 16 + low);
            i += 2;
        } else {
            out += text[i];
        }
    }
    if (!is_utf8(out)) throw ApiError(400, "invalid_argument", "The URL does not decode to UTF-8.",
                                       "Percent-encode the UTF-8 bytes of the text.");
    return out;
}

std::string to_text(const json& value) {
    return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

void Registry::add(Operation op) {
    const auto fail = [&](const std::string& why) { throw std::logic_error("operation '" + op.id + "': " + why); };
    if (op.id.empty() || op.summary.empty() || op.description.empty()) fail("needs an id, a summary and a description");
    if (op.method != "GET" && op.method != "POST" && op.method != "DELETE") fail("unknown method " + op.method);
    if (!op.path.starts_with('/')) fail("the path must start with /");
    if (!op.run) fail("has no handler");
    if (find(op.id)) fail("the id is taken");
    for (const auto part : split(op.path, '/')) {
        const auto name = placeholder(part);
        if (name.empty()) continue;
        const Param* p = find_param(op, name);
        if (!p || !p->required) fail("path parameter " + std::string(name) + " is not declared as required");
    }
    // Two paths clash if some request would match both.
    const auto mine = split(op.path, '/');
    for (const Operation& other : ops_) {
        const auto theirs = split(other.path, '/');
        if (other.method != op.method || theirs.size() != mine.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < mine.size(); ++i) {
            same = same && (mine[i] == theirs[i] || !placeholder(mine[i]).empty() || !placeholder(theirs[i]).empty());
        }
        if (same) fail("the path clashes with " + other.id);
    }
    ops_.push_back(std::move(op));
}

const Operation* Registry::find(std::string_view id) const noexcept {
    const auto it = std::find_if(ops_.begin(), ops_.end(), [&](const Operation& op) { return op.id == id; });
    return it == ops_.end() ? nullptr : &*it;
}

Registry::Route Registry::route(std::string_view method, std::string_view path) const {
    const auto parts = split(path, '/');
    std::string allowed;
    for (const Operation& op : ops_) {
        const auto pattern = split(op.path, '/');
        if (pattern.size() != parts.size()) continue;
        Route r{&op, {}};
        bool match = true;
        for (std::size_t i = 0; match && i < parts.size(); ++i) {
            if (const auto name = placeholder(pattern[i]); !name.empty()) {
                match = !parts[i].empty();
                if (match) r.path_args.emplace_back(name, percent_decode(parts[i], false));
            } else {
                match = pattern[i] == parts[i];
            }
        }
        if (!match) continue;
        if (op.method == method) return r;
        allowed += (allowed.empty() ? "" : ", ") + op.method;
    }
    if (!allowed.empty()) throw ApiError(405, "method_not_allowed", "This path does not take " + std::string(method) + ".", "Allowed: " + allowed + ".");
    throw ApiError(404, "unknown_path", "There is no such operation.", "GET /openapi.json lists all of them.");
}

json Registry::check(const Operation& op, const json& args) const {
    if (!args.is_object()) bad_argument(op, "The arguments must be a JSON object.");
    for (const auto& [name, value] : args.items()) {
        if (!find_param(op, name)) bad_argument(op, "Unknown parameter '" + name + "'.");
    }
    json out = json::object();
    for (const Param& p : op.params) {
        const auto it = args.find(p.name);
        if (it == args.end() || it->is_null()) {
            if (p.required) bad_argument(op, "Parameter '" + p.name + "' is required: " + p.description);
            if (!p.fallback.is_null()) out[p.name] = p.fallback;
            continue;
        }
        const bool fits = p.type == ParamType::Integer   ? it->is_number_integer()
                          : p.type == ParamType::Boolean ? it->is_boolean()
                                                         : it->is_string();
        if (!fits) bad_argument(op, "Parameter '" + p.name + "' must be of type " + type_name(p.type) + ".");
        if (p.type == ParamType::Integer) {
            // A number above INT64_MAX is stored unsigned and would turn negative in get<>.
            const bool huge = it->is_number_unsigned() && it->get<std::uint64_t>() > static_cast<std::uint64_t>(INT64_MAX);
            const std::int64_t v = huge ? INT64_MAX : it->get<std::int64_t>();
            if (huge || (p.min && v < *p.min) || (p.max && v > *p.max)) {
                bad_argument(op, "Parameter '" + p.name + "' must be between " +
                                     (p.min ? std::to_string(*p.min) : "any") + " and " +
                                     (p.max ? std::to_string(*p.max) : "any") + ".");
            }
        }
        if (!p.choices.empty() && std::find(p.choices.begin(), p.choices.end(), it->get<std::string>()) == p.choices.end()) {
            std::string list;
            for (const auto& c : p.choices) list += (list.empty() ? "" : ", ") + c;
            bad_argument(op, "Parameter '" + p.name + "' must be one of: " + list + ".");
        }
        out[p.name] = *it;
    }
    return out;
}

json Registry::call(const Operation& op, const json& args, const Progress& progress) const { return op.run(check(op, args), progress); }

json Registry::request(std::string_view method, std::string_view path, std::string_view query, std::string_view body) const {
    const Route r = route(method, path);
    json args = json::object();
    if (!body.empty()) {
        if (method != "POST") bad_argument(*r.op, "Only POST takes a body; put the parameters into the URL.");
        args = json::parse(body, nullptr, false);
        if (args.is_discarded()) bad_argument(*r.op, "The body is not valid JSON.");
        if (!args.is_object()) bad_argument(*r.op, "The body must be a JSON object.");
    }
    for (const auto& [name, text] : r.path_args) put(*r.op, args, name, from_text(*find_param(*r.op, name), text));
    if (!query.empty()) {
        for (const auto pair : split(query, '&')) {
            if (pair.empty()) continue;
            const auto eq = pair.find('=');
            const std::string name = percent_decode(pair.substr(0, eq), true);
            const Param* p = find_param(*r.op, name);
            if (!p) bad_argument(*r.op, "Unknown parameter '" + name + "'.");
            put(*r.op, args, name, from_text(*p, eq == std::string_view::npos ? "" : percent_decode(pair.substr(eq + 1), true)));
        }
    }
    return call(*r.op, args);
}

json Registry::schema(const Param& p) {
    json s;
    s["type"] = type_name(p.type);
    if (p.min) s["minimum"] = *p.min;
    if (p.max) s["maximum"] = *p.max;
    if (!p.choices.empty()) s["enum"] = p.choices;
    if (!p.fallback.is_null()) s["default"] = p.fallback;
    return s;
}

json Registry::openapi(const std::string& version) const {
    json doc;
    doc["openapi"] = "3.1.0";
    doc["info"] = {{"title", "DiskWiz agent API"},
                   {"version", version},
                   {"description", "Answers questions about disk usage from snapshots of the file system. Read-only. "
                                   "Sizes are bytes; `allocated` is the space taken on disk."}};
    doc["security"] = json::array({{{"token", json::array()}}});
    json paths = json::object();
    for (const Operation& op : ops_) {
        json o;
        o["operationId"] = op.id;
        o["summary"] = op.summary;
        o["description"] = op.description;
        if (!op.keywords.empty()) o["x-keywords"] = op.keywords;
        json parameters = json::array();
        json body;
        for (const Param& p : op.params) {
            const bool in_path = op.path.find("{" + p.name + "}") != std::string::npos;
            json s = schema(p);
            if (op.method == "POST" && !in_path) {
                s["description"] = p.description;
                body["type"] = "object";
                body["properties"][p.name] = std::move(s);
                if (p.required) body["required"].push_back(p.name);
            } else {
                parameters.push_back({{"name", p.name}, {"in", in_path ? "path" : "query"}, {"required", p.required},
                                      {"description", p.description}, {"schema", std::move(s)}});
            }
        }
        if (!parameters.empty()) o["parameters"] = std::move(parameters);
        if (!body.is_null()) {
            o["requestBody"]["required"] = body.contains("required");
            o["requestBody"]["content"]["application/json"]["schema"] = std::move(body);
        }
        o["responses"]["200"]["description"] = "The answer";
        o["responses"]["200"]["content"]["application/json"]["schema"] = op.result;
        o["responses"]["default"] = {{"$ref", "#/components/responses/Error"}};
        std::string method = op.method;
        for (char& c : method) c = static_cast<char>(c - 'A' + 'a');
        paths[op.path][method] = std::move(o);
    }
    doc["paths"] = std::move(paths);
    doc["components"]["securitySchemes"]["token"] = {{"type", "http"}, {"scheme", "bearer"},
        {"description", "The token in the server's instance file."}};
    json error = {{"type", "object"}, {"required", {"code", "message"}},
                  {"properties", {{"code", {{"type", "string"}}}, {"message", {{"type", "string"}}},
                                  {"hint", {{"type", "string"}, {"description", "What to do next"}}}}}};
    json envelope = {{"type", "object"}, {"required", json::array({"error"})}, {"properties", {{"error", std::move(error)}}}};
    doc["components"]["responses"]["Error"]["description"] = "The request failed";
    doc["components"]["responses"]["Error"]["content"]["application/json"]["schema"] = std::move(envelope);
    return doc;
}

} // namespace wtng::server
