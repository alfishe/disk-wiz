#include "spent_view.hpp"
#include "format.hpp"
#include "percent_bar.hpp"
#include "told_row.hpp"
#include "treemap_widget.hpp"

#include "wtng/about.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/to_trash.hpp"

#include <QAction>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QHeaderView>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QSignalBlocker>
#include <QSplitter>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {

constexpr std::size_t kMostFiles = 200, kMostPlaces = 40;
constexpr int kValue = Qt::UserRole, kPath = Qt::UserRole + 1;
constexpr int kNoChoice = -2;
constexpr int kAll = -1;                // in the lists of applications and categories
constexpr qint64 kDay = 86400;
constexpr int kHourButtons = 1000;      // the id of a button of hours is this and the hours

QString count(quint64 n) { return QLocale().toString(qulonglong(n)); }
QString files_text(quint64 n, const char* what = "") { return count(n) + ' ' + what + (n == 1 ? "file" : "files"); }
QString moment(qint64 unix) { return QDateTime::fromSecsSinceEpoch(unix).toString("yyyy-MM-dd hh:mm"); }

QTreeWidget* list(const QStringList& columns, bool is_tree = false) {
    auto* t = new QTreeWidget;
    t->setHeaderLabels(columns);
    t->setRootIsDecorated(is_tree);
    t->setUniformRowHeights(true);
    t->setAlternatingRowColors(true);
    t->setExpandsOnDoubleClick(false);
    t->setTextElideMode(Qt::ElideMiddle);
    t->header()->setStretchLastSection(false);
    t->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int c = 1; c < int(columns.size()); ++c) t->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    t->setMinimumHeight(90);
    t->setItemDelegate(new Roomy<QStyledItemDelegate>(t));
    return t;
}

QTreeWidgetItem* row(const QStringList& cells) {
    auto* item = new QTreeWidgetItem(cells);
    for (int c = 1; c < int(cells.size()); ++c) item->setTextAlignment(c, Qt::AlignRight | Qt::AlignVCenter);
    return item;
}

// Nothing is easier to overlook than "0.00 B" in every other row.
QString amount(const wtng::UsageSum& s) { return s.files ? human_bytes(s.allocated) : QString(); }

quint64 bytes_of(const wtng::SpentSum& s) { return s.added.allocated + s.modified.allocated; }

// A list of rows that tell about themselves (told_row.hpp). The columns are still there for whoever asks for a value.
QTreeWidget* told_list(const QStringList& columns, bool is_tree = false) {
    QTreeWidget* t = list(columns, is_tree);
    tell_rows(t);
    return t;
}

double part(quint64 of, quint64 all) { return all ? double(of) / double(all) : 0.0; }

// The colour that this kind of data has in the treemap too.
QIcon dot(const QColor& c) {
    QPixmap p(20, 20);
    p.setDevicePixelRatio(2);
    p.fill(Qt::transparent);
    QPainter paint(&p);
    paint.setRenderHint(QPainter::Antialiasing);
    paint.setPen(Qt::NoPen);
    paint.setBrush(c);
    paint.drawRoundedRect(QRectF(0, 0, 10, 10), 2.5, 2.5);
    return p;
}
QIcon dot(wtng::Category c) { return dot(TreemapWidget::colourOf(c)); }

// For whoever does not know what a kind means.
QString in_words(wtng::Category c) { return to_text(wtng::meaning(c)); }

// Path and node in one, for what may be asked about a row later.
void refer(QTreeWidgetItem* item, wtng::NodeId node, const std::string& path) {
    item->setData(0, kValue, quint32(wtng::raw(node)));
    item->setData(0, kPath, QByteArray::fromStdString(path));
}
wtng::NodeId node_of(const QTreeWidgetItem* item) { return wtng::NodeId{item->data(0, kValue).toUInt()}; }

QString app_name(wtng::AppId a) { return a == wtng::AppId::None ? QString("No known program") : to_text(wtng::info(a).label); }

QString kept_apart(const wtng::Label& label) {   // what programs usually make again; no promise for a single file
    return label.category == wtng::Category::Cache || label.category == wtng::Category::Build ? to_text(wtng::info(label.category).label) : QString();
}

} // namespace

void show_in_file_manager(const std::filesystem::path& path) {
#if defined(__APPLE__)
    QProcess::startDetached("open", {"-R", QString::fromStdU16String(path.u16string())});
#elif defined(_WIN32)
    QProcess explorer;
    explorer.setProgram("explorer.exe");
    explorer.setNativeArguments("/select,\"" + shown_path(path) + '"');   // it takes no other quoting
    explorer.startDetached();
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(path.parent_path().string())));
#endif
}

// ---- the days ----

DayBars::DayBars(QWidget* parent) : QWidget(parent) {
    setMinimumSize(160, 90);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName("When it appeared");
}

void DayBars::show_days(std::vector<quint64> bytes, QStringList names, int chosen) {
    bytes_ = std::move(bytes);
    names_ = std::move(names);
    chosen_ = chosen;
    setAccessibleDescription(chosen_ >= 0 && chosen_ < names_.size() ? names_[chosen_] : QString("All days"));
    update();
}

int DayBars::day_at(int x) const {
    if (bytes_.empty() || x < 0 || x >= width()) return -1;
    return int(qint64(x) * qint64(bytes_.size()) / width());
}

void DayBars::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Base));
    if (bytes_.empty()) return;
    const quint64 most = std::max<quint64>(1, *std::max_element(bytes_.begin(), bytes_.end()));
    const int text = fontMetrics().height() + 2, room = height() - text - 4, n = int(bytes_.size());
    for (int i = 0; i < n; ++i) {
        const int left = int(qint64(i) * width() / n), right = int(qint64(i + 1) * width() / n);
        const int high = bytes_[std::size_t(i)] ? std::max(2, int(double(bytes_[std::size_t(i)]) / double(most) * room)) : 0;
        QColor c = palette().color(QPalette::Highlight);
        if (chosen_ >= 0 && chosen_ != i) c.setAlphaF(0.35f);
        p.fillRect(QRect(left, 4 + room - high, std::max(1, right - left - (n > 40 ? 1 : 3)), high), c);
    }
    p.setPen(palette().color(hasFocus() ? QPalette::WindowText : QPalette::PlaceholderText));
    const QRect below(2, height() - text, width() - 4, text);
    if (chosen_ >= 0 && chosen_ < names_.size()) {
        p.drawText(below, Qt::AlignCenter, names_[chosen_]);
    } else {
        p.drawText(below, Qt::AlignLeft | Qt::AlignVCenter, names_.first());
        p.drawText(below, Qt::AlignRight | Qt::AlignVCenter, names_.last());
    }
}

void DayBars::mousePressEvent(QMouseEvent* e) {
    if (const int day = day_at(int(e->position().x())); e->button() == Qt::LeftButton && day >= 0) emit chosen(day == chosen_ ? -1 : day);
}

void DayBars::keyPressEvent(QKeyEvent* e) {
    const int last = int(bytes_.size()) - 1;
    if (last < 0) return QWidget::keyPressEvent(e);
    switch (e->key()) {
        case Qt::Key_Left:   emit chosen(chosen_ < 0 ? last : std::max(0, chosen_ - 1)); break;
        case Qt::Key_Right:  emit chosen(chosen_ < 0 ? 0 : std::min(last, chosen_ + 1)); break;
        case Qt::Key_Delete:
        case Qt::Key_Space:  emit chosen(-1); break;
        default: QWidget::keyPressEvent(e);
    }
}

bool DayBars::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(e);
        const int day = day_at(help->pos().x());
        if (day >= 0) QToolTip::showText(help->globalPos(), names_[day] + '\n' + human_bytes(bytes_[std::size_t(day)]), this);
        else QToolTip::hideText();
        return true;
    }
    return QWidget::event(e);
}

// ---- the map ----

GrowthMap::GrowthMap(QWidget* parent) : QWidget(parent) { setMinimumSize(200, 90); }

void GrowthMap::show_tiles(std::vector<Tile> tiles) {
    tiles_ = std::move(tiles);
    place();
    update();
}

void GrowthMap::place() {
    std::vector<double> sizes;
    for (const Tile& t : tiles_) sizes.push_back(std::abs(double(t.change)));
    places_ = wtng::lay_out(sizes, width(), height());
}

void GrowthMap::resizeEvent(QResizeEvent*) { place(); }

int GrowthMap::tile_at(QPointF at) const {
    for (std::size_t i = 0; i < places_.size(); ++i) {
        const wtng::PlainRect& r = places_[i];
        if (at.x() >= r.x && at.x() < r.x + r.w && at.y() >= r.y && at.y() < r.y + r.h) return int(i);
    }
    return -1;
}

void GrowthMap::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const QColor base = palette().color(QPalette::Base);
    p.fillRect(rect(), base);
    if (tiles_.empty()) {
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(rect(), Qt::AlignCenter, "No folder changed much.");
        return;
    }
    const bool dark = base.lightness() < 128;
    for (std::size_t i = 0; i < places_.size(); ++i) {
        const wtng::PlainRect& at = places_[i];
        const QRectF r(at.x, at.y, at.w, at.h);
        const int hue = tiles_[i].change < 0 ? 150 : 355;
        p.fillRect(r.adjusted(0.5, 0.5, -0.5, -0.5), QColor::fromHsl(hue, 110, dark ? 70 : 205));
        if (r.width() < 46 || r.height() < 16) continue;
        p.setPen(dark ? Qt::white : Qt::black);
        const int line = p.fontMetrics().height(), wide = int(r.width()) - 8;
        p.drawText(QPointF(r.x() + 4, r.y() + 1 + p.fontMetrics().ascent()), p.fontMetrics().elidedText(tiles_[i].name, Qt::ElideMiddle, wide));
        if (r.height() >= 2 * line + 2) {
            p.drawText(QPointF(r.x() + 4, r.y() + 1 + line + p.fontMetrics().ascent()), p.fontMetrics().elidedText(signed_bytes(tiles_[i].change), Qt::ElideRight, wide));
        }
    }
}

void GrowthMap::mouseReleaseEvent(QMouseEvent* e) {
    const int i = tile_at(e->position());
    if (e->button() == Qt::LeftButton && i >= 0 && tiles_[std::size_t(i)].opens) emit opened(i);
}

bool GrowthMap::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(e);
        const int i = tile_at(help->pos());
        if (i >= 0) QToolTip::showText(help->globalPos(), plain_tip(tiles_[std::size_t(i)].details), this);
        else QToolTip::hideText();
        return true;
    }
    return QWidget::event(e);
}

// ---- the screen ----

SpentView::SpentView(QWidget* parent, std::filesystem::path history) : QWidget(parent), history_(std::move(history)) {
    auto* all = new QVBoxLayout(this);

    auto* bar = new QHBoxLayout;
    periods_ = new QButtonGroup(this);
    for (const auto& [id, text] : {std::pair{kHourButtons + 1, "Last hour"}, {kHourButtons + 6, "6 hours"}, {1, "Since yesterday"}, {7, "7 days"},
                                   {30, "30 days"}, {365, "Year"}}) {
        auto* b = new QPushButton(text);
        b->setCheckable(true);
        b->setChecked(id == days_);
        periods_->addButton(b, id);
        bar->addWidget(b);
    }
    connect(periods_, &QButtonGroup::idClicked, this, [this](int id) { id > kHourButtons ? choose_hours(id - kHourButtons) : choose_days(id); });
    auto* since = new QLabel("&since");
    since_edit_ = new QDateEdit(QDate::currentDate().addDays(-days_));
    since_edit_->setCalendarPopup(true);
    since_edit_->setDisplayFormat("yyyy-MM-dd");
    since_edit_->setMinimumDate(QDate(1971, 1, 1));
    since_edit_->setMaximumDate(QDate::currentDate());
    since_edit_->setKeyboardTracking(false);
    since->setBuddy(since_edit_);
    connect(since_edit_, &QDateEdit::dateChanged, this, &SpentView::choose_since);
    clear_ = new QPushButton("Clear Filters");
    connect(clear_, &QPushButton::clicked, this, [this] {
        category_.reset();
        app_.reset();
        only_day_ = -1;
        soon_.start();
    });
    bar->addWidget(since);
    bar->addWidget(since_edit_);
    filter_line_ = new QLabel;
    filter_line_->setTextFormat(Qt::PlainText);
    bar->addSpacing(12);
    bar->addWidget(filter_line_);
    bar->addWidget(clear_);
    bar->addStretch();
    daily_ = new QCheckBox("&Keep the sizes every day");
    daily_->setToolTip("Once a day the system starts this program without a window to note the sizes of this folder or drive.\n"
                       "Without gaps it can be told what grew and what was deleted since any day.");
    connect(daily_, &QCheckBox::clicked, this, &SpentView::switch_daily);
    bar->addWidget(daily_);
    all->addLayout(bar);

    const auto line = [&] {
        auto* l = new QLabel;
        l->setWordWrap(true);
        l->setTextFormat(Qt::PlainText);
        all->addWidget(l);
        return l;
    };
    daily_line_ = line();
    daily_line_->hide();
    place_line_ = line();
    place_line_->setTextFormat(Qt::RichText);
    connect(place_line_, &QLabel::linkActivated, this, [this](const QString& node) { look_into(wtng::NodeId{node.toUInt()}); });
    headline_ = line();
    QFont large = headline_->font();
    large.setPointSizeF(large.pointSizeF() * 1.4);
    large.setBold(true);
    headline_->setFont(large);
    summary_line_ = line();
    growth_line_ = line();
    disk_line_ = line();

    who_ = told_list({"Program", "Size"});
    what_ = told_list({"Kind", "Size"});
    when_ = new DayBars;
    auto* above = new QWidget;
    auto* filters = new QHBoxLayout(above);
    filters->setContentsMargins(0, 0, 0, 0);
    filters->addWidget(titled("Which program", "click one to see only its files", who_), 1);
    filters->addWidget(titled("What kind of data", "click one to see only that", what_), 1);
    filters->addWidget(titled("When it appeared", "click a bar to see only that time", when_), 1);
    connect(who_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (!item) return;
        const int v = item->data(0, kValue).toInt();
        app_ = v == kAll ? std::nullopt : std::optional(wtng::AppId(v));
        soon_.start();
    });
    connect(what_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (!item) return;
        const int v = item->data(0, kValue).toInt();
        category_ = v == kAll ? std::nullopt : std::optional(wtng::Category(v));
        soon_.start();
    });
    connect(when_, &DayBars::chosen, this, [this](int day) { only_day_ = day; soon_.start(); });

    heaps_ = told_list({"Folder", "Size", "Files", "What is in it", "Where"});
    folders_ = told_list({"Folder", "New", "Changed", "What is in it"}, true);
    folders_->setToolTip("Double-click a folder to look into it");
    files_ = told_list({"File", "Size", "When", "What it is", "Where"});
    files_->setHeaderHidden(false);         // it says how many there are
    changed_folders_ = list({"Folder", "Change", "Before", "Now"});
    changed_files_ = list({"File", "Change", "Before", "Now"});
    map_ = new GrowthMap;
    const auto side_by_side = [](const QList<QWidget*>& lists, const QList<int>& sizes) {
        auto* s = new QSplitter(Qt::Horizontal);
        for (QWidget* l : lists) s->addWidget(l);
        s->setSizes(sizes);
        return s;
    };
    lists_ = new QTabWidget;
    lists_->addTab(side_by_side({titled("Big folders", "many files each, at any depth", heaps_),
                                 titled("Big files", "the largest single ones", files_),
                                 titled("Folder by folder", "from the top down", folders_)}, {400, 400, 300}), "New and changed");
    lists_->addTab(side_by_side({titled("Folders", "double-click one to look into it", changed_folders_),
                                 titled("Files", "large ones only", changed_files_)}, {400, 600}), "Grown and deleted");
    heaps_->setToolTip("Folders that are large because of many files, such as photos copied into one place.\nDouble-click one to look into it.");
    files_->setToolTip("Double-click a file to see it among its neighbours");
    lists_->addTab(map_, "Map of changes");
    auto* parts = new QSplitter(Qt::Vertical);
    parts->addWidget(above);
    parts->addWidget(lists_);
    parts->setStretchFactor(0, 1);
    parts->setStretchFactor(1, 2);
    parts->setSizes({210, 360});
    all->addWidget(parts, 1);

    about_ = new AboutPanel;
    about_->add_button(show_in_file_manager_text(), AboutPanel::For::Everything, [this](wtng::NodeId n) { show_in_file_manager(wtng::place_on_disk(*now_.epoch, n)); });
    about_->add_button("Show in Folders", AboutPanel::For::Everything, [this](wtng::NodeId n) { emit fileActivated(QByteArray::fromStdString(now_.epoch->path_of(n))); });
    about_->add_button("Look Into It", AboutPanel::For::Folders, [this](wtng::NodeId n) { look_into(n); });
    all->addWidget(about_);
    for (QTreeWidget* t : {heaps_, folders_, files_, changed_folders_, changed_files_}) {
        connect(t, &QTreeWidget::currentItemChanged, this, [this, t](QTreeWidgetItem* item) { if (item) describe(t, item); });
        connect(t, &QTreeWidget::itemClicked, this, [this, t](QTreeWidgetItem* item) { describe(t, item); });
    }

    connect(folders_, &QTreeWidget::itemExpanded, this, &SpentView::open_folder);
    for (QTreeWidget* t : {heaps_, folders_, changed_folders_}) {
        connect(t, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
            if (node_of(item) != wtng::kInvalidNode) look_into(node_of(item));
        });
        t->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(t, &QTreeWidget::customContextMenuRequested, this, [this, t](const QPoint& at) { file_menu(t, at); });
    }
    connect(map_, &GrowthMap::opened, this, [this](int i) { look_into(places_[std::size_t(i)]); });
    for (QTreeWidget* t : {files_, changed_files_}) {
        connect(t, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
            if (node_of(item) != wtng::kInvalidNode) emit fileActivated(item->data(0, kPath).toByteArray());
        });
        t->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(t, &QTreeWidget::customContextMenuRequested, this, [this, t](const QPoint& at) { file_menu(t, at); });
    }

    soon_.setSingleShot(true);
    soon_.setInterval(0);
    connect(&soon_, &QTimer::timeout, this, &SpentView::refresh);
    refresh();
}

SpentView::~SpentView() {
    if (asking_.joinable()) asking_.join();
    if (worker_.joinable()) worker_.join();
}

void SpentView::setEpoch(wtng::EpochPtr epoch) {
    next_ = std::move(epoch);
    if (!working_) start();
}

void SpentView::set_daily_switch(DailySwitch s) {
    daily_switch_ = std::move(s);
    show_daily();
}

void SpentView::show_daily() {
    const bool known = now_.epoch && !now_.epoch->location().empty();
    daily_->setEnabled(known && !switching_);
    if (!switching_) daily_->setChecked(known && daily_switch_.is_on(wtng::utf8_path(now_.epoch->location())));
}

void SpentView::switch_daily(bool on) {
    if (switching_ || !now_.epoch) return;
    switching_ = true;
    daily_line_->hide();
    daily_line_->clear();
    show_daily();
    refusal_.clear();
    asking_ = std::thread([this, on, set = daily_switch_.set, root = wtng::utf8_path(now_.epoch->location())] {
        try {
            refusal_ = set(root, on);
        } catch (const std::exception& e) {
            refusal_ = e.what();
        }
        // By name, as below: a function object made here would be read there before the thread is joined.
        QMetaObject::invokeMethod(this, on ? "switched_on" : "switched_off", Qt::QueuedConnection);
    });
}

void SpentView::switched(const char* refused) {
    asking_.join();
    switching_ = false;
    if (!refusal_.empty()) {
        daily_line_->setText(QString(refused).arg(QString::fromStdString(refusal_)));
        daily_line_->show();
    }
    show_daily();
}

void SpentView::start() {
    if (!next_) {
        now_ = {};
        top_ = wtng::kInvalidNode;
        emit snapshotChanged();
        soon_.start();
        return;
    }
    working_ = true;
    if (!now_.epoch) headline_->setText(QString::fromUtf8("Working it out\u2026"));
    prepared_ = {};
    worker_ = std::thread([this, epoch = next_] {
        try {
            auto labels = std::make_shared<const wtng::Labels>(wtng::classify(*epoch));
            (void)wtng::remember(history_, *epoch, *labels);
            prepared_.trash = wtng::trash_bins(*epoch, *labels);
            if (!epoch->location().empty()) {
                const auto path = wtng::utf8_path(epoch->location());
                prepared_.space = wtng::disk_space(path);
                if (prepared_.space && prepared_.space->whole) prepared_.hidden = wtng::hidden_on_disk(path, epoch->backend().starts_with("ntfs-mft"));
            }
            prepared_.kinds = std::make_shared<const std::vector<wtng::MainKind>>(wtng::main_kinds(*epoch, *labels));
            prepared_.labels = std::move(labels);
        } catch (...) {}                // without labels there is nothing to show
        prepared_.epoch = epoch;
        QMetaObject::invokeMethod(this, "labelled", Qt::QueuedConnection);
    });
}

void SpentView::labelled() {
    if (worker_.joinable()) worker_.join();
    working_ = false;
    if (prepared_.epoch != next_) { start(); return; }
    if (!prepared_.labels) {
        now_ = {};
        prepared_ = {};
        emit snapshotChanged();
        refresh();
        headline_->setText("This could not be worked out.");
        return;
    }
    // The folder looked into, if it is still there: node ids mean something within one snapshot only.
    const bool same = now_.epoch && now_.epoch->location() == prepared_.epoch->location();
    const std::string path = same && top_ != wtng::kInvalidNode ? now_.epoch->path_of(top_) : std::string();
    now_ = std::exchange(prepared_, {});
    emit snapshotChanged();
    top_ = path.empty() ? wtng::kInvalidNode : now_.epoch->find_by_path(path);
    if (top_ != wtng::kInvalidNode && !now_.epoch->is_dir(top_)) top_ = wtng::kInvalidNode;
    if (!same) { category_.reset(); app_.reset(); only_day_ = -1; }
    refresh();
}

void SpentView::look_into(wtng::NodeId dir) {
    if (!now_.epoch || wtng::raw(dir) >= now_.epoch->node_count() || !now_.epoch->is_dir(dir)) return;
    top_ = dir;
    soon_.start();
}

void SpentView::check_period(int button) {
    periods_->setExclusive(false);
    for (QAbstractButton* b : periods_->buttons()) b->setChecked(periods_->id(b) == button);
    periods_->setExclusive(true);
}

void SpentView::choose_days(int days) {
    days_ = days;
    hours_ = 0;
    date_ = {};
    only_day_ = -1;
    check_period(days);
    const QSignalBlocker quiet(since_edit_);
    since_edit_->setDate(QDate::currentDate().addDays(-days));
    soon_.start();
}

void SpentView::choose_hours(int hours) {
    hours_ = std::clamp(hours, 1, 48);
    date_ = {};
    only_day_ = -1;
    check_period(kHourButtons + hours_);
    const QSignalBlocker quiet(since_edit_);
    since_edit_->setDate(QDateTime::currentDateTime().addSecs(-qint64(hours_) * 3600).date());
    soon_.start();
}

void SpentView::choose_since(const QDate& date) {
    date_ = date;
    hours_ = 0;
    only_day_ = -1;
    check_period(-1);
    soon_.start();
}

wtng::NodeId SpentView::top() const { return top_ == wtng::kInvalidNode ? now_.epoch->root() : top_; }

wtng::SpentQuery SpentView::query() const {
    wtng::SpentQuery q;
    q.top = top();
    q.since = since_;
    q.until = until_;
    q.day = day_;
    q.category = category_;
    q.app = app_;
    if (only_day_ >= 0) q.only_day = std::uint32_t(only_day_);
    q.max_files = kMostFiles;
    // By the snapshot itself and when it was taken: another one may come to lie where one that is gone was.
    if (now_.epoch && (earlier_of_ != now_.epoch.get() || earlier_taken_ != now_.epoch->taken() || earlier_since_ != since_)) {
        earlier_ = wtng::sizes_at(history_, *now_.epoch, since_);
        earlier_of_ = now_.epoch.get();
        earlier_taken_ = now_.epoch->taken();
        earlier_since_ = since_;
    }
    if (now_.epoch && earlier_) q.before = &earlier_->sizes;
    return q;
}

QString SpentView::day_name(std::size_t day) const {
    const auto date = [](qint64 t) { return QLocale().toString(QDateTime::fromSecsSinceEpoch(t).date(), QLocale::ShortFormat); };
    const qint64 start = since_ + qint64(day) * day_;
    if (day_ < kDay) {      // a part of a day: by the clock
        const auto time = [](qint64 t) { return QLocale().toString(QDateTime::fromSecsSinceEpoch(t).time(), "HH:mm"); };
        return time(start) + QString::fromUtf8(" \u2013 ") + time(std::min(start + day_, until_));
    }
    return day_ == kDay ? date(start + kDay / 2) : date(start) + QString::fromUtf8(" \u2013 ") + date(start + day_ - kDay / 2);
}

void SpentView::refresh() {
    soon_.stop();
    clear_->setVisible(category_ || app_ || only_day_ >= 0);
    show_daily();
    if (!now_.epoch) {
        for (QTreeWidget* t : {who_, what_, heaps_, folders_, files_, changed_folders_, changed_files_}) {
            const QSignalBlocker quiet(t);
            t->clear();
        }
        when_->show_days({}, {}, -1);
        map_->show_tiles({});
        for (QLabel* l : {place_line_, summary_line_, growth_line_, disk_line_, filter_line_}) l->clear();
        place_line_->hide();
        if (!working_) headline_->setText("Scan a folder or drive to see what took its space.");
        for (int t : {1, 2}) lists_->setTabVisible(t, false);
        about_->nothing();
        return;
    }
    // By the calendar, as days have 23 or 25 hours twice a year.
    const QDate start = date_.isValid() ? date_ : QDate::currentDate().addDays(-days_);
    since_ = start.startOfDay().toSecsSinceEpoch();
    until_ = std::max(since_ + 1, QDateTime::currentSecsSinceEpoch());
    day_ = until_ - since_ > 70 * kDay ? 7 * kDay : kDay;
    if (hours_ > 0 && !date_.isValid()) {       // by the clock: five minutes, a quarter of an hour or an hour to a bar
        since_ = until_ - qint64(hours_) * 3600;
        day_ = hours_ <= 2 ? 300 : hours_ <= 12 ? 900 : 3600;
    }

    place_line_->setVisible(top() != now_.epoch->root());
    if (place_line_->isVisibleTo(this)) {
        QStringList way;
        for (wtng::NodeId n = top();; n = now_.epoch->parent(n)) {
            const bool root = n == now_.epoch->root();
            const QString name = (root ? QString("Whole disk") : to_text(now_.epoch->name(n))).toHtmlEscaped();
            way.prepend(n == top() ? "<b>" + name + "</b>" : QString("<a href=\"%1\">%2</a>").arg(wtng::raw(n)).arg(name));
            if (root) break;
        }
        place_line_->setText(way.join(QString::fromUtf8(" \u203a ")));
    }
    show_spent(wtng::spent(*now_.epoch, *now_.labels, query()));
    show_growth();
    show_disk();
    describe_first();
    emit refreshed();
}

QString SpentView::period() const {
    if (date_.isValid()) return "since " + date_text(since_).left(10);
    if (hours_ > 0) return hours_ == 1 ? QString("in the last hour") : QString("in the last %1 hours").arg(hours_);
    return days_ == 1 ? QString("since yesterday") : days_ == 365 ? QString("in the last year") : QString("in the last %1 days").arg(days_);
}

void SpentView::show_spent(const wtng::Spent& s) {
    headline_->setText(s.sum.added.files ? QString("%1 of new files %2").arg(human_bytes(s.sum.added.allocated), period())
                                         : QString("Nothing new %1").arg(period()));
    QStringList most;
    quint64 told = 0;
    for (const auto& f : s.folders) {
        if (f.sum.added.allocated == 0 || most.size() == 3 || told >= s.sum.added.allocated / 10 * 9) break;
        told += f.sum.added.allocated;
        most << QString("%1 (%2)").arg(to_text(now_.epoch->name(f.dir)), human_bytes(f.sum.added.allocated));
    }
    QStringList says;
    if (!most.isEmpty()) says << "Most of it is in " + most.join(", ") + ".";
    if (s.sum.added.files) says << count(s.sum.added.files) + (s.sum.added.files == 1 ? " new file." : " new files.");
    if (s.sum.modified.files) says << QString("%1 older %2 changed, %3 in all.")
                                             .arg(count(s.sum.modified.files), s.sum.modified.files == 1 ? "file" : "files", human_bytes(s.sum.modified.allocated));
    const wtng::ComparedFiles& known = s.sum.compared;
    if (known.files && earlier_) {
        says << QString("%1 of them %2 since %3: %4 of %5.")
                    .arg(count(known.files), known.files == 1 ? "counts with what it grew by" : "count with what they grew by",
                         date_text(earlier_->taken), human_bytes(known.grew), human_bytes(known.whole));
    }
    // A file system holds room ahead for a file that grows: on the disk, in these sizes, and not written by anybody.
    if (const wtng::BeyondEnd& room = s.beyond_end; room.files) {
        says << QString("%1 of all this is room beyond the end of %2 %3, which the file system holds for a file that grows.")
                    .arg(human_bytes(room.bytes), count(room.files), room.files == 1 ? "file" : "files");
    }
    summary_line_->setText(says.join(' '));
    filter_line_->setText(filters());
    summary_line_->setToolTip("For files that changed these are whole sizes, unless the history has what a file took at the start of "
                              "the period (single files from 100 MB): such a file counts with what it grew by");

    const auto fill = [](QTreeWidget* t, const QList<QTreeWidgetItem*>& rows, int chosen, quint64 all) {
        const QSignalBlocker quiet(t);
        t->clear();
        auto* everything = new QTreeWidgetItem({"Everything"});
        everything->setData(0, kValue, kAll);
        dress(everything, {}, human_bytes(all), {}, all ? 1 : 0);
        t->addTopLevelItem(everything);
        t->addTopLevelItems(rows);
        t->setCurrentItem(everything);
        for (QTreeWidgetItem* r : rows) if (r->data(0, kValue).toInt() == chosen) t->setCurrentItem(r);
    };
    quint64 all_apps = bytes_of(s.small_apps_sum), all_categories = 0;       // each list leaves out its own filter
    for (const auto& a : s.apps) all_apps += bytes_of(a.sum);
    for (const auto& c : s.categories) all_categories += bytes_of(c.sum);
    const auto sums = [](const QString& name, const wtng::SpentSum& sum, int value, quint64 all) {
        QTreeWidgetItem* r = row({name, human_bytes(bytes_of(sum))});
        dress(r, {}, human_bytes(bytes_of(sum)), {}, part(sum.added.allocated, all), part(sum.modified.allocated, all));
        r->setToolTip(0, plain_tip(QString("%1\nNew: %2 in %3 files\nIn older files that changed: %4 in %5 files")
                                       .arg(name, human_bytes(sum.added.allocated), count(sum.added.files), human_bytes(sum.modified.allocated), count(sum.modified.files))));
        r->setData(0, kValue, value);
        return r;
    };
    QList<QTreeWidgetItem*> apps, categories;
    bool has_app = !app_, has_category = !category_;
    QTreeWidgetItem* nobody = nullptr;              // answers no question, so it stands last
    for (const auto& a : s.apps) {
        QTreeWidgetItem* r = sums(app_name(a.app), a.sum, int(a.app), all_apps);
        if (a.app == wtng::AppId::None) nobody = r; else apps << r;
        has_app = has_app || a.app == app_;
    }
    if (nobody) apps << nobody;
    if (s.small_apps) {                             // to be read, not to be chosen
        QTreeWidgetItem* r = sums(QString("%1 smaller programs").arg(count(s.small_apps)), s.small_apps_sum, kNoChoice, all_apps);
        r->setFlags(Qt::NoItemFlags);
        apps << r;
    }
    for (const auto& c : s.categories) {
        categories << sums(to_text(wtng::info(c.category).label), c.sum, int(c.category), all_categories);
        categories.last()->setData(0, ToldRow::Colour, TreemapWidget::colourOf(c.category));
        has_category = has_category || c.category == category_;
    }
    // A filter that finds nothing any more must still be seen, or the empty lists make no sense.
    if (!has_app) apps << sums(app_name(*app_), {}, int(*app_), 0);
    if (!has_category) categories << sums(to_text(wtng::info(*category_).label), {}, int(*category_), 0);
    fill(who_, apps, app_ ? int(*app_) : kAll, all_apps);
    fill(what_, categories, category_ ? int(*category_) : kAll, all_categories);

    std::vector<quint64> days;
    QStringList names;
    for (std::size_t i = 0; i < s.days.size(); ++i) {
        days.push_back(s.days[i].allocated);
        names << day_name(i);
    }
    when_->show_days(std::move(days), std::move(names), only_day_);

    folders_->clear();
    for (const auto& f : s.folders) folders_->addTopLevelItem(folder_row(f, bytes_of(s.sum)));

    heaps_->clear();
    const quint64 largest_heap = s.heaps.empty() ? 0 : bytes_of(s.heaps.front().sum);
    for (const auto& h : s.heaps) {
        const quint64 bytes = bytes_of(h.sum), files = h.sum.added.files + h.sum.modified.files;
        const QString kind = (h.main_bytes >= bytes / 20 * 19 ? "" : "mostly ") + to_text(wtng::info(h.main).label);
        const QString name = h.dir == now_.epoch->root() ? QString("Right here") : to_text(now_.epoch->name(h.dir)), where = path_below(h.dir);
        QTreeWidgetItem* r = row({name, human_bytes(bytes), count(files), kind, where});
        dress(r, files_text(files) + middle_dot() + kind + middle_dot() + ago_text(h.last) + '\n' + where, human_bytes(bytes),
             TreemapWidget::colourOf(h.main), part(h.sum.added.allocated, largest_heap), part(h.sum.modified.allocated, largest_heap));
        refer(r, h.dir, now_.epoch->path_of(h.dir));
        r->setToolTip(0, plain_tip(QString("%1\nNew: %2 in %3\nIn older files that changed: %4 in %5\nWithout the files of other big folders in it")
                                       .arg(shown_path(wtng::place_on_disk(*now_.epoch, h.dir)), human_bytes(h.sum.added.allocated), files_text(h.sum.added.files),
                                            human_bytes(h.sum.modified.allocated), files_text(h.sum.modified.files))));
        heaps_->addTopLevelItem(r);
    }
    if (s.heaps.empty()) {
        auto* none = new QTreeWidgetItem({"No folder got large by many files."});
        none->setFlags(Qt::NoItemFlags);
        none->setData(0, kValue, quint32(wtng::raw(wtng::kInvalidNode)));
        heaps_->addTopLevelItem(none);
    }

    files_->clear();
    files_->headerItem()->setText(0, s.file_count > s.files.size() ? QString("The largest %1 of %2 files").arg(s.files.size()).arg(count(s.file_count)) : QString("File"));
    const quint64 largest_file = s.files.empty() ? 0 : s.files.front().counted;      // by what counts, as the list is
    for (const auto& f : s.files) {
        const wtng::Label& label = (*now_.labels)[wtng::raw(f.file)];
        const qint64 when = f.added ? qint64(now_.epoch->added(f.file)) : qint64(wtng::last_change(*now_.epoch, f.file));
        const std::string path = now_.epoch->path_of(f.file);
        // Of a file whose earlier size is known, what it grew by: that is what it counts with.
        const QString where = path_below(now_.epoch->parent(f.file));
        const QString size = f.compared ? '+' + human_bytes(f.counted) : human_bytes(now_.epoch->allocated(f.file));
        const QString kind = to_text(wtng::info(label.category).label), age = (f.added ? "new " : "changed ") + ago_text(when);
        QTreeWidgetItem* r = row({to_text(now_.epoch->name(f.file)), size, age, kind, where});
        const double share = part(f.counted, largest_file);
        dress(r, kind + (label.app == wtng::AppId::None ? QString() : middle_dot() + app_name(label.app)) + middle_dot() + age + '\n' + where, size,
             TreemapWidget::colourOf(label.category), f.added ? share : 0, f.added ? 0 : share);
        refer(r, f.file, path);
        QString tip = to_text(path) + '\n' + moment(when);
        if (f.compared) tip += QString("\nGrew by %1; %2 now").arg(human_bytes(f.counted), human_bytes(now_.epoch->allocated(f.file)));
        if (const quint64 beyond = now_.epoch->beyond_end(f.file)) tip += QString("\n%1 of it is room beyond its end").arg(human_bytes(beyond));
        if (const QString again = kept_apart(label); !again.isEmpty()) tip += '\n' + again + ": programs usually make this again";
        r->setToolTip(0, plain_tip(tip));
        files_->addTopLevelItem(r);
    }
}

// Without what every row would repeat.
QString SpentView::path_below(wtng::NodeId dir) const {
    if (dir == top()) return "right here";
    const qsizetype above = to_text(now_.epoch->path_of(top())).size() + 1;
    return "in " + to_text(now_.epoch->path_of(dir)).mid(above);
}

QString SpentView::filters() const {
    QStringList on;
    if (app_) on << app_name(*app_);
    if (category_) on << to_text(wtng::info(*category_).label);
    if (only_day_ >= 0) on << day_name(std::size_t(only_day_));
    return on.isEmpty() ? QString() : "Only: " + on.join(QString::fromUtf8(" \u00b7 "));
}

QString SpentView::grown(wtng::NodeId node) const {
    const auto at = changes_.find(node);
    if (at == changes_.end()) return {};
    const wtng::SizeChange& c = at->second;
    return QString("%1 since %2: it was %3 and is %4 now.").arg(signed_bytes(c.change), moment(changes_from_), human_bytes(c.before), human_bytes(c.now));
}

void SpentView::describe(QTreeWidget* list, const QTreeWidgetItem* item) {
    if (!now_.epoch) return;
    if (const wtng::NodeId node = node_of(item); node != wtng::kInvalidNode) return about_->show_about(tell(node, true, list == heaps_));
    const QString path = to_text(item->data(0, kPath).toByteArray().toStdString());
    if (path.isEmpty()) {
        return about_->show_about({item->text(0), {}, "Several small folders and files, none of them large enough for a row of its own.", {}, item->text(1) + " together."});
    }
    const std::filesystem::path was = wtng::utf8_path(now_.epoch->location()) / wtng::utf8_path(path.toStdString());
    about_->show_about({path.mid(path.lastIndexOf('/') + 1), {}, "It is not there any more: deleted or moved away.", "It was in " + shown_path(was.parent_path()),
                        QString("It took %1.").arg(item->text(2))});
}

About SpentView::tell(wtng::NodeId node, bool filtered, bool heap) const {
    const wtng::FileStoreEpoch& ep = *now_.epoch;
    const QColor colour = TreemapWidget::colourOf((*now_.kinds)[wtng::raw(node)].kind);
    const wtng::Label& label = (*now_.labels)[wtng::raw(node)];
    const QString where = shown_path(wtng::place_on_disk(ep, node));
    const QString name = to_text(ep.name(node)), by = label.app == wtng::AppId::None ? QString() : ", of " + app_name(label.app);
    const QString kind = to_text(wtng::info(label.category).label);
    QStringList change;
    if (const QString g = grown(node); !g.isEmpty()) change << g;
    wtng::SpentQuery q = query();
    if (!filtered) {
        q.category.reset();
        q.app.reset();
        q.only_day.reset();
    }
    const wtng::About in = wtng::about(ep, *now_.labels, (*now_.kinds)[wtng::raw(node)], node, q);
    if (!in.is_dir) {
        const qint64 added = ep.added(node), changed = ep.mtime(node);
        if (in.change == wtng::About::Change::New) change << QString("New: it appeared %1, on %2, and takes %3.").arg(ago_text(added), moment(added), human_bytes(ep.allocated(node)));
        else if (in.change == wtng::About::Change::None) change << QString("Not changed %1: it was written to %2, on %3. It takes %4.").arg(period(), ago_text(changed), moment(changed), human_bytes(ep.allocated(node)));
        else {
            // Written to, or put anew in its place by a program: the later of the two.
            const qint64 last = wtng::last_change(ep, node);
            QString more;
            if (change.isEmpty()) {
                more = in.grew && earlier_ ? QString("; it grew by %1 since %2").arg(human_bytes(*in.grew), date_text(earlier_->taken))
                                           : QString("; how much of that is new its date does not tell");
            }
            change << QString("It was there before and was written to %1, on %2. It takes %3%4.").arg(ago_text(last), moment(last), human_bytes(ep.allocated(node)), more);
        }
        if (in.beyond_end) {
            change << QString("%1 of that is room beyond its end, which the file system holds for a file that grows.").arg(human_bytes(in.beyond_end));
        }
        return {name, colour, (kind + by + ". " + in_words(label.category)).trimmed(), where, change.join(' '), node, false};
    }
    QStringList what;
    if (in.of_one_kind) {
        what << "A folder of " + kind + by + ". " + in_words(label.category);
    } else {
        QStringList kinds, programs;
        for (const auto& c : in.kinds) kinds << QString("%1 (%2)").arg(to_text(wtng::info(c.category).label), human_bytes(bytes_of(c.sum)));
        for (const auto& a : in.programs) programs << QString("%1 (%2)").arg(app_name(a.app), human_bytes(bytes_of(a.sum)));
        const wtng::MainKind most = in.most;
        const QString mostly = to_text(wtng::info(most.kind).label);
        what << (most.percent == 0 ? QString("A folder with nothing in it that takes space.") : most.percent >= 95 ? "A folder with " + mostly + "."
                                   : QString("A folder, mostly %1 (%2%).").arg(mostly).arg(most.percent));
        if (!kinds.isEmpty()) what << "New and changed in it: " + kinds.join(", ") + ".";
        if (!programs.isEmpty()) what << "Of these programs: " + programs.join(", ") + ".";
    }
    if (const quint64 files = in.sum.added.files + in.sum.modified.files; heap && files)
        what << QString("It is large because of many files: %1 on average.").arg(human_bytes(bytes_of(in.sum) / files));
    if (!filtered && in.sum.added.files + in.sum.modified.files) {      // elsewhere nothing on screen says which days
        QString days = period();
        days[0] = days[0].toUpper();
        change << days + ':';
    }
    if (in.sum.added.files) change << QString("%1 in %2.").arg(human_bytes(in.sum.added.allocated), files_text(in.sum.added.files, "new "));
    if (in.sum.modified.files) change << QString("%1 in %2 that changed.").arg(human_bytes(in.sum.modified.allocated), files_text(in.sum.modified.files, "older "));
    if (in.sum.added.files + in.sum.modified.files == 0) change << QString("Nothing new and nothing changed %1.").arg(period());
    change << QString("All of the folder takes %1 in %2.").arg(human_bytes(ep.subtree_allocated(node)), files_text(ep.subtree_files(node)));
    QStringList inside;
    for (const auto& f : in.inside) {
        inside << QString("%1 (%2)").arg(to_text(ep.name(f.dir)), human_bytes(bytes_of(f.sum)));
    }
    const QString place = inside.isEmpty() ? where : where + "\nMost of it is in " + inside.join(", ");
    if (in.unreadable) what << "It could not be read: what is in it is not counted.";
    return {name, colour, what.join(' '), place, change.join(' '), node, true};
}

// So that the answer is there without a click: the largest of the big folders, or of all, or the largest file.
void SpentView::describe_first() {
    for (QTreeWidget* t : {heaps_, folders_, files_}) {
        QTreeWidgetItem* const first = t->topLevelItem(0);
        if (!first || !(first->flags() & Qt::ItemIsEnabled)) continue;
        const QSignalBlocker quiet(t);
        t->setCurrentItem(first);
        return describe(t, first);
    }
    about_->nothing();
}

QTreeWidgetItem* SpentView::folder_row(const wtng::SpentFolder& f, quint64 all) const {
    QTreeWidgetItem* r = row({to_text(now_.epoch->name(f.dir)), amount(f.sum.added), amount(f.sum.modified)});
    refer(r, f.dir, {});
    r->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
    const wtng::Label& label = (*now_.labels)[wtng::raw(f.dir)];
    const bool whole = !wtng::category_text(label, true).empty();
    const wtng::Category kind = whole ? label.category : f.main;
    const QString text = to_text(wtng::info(kind).label);
    r->setText(3, whole || f.main_bytes >= bytes_of(f.sum) / 20 * 19 ? text : "mostly " + text);
    dress(r, r->text(3) + middle_dot() + files_text(f.sum.added.files + f.sum.modified.files), human_bytes(bytes_of(f.sum)), TreemapWidget::colourOf(kind),
         part(f.sum.added.allocated, all), part(f.sum.modified.allocated, all));
    r->setToolTip(0, plain_tip(shown_path(wtng::place_on_disk(*now_.epoch, f.dir))));
    return r;
}

void SpentView::open_folder(QTreeWidgetItem* item) {
    if (!now_.epoch || item->childCount() > 0) return;
    wtng::SpentQuery q = query();
    q.top = node_of(item);
    q.max_files = q.max_heaps = 0;
    const wtng::Spent s = wtng::spent(*now_.epoch, *now_.labels, q);
    for (const auto& f : s.folders) {
        item->addChild(folder_row(f, bytes_of(s.sum)));
    }
    if (s.folders.empty()) item->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicator);
}

void SpentView::show_growth() {
    changed_folders_->clear();
    changed_files_->clear();
    places_.clear();
    changes_.clear();
    const wtng::FileStoreEpoch& ep = *now_.epoch;
    const auto found = wtng::changes_since(history_, ep, *now_.labels, top(), since_, kMostPlaces);
    for (int t : {1, 2}) lists_->setTabVisible(t, found.has_value());
    if (!found) {
        map_->show_tiles({});
        growth_line_->setText("What grew and what was deleted will be shown from tomorrow on: today is the first day of the history.");
        return;
    }
    const qint64 net = qint64(found->growth.now - found->growth.before);
    QString text = net ? QString("%1 in all since %2").arg(signed_bytes(net), moment(found->from)) : QString("As large as on %1").arg(moment(found->from));
    if (found->late) text += ", when the history starts";
    if (found->other_backend) text += ". The two scans were made in different ways, so a part of the difference may be folders that only one of them could read";
    if (category_ || app_ || only_day_ >= 0) text += ". The history does not know the filters: this is about all files";
    growth_line_->setText(text);
    changes_from_ = found->from;

    const auto larger = [](const wtng::SizeChange& a, const wtng::SizeChange& b) { return std::abs(a.change) > std::abs(b.change); };
    const auto details = [](const QString& path, const wtng::SizeChange& c) {
        return QString("%1\n%2\nBefore: %3\nNow: %4").arg(path, signed_bytes(c.change), human_bytes(c.before), c.exists ? human_bytes(c.now) : QString("deleted or moved away"));
    };
    std::vector<wtng::SizeChange> places = found->growth.places;
    std::erase_if(places, [](const wtng::SizeChange& c) { return c.change == 0; });
    std::stable_sort(places.begin(), places.end(), larger);
    std::vector<GrowthMap::Tile> tiles;
    for (const wtng::SizeChange& c : places) {
        const std::string below = wtng::name_below(ep, top(), c);
        const QString name = below.empty() ? QString("here, in smaller places") : to_text(below);
        const wtng::NodeId node = below.empty() ? wtng::kInvalidNode : wtng::find_change(ep, c);
        QTreeWidgetItem* r = row({name, signed_bytes(c.change), human_bytes(c.before), c.exists ? human_bytes(c.now) : QString("gone")});
        refer(r, node, below.empty() ? std::string() : c.path);
        if (node != wtng::kInvalidNode) changes_.emplace(node, c);
        r->setToolTip(0, plain_tip(details(to_text(c.path), c)));
        changed_folders_->addTopLevelItem(r);
        tiles.push_back({name, details(to_text(c.path), c), c.change, node != wtng::kInvalidNode});
        places_.push_back(node);
    }
    map_->show_tiles(std::move(tiles));

    std::vector<wtng::SizeChange> files = found->grew;
    files.insert(files.end(), found->shrank.begin(), found->shrank.end());
    std::stable_sort(files.begin(), files.end(), larger);
    changed_files_->headerItem()->setText(0, QString("File, from %1").arg(human_bytes(found->smallest_file)) +
                                                 (files.size() > kMostFiles ? QString(", %1 of %2").arg(kMostFiles).arg(count(files.size())) : QString()));
    if (files.size() > kMostFiles) files.resize(kMostFiles);
    for (const wtng::SizeChange& c : files) {
        const wtng::NodeId node = wtng::find_change(ep, c);
        QTreeWidgetItem* r = row({to_text(std::string_view(c.path).substr(c.path.rfind('/') + 1)), signed_bytes(c.change), c.before ? human_bytes(c.before) : QString("new"),
                                  c.exists ? human_bytes(c.now) : QString("gone")});
        refer(r, node, node == wtng::kInvalidNode ? c.path : ep.path_of(node));
        if (node != wtng::kInvalidNode) {
            changes_.emplace(node, c);
            r->setIcon(0, dot((*now_.labels)[wtng::raw(node)].category));
        }
        r->setToolTip(0, plain_tip(details(to_text(c.path), c)));
        changed_files_->addTopLevelItem(r);
    }
}

void SpentView::show_disk() {
    QStringList parts, tips;
    if (now_.space) {
        const wtng::DiskSpace& d = *now_.space;
        parts << QString("%1 free of %2").arg(human_bytes(d.free), human_bytes(d.total));
        if (const quint64 swap = d.swap_bytes(true) + d.swap_bytes(false)) {
            parts << human_bytes(swap) + " of memory in swap";
            tips << "Swap is memory that the system keeps on the disk. It shrinks when programs that use much memory are closed, at the latest after a restart.";
        }
        if (const quint64 unseen = d.unseen(now_.epoch->subtree_allocated(now_.epoch->root())); unseen >= quint64(1) << 30) {
            parts << human_bytes(unseen) + " not seen by the scan";
            QString tip = "Not seen: folders that this program may not read, snapshots, other volumes that share the disk, the file system itself.";
            for (const wtng::Hidden& h : now_.hidden) tip += "\n  " + QString::fromStdString(wtng::in_words(h));
            tips << tip;
        }
    }
    wtng::UsageSum trash;
    bool complete = true;
    for (const wtng::TrashBin& bin : now_.trash) {
        trash.add(bin.sum);
        complete = complete && bin.complete;
        tips << QString("Trash: %1, %2").arg(to_text(now_.epoch->path_of(bin.dir)), human_bytes(bin.sum.allocated)) + (bin.complete ? "" : ", partly unreadable");
    }
    if (trash.files > 0 || !complete) parts << (complete ? "" : "at least ") + human_bytes(trash.allocated) + " in the trash, free once it is emptied";
    disk_line_->setText(parts.join(QString::fromUtf8("  \u00b7  ")));
    disk_line_->setToolTip(plain_tip(tips.join('\n')));
}

void SpentView::file_menu(QTreeWidget* t, const QPoint& at) {
    const QTreeWidgetItem* item = t->itemAt(at);
    if (!item || node_of(item) == wtng::kInvalidNode) return;
    // Now, not when an entry is chosen: a new snapshot may come while the menu is open.
    const std::filesystem::path path = wtng::place_on_disk(*now_.epoch, node_of(item));
    const QByteArray inside = QByteArray::fromStdString(now_.epoch->path_of(node_of(item)));
    const bool file = t == files_ || t == changed_files_;
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    if (!file) menu->addAction("Look Into It", this, [this, inside] {
        if (now_.epoch) look_into(now_.epoch->find_by_path(std::string_view(inside.constData(), std::size_t(inside.size()))));
    });
    menu->addAction("Show in Folders", this, [this, inside] { emit fileActivated(inside); });
    menu->addAction(show_in_file_manager_text(), this, [path] { show_in_file_manager(path); });
    menu->addAction("Copy Path", this, [path] { QGuiApplication::clipboard()->setText(QString::fromStdU16String(path.u16string())); });
    if (!file) return menu->popup(t->viewport()->mapToGlobal(at));
    menu->addSeparator();
    menu->addAction(QString::fromUtf8("Move to %1\u2026").arg(trash_name()), this, [this, inside] { emit trashAsked(inside); });
    menu->popup(t->viewport()->mapToGlobal(at));
}
