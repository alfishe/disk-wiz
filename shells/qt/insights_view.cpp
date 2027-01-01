#include "insights_view.hpp"
#include "format.hpp"
#include "told_row.hpp"
#include "treemap_widget.hpp"

#include "wtng/query.hpp"
#include "wtng/to_trash.hpp"

#include <QGridLayout>
#include <QHeaderView>
#include <QLocale>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace {
constexpr int kQueryRole = Qt::UserRole;
constexpr int kPathRole = Qt::UserRole + 1;
constexpr const char* kHint = "Double-click a row to see its files.";
constexpr const char* kSays[] = {"what was not touched for long", "a few large files or many small ones", "what it is", "what the names end with", "what is in them is counted nowhere"};
constexpr const char* kTitles[] = {"By time of the last change", "By size", "By kind of data", "By extension", "Folders that could not be read"};
constexpr wtng::InsightType kTypes[] = {wtng::InsightType::Age, wtng::InsightType::SizeBucket, wtng::InsightType::FileType, wtng::InsightType::Extension};
} // namespace

InsightsView::InsightsView(QWidget* parent) : QWidget(parent) {
    hint_ = new QLabel;
    auto* cards = new QGridLayout;
    cards->setSpacing(10);
    for (int g = 0; g < GroupCount; ++g) {
        auto* t = lists_[std::size_t(g)] = new QTreeWidget;
        t->setColumnCount(ColumnCount);
        t->setUniformRowHeights(true);
        t->setRootIsDecorated(false);
        t->setTextElideMode(Qt::ElideMiddle);
        t->setExpandsOnDoubleClick(false);
        tell_rows(t);
        connect(t, &QTreeWidget::itemActivated, this, [this](const QTreeWidgetItem* row) {
            if (const QVariant query = row->data(Name, kQueryRole); query.isValid()) emit filesAsked(query.toString());
            if (const QVariant path = row->data(Name, kPathRole); path.isValid()) emit folderAsked(path.toByteArray());
        });
        QWidget* card = titled(kTitles[g], kSays[g], t);
        if (g == Unreadable) {
            closed_ = card;
            card->hide();
        } else {
            cards->addWidget(card, g / 2, g % 2);
        }
    }
    cards->setRowStretch(0, 3);
    cards->setRowStretch(1, 4);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(hint_);
    layout->addLayout(cards, 4);
    layout->addWidget(closed_, 1);          // takes no room while it is hidden
    setFocusProxy(lists_[Ages]);
}

InsightsView::~InsightsView() {
    if (worker_.joinable()) worker_.join();
}

void InsightsView::setEpoch(wtng::EpochPtr epoch, wtng::LabelsPtr labels) {
    ep_ = std::move(epoch);
    labels_ = std::move(labels);
    stale_ = true;
    for (QTreeWidget* t : lists_) t->clear();
    closed_->hide();
    hint_->clear();
    if (isVisible()) start();
}

void InsightsView::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    start();
}

void InsightsView::start() {
    if (!stale_ || working_ || !ep_ || !labels_) return;      // when the worker is done it looks again
    if (worker_.joinable()) worker_.join();
    stale_ = false;
    working_ = true;
    hint_->setText(QString::fromUtf8("Working it out\u2026"));
    worker_ = std::thread([this, epoch = ep_, labels = labels_] {
        result_ = {};
        try {
            const wtng::ViewModel all(epoch, labels);
            for (std::size_t g = 0; g < result_.rows.size(); ++g) result_.rows[g] = all.insight(kTypes[g]);
            result_.unreadable = wtng::unreadable_folders(*epoch);
            result_.reasons = wtng::reasons_now(*epoch, result_.unreadable);
            result_.epoch = epoch;
        } catch (...) {                                       // no memory: said below
        }
        QMetaObject::invokeMethod(this, "show_result", Qt::QueuedConnection);
    });
}

void InsightsView::show_result() {
    if (worker_.joinable()) worker_.join();
    working_ = false;
    const Result r = std::exchange(result_, {});
    if (stale_) {                                             // another snapshot came meanwhile
        if (isVisible()) start();
        return;
    }
    if (!r.epoch) {
        hint_->setText("This could not be worked out.");
        emit ready();
        return;
    }
    const QLocale locale;
    for (int g = 0; g < Unreadable; ++g) {
        quint64 most = 0;
        for (const wtng::CategoryStat& c : r.rows[std::size_t(g)]) most = std::max<quint64>(most, c.bytes);
        for (const wtng::CategoryStat& c : r.rows[std::size_t(g)]) {
            const QString share = QString::number(double(c.percent) * 100, 'f', 1), number = locale.toString(c.files);
            auto* row = new QTreeWidgetItem(lists_[std::size_t(g)], {to_text(c.label), human_bytes(c.bytes), share, number});
            QColor colour;
            for (std::size_t k = 0; g == Kinds && k < wtng::kCategoryCount; ++k) {
                if (c.label == wtng::info(wtng::Category(k)).label) colour = TreemapWidget::colourOf(wtng::Category(k));
            }
            dress(row, number + (c.files == 1 ? " file" : " files") + middle_dot() + share + '%', human_bytes(c.bytes), colour, most ? double(c.bytes) / double(most) : 0);
            row->setData(Name, kQueryRole, to_text(c.query));
            row->setToolTip(Name, plain_tip(to_text(c.query)));
        }
    }
    if (const int count = int(r.unreadable.size())) {
        QTreeWidget* const closed = lists_[Unreadable];
        for (int i = 0; i < std::min(count, kMostFolders); ++i) {
            const wtng::NodeId node = r.unreadable[std::size_t(i)];
            auto* row = new QTreeWidgetItem(closed, {shown_path(wtng::place_on_disk(*r.epoch, node))});
            row->setData(Name, kPathRole, QByteArray::fromStdString(r.epoch->path_of(node)));
            QString why;
            if (std::size_t(i) < r.reasons.size()) {
                why = to_text(wtng::in_words(r.reasons[std::size_t(i)], true));
                why[0] = why[0].toUpper();
                row->setData(Name, ToldRow::Words, why);
                row->setData(Name, Qt::AccessibleTextRole, row->text(Name) + ", " + why);
            }
            row->setToolTip(Name, plain_tip(row->text(Name) + (why.isEmpty() ? "" : '\n' + why)));
        }
        if (count > kMostFolders) new QTreeWidgetItem(closed, {QString("and %1 more").arg(locale.toString(count - kMostFolders))});
        closed_->show();
    }
    hint_->setText(kHint);
    emit ready();
}
