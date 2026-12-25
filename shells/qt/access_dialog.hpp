// Before a scan on macOS: asks for Full Disk Access once, instead of a question of the system for every folder.
#pragma once

#include <QDialog>
#include <QPushButton>
#include <QTimer>

#include <functional>

struct FullDiskAccess {                 // tests have their own
    std::function<bool()> granted;
    std::function<void()> open_settings;
    static FullDiskAccess of_the_system();
};

class AccessDialog : public QDialog {
    Q_OBJECT
public:
    // Ends by itself with Accepted once the access is there.
    static constexpr int WithoutIt = 2;
    AccessDialog(const FullDiskAccess&, const QString& folder, QWidget* parent = nullptr);

    QPushButton* settings() const { return settings_; }
    QPushButton* without() const { return without_; }

signals:
    void settings_opened();
    void cancelled();                   // by the user, not by a program that ends

private:
    FullDiskAccess access_;
    QTimer       look_;
    QPushButton* settings_;
    QPushButton* without_;
};
