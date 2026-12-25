// "What took the space": what appeared or changed in the last days, by application, kind of data, day,
// folder and file, and what grew or went since an earlier state of the disk (doc 19 section 2).
#pragma once

#include "about_panel.hpp"
#include "epoch_tree_model.hpp"

#include "wtng/classify.hpp"
#include "wtng/daily.hpp"
#include "wtng/disk_space.hpp"
#include "wtng/history.hpp"
#include "wtng/spent.hpp"
#include "wtng/state_dir.hpp"
#include "wtng/treemap.hpp"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDateEdit>
#include <QLabel>
#include <QPushButton>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QWidget>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <thread>
#include <vector>

// One bar for each day; choosing one again takes the choice back.
class DayBars : public QWidget {
    Q_OBJECT
public:
    explicit DayBars(QWidget* parent = nullptr);
    void show_days(std::vector<quint64> bytes, QStringList names, int chosen);
signals:
    void chosen(int day);               // -1: all
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    bool event(QEvent*) override;
private:
    int day_at(int x) const;
    std::vector<quint64> bytes_;
    QStringList names_;
    int chosen_ = -1;
};

// Folders as tiles: the area is how much one changed, the colour whether it grew or shrank.
class GrowthMap : public QWidget {
    Q_OBJECT
public:
    struct Tile { QString name, details; qint64 change; bool opens; };
    explicit GrowthMap(QWidget* parent = nullptr);
    void show_tiles(std::vector<Tile> tiles);
    int tile_at(QPointF) const;         // -1: none
signals:
    void opened(int tile);
protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    bool event(QEvent*) override;
private:
    void place();
    std::vector<Tile> tiles_;
    std::vector<wtng::PlainRect> places_;
};

// Keeping the sizes of a folder or drive every day.
struct DailySwitch {
    std::function<bool(const std::filesystem::path&)> is_on = [](const std::filesystem::path& root) {
        const auto roots = wtng::daily_of_the_user(false).roots();
        return std::find(roots.begin(), roots.end(), wtng::daily_root(root)) != roots.end();
    };
    std::function<std::string(const std::filesystem::path&, bool)> set = wtng::switch_daily;    // why not, or empty; on a thread
};

class SpentView : public QWidget {
    Q_OBJECT
public:
    explicit SpentView(QWidget* parent = nullptr, std::filesystem::path history = wtng::history_dir());
    ~SpentView() override;

    // What is on screen stays until the kinds of data of the new snapshot are known.
    void setEpoch(wtng::EpochPtr);
    void look_into(wtng::NodeId dir);
    void set_daily_switch(DailySwitch);

    QTreeWidget* who() const { return who_; }
    QTreeWidget* what() const { return what_; }
    DayBars*     when() const { return when_; }
    QTreeWidget* folders() const { return folders_; }
    QTreeWidget* heaps() const { return heaps_; }           // folders that many files made large
    QTreeWidget* files() const { return files_; }
    QTreeWidget* changed_folders() const { return changed_folders_; }
    QTreeWidget* changed_files() const { return changed_files_; }
    GrowthMap*   map() const { return map_; }
    QTabWidget*  lists() const { return lists_; }
    QCheckBox*   daily() const { return daily_; }
    QString      daily_problem() const { return daily_line_->text(); }
    QString      headline() const { return headline_->text(); }
    QString      summary() const { return summary_line_->text(); }
    QString      filter_line() const { return filter_line_->text(); }
    // About the row that was clicked last: what it is, where, what happened to it.
    QString      about_what() const { return about_->what(); }
    QString      about_where() const { return about_->where(); }
    QString      about_change() const { return about_->change(); }
    QString      growth_line() const { return growth_line_->text(); }
    QString      disk_line() const { return disk_line_->text(); }
    QString      place_line() const { return place_line_->text(); }
    void         choose_days(int days);
    void         choose_hours(int hours);           // up to now, by the clock and not by the calendar
    void         choose_since(const QDate&);

    // The snapshot whose labels are known, and these. Null while there is none.
    const wtng::EpochPtr&  epoch() const { return now_.epoch; }
    const wtng::LabelsPtr& labels() const { return now_.labels; }
    const EpochTreeModel::Kinds& kinds() const { return now_.kinds; }
    // What a node of epoch() is, where, and what changed in the chosen days, whatever the lists are narrowed to.
    About        tell(wtng::NodeId node) const { return tell(node, false, false); }

signals:
    void refreshed();
    void snapshotChanged();             // epoch() and labels() are others
    void fileActivated(const QByteArray& path);     // of the epoch, UTF-8: ids mean something within one snapshot only

    void trashAsked(const QByteArray& path);

private slots:
    void labelled();                    // the worker is done
    void switched_on() { switched("The sizes are not kept every day: %1"); }
    void switched_off() { switched("This could not be switched off: %1"); }
    void refresh();

private:
    struct Prepared {                   // everything about a snapshot that takes a while
        wtng::EpochPtr epoch;
        wtng::LabelsPtr labels;
        EpochTreeModel::Kinds kinds;
        std::vector<wtng::TrashBin> trash;
        std::optional<wtng::DiskSpace> space;
        std::vector<wtng::Hidden> hidden;       // what the system names of the space that the scan does not see
    };
    void start();
    void open_folder(QTreeWidgetItem*);
    void show_spent(const wtng::Spent&);
    void show_growth();
    void show_disk();
    QString filters() const;
    void describe(QTreeWidget*, const QTreeWidgetItem*);
    void describe_first();
    QString path_below(wtng::NodeId dir) const;
    QTreeWidgetItem* folder_row(const wtng::SpentFolder&, quint64 all) const;
    About tell(wtng::NodeId, bool filtered, bool heap) const;
    QString period() const;
    QString grown(wtng::NodeId) const;
    void show_daily();
    void switch_daily(bool on);
    void switched(const char* refused);
    void file_menu(QTreeWidget*, const QPoint&);
    wtng::SpentQuery query() const;
    wtng::NodeId top() const;
    QString day_name(std::size_t day) const;
    void    check_period(int button);       // of periods_, -1 for none

    const wtng::History history_;
    // What files took at the start of the period, from the history: a file that changed counts with what it grew by.
    // Of the snapshot and the start of the period that it was asked for.
    mutable std::optional<wtng::EarlierSizes> earlier_;
    mutable const wtng::FileStoreEpoch* earlier_of_ = nullptr;
    mutable std::int64_t earlier_since_ = 0, earlier_taken_ = 0;
    std::thread worker_;
    bool        working_ = false;
    DailySwitch daily_switch_;
    std::thread asking_;                // the scheduler of the system
    bool        switching_ = false;
    std::string refusal_;               // written by that thread, read once it has been joined
    wtng::EpochPtr next_;
    Prepared    prepared_;              // written by the worker, read once it has been joined
    Prepared    now_;

    qint64      since_ = 0, until_ = 1, day_ = 86400;
    int         days_ = 7;              // or
    int         hours_ = 0;             // the last hours, if above 0; or
    QDate       date_;                  // a date, if valid
    std::optional<wtng::Category> category_;
    std::optional<wtng::AppId> app_;
    int         only_day_ = -1;
    wtng::NodeId top_ = wtng::kInvalidNode;
    std::vector<wtng::NodeId> places_;  // of the tiles
    std::map<wtng::NodeId, wtng::SizeChange> changes_;      // what the history knows of the folders and files listed
    qint64      changes_from_ = 0;

    QTimer        soon_;                // many changes, one refresh; never while a list reports a choice
    QButtonGroup* periods_;
    QDateEdit*    since_edit_;
    QPushButton*  clear_;
    QCheckBox*    daily_;
    QLabel*       daily_line_;          // why it could not be switched
    QLabel*       place_line_;
    QLabel*       headline_;
    QLabel*       summary_line_;
    QLabel*       filter_line_;         // what the lists are narrowed to
    QLabel*       growth_line_;
    QLabel*       disk_line_;
    QTreeWidget*  who_;
    QTreeWidget*  what_;
    DayBars*      when_;
    QTabWidget*   lists_;
    QTreeWidget*  folders_;
    QTreeWidget*  heaps_;
    QTreeWidget*  files_;
    QTreeWidget*  changed_folders_;
    QTreeWidget*  changed_files_;
    GrowthMap*    map_;
    AboutPanel*   about_;
};
