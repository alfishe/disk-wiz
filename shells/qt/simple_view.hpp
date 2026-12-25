// "Simple": the disk with how full it is, and the largest of what the scanned folder holds. For whoever wants one
// answer and no tabs; a row that is opened leaves the mode and shows in the tree (doc 19).
#pragma once

#include "epoch_tree_model.hpp"

#include <QLabel>
#include <QProgressBar>
#include <QTreeWidget>
#include <QWidget>

class SimpleView : public QWidget {
    Q_OBJECT
public:
    static constexpr int kMost = 10;        // rows
    enum Column { Name = 0, Size, ColumnCount };

    explicit SimpleView(QWidget* parent = nullptr);

    // The kinds may come later than the snapshot, or not at all: the rows are then without a colour.
    void setEpoch(wtng::EpochPtr, EpochTreeModel::Kinds kinds = nullptr);

    QTreeWidget*  list() const { return list_; }
    QLabel*       disk() const { return disk_; }
    QLabel*       sizes() const { return sizes_; }
    QProgressBar* full() const { return full_; }

signals:
    void opened(const QByteArray& path);    // of the snapshot

private:
    wtng::EpochPtr ep_;
    QLabel*        disk_;
    QLabel*        sizes_;
    QProgressBar*  full_;
    QTreeWidget*   list_;
};
