// quote_argument.hpp — one argument of a Windows command line, as CommandLineToArgvW reads it back.
#pragma once

#include <string>
#include <string_view>

// Backslashes count only before a quote, also before the closing one: "C:\" would end in a quote.
inline std::wstring quote_argument(std::wstring_view text) {
    std::wstring out = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t c : text) {
        if (c == L'\\') {
            ++backslashes;
        } else {
            if (c == L'"') out.append(backslashes + 1, L'\\');
            backslashes = 0;
        }
        out += c;
    }
    out.append(backslashes, L'\\');
    return out + L'"';
}
