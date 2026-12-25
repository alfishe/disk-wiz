#include "access_dialog.hpp"
#include "format.hpp"

#include "wtng/scan_capability.hpp"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QLabel>
#include <QProcess>
#include <QVBoxLayout>

namespace {
// The bundle on macOS, which is what the list in the settings takes; else the program itself.
QString this_program() {
    const QString file = QCoreApplication::applicationFilePath();
    const qsizetype at = file.lastIndexOf(".app/Contents/MacOS/");
    return at < 0 ? file : file.left(at + 4);
}
} // namespace

FullDiskAccess FullDiskAccess::of_the_system() {
    return {wtng::has_full_disk_access,
            [] { QProcess::startDetached("open", {"x-apple.systempreferences:com.apple.preference.security?Privacy_AllFiles"}); }};
}

AccessDialog::AccessDialog(const FullDiskAccess& access, const QString& folder, QWidget* parent) : QDialog(parent), access_(access) {
    setWindowTitle("Allow Full Disk Access");
    const auto label = [](const QString& text) {
        auto* l = new QLabel(text);
        l->setWordWrap(true);
        l->setTextFormat(Qt::PlainText);
        return l;
    };
    auto* title = label("Allow Full Disk Access first");
    QFont large = title->font();
    large.setPointSizeF(large.pointSizeF() * 1.3);
    large.setBold(true);
    title->setFont(large);
    const QString program = QFileInfo(this_program()).completeBaseName();
    auto* all = new QVBoxLayout(this);
    all->setSpacing(12);
    all->addWidget(title);
    all->addWidget(label(QString("With it, %1 is scanned without interruptions. Without it macOS asks about Desktop, Documents, Downloads, "
                                 "photos and the data of other programs one by one, and what you refuse is missing from the result.").arg(folder)));
    all->addWidget(label(QString("1.  Open the settings with the button below.\n"
                                 "2.  Switch on \"%1\". If it is not in the list, press + and choose it, or drag it there from Finder.\n"
                                 "3.  The scan starts by itself. If macOS wants to quit and reopen the program, agree: it goes on after that.").arg(program)));
    auto* show = new QPushButton("Show This Program in Finder");
    show->setAutoDefault(false);
    connect(show, &QPushButton::clicked, this, [] { show_in_file_manager(std::filesystem::path(this_program().toStdU16String())); });
    all->addWidget(show, 0, Qt::AlignLeft);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    without_ = buttons->addButton("Scan Without It", QDialogButtonBox::ActionRole);
    settings_ = buttons->addButton("Open Settings", QDialogButtonBox::ActionRole);
    without_->setAutoDefault(false);
    buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);
    settings_->setDefault(true);
    settings_->setFocus();
    connect(buttons, &QDialogButtonBox::rejected, this, [this] { emit cancelled(); reject(); });
    connect(without_, &QPushButton::clicked, this, [this] { done(WithoutIt); });
    connect(settings_, &QPushButton::clicked, this, [this] {
        emit settings_opened();
        access_.open_settings();
    });
    all->addWidget(buttons);
    constexpr int kWide = 560;                     // texts that wrap: a dialog does not see by itself how high they get
    setMinimumSize(kWide, all->totalHeightForWidth(kWide));

    connect(&look_, &QTimer::timeout, this, [this] { if (access_.granted()) accept(); });
    look_.start(1000);
}
