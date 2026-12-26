// mcp.cpp — see mcp.hpp.
#include "mcp.hpp"

#include <algorithm>
#include <array>
#include <optional>

namespace wtng::server {
namespace {

constexpr std::array<std::string_view, 4> kProtocols = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};

// JSON-RPC error codes.
constexpr int kParseError = -32700, kInvalidRequest = -32600, kMethodNotFound = -32601, kInvalidParams = -32602,
              kInternal = -32603;

struct RpcError {
    int code;
    std::string message;
};

json rpc_error(const json& id, int code, const std::string& message) {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}};
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return out;
}

// Words of letters and digits; "listVolumes" counts as "list" and "volumes" too.
std::vector<std::string> words(std::string_view text) {
    std::vector<std::string> out;
    std::string word;
    const auto flush = [&] {
        if (!word.empty()) out.push_back(lower(word));
        word.clear();
    };
    for (const char c : text) {
        const bool upper = c >= 'A' && c <= 'Z';
        const bool part = upper || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || static_cast<unsigned char>(c) >= 0x80;
        if (!part || (upper && !word.empty() && !(word.back() >= 'A' && word.back() <= 'Z'))) flush();
        if (part) word += c;
    }
    flush();
    return out;
}

// 2 for the same word, 1 if they differ in the ending only ("files" and "file"), else 0.
int similar(std::string_view a, std::string_view b) {
    if (a == b) return 2;
    if (a.size() > b.size()) std::swap(a, b);
    return a.size() >= 3 && b.size() - a.size() <= 3 && b.starts_with(a) ? 1 : 0;
}

int best_match(const std::string& word, const std::vector<std::string>& in) {
    int best = 0;
    for (const std::string& w : in) best = std::max(best, similar(word, w));
    return best;
}

json example_of(const Operation& op) {
    json params = json::object();
    for (const Param& p : op.params) if (!p.example.is_null()) params[p.name] = p.example;
    return {{"operation", op.id}, {"params", std::move(params)}};
}

json describe(const Operation& op) {
    json params = json::object();
    for (const Param& p : op.params) {
        json j = Registry::schema(p);
        j["description"] = p.description;
        if (p.required) j["required"] = true;
        params[p.name] = std::move(j);
    }
    return {{"operation", op.id}, {"summary", op.summary}, {"description", op.description},
            {"params", std::move(params)}, {"example", example_of(op)}};
}

// The recipes of doc/recipes in short: an agent that has read them asks once and needs no `search`.
const char* const kInstructions =
    "Answers questions about disk usage on this machine: what takes the space, where, since when, of which program. Read-only. "
    "Most questions need ONE `invoke`; `path` is absolute or ~:\n"
    "- how full are the disks: listVolumes\n"
    "- what takes the space in a folder: getSummary {path} (its children by size); at any depth: getTop {path, kind: files|directories}; "
    "a folder that is large by many small files is a directory of getTop with many `files` for its size\n"
    "- what kind of data and which programs fill it: getCategories {path}; what no known program claims: getUnnamed {path}\n"
    "- what filled it lately, which program, when, which files: getSpent {path, period: 90m|6h|3d|2w}\n"
    "- what was deleted, what grew or shrank since then: getGrowth {path, period}\n"
    "- what one file or folder is, whose, whether it can be made again: getAbout {path}\n"
    "- how much is old or huge, which file types: getInsights {path}; a row's `query` lists its files with findFiles\n"
    "- files by name, size, age, kind, program: findFiles {path, query: \"*.iso >1g age>1y cat:video app:steam\"}; downloaded from a site: \"from:github.com\"\n"
    "- the sums are less than the disk has used: getDisk {path} (swap, snapshots, what no scan sees), getTrash {path}, getUnreadable {path}\n"
    "Do not check an answer with a second call: the answers agree with each other. `notes` in an answer already say what could not be "
    "read and which other disks lie below the path. A path that was never scanned is scanned when asked about, and a question with a "
    "period (findFiles with added< or age< too) brings the snapshot up to date by itself; for the others invoke `refresh` {path} only if snapshot.age_seconds is too large "
    "for the question. `search` gives the parameters of an operation if a call is refused. "
#if defined(__APPLE__)
    "macOS: the server reads what the program that started it may read. Without Full Disk Access the folders of other apps and of "
    "the system are closed: `notes` of an answer name some of them and say what opens them, getUnreadable lists them all. Use the "
    "paths that listVolumes gives."
#elif defined(_WIN32)
    "Windows: paths are like C:\\Users\\name; every drive letter is a disk of its own. Started elevated, the server reads NTFS "
    "directly and sees everything; otherwise folders of the system and of other users are unreadable (getUnreadable)."
#else
    "Linux: every mount is a disk of its own. An answer about / does not hold /home or /mnt/x if they are other disks: `notes` name "
    "them, ask about each by its path. Bringing a snapshot up to date reads the disk again: seconds for a million files."
#endif
    ;

json tools(const Registry& registry) {
    std::string known;
    for (const Operation& op : registry.operations()) known += (known.empty() ? "" : ", ") + op.id;
    const json annotations = {{"readOnlyHint", true}, {"destructiveHint", false}, {"openWorldHint", false}};
    return json::array({
        {{"name", "search"},
         {"title", "Find a disk usage operation"},
         {"description", "Finds operations for `invoke` (not files: to find files, invoke findFiles). Returns their parameters "
                         "and an example call. An empty query lists all of them."},
         {"inputSchema",
          {{"type", "object"},
           {"properties",
            {{"query", {{"type", "string"}, {"description", "Words, for example: largest directories"}}},
             {"limit", {{"type", "integer"}, {"minimum", 1}, {"maximum", 50}, {"default", 5}}}}}}},
         {"annotations", annotations}},
        {{"name", "invoke"},
         {"title", "Ask about disk usage"},
         {"description", "Runs one operation and returns its answer as JSON. Operations: " + known +
                         ". Example: {\"operation\":\"getSpent\",\"params\":{\"path\":\"~\",\"period\":\"6h\"}}. "
                         "Sizes are bytes on disk, `size` is the same for reading."},
         {"inputSchema",
          {{"type", "object"},
           {"properties",
            {{"operation", {{"type", "string"}, {"description", "The name of the operation"}}},
             {"params", {{"type", "object"}, {"description", "Its parameters"}}}}},
           {"required", json::array({"operation"})}}},
         {"annotations", annotations}},
    });
}

json content(const json& answer, bool failed) {
    json r = {{"content", json::array({{{"type", "text"}, {"text", to_text(answer)}}})}};
    if (failed) r["isError"] = true;
    return r;
}

} // namespace

json Mcp::search(std::string_view query, std::size_t limit) const {
    const auto wanted = words(query);
    std::vector<std::pair<int, const Operation*>> found;
    for (const Operation& op : registry_.operations()) {
        const auto name = words(op.id), summary = words(op.summary), text = words(op.description);
        std::vector<std::string> keys, params;
        for (const std::string& k : op.keywords) for (std::string& w : words(k)) keys.push_back(std::move(w));
        for (const Param& p : op.params) for (std::string& w : words(p.name + " " + p.description)) params.push_back(std::move(w));
        int score = lower(op.id) == lower(query) ? 100 : 0;
        for (const std::string& w : wanted) {
            score += 5 * best_match(w, name) + 4 * best_match(w, keys) + 3 * best_match(w, summary) + best_match(w, text) + best_match(w, params);
        }
        if (score > 0 || wanted.empty()) found.emplace_back(score, &op);
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    json list = json::array();
    for (std::size_t i = 0; i < found.size() && i < limit; ++i) list.push_back(describe(*found[i].second));
    json out = {{"operations", std::move(list)}, {"matches", found.size()}};
    if (found.empty()) {
        json all = json::array();
        for (const Operation& op : registry_.operations()) all.push_back(op.id);
        out["all_operations"] = std::move(all);
    }
    return out;
}

json Mcp::invoke(const std::string& operation, const json& params, const Progress& progress) const {
    const Operation* op = registry_.find(operation);
    if (!op) {
        std::string known;
        for (const Operation& o : registry_.operations()) known += (known.empty() ? "" : ", ") + o.id;
        throw ApiError(404, "unknown_operation", "There is no operation '" + operation + "'.", "Operations: " + known + ".");
    }
    std::optional<ApiError> problem;
    try {
        return registry_.call(*op, params, progress);
    } catch (const ApiError& e) {
        problem = e;
    }
    // A question about a place nobody scanned, or that is newer than the snapshot around it:
    // scan it, then answer.
    const Operation* scan = registry_.find("startScan");
    const bool newer = problem->code == "not_in_snapshot";
    if ((problem->code != "not_scanned" && !newer) || !scan || !params.contains("path")) throw *problem;
    json job;
    try {
        job = registry_.call(*scan, {{"path", params["path"]}}, progress);
    } catch (const ApiError& e) {
        if (!newer || e.code != "not_a_directory") throw;
    }
    if (job.is_null()) throw *problem;       // a new file: only a refresh can find it
    if (job.at("state") == "running") {
        throw ApiError(409, "scanning", "This place is scanned for the first time and that takes a while: " +
                       std::to_string(job.at("entries").get<std::uint64_t>()) + " entries so far.",
                       "Invoke getScan with {\"id\":\"" + job.at("id").get<std::string>() + "\",\"wait_ms\":30000}, then ask again.");
    }
    return registry_.call(*op, params, progress);
}

json Mcp::call_tool(const json& params, const Progress& progress) const {
    if (!params.is_object() || !params.contains("name") || !params["name"].is_string()) {
        throw RpcError{kInvalidParams, "tools/call needs the name of a tool"};
    }
    const std::string name = params["name"];
    const json args = params.contains("arguments") && !params["arguments"].is_null() ? params["arguments"] : json::object();
    if (!args.is_object()) throw RpcError{kInvalidParams, "arguments must be an object"};
    if (name != "search" && name != "invoke") throw RpcError{kInvalidParams, "Unknown tool: " + name + ". There are search and invoke."};
    // What goes wrong from here on the model can put right, so it is told in the result.
    try {
        if (name == "search") {
            const json query = args.value("query", json("")), limit = args.value("limit", json(5));
            const std::int64_t count = limit.is_number_integer() ? limit.get<std::int64_t>() : 0;
            if (!query.is_string() || count < 1 || count > 50) {
                throw ApiError(400, "invalid_argument", "query must be text and limit a number from 1 to 50.");
            }
            return content(search(query.get_ref<const std::string&>(), static_cast<std::size_t>(count)), false);
        }
        if (!args.contains("operation") || !args["operation"].is_string()) {
            throw ApiError(400, "invalid_argument", "invoke needs the name of an operation.",
                           "For example {\"operation\":\"listVolumes\"}. `search` finds operations.");
        }
        json op_params = args.contains("params") && !args["params"].is_null() ? args["params"] : json::object();
        // Some clients send nested objects as text.
        if (op_params.is_string()) op_params = json::parse(op_params.get_ref<const std::string&>(), nullptr, false);
        if (!op_params.is_object()) throw ApiError(400, "invalid_argument", "params must be an object.");
        return content(invoke(args["operation"], op_params, progress), false);
    } catch (const ApiError& e) {
        return content(e.to_json(), true);
    }
}

Mcp::Reply Mcp::handle(std::string_view body, const std::function<void(const std::string&)>& notify) const {
    const json request = json::parse(body, nullptr, false);
    if (request.is_discarded()) return {400, to_text(rpc_error(nullptr, kParseError, "The body is not valid JSON."))};
    const auto invalid = [](const json& id, const char* why) { return Reply{400, to_text(rpc_error(id, kInvalidRequest, why))}; };
    if (request.is_array()) return invalid(nullptr, "Batches are not supported.");
    if (!request.is_object()) return invalid(nullptr, "A request is an object.");
    const bool has_id = request.contains("id");
    const json id = has_id ? request["id"] : json(nullptr);
    if (has_id && !id.is_string() && !id.is_number()) return invalid(nullptr, "id must be text or a number.");
    if (request.value("jsonrpc", json()) != "2.0") return invalid(id, "jsonrpc must be \"2.0\".");
    if (!request.contains("method")) {
        // An answer to a request of ours; we never send any.
        if (request.contains("result") || request.contains("error")) return {202, ""};
        return invalid(id, "There is no method.");
    }
    if (!request["method"].is_string()) return invalid(id, "method must be text.");
    if (!has_id) return {202, ""};

    const std::string method = request["method"];
    const json params = request.contains("params") ? request["params"] : json::object();
    json result;
    try {
        if (method == "initialize") {
            const json wish = params.is_object() ? params.value("protocolVersion", json()) : json();
            const std::string asked = wish.is_string() ? wish.get<std::string>() : std::string();
            std::string_view version = kProtocols.front();
            for (const std::string_view known : kProtocols) if (asked == known) version = known;
            result = {{"protocolVersion", version},
                      {"capabilities", {{"tools", json::object()}}},
                      {"serverInfo", {{"name", "wtng"}, {"title", "Disk usage"}, {"version", version_}}},
                      {"instructions", kInstructions}};
        } else if (method == "ping") {
            result = json::object();
        } else if (method == "tools/list") {
            result = {{"tools", tools(registry_)}};
        } else if (method == "tools/call") {
            Progress progress;
            const json meta = params.is_object() ? params.value("_meta", json()) : json();
            const json token = meta.is_object() ? meta.value("progressToken", json()) : json();
            if (notify && (token.is_string() || token.is_number_integer())) {
                // The protocol wants every value to be larger than the last one.
                progress = [&notify, token, last = std::int64_t{-1}](std::uint64_t done, const std::string& message) mutable {
                    last = std::max(last + 1, static_cast<std::int64_t>(done));
                    notify(to_text({{"jsonrpc", "2.0"}, {"method", "notifications/progress"},
                                    {"params", {{"progressToken", token}, {"progress", last}, {"message", message}}}}));
                };
            }
            result = call_tool(params, progress);
        } else {
            return {200, to_text(rpc_error(id, kMethodNotFound, "Unknown method: " + method))};
        }
    } catch (const RpcError& e) {
        return {200, to_text(rpc_error(id, e.code, e.message))};
    } catch (const std::exception& e) {
        return {200, to_text(rpc_error(id, kInternal, e.what()))};
    }
    return {200, to_text({{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}})};
}

} // namespace wtng::server
