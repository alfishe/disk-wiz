#include "start_page.hpp"
#include "format.hpp"

#include <QGridLayout>
#include <QProgressBar>
#include <QShowEvent>
#include <QVBoxLayout>

WelcomePage::WelcomePage(VolumeMenu* drives, QWidget* parent) : QWidget(parent), volumes_(drives),
    again_(new QPushButton), folder_(new QPushButton(QString("Choose a Folder") + QChar(0x2026))), looking_(new QLabel) {
    auto* title = new QLabel("What took the space on your disk?");
    QFont large = title->font();
    large.setPointSizeF(large.pointSizeF() * 1.8);
    large.setBold(true);
    title->setFont(large);
    auto* about = new QLabel("Choose a drive or a folder. You will see what appeared there in the last days, which programs "
                             "it belongs to, and which folders and files are the largest. A scan only reads: it changes nothing.");
    about->setWordWrap(true);

    auto* box = new QWidget;
    box->setMinimumWidth(520);
    box->setMaximumWidth(680);
    column_ = new QVBoxLayout(box);
    column_->setSpacing(12);
    column_->addWidget(title);
    column_->addWidget(about);
    column_->addWidget(again_, 0, Qt::AlignLeft);
    column_->addWidget(looking_);
    column_->addWidget(folder_, 0, Qt::AlignLeft);
    auto* around = new QVBoxLayout(this);
    around->addWidget(box, 0, Qt::AlignCenter);

    again_->hide();
    connect(again_, &QPushButton::clicked, this, &WelcomePage::again_asked);
    connect(folder_, &QPushButton::clicked, this, &WelcomePage::folder_asked);
    connect(volumes_, &VolumeMenu::listed, this, &WelcomePage::show_drives);
}

void WelcomePage::offer_again(const QString& path) {
    again_->setText(QString("Open %1 Again").arg(QString(path).replace('&', "&&")));
    again_->setDefault(true);
    again_->show();
}

void WelcomePage::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (e->spontaneous()) return;
    if (!list_) looking_->setText(QString("Looking for drives") + QChar(0x2026));
    volumes_->start();
}

void WelcomePage::show_drives() {
    delete list_;                       // its rows, and no button that is being clicked: the list comes from a queue
    buttons_.clear();
    list_ = new QWidget;
    auto* rows = new QGridLayout(list_);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setHorizontalSpacing(12);
    rows->setColumnStretch(1, 1);
    int r = 0;
    for (const Volume& v : volumes_->found()) {
        auto* name = new QLabel(v.name.isEmpty() ? v.path : v.name);
        name->setTextFormat(Qt::PlainText);
        name->setToolTip(plain_tip(v.path));
        auto* used = new QProgressBar;
        used->setRange(0, 1000);
        used->setValue(v.total ? int(double(v.total - std::min(v.free, v.total)) / double(v.total) * 1000) : 0);
        used->setTextVisible(false);
        auto* free = new QLabel(QString("%1 free of %2").arg(human_bytes(v.free), human_bytes(v.total)));
        auto* scan = new QPushButton("Scan");
        scan->setAccessibleName("Scan " + v.path);
        connect(scan, &QPushButton::clicked, this, [this, path = v.path] { emit drive_asked(path); });
        buttons_ << scan;
        int c = 0;
        for (QWidget* w : std::initializer_list<QWidget*>{name, used, free, scan}) rows->addWidget(w, r, c++);
        ++r;
    }
    looking_->setText(r ? "Drives of this computer:" : "No drives found");
    column_->insertWidget(column_->indexOf(looking_) + 1, list_);
}
