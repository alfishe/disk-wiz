// The column "%" of the tree: the share as a bar with the number on it.
#pragma once

#include "epoch_tree_model.hpp"

#include <QApplication>
#include <QPainter>
#include <QStyledItemDelegate>

#include <algorithm>
#include <utility>

class PercentBar : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    static constexpr int ColourRole = EpochTreeModel::ColourRole;       // of the bar; the colour of the selection if there is none

    // Where the bar is in a cell.
    static QRectF bar(const QRect& cell, double share) {
        const QRectF room = QRectF(cell).adjusted(3, 2, -3, -2);
        return {room.x(), room.y(), room.width() * std::clamp(share, 0.0, 1.0), room.height()};
    }
    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QStyleOptionViewItem o = option;
        initStyleOption(&o, index);
        const QString text = std::exchange(o.text, QString());
        const QStyle* const style = o.widget ? o.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &o, p, o.widget);      // the selection and the stripes
        const bool selected = o.state & QStyle::State_Selected;
        const QPalette::ColorGroup group = o.state & QStyle::State_Active ? QPalette::Active : QPalette::Inactive;
        QColor fill = o.palette.color(group, selected ? QPalette::HighlightedText : QPalette::Highlight);
        if (const QVariant own = index.data(ColourRole); own.isValid() && !selected) fill = own.value<QColor>();
        fill.setAlphaF(0.35f);
        p->save();
        p->fillRect(bar(o.rect, index.data(EpochTreeModel::ShareRole).toDouble()), fill);
        p->setFont(o.font);
        p->setPen(o.palette.color(group, selected ? QPalette::HighlightedText : QPalette::Text));
        p->drawText(o.rect.adjusted(6, 0, -6, 0), Qt::AlignRight | Qt::AlignVCenter, text);
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const QSize text = QStyledItemDelegate::sizeHint(option, index);
        return {std::max(100, text.width()), text.height()};
    }
};

// Rows with some air between them.
template <typename Delegate>
class Roomy : public Delegate {
public:
    using Delegate::Delegate;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const QSize s = Delegate::sizeHint(option, index);
        return {s.width() + 6, s.height() + 7};
    }
};
