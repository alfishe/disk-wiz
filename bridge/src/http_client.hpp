// http_client.hpp — one HTTP/1.1 request over a new TCP connection to this machine.
#pragma once

#include <functional>
#include <string_view>
#include <string>

namespace wtng::bridge {

struct Endpoint {
    std::string host = "127.0.0.1";
    int port = 0;
    std::string path = "/mcp";
    std::string token;
};

// "http://host[:port][/path]". False for anything else.
bool parse_url(const std::string& url, Endpoint& out);

enum class Outcome {
    Ok,            // an answer was read to its end
    Unreachable,   // no connection: the request was certainly not seen
    Lost,          // it broke afterwards: the request may have been carried out
};

struct Response {
    Outcome outcome = Outcome::Unreachable;
    int status = 0;
    std::string body;      // empty for an event stream: its events went to on_event
    std::string problem;   // what went wrong, for people
    bool stream = false;   // it was an event stream
};

// `on_event` gets the data of every server-sent event as it comes.
Response request(const Endpoint& to, const std::string& method, const std::string& path, const std::string& body,
                 const std::function<void(const std::string&)>& on_event, int timeout_seconds);

// The parts that read what a server sent, apart from the socket so that they can be tested.
class ResponseReader {
public:
    explicit ResponseReader(std::function<void(const std::string&)> on_event) : on_event_(std::move(on_event)) {}

    // Takes bytes as they come. False once nothing more is wanted: done() or failed().
    bool feed(std::string_view bytes);
    void end_of_stream();         // the server closed the connection

    bool done() const noexcept { return state_ == State::Done; }
    bool failed() const noexcept { return state_ == State::Failed; }
    int status() const noexcept { return status_; }
    bool stream() const noexcept { return stream_; }
    std::string& body() noexcept { return body_; }

private:
    enum class State { Head, Length, ChunkSize, ChunkData, ChunkEnd, Trailer, UntilClose, Done, Failed };
    bool line(std::string& out);  // takes one line off the buffer
    void head(const std::string& text);
    void payload(std::string_view bytes);
    void events();

    std::function<void(const std::string&)> on_event_;
    State state_ = State::Head;
    std::string buffer_, body_, event_text_, event_data_;
    std::size_t left_ = 0;
    int status_ = 0;
    bool stream_ = false;
};

} // namespace wtng::bridge
