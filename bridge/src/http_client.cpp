// http_client.cpp — see http_client.hpp.
#include "http_client.hpp"

#include <algorithm>
#include <charconv>
#include <cstring>

#if defined(_WIN32)
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <cerrno>
#  include <fcntl.h>
#  include <netdb.h>
#  include <sys/socket.h>
#  include <sys/time.h>
#  include <unistd.h>
#endif

namespace wtng::bridge {
namespace {

constexpr std::size_t kMaxHead = 64 * 1024;
constexpr std::size_t kMaxBody = 256 * 1024 * 1024;

#if defined(_WIN32)
using Handle = SOCKET;
constexpr Handle kNone = INVALID_SOCKET;
void close_socket(Handle h) { ::closesocket(h); }
std::string last_problem() {
    const int e = ::WSAGetLastError();
    return e == WSAECONNREFUSED ? "connection refused" : e == WSAETIMEDOUT ? "timed out" : "socket error " + std::to_string(e);
}
#else
using Handle = int;
constexpr Handle kNone = -1;
void close_socket(Handle h) { ::close(h); }
std::string last_problem() { return errno == EAGAIN || errno == EWOULDBLOCK ? "timed out" : std::strerror(errno); }
#endif

struct Connection {
    Handle handle = kNone;
    ~Connection() { if (handle != kNone) close_socket(handle); }
};

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

} // namespace

bool parse_url(const std::string& url, Endpoint& out) {
    constexpr std::string_view kScheme = "http://";
    if (!url.starts_with(kScheme)) return false;
    std::string_view rest = std::string_view(url).substr(kScheme.size());
    const auto slash = rest.find('/');
    const std::string_view path = slash == std::string_view::npos ? "/mcp" : rest.substr(slash);
    rest = rest.substr(0, slash);
    std::string_view host = rest, port = "80";
    const auto bracket = rest.starts_with('[') ? rest.find(']') : 0;
    if (bracket == std::string_view::npos) return false;
    if (const auto colon = rest.find(':', bracket); colon != std::string_view::npos) {
        host = rest.substr(0, colon);
        port = rest.substr(colon + 1);
    }
    int number = 0;
    const auto r = std::from_chars(port.data(), port.data() + port.size(), number);
    if (r.ec != std::errc{} || r.ptr != port.data() + port.size() || number < 1 || number > 65535 || host.empty()) return false;
    for (const char c : url) if (static_cast<unsigned char>(c) <= ' ' || c == 0x7F) return false;   // would break the request
    out.host = host;
    out.port = number;
    out.path = path;
    return true;
}

bool ResponseReader::line(std::string& out) {
    const auto at = buffer_.find('\n');
    if (at == std::string::npos) {
        if (buffer_.size() > kMaxHead) state_ = State::Failed;
        return false;
    }
    out = buffer_.substr(0, at);
    if (!out.empty() && out.back() == '\r') out.pop_back();
    buffer_.erase(0, at + 1);
    return true;
}

void ResponseReader::head(const std::string& text) {
    if (!text.starts_with("HTTP/1.") || text.size() < 12) { state_ = State::Failed; return; }
    const char* code = text.data() + 9;
    if (std::from_chars(code, code + 3, status_).ptr != code + 3 || status_ < 100) { state_ = State::Failed; return; }
    bool chunked = false, sized = false;
    left_ = 0;
    stream_ = false;
    for (std::size_t at = text.find('\n'); at != std::string::npos;) {
        const std::size_t next = text.find('\n', at + 1);
        std::string field = text.substr(at + 1, next == std::string::npos ? next : next - at - 1);
        at = next;
        const auto colon = field.find(':');
        if (colon == std::string::npos) continue;
        const std::string name = lower(field.substr(0, colon));
        std::string value = field.substr(colon + 1);
        value.erase(0, value.find_first_not_of(" \t"));
        value.erase(value.find_last_not_of(" \t\r") + 1);
        if (name == "content-length") {
            const auto r = std::from_chars(value.data(), value.data() + value.size(), left_);
            if (r.ec != std::errc{} || r.ptr != value.data() + value.size() || left_ > kMaxBody) { state_ = State::Failed; return; }
            sized = true;
        } else if (name == "transfer-encoding") {
            chunked = lower(value) == "chunked";
        } else if (name == "content-type") {
            stream_ = lower(value).starts_with("text/event-stream");
        }
    }
    if (status_ >= 100 && status_ < 200) state_ = State::Head;       // "continue": the answer follows
    else if (status_ == 204 || status_ == 304) state_ = State::Done;
    else if (chunked) state_ = State::ChunkSize;
    else if (sized) state_ = left_ == 0 ? State::Done : State::Length;
    else state_ = State::UntilClose;
}

void ResponseReader::payload(std::string_view bytes) {
    if (stream_) {
        event_text_.append(bytes);
        events();
    } else {
        body_.append(bytes);
    }
    if (body_.size() > kMaxBody || event_text_.size() > kMaxBody || event_data_.size() > kMaxBody) state_ = State::Failed;
}

// An event ends with an empty line. One that breaks off before it is dropped, as the standard says.
void ResponseReader::events() {
    std::size_t from = 0;
    for (;;) {
        const auto at = event_text_.find('\n', from);
        if (at == std::string::npos) break;
        std::string_view l = std::string_view(event_text_).substr(from, at - from);
        if (l.ends_with('\r')) l.remove_suffix(1);
        from = at + 1;
        if (l.empty()) {
            if (!event_data_.empty() && on_event_) on_event_(event_data_);
            event_data_.clear();
        } else if (l.starts_with("data:")) {
            l.remove_prefix(5);
            if (l.starts_with(' ')) l.remove_prefix(1);
            if (!event_data_.empty()) event_data_ += '\n';
            event_data_ += l;
        }
    }
    event_text_.erase(0, from);
}

bool ResponseReader::feed(std::string_view bytes) {
    buffer_.append(bytes);
    std::string text;
    while (!done() && !failed()) {
        switch (state_) {
            case State::Head: {
                const auto end = buffer_.find("\r\n\r\n");
                if (end == std::string::npos) {
                    if (buffer_.size() > kMaxHead) state_ = State::Failed;
                    return !failed();
                }
                text = buffer_.substr(0, end);
                buffer_.erase(0, end + 4);
                head(text);
                break;
            }
            case State::Length:
            case State::ChunkData: {
                if (buffer_.empty()) return true;
                const std::size_t n = std::min(left_, buffer_.size());
                payload(std::string_view(buffer_).substr(0, n));
                buffer_.erase(0, n);
                left_ -= n;
                if (failed() || left_ != 0) break;
                state_ = state_ == State::Length ? State::Done : State::ChunkEnd;
                break;
            }
            case State::ChunkSize: {
                if (!line(text)) return !failed();
                text = text.substr(0, text.find(';'));
                const auto r = std::from_chars(text.data(), text.data() + text.size(), left_, 16);
                if (r.ec != std::errc{} || r.ptr != text.data() + text.size() || left_ > kMaxBody) state_ = State::Failed;
                else state_ = left_ == 0 ? State::Trailer : State::ChunkData;
                break;
            }
            case State::ChunkEnd:
                if (!line(text)) return !failed();
                state_ = text.empty() ? State::ChunkSize : State::Failed;
                break;
            case State::Trailer:
                if (!line(text)) return !failed();
                if (text.empty()) state_ = State::Done;
                break;
            case State::UntilClose:
                payload(buffer_);
                buffer_.clear();
                return !failed();
            case State::Done:
            case State::Failed:
                break;
        }
    }
    return false;
}

void ResponseReader::end_of_stream() {
    if (state_ == State::UntilClose) {
        state_ = State::Done;
    } else if (state_ != State::Done) {
        state_ = State::Failed;
    }
}

Response request(const Endpoint& to, const std::string& method, const std::string& path, const std::string& body,
                 const std::function<void(const std::string&)>& on_event, int timeout_seconds) {
#if defined(_WIN32)
    static const int started = [] { WSADATA d; return ::WSAStartup(MAKEWORD(2, 2), &d); }();
    if (started != 0) return {Outcome::Unreachable, 0, "", "Winsock does not start"};
#endif
    Response out;
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    std::string host = to.host;
    if (host.starts_with('[')) host = host.substr(1, host.size() - 2);
    if (::getaddrinfo(host.c_str(), std::to_string(to.port).c_str(), &hints, &found) != 0) {
        out.problem = "unknown host " + to.host;
        return out;
    }
    Connection c;
    for (const addrinfo* a = found; a; a = a->ai_next) {
        c.handle = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (c.handle == kNone) { out.problem = last_problem(); continue; }
#if !defined(_WIN32)
        ::fcntl(c.handle, F_SETFD, FD_CLOEXEC);   // the server we may start must not inherit it
#endif
        if (::connect(c.handle, a->ai_addr, static_cast<socklen_t>(a->ai_addrlen)) == 0) break;
        out.problem = last_problem();
        close_socket(c.handle);
        c.handle = kNone;
    }
    ::freeaddrinfo(found);
    if (c.handle == kNone) return out;

#if defined(_WIN32)
    const DWORD limit = static_cast<DWORD>(timeout_seconds) * 1000;
#else
    const timeval limit{timeout_seconds, 0};
#endif
    for (const int option : {SO_RCVTIMEO, SO_SNDTIMEO}) {
        ::setsockopt(c.handle, SOL_SOCKET, option, reinterpret_cast<const char*>(&limit), sizeof limit);
    }
#if defined(__APPLE__)
    const int on = 1;
    ::setsockopt(c.handle, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif

    std::string text = method + " " + path + " HTTP/1.1\r\nHost: " + to.host + ":" + std::to_string(to.port) +
                       "\r\nAccept: application/json, text/event-stream\r\nConnection: close\r\n";
    if (!to.token.empty()) text += "Authorization: Bearer " + to.token + "\r\n";
    if (method == "POST") text += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    text += "\r\n" + body;

    out.outcome = Outcome::Lost;
#if defined(__linux__)
    constexpr int kFlags = MSG_NOSIGNAL;
#else
    constexpr int kFlags = 0;
#endif
    for (std::string_view rest = text; !rest.empty();) {
        const std::size_t part = std::min<std::size_t>(rest.size(), 1024 * 1024);
#if defined(_WIN32)
        const int n = ::send(c.handle, rest.data(), static_cast<int>(part), kFlags);
#else
        const ssize_t n = ::send(c.handle, rest.data(), part, kFlags);
        if (n < 0 && errno == EINTR) continue;
#endif
        // The server may refuse a large body early and close: read what it said.
        if (n <= 0) { out.problem = last_problem(); break; }
        rest.remove_prefix(static_cast<std::size_t>(n));
    }

    ResponseReader reader(on_event);
    char part[64 * 1024];
    for (;;) {
#if defined(_WIN32)
        const int n = ::recv(c.handle, part, sizeof part, 0);
#else
        const ssize_t n = ::recv(c.handle, part, sizeof part, 0);
        if (n < 0 && errno == EINTR) continue;
#endif
        if (n < 0) { out.problem = last_problem(); break; }
        if (n == 0) { reader.end_of_stream(); break; }
        if (!reader.feed({part, static_cast<std::size_t>(n)})) break;
    }
    if (reader.done()) {
        out.outcome = Outcome::Ok;
        out.status = reader.status();
        out.stream = reader.stream();
        out.body = std::move(reader.body());
        out.problem.clear();
    } else if (out.problem.empty()) {
        out.problem = reader.failed() ? "the answer broke off or is not HTTP" : "the connection was closed";
    }
    return out;
}

} // namespace wtng::bridge
