// what_opens.hpp — the sentence in the note of an answer that says what opens the folders that could not be read.
#pragma once

#include "wtng/closed.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace wtng::server {

// Of the reasons the one that somebody can do most about. `one`: it is about one folder.
inline std::string what_opens(const std::vector<WhyClosed>& reasons, bool one) {
    const auto some = [&](WhyClosed why) { return std::find(reasons.begin(), reasons.end(), why) != reasons.end(); };
    const std::string it = one ? "it" : "them";
    if (some(WhyClosed::Guarded)) {
        return std::string("macOS guards ") + (one ? "it" : "such folders") + ": give the program that started the server Full Disk Access "
               "(System Settings, Privacy & Security), start it again and scan again.";
    }
    if (some(WhyClosed::Rights)) return "A server with more rights can read " + it + '.';
    if (some(WhyClosed::Sealed)) return "macOS lets no program read " + it + ", also not one with Full Disk Access.";
    if (some(WhyClosed::Failed)) return "The system reports a fault, not a lack of rights.";
    return std::string(one ? "It" : "They") + " can be read now: scan again.";
}

} // namespace wtng::server
