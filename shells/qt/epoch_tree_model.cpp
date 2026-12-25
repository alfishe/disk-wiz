#include "epoch_tree_model.hpp"
#include "format.hpp"
#include "treemap_widget.hpp"
#include "wtng/human_units.hpp"

#include <QColor>
#include <QDateTime>
#include <QLocale>
#include <algorithm>

namespace {
QString humanBytes(quint64 b) {
    char buf[64]; wtng::util::format_bytes(buf, sizeof(buf), b);
    return QString::fromUtf8(buf);
}
QString text(std::string_view s) { return QString::fromUtf8(s.data(), qsizetype(s.size())); }
} // namespace

void EpochTreeModel::setEpoch(wtng::EpochPtr epoch) {
    beginResetModel();
    ep_ = std::move(epoch);
    sortedKids_.clear();
    rowOf_.clear();
    labels_.clear();
    kinds_.reset();
    rootId_ = ep_ ? wtng::raw(ep_->root()) : 0;
    endResetModel();
}

void EpochTreeModel::setKinds(const wtng::EpochPtr& of, Kinds kinds) {
    if (!ep_ || of != ep_ || !kinds || kinds->size() != ep_->node_count()) return;
    kinds_ = std::move(kinds);
    // Nobody knows which rows are on screen; a view repaints all of them for a change of the first.
    emit dataChanged(index(0, 0, {}), index(0, ColumnCount - 1, {}));
}

wtng::MainKind EpochTreeModel::kind(wtng::NodeId node) const {
    if (kinds_) return (*kinds_)[wtng::raw(node)];
    return {label(node).category, 0};
}

const wtng::Label& EpochTreeModel::label(wtng::NodeId node) const {
    const auto it = labels_.find(wtng::raw(node));
    if (it != labels_.end()) return it.value();
    const wtng::NodeId dir = ep_->parent(node);
    if (dir == node) return *labels_.insert(wtng::raw(node), wtng::classify(*ep_, node));
    const wtng::Labels labels = wtng::classify_children(*ep_, dir);   // for the whole folder: far cheaper than row by row
    std::size_t i = 0;
    for (const wtng::NodeId kid : ep_->children(dir)) labels_.insert(wtng::raw(kid), labels[i++]);
    return labels_[wtng::raw(node)];
}

const QVector<quint32>& EpochTreeModel::kids(quint32 node) const {
    auto it = sortedKids_.find(node);
    if (it != sortedKids_.end()) return it.value();
    QVector<quint32> v;
    if (ep_) {
        // The core does the sorting (ADR-2); the model just caches the result per node.
        const auto sorted = wtng::sort_children(*ep_, wtng::NodeId{node}, key_, asc_);
        v.reserve(int(sorted.size()));
        for (auto c : sorted) v.push_back(wtng::raw(c));
        for (int i = 0; i < v.size(); ++i) rowOf_[v[i]] = i;
    }
    return *sortedKids_.insert(node, std::move(v));
}

void EpochTreeModel::sort(int column, Qt::SortOrder order) {
    wtng::SortKey key = wtng::SortKey::Logical;
    switch (column) {
        case Name:     key = wtng::SortKey::Name; break;
        case Size:     key = wtng::SortKey::Logical; break;
        case Percent:  key = wtng::SortKey::Logical; break;   // percent is a ratio of size
        case OnDisk:   key = wtng::SortKey::Allocated; break;
        case Files:    key = wtng::SortKey::Files; break;
        case Folders:  key = wtng::SortKey::Folders; break;
        case Modified: key = wtng::SortKey::Mtime; break;
        case Added:    key = wtng::SortKey::Added; break;
        case Category: key = wtng::SortKey::Category; break;
        case Application: key = wtng::SortKey::App; break;
        default: return;
    }
    const bool asc = (order == Qt::AscendingOrder);
    if (key == key_ && asc == asc_) return;
    // A change of layout, not a reset: the view keeps what is expanded and selected.
    emit layoutAboutToBeChanged({}, QAbstractItemModel::VerticalSortHint);
    const QModelIndexList before = persistentIndexList();
    key_ = key;
    asc_ = asc;
    sortedKids_.clear();
    rowOf_.clear();
    QModelIndexList after;
    for (const QModelIndex& old : before) {
        const QModelIndex moved = indexFor(quint32(old.internalId()));
        after.push_back(moved.isValid() ? moved.siblingAtColumn(old.column()) : QModelIndex());
    }
    changePersistentIndexList(before, after);
    emit layoutChanged({}, QAbstractItemModel::VerticalSortHint);
}

bool EpochTreeModel::isDirectory(const QModelIndex& index) const {
    return ep_ && index.isValid() && ep_->is_dir(wtng::NodeId{quint32(index.internalId())});
}

QModelIndex EpochTreeModel::indexFor(quint32 id) const {
    if (!ep_ || id >= ep_->node_count()) return {};
    if (id == rootId_) return index(0, 0, QModelIndex());
    const quint32 p = wtng::raw(ep_->parent(wtng::NodeId{id}));
    if (p == id) return {};
    const QModelIndex parentIdx = indexFor(p);     // walk up to the root
    kids(p);                                        // populate rowOf_ for p's children
    const int row = rowOf_.value(id, -1);
    if (row < 0) return {};
    return index(row, 0, parentIdx);
}

QModelIndex EpochTreeModel::index(int row, int column, const QModelIndex& parent) const {
    if (!ep_ || row < 0 || column < 0 || column >= ColumnCount) return {};
    if (!parent.isValid()) {                       // top level: the single drive/folder root
        if (row != 0) return {};
        return createIndex(0, column, rootId_);
    }
    const auto& kv = kids(quint32(parent.internalId()));
    if (row >= kv.size()) return {};
    return createIndex(row, column, kv[row]);
}

QModelIndex EpochTreeModel::parent(const QModelIndex& child) const {
    if (!ep_ || !child.isValid()) return {};
    const quint32 id = quint32(child.internalId());
    if (id == rootId_) return {};                  // the root sits at the top level
    const quint32 p = wtng::raw(ep_->parent(wtng::NodeId{id}));
    if (p == id) return {};
    if (p == rootId_) return createIndex(0, 0, rootId_);
    const quint32 gp = wtng::raw(ep_->parent(wtng::NodeId{p}));
    kids(gp);                                       // ensure rowOf_[p] is populated
    return createIndex(rowOf_.value(p, 0), 0, p);
}

int EpochTreeModel::rowCount(const QModelIndex& parent) const {
    if (!ep_) return 0;
    if (!parent.isValid()) return 1;               // the root row
    if (parent.column() != 0) return 0;            // only the first column has children
    return int(kids(quint32(parent.internalId())).size());
}

int EpochTreeModel::columnCount(const QModelIndex&) const { return ColumnCount; }

bool EpochTreeModel::hasChildren(const QModelIndex& parent) const {
    if (!ep_) return false;
    if (!parent.isValid()) return true;
    if (parent.column() != 0) return false;
    return !ep_->children(wtng::NodeId{quint32(parent.internalId())}).empty();   // asked for every row: no sorting
}

// Of the parent's subtree; the root is a parent of itself.
double EpochTreeModel::share(wtng::NodeId node) const {
    const quint64 all = ep_->subtree_logical(ep_->parent(node));
    return all ? double(ep_->subtree_logical(node)) / double(all) : 0.0;
}

QVariant EpochTreeModel::data(const QModelIndex& index, int role) const {
    if (!ep_ || !index.isValid()) return {};
    const wtng::NodeId node{quint32(index.internalId())};
    const bool dir = ep_->is_dir(node);

    if (role == Qt::TextAlignmentRole && index.column() != Name && index.column() != Category &&
        index.column() != Application)
        return int(Qt::AlignRight | Qt::AlignVCenter);

    if (role == ShareRole) return share(node);
    if (role == ColourRole || (role == Qt::DecorationRole && index.column() == Name)) {
        const bool known = !dir || kinds_ || !wtng::category_text(label(node), true).empty();
        return known ? QVariant(TreemapWidget::colourOf(kind(node).kind)) : role == ColourRole ? QVariant() : QVariant(QColor(Qt::transparent));
    }

    if (role == Qt::ToolTipRole && wtng::has(ep_->flags(node), wtng::NodeFlags::AccessDenied))
        return "This folder could not be read: what is in it is not counted.";
    if (role == Qt::ToolTipRole && wtng::has(ep_->flags(node), wtng::NodeFlags::CountedElsewhere))
        return "A hard link or a clone: it takes no space of its own, its bytes are counted at another file.";

    if (role == Qt::ToolTipRole && index.column() == Modified) return date_text(ep_->mtime(node));
    if (role == Qt::ToolTipRole && index.column() == Added) return date_text(ep_->added(node));

    if (role != Qt::DisplayRole) return {};

    switch (index.column()) {
        case Name:
            return QString::fromUtf8(std::string(ep_->name(node)).c_str()) + (dir && !ep_->name(node).ends_with('/') && !ep_->name(node).ends_with('\\') ? "/" : "");
        case Size:
            return humanBytes(ep_->subtree_logical(node));
        case Percent:
            return QString::asprintf("%.1f%%", 100.0 * share(node));
        case OnDisk:
            return humanBytes(ep_->subtree_allocated(node));
        case Files:
            return QLocale().toString(qulonglong(ep_->subtree_files(node)));
        case Folders:
            return dir ? QLocale().toString(qulonglong(ep_->subtree_dirs(node) - 1)) : QString();     // in it: not itself
        case Modified:    return ago_text(ep_->mtime(node));
        case Added:       return ago_text(ep_->added(node));
        case Category: {
            if (const auto own = wtng::category_text(label(node), dir); !own.empty()) return text(own);
            const wtng::MainKind most = kind(node);     // a folder with a mix in it
            return most.percent ? (most.percent >= 95 ? "" : "mostly ") + text(wtng::info(most.kind).label) : QString();
        }
        case Application: return text(wtng::app_text(label(node)));
    }
    return {};
}

QVariant EpochTreeModel::headerData(int section, Qt::Orientation o, int role) const {
    if (role == Qt::InitialSortOrderRole) {     // the largest and the newest first, names from A
        return int(section == Name || section == Category || section == Application ? Qt::AscendingOrder : Qt::DescendingOrder);
    }
    if (role != Qt::DisplayRole || o != Qt::Horizontal) return {};
    switch (section) {
        case Name:     return "Name";
        case Size:     return "Size";
        case Percent:  return "%";
        case OnDisk:   return "On Disk";
        case Files:    return "Files";
        case Folders:  return "Folders";
        case Modified: return "Modified";
        case Added:    return "Added";
        case Category: return "What it is";
        case Application: return "Application";
    }
    return {};
}
