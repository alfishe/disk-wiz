// coverage.hpp — how much of a disk the rules of classify.hpp name: the share of bytes without a program and of the
// kind "Other", and the places where most of them are. A measurement of the rules, to see which ones are missing
// (doc/gaps.md, K1).
#pragma once

#include "wtng/classify.hpp"
#include "wtng/file_store.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace wtng {

struct CoverageSum {
    std::uint64_t bytes = 0;        // of all files
    std::uint64_t no_program = 0;   // of files that no rule gives to an application, and that are not of the system
    std::uint64_t other = 0;        // of files of the kind "Other"
    std::uint64_t neither = 0;      // both
};

struct CoveragePlace {
    NodeId        dir = kInvalidNode;
    std::uint64_t bytes = 0;        // of such files below it
};

struct Coverage {
    CoverageSum all;
    CoverageSum recent;                         // files changed at `since` or later
    std::vector<CoveragePlace> no_program;      // the largest first
    std::vector<CoveragePlace> other;
    // The endings of the names of the kind "Other" that take most, in lower case and without the dot; "" is for names
    // without one. A rule for an ending is what such files lack.
    std::vector<std::pair<std::string, std::uint64_t>> other_endings;
};

// A place is a directory with at least 1/`parts` of all such bytes in its own files and in directories below that are
// each smaller than that: there the files lie, or spread out. Its bytes are those, without the larger directories
// below, which are places of their own. At most `most` places of each. `top`: of the files below this directory only;
// the whole tree by default.
Coverage coverage(const FileStoreEpoch&, const Labels&, std::int64_t since, std::size_t most = 20, std::uint64_t parts = 100,
                  NodeId top = kInvalidNode);

} // namespace wtng
