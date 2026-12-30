#include "files_view.hpp"
#include "format.hpp"

#include "wtng/to_trash.hpp"

#include <QClipboard>
#include <QGuiApplication>
#include <QHeaderView>
#include <QLocale>
#include <QMenu>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <optional>

namespace {
// By the column that is clicked. The folder of a file has no order in the engine.
std::optional<wtng::SortKey> key_of(int column) {
    switch (column) {
        case FilesModel::Name:        return wtng::SortKey::Name;
        case FilesModel::Size:        return wtng::SortKey::Logical;
        case FilesModel::OnDisk:      return wtng::SortKey::Allocated;
        case FilesModel::Modified:    return wtng::SortKey::Mtime;
        case FilesModel::Added:       return wtng::SortKey::Added;
        case FilesModel::Category:    return wtng::SortKey::Category;
        case FilesModel::Application: return wtng::SortKey::App;
    }
    return std::nullopt;
}
bool is_text(int column) { return column == FilesModel::Name || column >= FilesModel::Category; }
constexpr const char* kTitles[] = {"Name", "Size", "On Disk", "Modified", "Added", "Category", "Application", "Folder"};
} // namespace

// ---- the list ----

void FilesModel::show_files(wtng::EpochPtr epoch, wtng::LabelsPtr labels, std::vector<wtng::NodeId> files) {
    beginResetModel();
    ep_ = std::move(epoch);
    labels_ = std::move(labels);
    files_ = std::move(files);
    endResetModel();
}

QVariant FilesModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) return {};
    const wtng::NodeId id = node(index);
    if (role == Qt::TextAlignmentRole && !is_text(index.column())) return int(Qt::AlignRight | Qt::AlignVCenter);
    if (role == Qt::ToolTipRole) return plain_tip(QString::fromStdU16String(wtng::place_on_disk(*ep_, id).u16string()));
    if (role != Qt::DisplayRole) return {};
    switch (index.column()) {
        case Name:        return to_text(ep_->name(id));
        case Size:        return human_bytes(ep_->logical(id));
        case OnDisk:      return human_bytes(ep_->allocated(id));
        case Modified:    return date_text(ep_->mtime(id));
        case Added:       return date_text(ep_->added(id));
        case Category:    return to_text(wtng::category_text((*labels_)[wtng::raw(id)], false));
        case Application: return to_text(wtng::app_text((*labels_)[wtng::raw(id)]));
        case Folder:      return to_text(ep_->path_of(ep_->parent(id)));
    }
    return {};
}

QVariant FilesModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal || section < 0 || section >= ColumnCount) return {};
    if (role == Qt::InitialSortOrderRole) return int(is_text(section) ? Qt::AscendingOrder : Qt::DescendingOrder);
    return role == Qt::DisplayRole ? QVariant(kTitles[section]) : QVariant();
}

// ---- the page ----

FilesView::FilesView(QWidget* parent) : QWidget(parent) {
    query_ = new QLineEdit;
    query_->setPlaceholderText("A part of the name, or:   *.mp3|*.wav   >=100m   age<30   added<7   cat:video   app:docker   !cache");
    query_->setClearButtonEnabled(true);
    query_->setAccessibleName("Search the files");
    query_->setToolTip("Words are looked for in the names of files and folders. All that is written must fit; a | b means either, ! not.");
    summary_ = new QLabel;
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    model_ = new FilesModel(this);
    list_ = new QTreeView;
    list_->setModel(model_);
    list_->setRootIsDecorated(false);
    list_->setUniformRowHeights(true);
    list_->setAlternatingRowColors(true);
    list_->setTextElideMode(Qt::ElideMiddle);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    list_->header()->setSectionsClickable(true);
    list_->header()->setSortIndicatorShown(true);
    list_->header()->setSortIndicator(FilesModel::Size, Qt::DescendingOrder);
    const int widths[] = {320, 90, 90, 130, 130, 140, 120, 400};
    for (int c = 0; c < FilesModel::ColumnCount; ++c) list_->setColumnWidth(c, widths[c]);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(query_);
    layout->addWidget(list_, 1);
    layout->addWidget(summary_);
    setFocusProxy(query_);

    soon_.setSingleShot(true);
    soon_.setInterval(200);
    connect(&soon_, &QTimer::timeout, this, &FilesView::search);
    const auto again = [this](int wait) { return [this, wait] { stale_ = true; soon_.start(wait); }; };
    connect(query_, &QLineEdit::textChanged, this, again(200));
    connect(query_, &QLineEdit::returnPressed, this, again(0));
    connect(list_->header(), &QHeaderView::sortIndicatorChanged, this, [this, again](int column, Qt::SortOrder order) {
        if (!key_of(column)) {      // no order: the arrow goes back
            const QSignalBlocker quiet(list_->header());
            list_->header()->setSortIndicator(by_, order_);
            return;
        }
        by_ = column;
        order_ = order;
        again(0)();
    });
    connect(list_, &QTreeView::activated, this, [this](const QModelIndex& at) { emit fileActivated(path_of(at)); });
    connect(list_, &QTreeView::customContextMenuRequested, this, &FilesView::menu);
}

void FilesView::setEpoch(wtng::EpochPtr epoch, wtng::LabelsPtr labels) {
    ep_ = std::move(epoch);
    labels_ = std::move(labels);
    stale_ = true;
    if (!ep_ || !labels_) model_->show_files(nullptr, nullptr, {});
    if (isVisible() || !ep_) search();
    else if (model_->rowCount()) model_->show_files(nullptr, nullptr, {});      // nothing holds the old snapshot
}

void FilesView::show_folder(const QByteArray& folder, const QByteArray& file) {
    wanted_ = file;
    query_->setText(QString::fromStdString(wtng::query_in_folder(std::string_view(folder.constData(), std::size_t(folder.size())))));
    stale_ = true;      // also if the text was there already
    soon_.start(0);
}

void FilesView::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (stale_) soon_.start(0);
}

void FilesView::search() {
    soon_.stop();
    if (!stale_ || (ep_ && !isVisible())) return;
    stale_ = false;
    if (!ep_ || !labels_) {
        summary_->clear();
        return;
    }
    const bool asked = !wanted_.isEmpty();
    const QByteArray selected = asked ? std::exchange(wanted_, {}) : path_of(list_->currentIndex());
    const QByteArray query = query_->text().toUtf8();
    wtng::SearchResult r = wtng::search_files(*ep_, labels_.get(), std::string_view(query.constData(), std::size_t(query.size())), kMost, *key_of(by_), order_ == Qt::AscendingOrder);
    const auto shown = r.files.size();
    model_->show_files(ep_, labels_, std::move(r.files));
    if (!selected.isEmpty()) {
        const wtng::NodeId node = ep_->find_by_path(std::string_view(selected.constData(), std::size_t(selected.size())));
        for (int row = 0; node != wtng::kInvalidNode && row < model_->rowCount(); ++row) {
            if (model_->node(model_->index(row, 0)) != node) continue;
            list_->setCurrentIndex(model_->index(row, 0));
            if (asked) list_->scrollTo(list_->currentIndex(), QAbstractItemView::PositionAtCenter);
            break;
        }
    }
    QString text = QString("%1 files · %2").arg(QLocale().toString(r.matches), human_bytes(r.logical));
    if (shown < r.matches) text += QString(" · the first %1 are listed").arg(QLocale().toString(qulonglong(shown)));
    summary_->setText(text);
    emit searched();
}

QByteArray FilesView::path_of(const QModelIndex& at) const {
    return at.isValid() ? QByteArray::fromStdString(model_->epoch()->path_of(model_->node(at))) : QByteArray();
}

void FilesView::menu(const QPoint& at) {
    const QModelIndex index = list_->indexAt(at);
    if (!index.isValid()) return;
    // Now, not when an entry is chosen: a new snapshot may come while the menu is open.
    const std::filesystem::path path = wtng::place_on_disk(*model_->epoch(), model_->node(index));
    const QByteArray inside = path_of(index);
    auto* m = new QMenu(this);
    m->setAttribute(Qt::WA_DeleteOnClose);
    m->addAction("Show in Folders", this, [this, inside] { emit fileActivated(inside); });
    m->addAction(show_in_file_manager_text(), this, [path] { show_in_file_manager(path); });
    m->addAction("Copy Path", this, [path] { QGuiApplication::clipboard()->setText(QString::fromStdU16String(path.u16string())); });
    if (kOfferTrash) m->addAction(QString::fromUtf8("Move to %1\u2026").arg(trash_name()), this, [this, inside] { emit trashAsked(inside); });
    m->popup(list_->viewport()->mapToGlobal(at));
}
