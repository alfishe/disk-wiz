// "Files": what a query finds in the whole snapshot, as a flat list (doc 19 section 4). Without a query: all files.
#pragma once

#include "wtng/classify.hpp"
#include "wtng/query.hpp"

#include <QAbstractTableModel>
#include <QLabel>
#include <QLineEdit>
#include <QTimer>
#include <QTreeView>
#include <QWidget>

class FilesModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Name = 0, Size, OnDisk, Modified, Added, Category, Application, Folder, ColumnCount };
    using QAbstractTableModel::QAbstractTableModel;

    void show_files(wtng::EpochPtr, wtng::LabelsPtr, std::vector<wtng::NodeId> files);
    // The snapshot that the rows are of; the page may have the next one already.
    const wtng::EpochPtr& epoch() const { return ep_; }
    wtng::NodeId node(const QModelIndex& index) const { return index.isValid() ? files_[std::size_t(index.row())] : wtng::kInvalidNode; }

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(files_.size()); }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : ColumnCount; }
    QVariant data(const QModelIndex&, int role) const override;
    QVariant headerData(int section, Qt::Orientation, int role) const override;

private:
    wtng::EpochPtr  ep_;
    wtng::LabelsPtr labels_;
    std::vector<wtng::NodeId> files_;
};

class FilesView : public QWidget {
    Q_OBJECT
public:
    static constexpr std::uint32_t kMost = 100'000;     // rows; nobody reads more, and they cost memory

    explicit FilesView(QWidget* parent = nullptr);

    // Searches again if the list can be seen, or else once it can. `labels` are those of the snapshot.
    void setEpoch(wtng::EpochPtr, wtng::LabelsPtr labels);

    // Lists what is in this folder of the snapshot, with that file (if one is named) selected.
    void show_folder(const QByteArray& folder, const QByteArray& file = {});

    QLineEdit*  query() const { return query_; }
    QTreeView*  list() const { return list_; }
    FilesModel* model() const { return model_; }
    QString     summary() const { return summary_->text(); }

signals:
    void searched();
    void fileActivated(const QByteArray& path);
    void trashAsked(const QByteArray& path);

protected:
    void showEvent(QShowEvent*) override;

private slots:
    void search();

private:
    QByteArray path_of(const QModelIndex&) const;
    void menu(const QPoint&);

    wtng::EpochPtr  ep_;
    wtng::LabelsPtr labels_;
    int         by_ = FilesModel::Size;
    Qt::SortOrder order_ = Qt::DescendingOrder;
    bool        stale_ = false;     // the list is of another snapshot, query or order
    QByteArray  wanted_;            // the file to select once the list is there
    QTimer      soon_;              // while somebody types
    QLineEdit*  query_;
    QLabel*     summary_;
    QTreeView*  list_;
    FilesModel* model_;
};
