// main.cpp — wtng-mcp-bridge: MCP over stdio for agents, forwarded to `wtng-cli serve`.
#include "bridge.hpp"
#include "instance.hpp"
#include "launcher.hpp"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>

#if defined(_WIN32)
#  include <fcntl.h>
#  include <io.h>
#endif

int main(int argc, char** argv) {
    wtng::bridge::Options options;
    std::string url;
    if (const char* given = std::getenv("WTNG_MCP_URL")) url = given;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--url" && i + 1 < argc) {
            url = argv[++i];
        } else {
            const bool help = a == "-h" || a == "--help";
            std::fprintf(help ? stdout : stderr,
                         "usage: wtng-mcp-bridge [--url http://127.0.0.1:PORT/mcp]\n"
                         "\n"
                         "An MCP server on stdin and stdout for AI agents. It passes every message to\n"
                         "`wtng-cli serve` and starts that if it does not run.\n"
                         "\n"
                         "  --url           use the server there and never start one (also WTNG_MCP_URL);\n"
                         "                  its token is taken from WTNG_MCP_TOKEN\n"
                         "  WTNG_CLI        the wtng-cli to start, if it is not next to this program\n"
                         "  WTNG_STATE_DIR  where the server keeps server.json\n");
            return help ? 0 : 2;
        }
    }
    if (!url.empty()) {
        wtng::bridge::Endpoint e;
        if (!wtng::bridge::parse_url(url, e)) {
            std::fprintf(stderr, "wtng-mcp-bridge: not an http:// address: %s\n", url.c_str());
            return 2;
        }
        if (const char* token = std::getenv("WTNG_MCP_TOKEN")) e.token = token;
        options.fixed = e;
    }
    options.state_dir = wtng::server::state_dir();
    options.program = wtng::bridge::find_server_program();
#if defined(_WIN32)
    ::_setmode(::_fileno(stdin), _O_BINARY);
    ::_setmode(::_fileno(stdout), _O_BINARY);
#else
    std::signal(SIGPIPE, SIG_IGN);
#endif
    std::ios::sync_with_stdio(false);
    wtng::bridge::Bridge bridge(options, [](const std::string& line) {
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
    });
    bridge.run(std::cin);
    return 0;
}
