// open_files.cpp — see scan/open_files.hpp.
#include "scan/open_files.hpp"
#include "scan/parallel_for.hpp"

#include <libproc.h>
#include <sys/fcntl.h>
#include <sys/proc_info.h>
#include <sys/stat.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <thread>

namespace wtng {
namespace {

struct Open {
    pid_t pid;
    std::int32_t fd;
};

// The files a process has open: their numbers only, which is one call however many they are.
void open_files_of(pid_t pid, std::vector<Open>& out) {
    const int bytes = ::proc_pidinfo(pid, PROC_PIDLISTFDS, 0, nullptr, 0);
    if (bytes <= 0) return;     // gone, or of another user
    std::vector<proc_fdinfo> open(static_cast<std::size_t>(bytes) / sizeof(proc_fdinfo) + 16);
    const int got = ::proc_pidinfo(pid, PROC_PIDLISTFDS, 0, open.data(), static_cast<int>(open.size() * sizeof(proc_fdinfo)));
    if (got <= 0) return;
    open.resize(std::min(open.size(), static_cast<std::size_t>(got) / sizeof(proc_fdinfo)));
    for (const proc_fdinfo& f : open) {
        if (f.proc_fdtype == PROX_FDTYPE_VNODE) out.push_back({pid, f.proc_fd});
    }
}

// The path of one of them, if it is a plain file open for writing. Without the path first: that is the cheaper
// question, and most files are open for reading.
void written_file(const Open& o, std::vector<std::string>& out) {
    vnode_fdinfo info;
    if (::proc_pidfdinfo(o.pid, o.fd, PROC_PIDFDVNODEINFO, &info, sizeof info) < static_cast<int>(sizeof info)) return;
    if ((info.pfi.fi_openflags & FWRITE) == 0 || !S_ISREG(info.pvi.vi_stat.vst_mode)) return;
    vnode_fdinfowithpath file;
    if (::proc_pidfdinfo(o.pid, o.fd, PROC_PIDFDVNODEPATHINFO, &file, sizeof file) < static_cast<int>(sizeof file)) return;
    file.pvip.vip_path[sizeof file.pvip.vip_path - 1] = 0;
    if (file.pvip.vip_path[0] == '/') out.emplace_back(file.pvip.vip_path);
}

constexpr std::size_t kChunk = 64;
constexpr auto kLongest = std::chrono::seconds(1);

} // namespace

// Every open file costs a call, and one program can hold a hundred thousand of them. A virtual machine that shared a
// folder did: half a second on one thread, and while it was busy single calls took a third of a second each, twelve
// seconds and more in all. So the files, not the programs, are shared out among the threads; the programs with few
// files come first; and the question has a limit, after which the rest is left: a file that is not found here is told
// by the change history when it is closed.
std::vector<std::string> files_being_written(const std::filesystem::path&, std::stop_token cancel) {
    const int count = ::proc_listallpids(nullptr, 0);
    if (count <= 0) return {};
    std::vector<pid_t> pids(static_cast<std::size_t>(count) + 64);
    const int got = ::proc_listallpids(pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
    pids.resize(std::min(pids.size(), static_cast<std::size_t>(std::max(got, 0))));

    std::vector<std::vector<Open>> of_each(pids.size());
    for (std::size_t i = 0; i < pids.size(); ++i) open_files_of(pids[i], of_each[i]);
    std::stable_sort(of_each.begin(), of_each.end(), [](const auto& a, const auto& b) { return a.size() < b.size(); });
    std::vector<Open> open;
    for (const auto& of_one : of_each) open.insert(open.end(), of_one.begin(), of_one.end());

    const auto until = std::chrono::steady_clock::now() + kLongest;
    const std::size_t chunks = (open.size() + kChunk - 1) / kChunk;
    std::vector<std::vector<std::string>> found(chunks);
    detail::parallel_for(chunks, std::clamp(std::thread::hardware_concurrency(), 1u, 8u), [&](std::size_t c) {
        if (cancel.stop_requested() || std::chrono::steady_clock::now() > until) return;
        const std::size_t end = std::min(open.size(), (c + 1) * kChunk);
        for (std::size_t i = c * kChunk; i < end; ++i) written_file(open[i], found[c]);
    });
    std::vector<std::string> out;
    for (auto& of_one : found) std::move(of_one.begin(), of_one.end(), std::back_inserter(out));
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

} // namespace wtng
