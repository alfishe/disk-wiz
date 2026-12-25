// origin.cpp — see origin.hpp.
#include "origin.hpp"

#include <algorithm>
#include <cstdlib>
#include <vector>

#if defined(_WIN32)
#  include "platform/win/directory.hpp"
#elif defined(__APPLE__)
#  include <CoreFoundation/CoreFoundation.h>
#  include <sys/xattr.h>
#else
#  include <sys/xattr.h>
#endif

namespace wtng::server {
namespace {

constexpr std::size_t kMaxMark = 64 * 1024;

#if !defined(_WIN32)
std::optional<std::string> attribute(const std::filesystem::path& file, const char* name) {
    std::string value(kMaxMark, '\0');
#  if defined(__APPLE__)
    const ssize_t n = ::getxattr(file.c_str(), name, value.data(), value.size(), 0, XATTR_NOFOLLOW);
#  else
    const ssize_t n = ::lgetxattr(file.c_str(), name, value.data(), value.size());
#  endif
    if (n < 0) return std::nullopt;
    value.resize(static_cast<std::size_t>(n));
    return value;
}
#endif

#if defined(__APPLE__)
template <typename T>
struct Owned {
    T ref;
    ~Owned() { if (ref) CFRelease(ref); }
};

// The first address in a property list that is an array of strings.
std::string first_address(const std::string& list) {
    const Owned<CFDataRef> data{CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(list.data()), static_cast<CFIndex>(list.size()))};
    if (!data.ref) return "";
    const Owned<CFPropertyListRef> parsed{CFPropertyListCreateWithData(nullptr, data.ref, kCFPropertyListImmutable, nullptr, nullptr)};
    if (!parsed.ref || CFGetTypeID(parsed.ref) != CFArrayGetTypeID()) return "";
    const auto array = static_cast<CFArrayRef>(parsed.ref);
    for (CFIndex i = 0; i < CFArrayGetCount(array); ++i) {
        const auto item = static_cast<CFTypeRef>(CFArrayGetValueAtIndex(array, i));
        if (CFGetTypeID(item) != CFStringGetTypeID()) continue;
        const auto text = static_cast<CFStringRef>(item);
        std::vector<char> buffer(static_cast<std::size_t>(CFStringGetMaximumSizeForEncoding(CFStringGetLength(text), kCFStringEncodingUTF8)) + 1);
        if (CFStringGetCString(text, buffer.data(), static_cast<CFIndex>(buffer.size()), kCFStringEncodingUTF8) && buffer[0]) return buffer.data();
    }
    return "";
}
#endif

} // namespace

std::string without_secrets(std::string_view url) {
    url = url.substr(0, url.find_first_of("?#"));
    const auto scheme = url.find("://");
    if (scheme == std::string_view::npos) return url.starts_with("data:") ? "data:" : std::string(url);
    const auto host = scheme + 3;
    const auto end = std::min(url.find('/', host), url.size());
    const auto user = url.substr(host, end - host).rfind('@');
    if (user == std::string_view::npos) return std::string(url);
    return std::string(url.substr(0, host)) + std::string(url.substr(host + user + 1));
}

std::optional<std::string> origin_from_zone(std::string_view text) {
    bool internet = false;
    std::string address;
    while (!text.empty()) {
        const auto end = std::min(text.find('\n'), text.size());
        std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(text.size(), end + 1));
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line == "ZoneId=3" || line == "ZoneId=4") internet = true;
        if (line.starts_with("HostUrl=")) address = without_secrets(line.substr(8));
        if (address.empty() && line.starts_with("ReferrerUrl=")) address = without_secrets(line.substr(12));
    }
    if (!internet) return std::nullopt;
    return address == "about:internet" ? "" : address;   // what Windows writes when it does not tell
}

std::optional<std::string> download_origin(const std::filesystem::path& file) {
#if defined(_WIN32)
    const win::Handle mark(win::extended(file) + L":Zone.Identifier", GENERIC_READ, 0);
    if (!mark) return std::nullopt;
    std::string text(kMaxMark, '\0');
    DWORD n = 0;
    if (!::ReadFile(mark.get(), text.data(), static_cast<DWORD>(text.size()), &n, nullptr)) return std::nullopt;
    text.resize(n);
    return origin_from_zone(text);
#elif defined(__APPLE__)
    if (const auto list = attribute(file, "com.apple.metadata:kMDItemWhereFroms")) return without_secrets(first_address(*list));
    // Also set on what an unpacked download contained. The address is not in it.
    if (attribute(file, "com.apple.quarantine")) return "";
    return std::nullopt;
#else
    if (const auto url = attribute(file, "user.xdg.origin.url")) return without_secrets(*url);
    return std::nullopt;
#endif
}

} // namespace wtng::server
