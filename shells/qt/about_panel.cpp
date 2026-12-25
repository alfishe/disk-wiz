#include "about_panel.hpp"

#include <QGridLayout>
#include <QVBoxLayout>

AboutPanel::AboutPanel(QWidget* parent) : QFrame(parent) {
    setFrameShape(QFrame::StyledPanel);
    auto* grid = new QGridLayout(this);
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(3);
    grid->setColumnStretch(1, 1);
    const auto say = [&](int at, const QString& question) {
        auto* q = new QLabel(question);
        q->setForegroundRole(QPalette::PlaceholderText);
        auto* a = new QLabel;
        a->setTextFormat(Qt::PlainText);
        a->setWordWrap(true);
        a->setTextInteractionFlags(Qt::TextSelectableByMouse);
        a->setAccessibleName(question);
        grid->addWidget(q, at, 0, Qt::AlignTop | Qt::AlignRight);
        grid->addWidget(a, at, 1);
        return a;
    };
    name_ = say(0, "Selected");
    QFont strong = name_->font();
    strong.setBold(true);
    name_->setFont(strong);
    what_ = say(1, "What it is");
    where_ = say(2, "Where it is");
    change_ = say(3, "What changed");
    auto* column = new QVBoxLayout;
    column->setObjectName("buttons");
    column->addStretch();
    grid->addLayout(column, 0, 2, 4, 1);
    hide();
}

void AboutPanel::add_button(const QString& text, For whom, std::function<void(wtng::NodeId)> what) {
    auto* b = new QPushButton(text);
    connect(b, &QPushButton::clicked, this, [this, what = std::move(what)] {
        if (node_ != wtng::kInvalidNode) what(node_);
    });
    auto* column = findChild<QVBoxLayout*>("buttons");
    column->insertWidget(column->count() - 1, b);
    buttons_.push_back({b, whom});
}

void AboutPanel::show_about(const About& a) {
    node_ = a.node;
    name_->setText(a.name);
    name_->setStyleSheet(a.colour.isValid() ? QString("border-left: 4px solid %1; padding-left: 6px").arg(a.colour.name()) : QString());
    what_->setText(a.what);
    where_->setText(a.where);
    change_->setText(a.change);
    for (const Button& b : buttons_) {
        b.button->setEnabled(node_ != wtng::kInvalidNode);
        b.button->setVisible(b.whom == For::Everything || (node_ != wtng::kInvalidNode && a.folder));
    }
    show();
}

void AboutPanel::nothing() {
    node_ = wtng::kInvalidNode;
    hide();
}

void AboutPanel::outdated() {
    node_ = wtng::kInvalidNode;
    for (const Button& b : buttons_) b.button->setEnabled(false);
}
