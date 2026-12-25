// What a thing is, where it is and what changed, in words, with buttons for what can be done with it.
#pragma once

#include "wtng/file_store.hpp"

#include <QColor>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QString>

#include <functional>
#include <vector>

struct About {
    QString name;
    QColor colour;              // of its kind, if known
    QString what, where, change;
    wtng::NodeId node = wtng::kInvalidNode;     // none: it is gone, or not one thing
    bool folder = false;
};

class AboutPanel : public QFrame {
    Q_OBJECT
public:
    explicit AboutPanel(QWidget* parent = nullptr);
    enum class For { Everything, Folders };
    // `what` is called with the node of the last show_about().
    void add_button(const QString& text, For, std::function<void(wtng::NodeId)> what);

    void show_about(const About&);
    void nothing();             // hides it
    void outdated();            // the text stays, the buttons rest: its node belongs to a snapshot that is gone

    QString name() const { return name_->text(); }
    QString what() const { return what_->text(); }
    QString where() const { return where_->text(); }
    QString change() const { return change_->text(); }

private:
    struct Button { QPushButton* button; For whom; };
    wtng::NodeId node_ = wtng::kInvalidNode;
    std::vector<Button> buttons_;
    QLabel *name_, *what_, *where_, *change_;
};
