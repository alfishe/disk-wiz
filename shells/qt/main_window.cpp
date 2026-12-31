#include "main_window.hpp"
#include "format.hpp"
#include "percent_bar.hpp"
#include "quote_argument.hpp"

#include "wtng/disk_space.hpp"
#include "wtng/scan_capability.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDateTime>
#include <QFileDialog>
#include <QHeaderView>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QSplitter>
#include <QStatusBar>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#if defined(_WIN32)
#  include <windows.h>
#  include <shellapi.h>   // ShellExecuteEx (not pulled in under WIN32_LEAN_AND_MEAN)
#endif

namespace {
// Relaunch this executable elevated (UAC), passing --scan so the new instance scans the same
// target with the fast MFT engine. Returns true if the elevated process was launched (this one
// should then quit). The production design uses a separate scan helper (doc 10/14); relaunching
// the GUI is the pragmatic interim.
bool relaunchElevated(const std::filesystem::path& scanPath) {
#if defined(_WIN32)
    const std::wstring exe = QCoreApplication::applicationFilePath().toStdWString();
    const std::wstring params = L"--scan " + quote_argument(scanPath.wstring());
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";                 // triggers the UAC prompt
    sei.lpFile = exe.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_NORMAL;
    return ::ShellExecuteExW(&sei) != FALSE;
#else
    (void)scanPath;
    return false;
#endif
}
} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle("DiskWiz");
    resize(1400, 880);

    tree_ = new QTreeView;
    tree_->setUniformRowHeights(true);
    tree_->setAlternatingRowColors(true);
    model_ = new EpochTreeModel(this);
    tree_->setModel(model_);
    tree_->setSortingEnabled(true);
    tree_->header()->setSortIndicator(EpochTreeModel::Size, Qt::DescendingOrder);
    tree_->setItemDelegate(new Roomy<QStyledItemDelegate>(tree_));
    tree_->setItemDelegateForColumn(EpochTreeModel::Percent, new Roomy<PercentBar>(tree_));
    tree_->setIconSize({10, 10});             // a square with the colour of the kind
    tree_->header()->moveSection(EpochTreeModel::Category, EpochTreeModel::Percent + 1);
    treemap_ = new TreemapWidget;
    legend_ = new TreemapLegend(treemap_);
    crumbs_ = new QLabel;
    crumbs_->setTextFormat(Qt::RichText);
    crumbs_->setWordWrap(true);
    crumbs_->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    crumbs_->setAccessibleName("The folder of the treemap");
    connect(crumbs_, &QLabel::linkActivated, this, [this](const QString& levels) { go_up_by(levels.toInt()); });
    auto* picture = new QWidget;
    auto* column = new QVBoxLayout(picture);
    column->setContentsMargins(4, 2, 0, 2);
    column->setSpacing(2);
    column->addWidget(crumbs_);
    column->addWidget(treemap_, 1);
    column->addWidget(legend_);

    // Tree on the left, treemap on the right (TDD 06 §1: linked panes over one model).
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(tree_);
    splitter->addWidget(picture);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    splitter->setSizes({900, 500});   // all columns of the tree fit
    spent_ = new SpentView;
    tabs_ = new QTabWidget;
    tabs_->setDocumentMode(true);
    tabs_->addTab(spent_, "What took the space");
    auto* folders = new QWidget;
    auto* below = new QVBoxLayout(folders);
    below->setContentsMargins(0, 0, 0, 6);
    below->addWidget(splitter, 1);
    about_ = new AboutPanel;
    about_->add_button(show_in_file_manager_text(), AboutPanel::For::Everything, [this](wtng::NodeId n) { show_in_file_manager(wtng::place_on_disk(*session_epoch_, n)); });
    about_->add_button("What Is New in It", AboutPanel::For::Folders, [this](wtng::NodeId n) {
        tabs_->setCurrentWidget(spent_);
        spent_->look_into(n);
    });
    below->addWidget(about_);
    tabs_->addTab(folders, "Folders");
    tell_ = new QTimer(this);
    tell_->setSingleShot(true);
    tell_->setInterval(40);
    connect(tell_, &QTimer::timeout, this, &MainWindow::tell_about_selected);
    connect(tabs_, &QTabWidget::currentChanged, tell_, qOverload<>(&QTimer::start));
    files_ = new FilesView;
    tabs_->addTab(files_, "Files");
    insights_ = new InsightsView;
    tabs_->addTab(insights_, "Insights");
    volumes_ = new VolumeMenu(this);
    panel_ = new ScanPanel;
    start_ = new WelcomePage(volumes_);
    pages_ = new QStackedWidget;
    pages_->addWidget(start_);
    pages_->addWidget(tabs_);
    simple_ = new SimpleView;
    pages_->addWidget(simple_);
    connect(simple_, &SimpleView::opened, this, [this](const QByteArray& path) {
        simple_action_->setChecked(false);       // out of the mode, to the row
        show_in_tree(path);
    });
    auto* middle = new QWidget;
    auto* rows = new QVBoxLayout(middle);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(0);
    rows->addWidget(panel_);
    rows->addWidget(pages_, 1);
    setCentralWidget(middle);
    panel_->hide();
    connect(panel_->stop(), &QPushButton::clicked, this, &MainWindow::stop);
    connect(start_, &WelcomePage::folder_asked, this, &MainWindow::choose_folder);
    connect(start_, &WelcomePage::drive_asked, this, &MainWindow::choose_drive);
    connect(start_, &WelcomePage::again_asked, this, &MainWindow::open_again);

    connect(spent_, &SpentView::fileActivated, this, &MainWindow::show_in_tree);
    connect(files_, &FilesView::fileActivated, this, &MainWindow::show_in_tree);
    connect(files_, &FilesView::trashAsked, this, &MainWindow::trash);
    connect(insights_, &InsightsView::folderAsked, this, &MainWindow::show_in_tree);
    connect(insights_, &InsightsView::filesAsked, this, [this](const QString& query) {
        files_->query()->setText(query);
        tabs_->setCurrentWidget(files_);
        files_->list()->setFocus();
    });
    // The kinds of data are worked out once, for all pages.
    connect(spent_, &SpentView::snapshotChanged, this, [this] {
        files_->setEpoch(spent_->epoch(), spent_->labels());
        insights_->setEpoch(spent_->epoch(), spent_->labels());
        treemap_->setLabels(spent_->epoch(), spent_->labels());
        model_->setKinds(spent_->epoch(), spent_->kinds());
        simple_->setEpoch(spent_->epoch(), spent_->kinds());
        tree_->viewport()->update();
        tell_->start();
    });
    connect(spent_, &SpentView::trashAsked, this, &MainWindow::trash);
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tree_, &QTreeView::customContextMenuRequested, this, &MainWindow::tree_menu);
    confirm = [this](const QString& question) {
        QMessageBox box(QMessageBox::Warning, QString("Move to %1").arg(trash_name()), question, QMessageBox::Cancel, this);
        const QAbstractButton* const yes = box.addButton(QString("Move to %1").arg(trash_name()), QMessageBox::AcceptRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.setTextFormat(Qt::PlainText);
        box.exec();
        return box.clickedButton() == yes;
    };
    // Treemap → tree: a click selects; a double click goes one folder deeper, towards the tile.
    connect(treemap_, &TreemapWidget::tileClicked, this, [this](quint32 nodeId, bool) {
        const QModelIndex idx = model_->indexFor(nodeId);
        if (idx.isValid()) { tree_->setCurrentIndex(idx); tree_->scrollTo(idx); }
    });
    connect(treemap_, &TreemapWidget::menuAsked, this, &MainWindow::map_menu);
    connect(treemap_, &TreemapWidget::rootChanged, this, [this] {
        const auto ep = session_epoch_;
        up_->setEnabled(ep && treemap_->root() != ep->root());
        whole_->setEnabled(up_->isEnabled());
        show_crumbs();
    });
    // Tree → treemap: what is selected is outlined; double-clicking a folder zooms to it.
    connect(tree_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex& index) {
        treemap_->setSelected(index.isValid() ? wtng::NodeId{quint32(index.internalId())} : wtng::kInvalidNode);
        tell_->start();
    });
    connect(tree_, &QTreeView::doubleClicked, this, &MainWindow::zoom_to);
    tree_->setExpandsOnDoubleClick(false);    // it zooms; the arrow keys and the triangle expand

    ticker_ = new QTimer(this);
    ticker_->setInterval(100);
    connect(ticker_, &QTimer::timeout, this, &MainWindow::show_progress);

    toolbar_ = addToolBar("Main");
    starters_ << toolbar_->addAction("Scan Folder…", QKeySequence::Open, this, &MainWindow::choose_folder);
    auto* drives = new QAction("Drives", this);
    drives->setMenu(volumes_);
    toolbar_->addAction(drives);
    if (auto* button = qobject_cast<QToolButton*>(toolbar_->widgetForAction(drives))) button->setPopupMode(QToolButton::InstantPopup);
    starters_ << drives;
    connect(volumes_, &VolumeMenu::chosen, this, &MainWindow::choose_drive);
#if defined(_WIN32)
    starters_ << toolbar_->addAction("Scan C:\\", this, [this]() {
        scan(std::filesystem::path("C:\\"), Read::Changes, /*offerElevation=*/true);
    });
#endif
    rescan_ = toolbar_->addAction("Rescan", QKeySequence(Qt::Key_F5), this, &MainWindow::open_again);
    rescan_->setEnabled(false);
    stop_action_ = toolbar_->addAction("Stop", QKeySequence(Qt::Key_Escape), this, &MainWindow::stop);
    stop_action_->setEnabled(false);
    toolbar_->addSeparator();
    up_ = toolbar_->addAction("Up", QKeySequence(Qt::Key_Backspace), this, &MainWindow::go_up);
    whole_ = toolbar_->addAction("Whole Disk", QKeySequence(Qt::CTRL | Qt::Key_Home), this, [this]() {
        if (session_epoch_) treemap_->setRoot(session_epoch_->root());   // zoom the treemap out
    });
    up_->setEnabled(false);
    whole_->setEnabled(false);
    toolbar_->addSeparator();
    simple_action_ = toolbar_->addAction("Simple");
    simple_action_->setCheckable(true);
    simple_action_->setToolTip("Only how full the disk is and the largest of what it holds");
    connect(simple_action_, &QAction::toggled, this, [this] { show_page(); });
    auto* find = new QAction("Find", this);
    find->setShortcut(QKeySequence::Find);
    connect(find, &QAction::triggered, this, [this] {
        tabs_->setCurrentWidget(files_);
        files_->query()->setFocus();
        files_->query()->selectAll();
    });
    addAction(find);
}

MainWindow::~MainWindow() {
    // Before any widget goes: the worker posts its result to this window.
    stop();
    if (worker_.joinable()) worker_.join();
}

void MainWindow::stop() { stop_.request_stop(); }

void MainWindow::choose_folder() {
    const QString dir = QFileDialog::getExistingDirectory(this, "Choose a folder to scan", QString::fromStdU16String(current_.u16string()));
    if (!dir.isEmpty()) scan(std::filesystem::path(dir.toStdU16String()), Read::Changes);
}

void MainWindow::choose_drive(const QString& chosen) {
    const std::filesystem::path path(chosen.toStdU16String());
    scan(path, Read::Changes, /*offerElevation=*/path == path.root_path());
}

void MainWindow::open_again() {
    scan(current_, session_epoch_ ? Read::Disk : Read::Changes);     // a folder of the last time may have a saved snapshot
}

void MainWindow::show_page() {
    // A scan that ends at once shows no panel: that would only flicker.
    const bool scanning = ticker_->isActive() && elapsed_.elapsed() >= 300;
    panel_->set_large(!session_epoch_);
    panel_->setVisible(scanning);
    pages_->setCurrentWidget(!session_epoch_ ? static_cast<QWidget*>(start_) : simple_action_->isChecked() ? static_cast<QWidget*>(simple_) : tabs_);
    // What belongs to the tabs has no use beside the simple page.
    up_->setVisible(!simple_action_->isChecked());
    whole_->setVisible(!simple_action_->isChecked());
    pages_->setVisible(session_epoch_ || !scanning);
    start_->setEnabled(!stop_action_->isEnabled());
}

void MainWindow::go_up() {
    if (session_epoch_ && treemap_->root() != session_epoch_->root()) treemap_->setRoot(session_epoch_->parent(treemap_->root()));
}

void MainWindow::go_up_by(int levels) {
    if (!session_epoch_ || treemap_->epoch() != session_epoch_) return;
    wtng::NodeId node = treemap_->root();
    for (; levels > 0 && node != session_epoch_->root(); --levels) node = session_epoch_->parent(node);
    treemap_->setRoot(node);
    const QModelIndex at = model_->indexFor(wtng::raw(node));
    tree_->setCurrentIndex(at);
    tree_->scrollTo(at);
}

void MainWindow::show_crumbs() {
    const wtng::EpochPtr& ep = treemap_->epoch();     // whose root it is
    if (!ep) return crumbs_->clear();
    // A link says how many levels up it leads, and not to which node: ids mean something within one snapshot only.
    QStringList parts;
    int levels = 0;
    for (wtng::NodeId node = treemap_->root();; node = ep->parent(node), ++levels) {
        const QString name = crumbs_->fontMetrics().elidedText(to_text(ep->name(node)), Qt::ElideMiddle, 260).toHtmlEscaped();
        parts.prepend(levels ? QString("<a href=\"%1\">%2</a>").arg(QString::number(levels), name) : "<b>" + name + "</b>");
        if (node == ep->root()) break;
    }
    crumbs_->setText(parts.join(QString(" ") + QChar(0x203A) + ' '));
}

void MainWindow::remember_in(std::unique_ptr<QSettings> settings) {
    settings_ = std::move(settings);
    if (!settings_) return;
    restoreGeometry(settings_->value("geometry").toByteArray());
    if (const int tab = settings_->value("tab", 0).toInt(); tab >= 0 && tab < tabs_->count()) tabs_->setCurrentIndex(tab);
    simple_action_->setChecked(settings_->value("simple", false).toBool());
    const QString last = settings_->value("folder").toString();
    // macOS ended the program to give it the access that a scan was waiting for: that scan goes on.
    const QString waiting = settings_->value("waiting/folder").toString();
    const qint64 asked = settings_->value("waiting/since").toLongLong(), now = QDateTime::currentSecsSinceEpoch();
    settings_->remove("waiting");
    if (!waiting.isEmpty() && asked <= now && now - asked < 15 * 60) {
        QTimer::singleShot(0, this, [this, waiting] { choose_drive(waiting); });
    }
    if (last.isEmpty() || !current_.empty() || stop_action_->isEnabled()) return;
    // Not scanned by itself: that may take long, and the drive may be gone.
    current_ = std::filesystem::path(last.toStdU16String());
    rescan_->setEnabled(true);
    start_->offer_again(last);
}

void MainWindow::closeEvent(QCloseEvent* e) {
    if (settings_) {
        settings_->setValue("geometry", saveGeometry());
        settings_->setValue("tab", tabs_->currentIndex());
        settings_->setValue("simple", simple_action_->isChecked());
        if (!current_.empty()) settings_->setValue("folder", QString::fromStdU16String(current_.u16string()));
        settings_->sync();
    }
    QMainWindow::closeEvent(e);
}

void MainWindow::show_in_tree(const QByteArray& path) {
    const wtng::NodeId node = session_epoch_ ? session_epoch_->find_by_path(std::string_view(path.constData(), std::size_t(path.size()))) : wtng::kInvalidNode;
    if (node == wtng::kInvalidNode) return;      // gone since
    tabs_->setCurrentIndex(1);
    tree_->setCurrentIndex(model_->indexFor(wtng::raw(node)));
    tree_->scrollTo(tree_->currentIndex());
}

void MainWindow::tell_about_selected() {
    // The kinds of data of a new snapshot take a moment; this comes again with them.
    if (tabs_->currentIndex() != 1 || !session_epoch_ || spent_->epoch() != session_epoch_) return;
    const QModelIndex at = tree_->currentIndex();
    about_->show_about(spent_->tell(at.isValid() ? wtng::NodeId{quint32(at.internalId())} : session_epoch_->root()));
}

void MainWindow::zoom_to(const QModelIndex& index) {
    if (!index.isValid() || !treemap_->hasEpoch() || !model_->isDirectory(index)) return;
    treemap_->setRoot(wtng::NodeId{quint32(index.internalId())});
}

void MainWindow::set_scanning(bool on) {
    for (QAction* a : starters_) a->setEnabled(!on);
    rescan_->setEnabled(!on && !current_.empty());
    stop_action_->setEnabled(on);
    if (on) ticker_->start(); else ticker_->stop();
    show_page();
}

void MainWindow::scan(const std::filesystem::path& path, Read how, bool offerElevation) {
    if (stop_action_->isEnabled() || findChild<AccessDialog*>()) return;    // one at a time
    if (!without_access_ && wtng::meets_guarded_folders(path) && !access.granted()) return ask_for_access(path, how, offerElevation);
    scan_now(path, how, offerElevation);
}

void MainWindow::ask_for_access(const std::filesystem::path& path, Read how, bool offerElevation) {
    const QString folder = QString::fromStdU16String(path.u16string());
    auto* ask = new AccessDialog(access, folder, this);
    const auto forget = [this] { if (settings_) settings_->remove("waiting"); };
    connect(ask, &AccessDialog::settings_opened, this, [this, folder] {
        if (!settings_) return;
        settings_->setValue("waiting/folder", folder);
        settings_->setValue("waiting/since", QDateTime::currentSecsSinceEpoch());
        settings_->sync();              // macOS may end the program without asking it
    });
    connect(ask, &AccessDialog::cancelled, this, forget);
    connect(ask, &QDialog::finished, this, [this, ask, path, how, offerElevation, forget](int answer) {
        ask->setParent(nullptr);        // it no longer stands for a question that is open
        ask->deleteLater();
        if (answer == QDialog::Rejected) return;       // also how macOS closes it to end the program: the scan still waits
        forget();
        without_access_ = answer == AccessDialog::WithoutIt;
        scan_now(path, how, offerElevation);
    });
    ask->open();
}

void MainWindow::scan_now(const std::filesystem::path& path, Read how, bool offerElevation) {
    if (offerElevation) {
        const wtng::ScanAssessment a = wtng::assess_target({{path}});
        if (a.elevation_would_help) {
            const auto choice = QMessageBox::question(
                this, "Faster scan available",
                QString::fromStdString(a.reason) +
                    ".\n\nRestart DiskWiz as administrator to use the much faster "
                    "raw-MFT scan? Choose No to scan now with the slower method.",
                QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);
            if (choice == QMessageBox::Cancel) return;
            if (choice == QMessageBox::Yes) {
                if (relaunchElevated(path)) { QApplication::quit(); return; }
                QMessageBox::warning(this, "Could not elevate",
                                     "Elevation was cancelled or failed; scanning with the "
                                     "slower method instead.");
            }
        }
    }

    if (worker_.joinable()) worker_.join();
    // Not path.string(): that throws on Windows for names outside the ANSI code page.
    const QString shown = QString::fromStdU16String(path.u16string());
    scanning_ = shown;
    since_.clear();
    pending_ = path;
    stop_ = {};
    step_ = {};
    progress_.restart();
    bytes_used_ = 0;
    items_before_ = session_epoch_ && path == current_ ? session_epoch_->node_count() : 0;
    elapsed_.start();
    set_scanning(true);
    statusBar()->showMessage(QString("Scanning %1").arg(shown));

    worker_ = std::thread([this, path, shown, how, cancel = stop_.get_token()]() {
        result_ = {nullptr, {}, wtng::ScanError::Io, shown};
        try {
            wtng::ScanOptions options;
            options.cancel = cancel;
            options.progress_cb = [this](std::uint32_t done, std::uint32_t total, const char* name) {
                std::lock_guard<std::mutex> lock(mu_);
                if (step_.name != name) step_ = {name, 0, 0, elapsed_.elapsed()};
                step_.done = done;
                step_.total = total;
            };
            options.progress = &progress_;
            if (const auto space = wtng::disk_space(path); space && space->whole && space->total > space->free) bytes_used_ = space->total - space->free;
            wtng::ScanStats saved;
            options.cache_only = true;
            if (how == Read::Changes && session_.scan({path}, options, saved) == wtng::ScanError::Ok) {
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    saved_ = {session_.epoch(), saved, wtng::ScanError::Ok, shown};
                }
                QMetaObject::invokeMethod(this, "show_saved", Qt::QueuedConnection);
                options.cache_only = false;
                std::uint32_t applied = 0;
                wtng::ScanStats rescan;
                result_.error = session_.catch_up({path}, options, applied, &rescan);
                result_.stats = rescan.backend.empty() ? saved : rescan;
                result_.stats.wall_ms = saved.wall_ms;
            } else {
                options.cache_only = false;
                options.use_cache = false;
                result_.error = session_.scan({path}, options, result_.stats);
            }
        } catch (const std::exception& e) {
            result_.stats.error = e.what();   // an exception leaving the thread would end the process
        } catch (...) {
            result_.stats.error = "unknown error";
        }
        result_.epoch = session_.epoch();
        // All widgets are accessed only on the UI thread. By name, so that nothing built by
        // this thread travels through Qt's queue.
        QMetaObject::invokeMethod(this, "show_result", Qt::QueuedConnection);
    });
}

void MainWindow::tree_menu(const QPoint& at) {
    const QModelIndex index = tree_->indexAt(at);
    if (index.isValid() && session_epoch_) menu_for(wtng::NodeId{quint32(index.internalId())})->popup(tree_->viewport()->mapToGlobal(at));
}

void MainWindow::map_menu(quint32 id, const QPoint& at) {
    if (!session_epoch_) return;
    const wtng::NodeId node{id};
    QMenu* const menu = menu_for(node);
    const QByteArray inside = QByteArray::fromStdString(session_epoch_->path_of(node));
    auto* show = new QAction("Show in Folders", menu);
    connect(show, &QAction::triggered, this, [this, inside] {
        show_in_tree(inside);
        tree_->setFocus();
    });
    menu->insertAction(menu->actions().value(0), show);
    menu->popup(at);
}

QMenu* MainWindow::menu_for(wtng::NodeId node) {
    // Now, not when an entry is chosen: a new snapshot may come while the menu is open.
    const std::filesystem::path path = wtng::place_on_disk(*session_epoch_, node);
    const QByteArray inside = QByteArray::fromStdString(session_epoch_->path_of(node));
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    // A file: the folder that it is in, with the file selected.
    const bool file = !session_epoch_->is_dir(node);
    const QByteArray folder = file ? QByteArray::fromStdString(session_epoch_->path_of(session_epoch_->parent(node))) : inside;
    menu->addAction("Show in Files", this, [this, folder, chosen = file ? inside : QByteArray()] {
        files_->show_folder(folder, chosen);
        tabs_->setCurrentWidget(files_);
        files_->list()->setFocus();
    });
    menu->addAction(show_in_file_manager_text(), this, [path] { show_in_file_manager(path); });
    menu->addAction("Copy Path", this, [path] { QGuiApplication::clipboard()->setText(QString::fromStdU16String(path.u16string())); });
    if (kOfferTrash) menu->addAction(QString::fromUtf8("Move to %1\u2026").arg(trash_name()), this, [this, inside] { trash(inside); })->setEnabled(node != session_epoch_->root());
    return menu;
}

void MainWindow::trash(const QByteArray& path) {
    if (stop_action_->isEnabled()) {
        statusBar()->showMessage("Wait for the scan to end, or stop it, before moving anything.");
        return;
    }
    const wtng::EpochPtr seen = session_epoch_;
    const wtng::NodeId node = seen ? seen->find_by_path(std::string_view(path.constData(), std::size_t(path.size()))) : wtng::kInvalidNode;
    if (node == wtng::kInvalidNode) return;
    const QString shown = QString::fromStdU16String(wtng::place_on_disk(*seen, node).u16string());
    if (!confirm(QString("Move this to the %1?\n\n%2\n\n%3%4. The space is free once the %1 is emptied; until then it can be put back.")
                     .arg(trash_name(), shown, seen->is_dir(node) ? "The folder and everything in it, " : "", human_bytes(seen->subtree_allocated(node))))) return;
    if (stop_action_->isEnabled()) return;       // a scan began while the question was open
    if (worker_.joinable()) worker_.join();
    elapsed_.start();
    set_scanning(true);
    ticker_->stop();
    stop_action_->setEnabled(true);              // keeps other work away; a move cannot be stopped half way
    statusBar()->showMessage(QString("Moving %1 to the %2").arg(shown, trash_name()));
    result_.path = shown;
    worker_ = std::thread([this, seen, node] {
        try {
            trashed_ = session_.trash(*seen, node);
        } catch (...) {
            trashed_ = {false, "not enough memory", {}};
        }
        QMetaObject::invokeMethod(this, "show_trashed", Qt::QueuedConnection);
    });
}

void MainWindow::show_trashed() {
    if (worker_.joinable()) worker_.join();
    set_scanning(false);
    if (trashed_.ok) show_epoch(session_.epoch());
    statusBar()->showMessage(trashed_.ok ? QString("Moved %1 to the %2").arg(result_.path, trash_name())
                                         : QString("Not moved: %1 (%2)").arg(QString::fromStdString(trashed_.problem), result_.path));
    emit trashFinished(trashed_.ok);
}

void MainWindow::show_progress() {
    Step step;
    {
        std::lock_guard<std::mutex> lock(mu_);
        step = step_;
    }
    const qint64 now = elapsed_.elapsed();
    panel_->show_state({scanning_, since_, now, step.done, items_before_, bytes_used_, QString::fromStdString(step.name),
                        step.done, step.total, now - step.began}, progress_);
    if (!panel_->isHidden()) return;
    show_page();
    if (!panel_->isHidden()) statusBar()->clearMessage();     // the panel says it better
}

void MainWindow::show_saved() {
    Result saved;
    {
        std::lock_guard<std::mutex> lock(mu_);
        saved = saved_;
        saved_ = {};
    }
    if (!saved.epoch) return;
    current_ = pending_;
    show_epoch(saved.epoch);
    since_ = date_text(saved.stats.taken_unix);
    items_before_ = saved.epoch->node_count();
    show_page();
}

void MainWindow::show_epoch(const wtng::EpochPtr& epoch) {
    const auto old = session_epoch_;
    if (old == epoch) return;
    // By path: node ids mean something within one snapshot only.
    std::vector<std::string> expanded;
    std::string selected, zoomed;
    const bool same = old && epoch && shown_ == current_;
    if (same) {
        std::vector<QModelIndex> todo{model_->index(0, 0, {})};
        while (!todo.empty()) {
            const QModelIndex at = todo.back();
            todo.pop_back();
            if (!tree_->isExpanded(at)) continue;
            expanded.push_back(old->path_of(wtng::NodeId{quint32(at.internalId())}));
            for (int r = 0; r < model_->rowCount(at); ++r) todo.push_back(model_->index(r, 0, at));
        }
        if (tree_->currentIndex().isValid()) selected = old->path_of(wtng::NodeId{quint32(tree_->currentIndex().internalId())});
        zoomed = old->path_of(treemap_->root());
    }
    shown_ = current_;
    session_epoch_ = epoch;
    about_->outdated();
    model_->setEpoch(epoch);
    spent_->setEpoch(epoch);
    simple_->setEpoch(epoch);       // the colours of the kinds come with them
    if (!epoch) return;
    const auto find = [&](const std::string& path) { return path.empty() ? wtng::kInvalidNode : epoch->find_by_path(path); };
    const wtng::NodeId root = find(zoomed);
    treemap_->setEpoch(epoch, root != wtng::kInvalidNode && epoch->is_dir(root) ? root : epoch->root());
    if (!same) {
        tree_->expand(model_->index(0, 0, {}));
        for (int c = 0; c < EpochTreeModel::ColumnCount; ++c) tree_->resizeColumnToContents(c);
        // The kinds of the folders come a moment later.
        tree_->setColumnWidth(EpochTreeModel::Category, tree_->fontMetrics().horizontalAdvance("mostly Builds & packages") + 16);
        // One long name must not push the sizes out of sight.
        const int wide = tree_->isVisible() ? tree_->viewport()->width() : width() * 3 / 5;    // behind the other tab it has no size yet
        const int most = std::max(200, wide * 2 / 5);
        tree_->setColumnWidth(EpochTreeModel::Name, std::clamp(tree_->columnWidth(EpochTreeModel::Name), 200, most));    // deeper folders are indented
        return;
    }
    for (const std::string& path : expanded) {     // from the top down
        if (const wtng::NodeId node = find(path); node != wtng::kInvalidNode) tree_->expand(model_->indexFor(wtng::raw(node)));
    }
    if (const wtng::NodeId node = find(selected); node != wtng::kInvalidNode) {
        tree_->setCurrentIndex(model_->indexFor(wtng::raw(node)));
        tree_->scrollTo(tree_->currentIndex());
    }
}

QString MainWindow::summary(const wtng::ScanStats& stats) const {
    const wtng::FileStoreEpoch& ep = *session_epoch_;
    // Of the snapshot, not of the last operation: a catch-up counts only what it touched.
    QString text = QString("%1 files · %2 folders · %3 · %4 s")
                       .arg(QLocale().toString(qulonglong(ep.subtree_files(ep.root()))), QLocale().toString(qulonglong(ep.subtree_dirs(ep.root()))),
                            human_bytes(ep.subtree_logical(ep.root())))
                       .arg(double(elapsed_.elapsed()) / 1000, 0, 'f', 1);
    if (stats.unreadable) text += QString(" · folders that could not be read: %1").arg(stats.unreadable);
    return text;
}

void MainWindow::show_result() {
    if (worker_.joinable()) worker_.join();
    const auto& [epoch, stats, error, path] = result_;
    if (error == wtng::ScanError::Ok) current_ = pending_;
    set_scanning(false);
    if (error != wtng::ScanError::Ok) {
        // `epoch` is still the previous scan: leave what is shown as it is.
        const QString reason = QString::fromStdString(stats.error);
        statusBar()->showMessage(error == wtng::ScanError::Cancelled
                                     ? QString("Stopped scanning %1. What is shown is not up to date.").arg(path)
                                     : QString("Could not scan %1: %2").arg(path, reason.isEmpty() ? QString::fromUtf8(wtng::to_string(error)) : reason));
        emit scanFinished(false);
        return;
    }
    show_epoch(epoch);
    show_page();
    statusBar()->setToolTip("Read by: " + QString::fromStdString(stats.backend));
    statusBar()->showMessage(epoch ? summary(stats) : QString("Nothing to show"));
    emit scanFinished(true);
}
