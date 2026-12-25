// epoch_tree_model.hpp — a real QAbstractItemModel exposing a FileStoreEpoch as a navigable
// tree (TDD 06 §3). Lazy: children of a node are materialized and size-sorted on first access,
// so it handles large trees without building anything up front. The QModelIndex internal id is
// the NodeId, so navigation is O(depth), not O(nodes).
#pragma once

#include "wtng/classify.hpp"
#include "wtng/file_store.hpp"
#include "wtng/query.hpp"

#include <QAbstractItemModel>
#include <QHash>
#include <QVector>

class EpochTreeModel : public QAbstractItemModel {
    Q_OBJECT
public:
    enum Column { Name = 0, Size, Percent, OnDisk, Files, Folders, Modified, Added, Category, Application, ColumnCount };
    static constexpr int ShareRole = Qt::UserRole;      // of any column: the share of the parent, 0 to 1
    static constexpr int ColourRole = Qt::UserRole + 1; // and the colour of what most of it is

    explicit EpochTreeModel(QObject* parent = nullptr) : QAbstractItemModel(parent) {}

    // Swap in a new scan result. Resets the view and drops the caches.
    void setEpoch(wtng::EpochPtr epoch);
    const wtng::EpochPtr& epoch() const { return ep_; }
    // What most of each folder is. Taken only if they are of the snapshot that is shown.
    using Kinds = std::shared_ptr<const std::vector<wtng::MainKind>>;
    void setKinds(const wtng::EpochPtr& of, Kinds kinds);

    QModelIndex index(int row, int column, const QModelIndex& parent) const override;
    QModelIndex parent(const QModelIndex& child) const override;
    int rowCount(const QModelIndex& parent) const override;
    int columnCount(const QModelIndex& parent) const override;
    bool hasChildren(const QModelIndex& parent) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation, int role) const override;

    // Called by the QTreeView when a column header is clicked (setSortingEnabled(true)).
    // Maps the column to a core SortKey and re-sorts every level via sort_children.
    void sort(int column, Qt::SortOrder order) override;
    bool isDirectory(const QModelIndex& index) const;

    wtng::SortKey sortKey() const { return key_; }
    bool          sortAscending() const { return asc_; }

    // Build the QModelIndex for a node id (column 0), so a treemap click can select/scroll
    // to the matching tree row. Returns an invalid index if the node is not in this epoch.
    QModelIndex indexFor(quint32 nodeId) const;

private:
    wtng::EpochPtr ep_;
    Kinds          kinds_;                          // null until they are known
    quint32        rootId_ = 0;
    wtng::SortKey  key_ = wtng::SortKey::Logical;   // default: largest first (disk view)
    bool           asc_ = false;

    // Lazily-built, sorted child lists, and each node's row within its parent.
    mutable QHash<quint32, QVector<quint32>> sortedKids_;
    mutable QHash<quint32, int>              rowOf_;

    mutable QHash<quint32, wtng::Label>      labels_;   // of the rows shown so far

    const QVector<quint32>& kids(quint32 node) const;
    const wtng::Label& label(wtng::NodeId node) const;
    double share(wtng::NodeId node) const;
    wtng::MainKind kind(wtng::NodeId node) const;
};
