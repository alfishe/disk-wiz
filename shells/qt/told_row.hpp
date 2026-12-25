// A row that tells about one thing: a dot with the colour of its kind, the name, a line of words below it, the size
// at the right, and a thin bar for the share. All of it is in column 0; other columns keep the plain values.
#pragma once

#include <QApplication>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

class ToldRow : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    enum Role {
        Words = Qt::UserRole + 10,      // the lines below the name; a list without them has rows of one line
        Value,                          // text at the right
        Colour,                         // of the dot and the bar
        Share, PaleShare,               // of the bar, 0 to 1: what is new, and after it what changed
    };

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QStyleOptionViewItem o = option;
        initStyleOption(&o, index);
        const QString name = std::exchange(o.text, QString());
        o.icon = QIcon();
        o.features &= ~QStyleOptionViewItem::HasDecoration;
        const QStyle* const style = o.widget ? o.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &o, p, o.widget);      // the selection and the stripes

        const bool selected = o.state & QStyle::State_Selected;
        const QPalette::ColorGroup group = o.state & QStyle::State_Active ? QPalette::Active : QPalette::Inactive;
        const QColor text = o.palette.color(group, selected ? QPalette::HighlightedText : QPalette::Text);
        QColor dim = text;
        dim.setAlphaF(selected ? 0.85f : 0.62f);
        const QColor colour = index.data(Colour).value<QColor>();
        const QString words = index.data(Words).toString(), value = index.data(Value).toString();
        const bool bar = index.data(Share).isValid();

        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        QRect r = o.rect.adjusted(kSide, kAbove, -kSide, -kAbove);
        if (bar) {
            const QRectF track(r.x(), r.bottom() - kBar + 1, r.width(), kBar);
            QColor empty = text;
            empty.setAlphaF(0.12f);
            QPainterPath round;
            round.addRoundedRect(track, kBar / 2.0, kBar / 2.0);
            p->fillPath(round, empty);
            const QColor full = selected ? text : colour.isValid() ? colour : o.palette.color(group, QPalette::Highlight);
            QColor pale = full;
            pale.setAlphaF(0.45f);
            const double a = std::clamp(index.data(Share).toDouble(), 0.0, 1.0), b = std::clamp(index.data(PaleShare).toDouble(), 0.0, 1.0 - a);
            p->setClipPath(round, Qt::IntersectClip);
            p->fillRect(QRectF(track.x(), track.y(), track.width() * a, kBar), full);
            p->fillRect(QRectF(track.x() + track.width() * a, track.y(), track.width() * b, kBar), pale);
            p->restore();
            p->save();
            p->setRenderHint(QPainter::Antialiasing);
            r.setBottom(r.bottom() - kBar - 2);
        }
        const QFontMetrics big(o.font);
        if (colour.isValid() && !words.isEmpty()) {
            p->setPen(Qt::NoPen);
            p->setBrush(colour);
            p->drawRoundedRect(QRectF(r.x(), r.y() + (big.height() - kDot) / 2.0, kDot, kDot), 2.5, 2.5);
        }
        const int left = colour.isValid() && !words.isEmpty() ? kDot + 6 : 0;
        QRect line(r.x() + left, r.y(), r.width() - left, big.height());
        p->setFont(o.font);
        p->setPen(text);
        const int taken = value.isEmpty() ? 0 : big.horizontalAdvance(value) + 10;
        p->drawText(line, Qt::AlignRight | Qt::AlignVCenter, value);
        p->drawText(line.adjusted(0, 0, -taken, 0), Qt::AlignLeft | Qt::AlignVCenter, big.elidedText(name, Qt::ElideMiddle, std::max(0, line.width() - taken)));
        if (!words.isEmpty()) {
            const QFont small = small_font(o.font);
            const QFontMetrics fine(small);
            p->setFont(small);
            p->setPen(dim);
            for (const QString& w : words.split('\n')) {
                line = QRect(line.x(), line.bottom() + 1, line.width(), fine.height());
                p->drawText(line, Qt::AlignLeft | Qt::AlignVCenter, fine.elidedText(w, Qt::ElideMiddle, line.width()));
            }
        }
        p->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const QFontMetrics big(option.font);
        int high = big.height() + 2 * kAbove;
        if (const QString words = index.data(Words).toString(); !words.isEmpty()) high += int(words.count('\n') + 1) * (QFontMetrics(small_font(option.font)).height() + 1);
        if (index.data(Share).isValid()) high += kBar + 2;
        return {120, high};
    }

private:
    static constexpr int kSide = 6, kAbove = 4, kBar = 4, kDot = 9;
    static QFont small_font(QFont f) {
        if (f.pointSizeF() > 0) f.setPointSizeF(f.pointSizeF() * 0.88);
        return f;
    }
};

// Makes a list one of such rows. The columns are still there for whoever asks for a value.
inline void tell_rows(QTreeWidget* t) {
    t->setItemDelegate(new ToldRow(t));
    for (int c = 1; c < t->columnCount(); ++c) t->setColumnHidden(c, true);
    t->setHeaderHidden(true);
    t->setAlternatingRowColors(false);
}

inline void dress(QTreeWidgetItem* r, const QString& words, const QString& value, const QColor& colour, double share, double pale = 0) {
    r->setData(0, ToldRow::Words, words);
    r->setData(0, ToldRow::Value, value);
    if (colour.isValid()) r->setData(0, ToldRow::Colour, colour);
    r->setData(0, ToldRow::Share, share);
    r->setData(0, ToldRow::PaleShare, pale);
    r->setData(0, Qt::AccessibleTextRole, QStringList{r->text(0), value, words}.join(", ").replace('\n', ", "));
}

// A list with a line above it that says what it is and what a click does.
inline QWidget* titled(const QString& title, const QString& hint, QWidget* what) {
    auto* box = new QWidget;
    auto* in = new QVBoxLayout(box);
    in->setContentsMargins(0, 0, 0, 0);
    in->setSpacing(2);
    auto* l = new QLabel(QString("<b>%1</b>&nbsp; %2").arg(title, hint));
    l->setTextFormat(Qt::RichText);
    in->addWidget(l);
    in->addWidget(what, 1);
    what->setAccessibleName(title);
    return box;
}

inline QString middle_dot() { return QString::fromUtf8(" \u00b7 "); }
