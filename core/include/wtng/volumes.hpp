// volumes.hpp — the drives of this computer that are worth a scan: one list for the server, the windows and the
// command line, so that all of them offer the same ones.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace wtng {

struct Volume {
    std::string path;           // where it is mounted, UTF-8, as the system writes paths
    std::string label;          // its name, if it has one
    std::string file_system;    // as the system names it
    std::string device;         // what is mounted, as the system names it
    std::string part;           // what of the device, if not all of it: a subvolume or a folder
    std::uint64_t total = 0;
    std::uint64_t free = 0;         // unused blocks
    std::uint64_t available = 0;    // what this user may still write
    // Of another computer. Such a drive has no history of changes, so every look at it reads it anew, and it may
    // stop answering.
    bool network = false;
    bool ready = true;          // false: a drive without a disk, or a server that did not answer in time
    // The system keeps it from the user (macOS: mounted "nobrowse", as the recovery volume and the images of
    // installers are; the Finder shows none of them). Not offered, unless it is the root.
    bool hidden = false;
};

enum class VolumeSystem { Mac, Linux, Windows };
constexpr VolumeSystem this_volume_system() {
#if defined(_WIN32)
    return VolumeSystem::Windows;
#elif defined(__APPLE__)
    return VolumeSystem::Mac;
#else
    return VolumeSystem::Linux;
#endif
}

// What a server that does not answer is given before its drive is listed as not ready.
inline constexpr std::chrono::milliseconds kVolumePatience{800};

// Everything that is mounted. Sizes are asked of what may hold files. A drive that may take long to answer (a network
// drive; on Windows also one with a disk that can be taken out) is asked on a thread of its own and given `patience`,
// all of them at once: a dead server holds nobody up, and is not asked again while its answer is awaited.
std::vector<Volume> mounted_volumes(std::chrono::milliseconds patience = kVolumePatience);

// Those with files of the user or the system, each once, in the order of their paths: no file systems that live in
// memory or in an image, no parts of the system that the scan of its root covers, no drive without a disk. A network
// drive that did not answer stays, as not ready: it is there, and who asks should know.
std::vector<Volume> worth_scanning(std::vector<Volume>, VolumeSystem = this_volume_system());

inline std::vector<Volume> volumes(std::chrono::milliseconds patience = kVolumePatience) {
    return worth_scanning(mounted_volumes(patience));
}

// Whether Linux names a file system of another computer so. macOS and Windows tell it of each drive themselves.
bool is_network_file_system(std::string_view type);

namespace detail {

// What a drive tells when it is asked.
struct VolumeAnswer {
    bool ok = false;
    std::uint64_t total = 0, free = 0, available = 0;
    std::string label, file_system;
};

// Asks drives that may not answer: each on a thread of its own, which is left to itself when it takes too long.
// While a question about a drive has no answer, that drive is not asked again: a dead server costs one thread, not
// one for each time somebody lists the drives.
class PatientAsker {
public:
    using Question = std::function<VolumeAnswer()>;
    struct Pending;
    PatientAsker();

    // Null if the drive is being asked already, or no thread could be started.
    std::shared_ptr<Pending> ask(const std::string& drive, Question question);
    // The answer, if it came by then; else one that is not ok.
    static VolumeAnswer wait(const std::shared_ptr<Pending>& asked, std::chrono::steady_clock::time_point until);
    std::size_t waiting() const;    // questions without an answer

private:
    struct State;
    std::shared_ptr<State> state_;  // the threads keep it: an asker may go before they end
};

// What is mounted according to the text of /proc/self/mountinfo, by name alone: no drive is asked anything.
std::vector<Volume> linux_mounted(std::string_view mountinfo);
// The same with sizes from `ask` for what may hold files (network drives through `patient`).
std::vector<Volume> linux_volumes(std::string_view mountinfo, const std::function<VolumeAnswer(const std::string& path)>& ask,
                                  PatientAsker& patient, std::chrono::milliseconds patience);
// worth_scanning() without what the sizes tell: by the names of the file systems and the places alone, each once.
// Where scans end and what the notes of an answer name, which must cost no question to a drive.
std::vector<Volume> worth_naming(std::vector<Volume>, VolumeSystem = this_volume_system());

} // namespace detail

} // namespace wtng
