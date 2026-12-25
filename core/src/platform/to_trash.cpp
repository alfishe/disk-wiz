// to_trash.cpp — see to_trash.hpp. What macOS does is in mac/to_trash.mm.
#include "platform/to_trash.hpp"

#include "wtng/classify.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/state_dir.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <memory>
#include <thread>
#include <vector>

#if defined(_WIN32)
#  include <shellapi.h>
#  include <shlobj.h>
#  include <shobjidl.h>
#else
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#  if defined(__linux__)
#    include <linux/fs.h>
#    include <sys/syscall.h>
#  endif
#endif

namespace wtng {
namespace {

namespace fs = std::filesystem;

bool same_place(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    return fs::equivalent(a, b, ec) && !ec;
}

// Empty if nothing speaks against it.
std::string refusal(const fs::path& path) {
    if (!path.is_absolute() || path == path.root_path() || !path.has_filename()) return "this is not a file or folder that can go to the trash";
    std::error_code ec;
    if (fs::is_directory(fs::symlink_status(path, ec))) {
#if defined(_WIN32)
        fs::path home = env_path("USERPROFILE");
#else
        fs::path home = env_path("HOME");
        struct stat own, above;
        if (::lstat(path.c_str(), &own) == 0 && ::lstat(path.parent_path().c_str(), &above) == 0 && own.st_dev != above.st_dev) {
            return "another disk is mounted here";
        }
#endif
        for (; !home.empty(); home = home.parent_path()) {
            if (same_place(path, home)) return "this folder holds the home folder";
            if (home == home.parent_path()) break;
        }
    }
    return {};
}

} // namespace

fs::path place_on_disk(const FileStoreEpoch& ep, NodeId node) {
    std::vector<NodeId> way;
    for (; node != ep.root(); node = ep.parent(node)) way.push_back(node);
    fs::path out = utf8_path(ep.location());
    for (auto it = way.rbegin(); it != way.rend(); ++it) out /= utf8_path(ep.name(*it));
    return out;
}

Trashed move_to_trash(const FileStoreEpoch& ep, NodeId node) {
    if (raw(node) >= ep.node_count() || ep.location().empty()) return {false, "there is no such file", {}};
    if (node == ep.root()) return {false, "this is all that was scanned", {}};
    if (classify(ep, node).category == Category::Trash) return {false, "it is in the trash already", {}};
    const fs::path path = place_on_disk(ep, node);
    FsEntry now;
    if (!stat_entry(path, now)) return {false, "it is not there any more", {}};
    constexpr auto kKind = NodeFlags::Directory | NodeFlags::Symlink;
    const bool dir = ep.is_dir(node);
    if ((now.flags & kKind) != (ep.flags(node) & kKind) || (!dir && (now.logical != ep.logical(node) || now.mtime_unix != ep.mtime(node)))) {
        return {false, "it changed since the scan: scan again and look at it first", {}};
    }
    return move_to_trash(path);
}

Trashed move_to_trash(const fs::path& path) {
    if (std::string no = refusal(path); !no.empty()) return {false, std::move(no), {}};
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(path, ec))) return {false, "it is not there any more", {}};
    return platform::to_trash(path);
}

// ---- Linux: the Trash specification of freedesktop.org ----

#if !defined(_WIN32) && !defined(__APPLE__)

namespace {

std::string escaped(const std::string& path) {
    std::string out;
    for (const char c : path) {
        const auto u = static_cast<unsigned char>(c);
        const bool plain = (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || std::strchr("-_.~/", c);
        if (c != '\0' && plain) { out += c; continue; }
        char hex[4];
        std::snprintf(hex, sizeof hex, "%%%02X", static_cast<unsigned>(u));
        out += hex;
    }
    return out;
}

// A directory of our own that is no link, made if it is not there.
bool own_directory(const fs::path& dir) {
    struct stat st;
    if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) return false;
    return ::lstat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == ::geteuid();
}

// The trash on the file system of `path`, without copying: that of the home folder, else one at the top.
fs::path trash_for(const fs::path& path, dev_t device, fs::path& top) {
    top.clear();
    fs::path data = env_path("XDG_DATA_HOME");
    if (!data.is_absolute()) data = env_path("HOME") / ".local" / "share";
    std::error_code ec;
    fs::create_directories(data, ec);
    struct stat st;
    if (data.is_absolute() && ::stat(data.c_str(), &st) == 0 && st.st_dev == device && own_directory(data / "Trash")) return data / "Trash";
    fs::path mount = path.parent_path();
    for (; mount != mount.parent_path(); mount = mount.parent_path()) {
        if (::lstat(mount.parent_path().c_str(), &st) != 0 || st.st_dev != device) break;
    }
    top = mount;
    const std::string uid = std::to_string(::geteuid());
    if (::lstat((mount / ".Trash").c_str(), &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & S_ISVTX) && own_directory(mount / ".Trash" / uid)) {
        return mount / ".Trash" / uid;
    }
    const fs::path own = mount / (".Trash-" + uid);
    return own_directory(own) ? own : fs::path();
}

int rename_to_free_name(const fs::path& from, const fs::path& to) {
#if defined(SYS_renameat2) && defined(RENAME_NOREPLACE)
    if (::syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) return 0;
    if (errno != EINVAL && errno != ENOSYS) return errno;
#endif
    struct stat st;   // a file system without that flag
    if (::lstat(to.c_str(), &st) == 0) return EEXIST;
    return ::rename(from.c_str(), to.c_str()) == 0 ? 0 : errno;
}

} // namespace

namespace platform {

Trashed to_trash(const fs::path& path) {
    struct stat st;
    if (::lstat(path.c_str(), &st) != 0) return {false, "it is not there any more", {}};
    fs::path top;
    const fs::path trash = trash_for(path, st.st_dev, top);
    if (trash.empty() || !own_directory(trash / "files") || !own_directory(trash / "info")) {
        return {false, "there is no trash on this disk, and none could be made", {}};
    }
    if (const auto [end, _] = std::mismatch(trash.begin(), trash.end(), path.begin(), path.end()); end == trash.end()) {
        return {false, "it is in the trash already", {}};
    }
    // The names there are free of "..": below the top they are relative, so that the disk may be mounted elsewhere.
    const std::string origin = top.empty() ? path.string() : path.lexically_relative(top).string();
    char when[32];
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    ::localtime_r(&now, &local);
    std::strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", &local);
    const std::string info = "[Trash Info]\nPath=" + escaped(origin) + "\nDeletionDate=" + when + "\n";
    const std::string name = path.filename().string();
    for (int n = 1; n < 10000; ++n) {
        std::string free_name = n == 1 ? name : name + '.' + std::to_string(n);
        if (free_name.size() > 240) free_name = name.substr(0, 230) + '.' + std::to_string(n);   // room for ".trashinfo"
        const fs::path note = trash / "info" / (free_name + ".trashinfo"), target = trash / "files" / free_name;
        const int fd = ::open(note.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);   // reserves the name
        if (fd < 0) {
            if (errno == EEXIST) continue;
            return {false, std::string("the trash cannot be written: ") + std::strerror(errno), {}};
        }
        const bool written = ::write(fd, info.data(), info.size()) == static_cast<ssize_t>(info.size());
        const bool closed = ::close(fd) == 0;
        const int failed = written && closed ? rename_to_free_name(path, target) : EIO;
        if (failed == 0) return {true, {}, target};
        ::unlink(note.c_str());
        if (failed != EEXIST) return {false, std::strerror(failed), {}};
    }
    return {false, "the trash has too many files of this name", {}};
}

} // namespace platform
#endif

// ---- Windows ----

#if defined(_WIN32)
namespace {

// Lets nothing be deleted for good: Windows would do so, without a question, with what is larger than the
// Recycle Bin or on a drive without one.
class OnlyRecycle final : public IFileOperationProgressSink {
public:
    bool refused = false;
    HRESULT result = E_FAIL;

    IFACEMETHODIMP QueryInterface(REFIID id, void** out) override {
        if (id != IID_IUnknown && id != IID_IFileOperationProgressSink) { *out = nullptr; return E_NOINTERFACE; }
        *out = static_cast<IFileOperationProgressSink*>(this);
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return 1; }      // on the stack of the one who uses it
    IFACEMETHODIMP_(ULONG) Release() override { return 1; }
    IFACEMETHODIMP PreDeleteItem(DWORD flags, IShellItem*) override {
        if (flags & TSF_DELETE_RECYCLE_IF_POSSIBLE) return S_OK;
        refused = true;
        return E_ABORT;
    }
    IFACEMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT hr, IShellItem*) override { result = hr; return S_OK; }
    IFACEMETHODIMP StartOperations() override { return S_OK; }
    IFACEMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
    IFACEMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
    IFACEMETHODIMP ResetTimer() override { return S_OK; }
    IFACEMETHODIMP PauseTimer() override { return S_OK; }
    IFACEMETHODIMP ResumeTimer() override { return S_OK; }
};

struct ReleaseIt { void operator()(IUnknown* p) const { p->Release(); } };
template <typename T> using Com = std::unique_ptr<T, ReleaseIt>;

HRESULT recycle(const fs::path& path, OnlyRecycle& sink) {
    IFileOperation* raw_operation = nullptr;
    HRESULT hr = ::CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&raw_operation));
    if (FAILED(hr)) return hr;
    const Com<IFileOperation> operation(raw_operation);
    hr = operation->SetOperationFlags(FOF_NO_UI | FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOFX_ADDUNDORECORD | FOFX_EARLYFAILURE);
    if (FAILED(hr)) return hr;
    IShellItem* raw_item = nullptr;
    hr = ::SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&raw_item));
    if (FAILED(hr)) return hr;
    const Com<IShellItem> item(raw_item);
    if (FAILED(hr = operation->DeleteItem(item.get(), &sink))) return hr;
    if (FAILED(hr = operation->PerformOperations())) return hr;
    BOOL aborted = FALSE;
    (void)operation->GetAnyOperationsAborted(&aborted);
    return aborted ? E_ABORT : sink.result;
}

} // namespace

namespace platform {

Trashed to_trash(const fs::path& path) {
    OnlyRecycle sink;
    HRESULT hr = E_FAIL;
    std::thread([&] {       // a single-threaded apartment of its own, whatever the caller has
        if (FAILED(hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
        fs::path plain = path;
        hr = recycle(plain.make_preferred(), sink);
        ::CoUninitialize();
    }).join();
    if (sink.refused) return {false, "the Recycle Bin cannot take it: too large, or this drive has none", {}};
    // Success codes also tell that the user or a program kept it.
    const bool gone = ::GetFileAttributesW(platform::win_extended(path).c_str()) == INVALID_FILE_ATTRIBUTES;
    if (SUCCEEDED(hr) && gone) return {true, {}, {}};
    if (hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) || hr == static_cast<HRESULT>(0x80270024)) return {false, "access denied", {}};
    if (hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) || hr == static_cast<HRESULT>(0x80270027)) return {false, "a program has it open", {}};
    char code[48];
    std::snprintf(code, sizeof code, "Windows refused (0x%08lX)", static_cast<unsigned long>(hr));
    return {false, code, {}};
}

} // namespace platform
#endif

} // namespace wtng
