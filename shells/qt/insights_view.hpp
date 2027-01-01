// "Insights": the files by age, size, kind and extension, and the folders that could not be read (doc 19 section 4).
#pragma once

#include "wtng/closed.hpp"
#include "wtng/viewmodel.hpp"

#include <QLabel>
#include <QTreeWidget>
#include <QWidget>

#include <array>
#include <thread>

class InsightsView : public QWidget {
    Q_OBJECT
public:
    enum Column { Name = 0, Size, Share, Files, ColumnCount };
    enum Group { Ages = 0, Sizes, Kinds, Extensions, Unreadable, GroupCount };
    static constexpr int kMostFolders = 1000;       // that could not be read; how many there are is told

    explicit InsightsView(QWidget* parent = nullptr);
    ~InsightsView() override;

    // Works them out on another thread, if the page can be seen or else once it can.
    void setEpoch(wtng::EpochPtr, wtng::LabelsPtr);

    QTreeWidget* list(Group g) const { return lists_[g]; }

signals:
    void ready();
    void filesAsked(const QString& query);
    void folderAsked(const QByteArray& path);       // of the snapshot

protected:
    void showEvent(QShowEvent*) override;

private slots:
    void show_result();

private:
    // Written by the worker, read once it has been joined.
    struct Result {
        wtng::EpochPtr epoch;                       // none: it could not be worked out
        std::array<std::vector<wtng::CategoryStat>, Unreadable> rows;
        std::vector<wtng::NodeId> unreadable;
        std::vector<wtng::WhyClosed> reasons;       // of each; none if nobody knows where the folders are
    };
    void start();

    wtng::EpochPtr  ep_;
    wtng::LabelsPtr labels_;
    bool            stale_ = false;                 // the list is of another snapshot
    bool            working_ = false;
    Result          result_;
    std::thread     worker_;
    QLabel*         hint_;
    std::array<QTreeWidget*, GroupCount> lists_;
    QWidget*        closed_;                        // the card of the folders that could not be read
};
