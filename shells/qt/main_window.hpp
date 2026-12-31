// The window of the Qt shell: a tree and a treemap over one scan, which runs on a worker thread.
#pragma once

#include "access_dialog.hpp"
#include "epoch_tree_model.hpp"
#include "files_view.hpp"
#include "insights_view.hpp"
#include "scan_panel.hpp"
#include "simple_view.hpp"
#include "spent_view.hpp"
#include "start_page.hpp"
#include "treemap_widget.hpp"
#include "volumes.hpp"
#include "wtng/session.hpp"

#include <QAction>
#include <QElapsedTimer>
#include <QLabel>
#include <QMainWindow>
#include <QSettings>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTimer>
#include <QTreeView>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;            // ends a scan in progress

    enum class Read {
        Disk,           // all of it
        Changes,        // show the saved snapshot at once, then what changed since; all if there is none
    };
    // Scans `path` in the background; scanFinished() reports the end. `offerElevation` asks
    // to restart elevated when only that stands in the way of the fast Windows scanner.
    void scan(const std::filesystem::path& path, Read how = Read::Disk, bool offerElevation = false);
    void stop();                       // the scan ends soon, and what is shown stays
    void go_up();                      // the treemap: one folder up

    // Takes the size and place of the window, the tab and the last folder from there, and keeps them there when
    // the window closes. Without this call nothing is remembered.
    void remember_in(std::unique_ptr<QSettings>);

    QTreeView*      tree() const { return tree_; }
    EpochTreeModel* model() const { return model_; }
    TreemapWidget*  treemap() const { return treemap_; }
    SpentView*      spent() const { return spent_; }
    FilesView*      files() const { return files_; }
    InsightsView*   insights() const { return insights_; }
    QTabWidget*     tabs() const { return tabs_; }
    TreemapLegend*  legend() const { return legend_; }
    VolumeMenu*     volumes() const { return volumes_; }
    QLabel*         crumbs() const { return crumbs_; }
    ScanPanel*      panel() const { return panel_; }
    SimpleView*     simple() const { return simple_; }
    QAction*        simple_action() const { return simple_action_; }
    WelcomePage*      start_page() const { return start_; }
    AboutPanel*     about() const { return about_; }       // the row of the tree that is selected

    // Moves what this path of the snapshot names to the trash of the user, after asking.
    void trash(const QByteArray& path);
    FullDiskAccess access = FullDiskAccess::of_the_system();
    std::function<bool(const QString& question)> confirm;    // asks the user; tests answer themselves

signals:
    void scanFinished(bool ok);
    void trashFinished(bool ok);

protected:
    void closeEvent(QCloseEvent*) override;

private slots:
    void show_saved();                 // the snapshot that the worker is bringing up to date
    void show_result();                // the worker is done
    void show_progress();
    void show_trashed();               // the worker moved something to the trash, or could not
    void tree_menu(const QPoint&);
    void map_menu(quint32 node, const QPoint& globalPos);

private:
    void show_in_tree(const QByteArray& path);      // of the snapshot
    QMenu* menu_for(wtng::NodeId);                  // what can be done with it; deleted once it is closed
    // Written by the worker, read once it has been joined. (saved_: under mu_.)
    struct Result {
        wtng::EpochPtr  epoch;
        wtng::ScanStats stats;
        wtng::ScanError error = wtng::ScanError::Ok;
        QString         path;
    };

    void scan_now(const std::filesystem::path&, Read, bool offerElevation);
    void ask_for_access(const std::filesystem::path&, Read, bool offerElevation);
    void choose_folder();
    void choose_drive(const QString&);
    void open_again();
    void show_page();                  // the start page, the pages of the snapshot, or only how far the scan is
    void zoom_to(const QModelIndex& index);
    void tell_about_selected();
    void show_crumbs();                // the folders down to the one the treemap shows
    void go_up_by(int levels);         // and shows that folder in the tree
    void set_scanning(bool);
    // Shows it with what is expanded, selected and zoomed as far as it is still there.
    void show_epoch(const wtng::EpochPtr&);
    QString summary(const wtng::ScanStats&) const;

    wtng::Session   session_;
    std::thread     worker_;
    Result          result_;
    std::mutex      mu_;
    Result          saved_;
    std::stop_source stop_;
    struct Step {
        std::string name;
        quint32 done = 0, total = 0;
        qint64  began = 0;              // by elapsed_
    };
    Step step_;                         // of a catch-up; guarded by mu_
    wtng::ScanProgress progress_;
    std::atomic<quint64> bytes_used_{0};
    quint64         items_before_ = 0;
    bool            without_access_ = false;       // the user said so; not asked again
    wtng::Trashed   trashed_;          // by the worker, as result_
    QElapsedTimer   elapsed_;
    QTimer*         ticker_;
    QTimer*         tell_;             // so that going through many rows tells about the last one only
    AboutPanel*     about_;
    std::filesystem::path current_;    // what the session has, for Rescan
    std::filesystem::path pending_;    // what is being scanned
    std::filesystem::path shown_;      // what the views have
    wtng::EpochPtr  session_epoch_;    // what the views show
    QString         scanning_, since_;
    QAction*        rescan_;
    QAction*        stop_action_;
    QAction*        up_;
    QAction*        whole_;
    QList<QAction*> starters_;         // not while a scan runs
    QTreeView*      tree_;
    EpochTreeModel* model_;
    TreemapWidget*  treemap_;
    TreemapLegend*  legend_;
    QLabel*         crumbs_;
    VolumeMenu*     volumes_;
    std::unique_ptr<QSettings> settings_;
    SimpleView*     simple_ = nullptr;
    QAction*        simple_action_ = nullptr;      // checked: the simple page is shown in place of the tabs
    SpentView*      spent_;
    FilesView*      files_;
    InsightsView*   insights_;
    QTabWidget*     tabs_;
    ScanPanel*      panel_;
    WelcomePage*      start_;
    QStackedWidget* pages_;
    QToolBar*       toolbar_;
};
