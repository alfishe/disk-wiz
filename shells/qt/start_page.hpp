// What the window shows before the first scan: what this is, and where to begin.
#pragma once

#include "volumes.hpp"

#include <QLabel>
#include <QPushButton>
#include <QWidget>

class QGridLayout;

// (Not "StartPage": Windows has a function of that name.)
class WelcomePage : public QWidget {
    Q_OBJECT
public:
    explicit WelcomePage(VolumeMenu* drives, QWidget* parent = nullptr);

    void offer_again(const QString& path);      // the folder of the last time

    QPushButton* again() const { return again_; }
    QPushButton* folder() const { return folder_; }
    QList<QPushButton*> drives() const { return buttons_; }

signals:
    void again_asked();
    void folder_asked();
    void drive_asked(const QString& path);

protected:
    void showEvent(QShowEvent*) override;       // looks for the drives

private:
    void show_drives();

    VolumeMenu*  volumes_;
    QPushButton* again_;
    QPushButton* folder_;
    QLabel*      looking_;
    QWidget*     list_ = nullptr;
    class QVBoxLayout* column_;
    QList<QPushButton*> buttons_;
};
