// How far a scan is: a strip above the pages, or the whole window while there is nothing else to show.
#pragma once

#include "wtng/types.hpp"

#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QWidget>

class QVBoxLayout;

class ScanPanel : public QWidget {
    Q_OBJECT
public:
    explicit ScanPanel(QWidget* parent = nullptr);

    struct State {
        QString what;                   // is scanned
        QString since;                  // not empty: only what changed since then is looked for
        qint64  ms = 0;
        quint64 changes = 0;            // found so far
        quint64 items_before = 0;       // of the last scan of the same folder; 0 if there was none
        quint64 bytes_used = 0;         // of a whole disk; 0 for a folder
    };
    void show_state(const State&, const wtng::ScanProgress&);
    void set_large(bool);
    // From 0 to 1, or less than 0: not known.
    static double share(const State&, quint64 items, quint64 bytes);

    QString title() const { return title_->text(); }
    QString details() const { return details_->text(); }
    QProgressBar* bar() const { return bar_; }
    QPushButton*  stop() const { return stop_; }

private:
    QWidget*      box_;
    QVBoxLayout*  around_;
    QLabel*       title_;
    QLabel*       details_;
    QProgressBar* bar_;
    QPushButton*  stop_;
    QFont         plain_;
};
