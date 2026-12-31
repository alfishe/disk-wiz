#include "scan_panel.hpp"
#include "format.hpp"

#include <QHBoxLayout>
#include <QLocale>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

ScanPanel::ScanPanel(QWidget* parent) : QWidget(parent), box_(new QWidget), around_(new QVBoxLayout(this)),
    title_(new QLabel), details_(new QLabel), bar_(new QProgressBar), stop_(new QPushButton("Stop")) {
    title_->setTextFormat(Qt::PlainText);
    title_->setWordWrap(true);
    details_->setTextFormat(Qt::PlainText);
    bar_->setTextVisible(false);
    bar_->setAccessibleName("Progress of the scan");
    stop_->setToolTip("What is shown stays as it is (Esc)");
    plain_ = title_->font();

    auto* below = new QHBoxLayout;
    below->addWidget(details_, 1);
    below->addWidget(stop_);
    auto* in = new QVBoxLayout(box_);
    in->setContentsMargins(0, 0, 0, 0);
    in->addWidget(title_);
    in->addWidget(bar_);
    in->addLayout(below);
    around_->setContentsMargins(12, 8, 12, 8);
    around_->addWidget(box_);
}

void ScanPanel::set_large(bool on) {
    QFont f = plain_;
    f.setBold(true);
    if (on) f.setPointSizeF(f.pointSizeF() * 1.6);
    title_->setFont(f);
    box_->setMaximumWidth(on ? 640 : QWIDGETSIZE_MAX);
    box_->setMinimumWidth(on ? 420 : 0);
    around_->setAlignment(box_, on ? Qt::AlignCenter : Qt::Alignment());
    box_->layout()->setSpacing(on ? 12 : 4);
    setSizePolicy(QSizePolicy::Preferred, on ? QSizePolicy::Expanding : QSizePolicy::Maximum);
}

double ScanPanel::share(const State& s, quint64 items, quint64 bytes) {
    double part = -1;
    if (items == 0) return part;
    if (s.items_before) part = double(items) / double(s.items_before);
    else if (s.bytes_used) part = double(bytes) / double(s.bytes_used);
    return part > 1 ? -1 : part;        // more than there was: how much is left is not known any more
}

double ScanPanel::seconds_left(qint64 ms, quint64 done, quint64 total) {
    if (ms < 1000 || done >= total || double(done) < double(total) * 0.05) return -1;
    return double(ms) / 1000 * double(total - done) / double(done);
}

namespace {
QString duration(qint64 seconds) {
    return seconds < 60 ? QString("%1 s").arg(seconds) : QString("%1 min %2 s").arg(seconds / 60).arg(seconds % 60);
}
} // namespace

void ScanPanel::show_state(const State& s, const wtng::ScanProgress& p) {
    const quint64 files = p.files, dirs = p.dirs, bytes = p.bytes, items = files + dirs;
    const bool read = p.read;
    const bool step = !read && items == 0 && !s.step.isEmpty(), counted = step && s.total > 0;
    const double part = read ? -1 : counted ? std::min(double(s.done) / double(s.total), 1.0) : share(s, items, bytes);
    title_->setText(read                        ? QString("Putting the result together") + QChar(0x2026)
                    : step                      ? s.step
                    : items == 0 && !s.since.isEmpty() ? QString("Looking for what changed in %1 since %2").arg(s.what, s.since)
                                                : QString("Scanning %1").arg(s.what));
    if (part < 0) {
        bar_->setRange(0, 0);           // moves by itself
    } else {
        bar_->setRange(0, 1000);
        bar_->setValue(int(part * 1000));
    }
    QStringList parts;
    const QLocale here;
    if (part >= 0) parts << QString("about %1%").arg(int(part * 100));
    if (items) parts << here.toString(qulonglong(files)) + " files" << here.toString(qulonglong(dirs)) + " folders" << human_bytes(bytes);
    else if (counted) parts << QString("%1 of about %2").arg(here.toString(qulonglong(s.done)), here.toString(qulonglong(s.total)));
    else if (s.changes) parts << here.toString(qulonglong(s.changes)) + " changes";
    if (const double left = counted ? seconds_left(s.step_ms, s.done, s.total) : -1; left >= 0) {
        parts << QString("about %1 left in this step").arg(duration(qint64(std::ceil(left))));
    }
    parts << duration(s.ms / 1000);
    details_->setText(parts.join(QString::fromUtf8(" \u00b7 ")));
}
