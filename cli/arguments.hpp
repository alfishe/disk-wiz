// The arguments after the name of a command, in UTF-8.
#pragma once

#include "wtng/fs_entry.hpp"

#include <string>
#include <vector>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h>
#endif

// On Windows `argv` has lost what is not in the ANSI code page.
inline std::vector<std::string> arguments(int argc, char** argv) {
#if defined(_WIN32)
    (void)argc;
    (void)argv;
    std::vector<std::string> out;
    int n = 0;
    if (wchar_t** wide = ::CommandLineToArgvW(::GetCommandLineW(), &n)) {
        for (int i = 2; i < n; ++i) out.push_back(wtng::to_utf8(wide[i]));
        ::LocalFree(wide);
    }
    return out;
#else
    return {argv + 2, argv + argc};
#endif
}
