// treemap_widget.hpp — renders the core's squarified treemap layout (TDD 13). The layout is
// computed by wtng::build_treemap; this widget only paints the tiles and handles hit-testing,
// so all the geometry is unit-tested in the core. (Rendering is QPainter for now; the GPU
// scene-graph backend is a drop-in upgrade that does not change the tested layout — TDD 13 §3.)
#pragma once

#include "wtng/classify.hpp"
#include "wtng/file_store.hpp"
#include "wtng/treemap.hpp"

#include <QColor>
#include <QString>
#include <QTimer>
#include <QWidget>
#include <chrono>
#include <map>
#include <optional>
#include <thread>
#include <vector>

class TreemapWidget : public QWidget {
    Q_OBJECT
public:
    explicit TreemapWidget(QWidget* parent = nullptr);
    ~TreemapWidget() override;

    void setEpoch(wtng::EpochPtr epoch, wtng::NodeId root);
    void setRoot(wtng::NodeId root);            // zoom to a subtree
    // The kinds of data, which are known later than the snapshot. Those of another snapshot are ignored.
    void setLabels(const wtng::EpochPtr& of, wtng::LabelsPtr labels);
    const wtng::EpochPtr& epoch() const { return ep_; }
    wtng::NodeId root() const { return root_; }
    void setSelected(wtng::NodeId);             // outlined; kInvalidNode for none
    QRectF selectionRect() const;               // empty if it is not in the picture
    bool hasEpoch() const { return static_cast<bool>(ep_); }

    // What the folder shown holds, the largest first. Empty until the labels are known.
    struct Kind { wtng::Category category; quint64 bytes; double share; };
    const std::vector<Kind>& kinds() const;
    static QColor colourOf(wtng::Category);
    QColor colourAt(QPointF) const;             // of the tile there; invalid if there is none
    QString details(QPointF) const;             // path, size, share and kind of the tile there; empty if there is none

    // A folder that takes longer than this to lay out is laid out anew when the window rests, not at every step of a
    // resize (25 ms for a folder of 100 000 files): until then its picture is stretched.
    void setLayoutBudget(std::chrono::nanoseconds budget) { layout_budget_ = budget; }
    int layoutCount() const { return layouts_; }

signals:
    void tileClicked(quint32 nodeId, bool isDir);
    void menuAsked(quint32 nodeId, const QPoint& globalPos);     // for the smaller items: of the folder shown
    void rootChanged();
    void kindsChanged();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;     // the right button, or the menu key for the selected tile
    void resizeEvent(QResizeEvent*) override;
    void keyPressEvent(QKeyEvent*) override;     // arrows: another tile; Enter: into the folder; Backspace: out of it
    void focusInEvent(QFocusEvent*) override { update(); }
    void focusOutEvent(QFocusEvent*) override { update(); }
    bool event(QEvent*) override;

private slots:
    void kinds_counted();

private:
    void relayout();
    void count_kinds();
    QRectF place(const wtng::TreemapRect&) const;   // of a tile in the widget, which may be of another size than the layout
    bool is_rest(const wtng::TreemapRect& t) const { return t.node == root_ && tiles_.size() > 1; }    // the smaller items
    bool is_in(wtng::NodeId node, wtng::NodeId folder) const;
    std::optional<std::size_t> selected_tile() const;
    void zoom_towards(wtng::NodeId);
    const wtng::TreemapRect* tileAt(QPointF) const;
    QColor colorFor(wtng::NodeId tile) const;

    wtng::EpochPtr               ep_;
    wtng::NodeId                 root_{};
    wtng::NodeId                 selected_ = wtng::kInvalidNode;
    std::vector<wtng::TreemapRect> tiles_;
    QSizeF                       laid_out_;     // the size that tiles_ are for
    std::chrono::nanoseconds     layout_budget_{std::chrono::milliseconds(4)}, last_layout_{0};
    int                          layouts_ = 0;
    QTimer                       settle_;       // runs while the window is resized
    wtng::LabelsPtr              labels_;       // of ep_, or null
    std::map<quint32, std::vector<Kind>> kinds_;  // of the folders shown so far with these labels: counting takes a while
    // The kinds are counted by a thread (55 ms for a million files). Written by it, read once it has been joined.
    struct Counted {
        wtng::EpochPtr epoch;
        wtng::LabelsPtr labels;
        wtng::NodeId root{};
        std::vector<Kind> kinds;
    };
    Counted                      counted_;
    std::thread                  counter_;
    bool                         counting_ = false;
};

// What the colours of a treemap mean, as many lines as that takes.
class TreemapLegend : public QWidget {
    Q_OBJECT
public:
    explicit TreemapLegend(TreemapWidget* map, QWidget* parent = nullptr);
    QStringList entries() const;
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize sizeHint() const override { return {200, heightForWidth(200)}; }
    QSize minimumSizeHint() const override { return {100, fontMetrics().height() + 4}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    std::vector<QRect> places(int width) const;     // one for each entry
    TreemapWidget* map_;
};
