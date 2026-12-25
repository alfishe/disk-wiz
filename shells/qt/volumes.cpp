#include "volumes.hpp"
#include "format.hpp"

#include "wtng/volumes.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace {

Volume from_engine(const wtng::Volume& e) {
    Volume v;
    v.path = QString::fromStdString(e.path);
    v.name = QString::fromStdString(e.label);
    v.type = QString::fromStdString(e.file_system);
    v.device = QString::fromStdString(e.device);
    v.part = QString::fromStdString(e.part);
    v.total = e.total;
    v.free = e.available;       // what this user may still write, as the menu says it
    v.ready = e.ready;
    v.network = e.network;
    v.hidden = e.hidden;
    return v;
}

wtng::Volume to_engine(const Volume& v) {
    wtng::Volume e;
    e.path = v.path.toStdString();
    e.label = v.name.toStdString();
    e.file_system = v.type.toStdString();
    e.device = v.device.toStdString();
    e.part = v.part.toStdString();
    e.total = v.total;
    e.free = e.available = v.free;
    e.ready = v.ready;
    e.network = v.network;
    e.hidden = v.hidden;
    return e;
}

} // namespace

std::vector<Volume> mounted_volumes() {
    std::vector<Volume> out;
    for (const wtng::Volume& v : wtng::mounted_volumes()) out.push_back(from_engine(v));
    return out;
}

std::vector<Volume> worth_scanning(std::vector<Volume> all, System system) {
    std::vector<wtng::Volume> asked;
    for (const Volume& v : all) asked.push_back(to_engine(v));
    const wtng::VolumeSystem of = system == System::Mac ? wtng::VolumeSystem::Mac
                                : system == System::Windows ? wtng::VolumeSystem::Windows : wtng::VolumeSystem::Linux;
    std::vector<Volume> out;
    for (const wtng::Volume& v : wtng::worth_scanning(std::move(asked), of)) out.push_back(from_engine(v));
    return out;
}

QString volume_state(const Volume& v) {
    if (!v.ready) return QStringLiteral("network drive, does not answer");
    const QString sizes = QString("%1 free of %2").arg(human_bytes(v.free), human_bytes(v.total));
    return v.network ? QStringLiteral("network drive, ") + sizes : sizes;
}

// ---- the menu ----

struct VolumeMenu::Search {
    std::mutex mu;
    std::condition_variable ended;
    VolumeMenu* menu = nullptr;         // null once it is gone
    std::vector<Volume> found;
    bool done = false;
};

VolumeMenu::VolumeMenu(QWidget* parent) : QMenu(parent) {
    say("Looking for drives" + QString(QChar(0x2026)));
    connect(this, &QMenu::aboutToShow, this, &VolumeMenu::start);
}

VolumeMenu::~VolumeMenu() {
    if (!search_) return;
    // A drive that does not answer must not keep the window from closing: the thread is left to itself then.
    std::unique_lock<std::mutex> lock(search_->mu);
    search_->menu = nullptr;
    search_->ended.wait_for(lock, std::chrono::seconds(1), [this] { return search_->done; });
}

void VolumeMenu::say(const QString& text) {
    clear();
    addAction(text)->setEnabled(false);
}

void VolumeMenu::start() {
    if (search_) return;                // what was found before stays until then
    search_ = std::make_shared<Search>();
    search_->menu = this;
    std::thread([search = search_, look = look] {
        std::vector<Volume> found;
        try { found = worth_scanning(look()); } catch (...) {}
        std::lock_guard<std::mutex> lock(search->mu);
        search->found = std::move(found);
        search->done = true;
        if (search->menu) QMetaObject::invokeMethod(search->menu, "show_found", Qt::QueuedConnection);
        search->ended.notify_all();
    }).detach();
}

void VolumeMenu::show_found() {
    const auto search = std::exchange(search_, nullptr);
    {
        std::lock_guard<std::mutex> lock(search->mu);
        found_ = std::move(search->found);
    }
    clear();
    for (const Volume& v : found_) {
        // A name that the path ends with tells nothing more.
        const bool named = !v.name.isEmpty() && v.name != v.path && !v.path.endsWith(QLatin1Char('/') + v.name);
        QString text = named ? QString("%1 (%2)").arg(v.name, v.path) : v.path;
        text.replace('&', "&&").replace('\t', ' ');
        // What follows a tab stands in a column of its own.
        QAction* const a = addAction(QString("%1\t%2").arg(text, volume_state(v)));
        connect(a, &QAction::triggered, this, [this, path = v.path] { emit chosen(path); });
    }
    if (found_.empty()) say("No drives found");
    emit listed();
}
