// The drives of this computer, to choose one to scan. Which ones there are is the engine's to say
// (wtng/volumes.hpp): the server and the other window offer the same.
#pragma once

#include <QMenu>
#include <QString>

#include <functional>
#include <memory>
#include <vector>

struct Volume {
    QString path, name;
    QString type, device;       // as the system names them
    QString part;               // what of the device is mounted, if not all of it: a subvolume or a folder
    quint64 total = 0, free = 0;
    bool    ready = true;       // false: a drive without a disk, or a server that did not answer in time
    bool    network = false;    // of another computer: no history of changes, every look reads it anew
    bool    hidden = false;     // the system keeps it from the user
};

enum class System { Mac, Linux, Windows };
constexpr System this_system() {
#if defined(_WIN32)
    return System::Windows;
#elif defined(__APPLE__)
    return System::Mac;
#else
    return System::Linux;
#endif
}

// Everything that is mounted. A network drive that does not answer is waited for a moment and then told as not ready.
std::vector<Volume> mounted_volumes();
// Those with files of the user or the system, each once, the root first: no file systems that live in memory
// or in an image, and no parts of the system that the scan of its root covers. A network drive that does not answer
// stays.
std::vector<Volume> worth_scanning(std::vector<Volume>, System = this_system());
// What the menu says of a drive after its name.
QString volume_state(const Volume&);

// Asks for the drives each time it opens, on a thread of its own.
class VolumeMenu : public QMenu {
    Q_OBJECT
public:
    explicit VolumeMenu(QWidget* parent = nullptr);
    ~VolumeMenu() override;

    std::function<std::vector<Volume>()> look = mounted_volumes;    // tests have their own drives

    void start();                       // looks now, unless it is looking already; listed() tells the end
    const std::vector<Volume>& found() const { return found_; }

signals:
    void listed();
    void chosen(const QString& path);

private slots:
    void show_found();

private:
    void say(const QString& text);      // instead of drives

    struct Search;
    std::vector<Volume> found_;
    std::shared_ptr<Search> search_;    // while one runs
};
