#include "treemap_widget.hpp"
#include "format.hpp"

#include "wtng/to_trash.hpp"

#include <QContextMenuEvent>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

#include <algorithm>

namespace {
QString percent(double share) { return share > 0 && share < 0.001 ? QString("<0.1%") : QString::asprintf("%.1f%%", 100 * share); }
QColor text_on(const QColor& c) { return qGray(c.rgb()) < 125 ? Qt::white : Qt::black; }
} // namespace

TreemapWidget::TreemapWidget(QWidget* parent) : QWidget(parent) {
    setMinimumSize(200, 150);
    setMouseTracking(false);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName("Treemap");
    setAutoFillBackground(true);
    settle_.setSingleShot(true);
    settle_.setInterval(120);
    connect(&settle_, &QTimer::timeout, this, [this] {
        relayout();
        update();
    });
}

TreemapWidget::~TreemapWidget() {
    if (counter_.joinable()) counter_.join();
}

QRectF TreemapWidget::place(const wtng::TreemapRect& t) const {
    const double sx = double(width()) / laid_out_.width(), sy = double(height()) / laid_out_.height();
    return {double(t.x) * sx, double(t.y) * sy, double(t.w) * sx, double(t.h) * sy};
}

void TreemapWidget::setEpoch(wtng::EpochPtr epoch, wtng::NodeId root) {
    if (epoch != ep_) {
        labels_ = nullptr;
        kinds_.clear();
    }
    ep_ = std::move(epoch);
    root_ = root;
    selected_ = wtng::kInvalidNode;
    relayout();
    count_kinds();
    update();
    emit rootChanged();
}

void TreemapWidget::setSelected(wtng::NodeId node) {
    selected_ = node;
    update();
}

// A folder is drawn as the tiles in it, so its place is what they cover together.
QRectF TreemapWidget::selectionRect() const {
    QRectF out;
    if (!ep_ || selected_ == wtng::kInvalidNode) return out;
    for (const auto& t : tiles_) if (is_in(t.node, selected_)) out |= place(t);
    return out;
}

bool TreemapWidget::is_in(wtng::NodeId n, wtng::NodeId folder) const {
    for (;; n = ep_->parent(n)) {
        if (n == folder) return true;
        if (n == root_ || n == ep_->parent(n)) return false;
    }
}

// Of a folder that is divided: its largest.
std::optional<std::size_t> TreemapWidget::selected_tile() const {
    std::optional<std::size_t> out;
    if (selected_ == wtng::kInvalidNode) return out;
    for (std::size_t i = 0; i < tiles_.size(); ++i) {
        const auto& t = tiles_[i];
        if (!is_rest(t) && is_in(t.node, selected_) && (!out || t.w * t.h > tiles_[*out].w * tiles_[*out].h)) out = i;
    }
    return out;
}

void TreemapWidget::keyPressEvent(QKeyEvent* e) {
    static constexpr std::pair<int, wtng::Side> kArrows[] = {
        {Qt::Key_Left, wtng::Side::Left}, {Qt::Key_Right, wtng::Side::Right}, {Qt::Key_Up, wtng::Side::Up}, {Qt::Key_Down, wtng::Side::Down}};
    const auto* arrow = std::find_if(std::begin(kArrows), std::end(kArrows), [&](const auto& a) { return a.first == e->key(); });
    const bool enter = e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter;
    if ((e->modifiers() & ~Qt::KeypadModifier) || tiles_.empty() || (arrow == std::end(kArrows) && !enter && e->key() != Qt::Key_Backspace)) {
        QWidget::keyPressEvent(e);
        return;
    }
    const auto at = selected_tile();
    if (enter) {
        if (at) zoom_towards(tiles_[*at].node);
        return;
    }
    if (e->key() == Qt::Key_Backspace) {
        if (root_ != ep_->root()) setRoot(ep_->parent(root_));
        return;
    }
    std::size_t to = 0;
    if (at) to = wtng::next_tile(tiles_, *at, arrow->second);
    else for (std::size_t i = 1; i < tiles_.size(); ++i) if (is_rest(tiles_[to]) || (!is_rest(tiles_[i]) && tiles_[i].w * tiles_[i].h > tiles_[to].w * tiles_[to].h)) to = i;
    const wtng::TreemapRect t = tiles_[to];
    if (is_rest(t)) return;     // nothing to select there
    emit tileClicked(wtng::raw(t.node), t.is_dir);
    const QPointF middle = place(t).center();
    const QString text = details(middle);
    setAccessibleDescription(text);
    QToolTip::showText(mapToGlobal(middle.toPoint()), plain_tip(text), this);
}

void TreemapWidget::setRoot(wtng::NodeId root) {
    root_ = root;
    relayout();
    count_kinds();
    update();
    emit rootChanged();
}

void TreemapWidget::relayout() {
    settle_.stop();
    tiles_.clear();
    laid_out_ = size();
    if (ep_ && width() > 0 && height() > 0) {
        const auto began = std::chrono::steady_clock::now();
        tiles_ = wtng::build_treemap(*ep_, root_, float(width()), float(height()));
        last_layout_ = std::chrono::steady_clock::now() - began;
        ++layouts_;
    }
}

// The squarified layout depends on the shape of the canvas. A folder of many items takes longer to lay out than a
// step of a resize may take: its picture is stretched until the window rests.
void TreemapWidget::resizeEvent(QResizeEvent*) {
    if (tiles_.empty() || last_layout_ <= layout_budget_) relayout();
    else settle_.start();
}

// Hues as in the web app, told apart by lightness too.
QColor TreemapWidget::colourOf(wtng::Category category) {
    switch (category) {
        case wtng::Category::Video:     return {0xE4, 0x57, 0x2E};
        case wtng::Category::Audio:     return {0xB5, 0xA2, 0x1A};
        case wtng::Category::Image:     return {0xB6, 0x78, 0xE0};
        case wtng::Category::Archive:   return {0x4F, 0xB9, 0xD6};
        case wtng::Category::Code:      return {0x35, 0xA5, 0x6B};
        case wtng::Category::Document:  return {0xEC, 0x8F, 0xBE};
        case wtng::Category::App:       return {0x7C, 0x86, 0xE8};
        case wtng::Category::Container: return {0x1F, 0x7A, 0x8C};
        case wtng::Category::Ai:        return {0x8C, 0xCB, 0x52};
        case wtng::Category::Build:     return {0xA8, 0x67, 0x2A};
        case wtng::Category::Game:      return {0xC2, 0x25, 0x5C};
        case wtng::Category::Internet:  return {0xE3, 0xD0, 0x6B};
        case wtng::Category::Cache:     return {0xF0, 0xA0, 0x3C};
        case wtng::Category::System:    return {0x4A, 0x6F, 0xA5};
        case wtng::Category::Trash:     return {0x7A, 0x4B, 0x47};
        case wtng::Category::Other:     break;
    }
    return {0x9A, 0xA1, 0xAD};
}

// A folder too small to be divided has a colour only if all in it is of one kind.
QColor TreemapWidget::colorFor(wtng::NodeId tile) const {
    if (!labels_) return colourOf(wtng::Category::Other);
    const wtng::Label& label = (*labels_)[wtng::raw(tile)];
    return colourOf(wtng::category_text(label, ep_->is_dir(tile)).empty() ? wtng::Category::Other : label.category);
}

QColor TreemapWidget::colourAt(QPointF at) const {
    const auto* t = tileAt(at);
    return t ? colorFor(t->node) : QColor();
}

void TreemapWidget::setLabels(const wtng::EpochPtr& of, wtng::LabelsPtr labels) {
    if (!ep_ || of != ep_) return;
    labels_ = std::move(labels);
    kinds_.clear();
    count_kinds();
    update();
}

const std::vector<TreemapWidget::Kind>& TreemapWidget::kinds() const {
    static const std::vector<Kind> none;
    const auto known = kinds_.find(wtng::raw(root_));
    return known == kinds_.end() ? none : known->second;
}

// Tells the legend what is known of the folder shown, and has it counted if that is nothing yet.
void TreemapWidget::count_kinds() {
    emit kindsChanged();
    if (counting_ || !ep_ || !labels_ || !ep_->is_dir(root_) || kinds_.contains(wtng::raw(root_))) return;   // when the thread is done this looks again
    if (counter_.joinable()) counter_.join();
    counting_ = true;
    counter_ = std::thread([this, epoch = ep_, labels = labels_, root = root_] {
        counted_ = {epoch, labels, root, {}};
        try {
            std::vector<Kind>& kinds = counted_.kinds;
            const quint64 all = epoch->subtree_logical(root);
            for (const wtng::UsageCategory& c : wtng::usage_by_category(*epoch, *labels, root, 0)) {
                if (c.sum.logical) kinds.push_back({c.category, c.sum.logical, all ? double(c.sum.logical) / double(all) : 0});
            }
            // By size, as the tiles; the engine orders by what is taken on the disk.
            std::stable_sort(kinds.begin(), kinds.end(), [](const Kind& a, const Kind& b) { return a.bytes > b.bytes; });
        } catch (...) {     // no memory: a legend without entries
            counted_.kinds.clear();
        }
        QMetaObject::invokeMethod(this, "kinds_counted", Qt::QueuedConnection);
    });
}

void TreemapWidget::kinds_counted() {
    if (counter_.joinable()) counter_.join();
    counting_ = false;
    Counted counted = std::exchange(counted_, {});
    if (counted.epoch == ep_ && counted.labels == labels_) kinds_[wtng::raw(counted.root)] = std::move(counted.kinds);   // else of what is shown no more
    count_kinds();      // another folder may be shown by now
}

QString TreemapWidget::details(QPointF at) const {
    const auto* t = tileAt(at);
    if (!t) return {};
    const quint64 all = ep_->subtree_logical(root_);
    const auto path = [this](wtng::NodeId node) {
        return ep_->location().empty() ? to_text(ep_->path_of(node)) : QString::fromStdU16String(wtng::place_on_disk(*ep_, node).u16string());
    };
    if (is_rest(*t)) {      // the tile has no node of its own, only its area
        const double share = double(t->w) * double(t->h) / (laid_out_.width() * laid_out_.height());
        return QString("Smaller items in %1\nabout %2 · %3").arg(path(root_), human_bytes(quint64(share * double(all))), percent(share));
    }
    const quint64 bytes = ep_->subtree_logical(t->node);
    QString text = QString("%1\n%2 · %3 of %4").arg(path(t->node), human_bytes(bytes), percent(all ? double(bytes) / double(all) : 0), to_text(ep_->name(root_)));
    if (labels_) {
        const auto kind = wtng::category_text((*labels_)[wtng::raw(t->node)], t->is_dir);
        text += '\n' + (kind.empty() ? QString("A folder with several kinds of data") : to_text(kind));
    }
    return text;
}

bool TreemapWidget::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(e);
        const QString text = details(help->pos());
        if (!text.isEmpty()) QToolTip::showText(help->globalPos(), plain_tip(text), this);
        else QToolTip::hideText();
        return true;
    }
    return QWidget::event(e);
}

void TreemapWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().color(QPalette::Base));
    if (tiles_.empty()) {
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(rect(), Qt::AlignCenter,
                   ep_ ? "No items to display" : "Scan a folder or drive to see the treemap");
        return;
    }
    QFont label = p.font();
    label.setPointSize(8);
    p.setFont(label);

    for (const auto& t : tiles_) {
        const QRectF r = place(t);
        const QColor c = colorFor(t.node);
        p.fillRect(r, c);
        p.setPen(c.darker(140));
        p.drawRect(r);
        // Label tiles that are big enough to read.
        if (r.width() > 46 && r.height() > 16) {
            p.setPen(text_on(c));
            const QString name = is_rest(t) ? QString("smaller items") : to_text(ep_->name(t.node));
            p.drawText(r.adjusted(3, 1, -3, -1),
                       Qt::AlignLeft | Qt::AlignTop | Qt::TextSingleLine,
                       p.fontMetrics().elidedText(name, Qt::ElideRight, int(r.width()) - 6));
        }
    }
    if (const QRectF r = selectionRect(); !r.isEmpty()) {
        p.setPen(QPen(palette().color(QPalette::Highlight), 3));
        p.drawRect(r.adjusted(1, 1, -1, -1));
    }
    if (hasFocus()) {
        p.setPen(palette().color(QPalette::Highlight));
        p.drawRect(rect().adjusted(0, 0, -1, -1));
    }
}

const wtng::TreemapRect* TreemapWidget::tileAt(QPointF pos) const {
    for (const auto& t : tiles_) {
        const QRectF r = place(t);
        if (pos.x() >= r.left() && pos.x() < r.right() && pos.y() >= r.top() && pos.y() < r.bottom()) return &t;
    }
    return nullptr;
}

void TreemapWidget::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    if (const auto* t = tileAt(e->position())) emit tileClicked(wtng::raw(t->node), t->is_dir);
}

void TreemapWidget::mouseDoubleClickEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    if (const auto* t = tileAt(e->position())) zoom_towards(t->node);
}

void TreemapWidget::contextMenuEvent(QContextMenuEvent* e) {
    const wtng::TreemapRect* t = nullptr;
    QPoint at = e->globalPos();
    if (e->reason() != QContextMenuEvent::Keyboard) {
        t = tileAt(e->pos());
    } else if (const auto selected = selected_tile()) {
        t = &tiles_[*selected];
        at = mapToGlobal(place(*t).center().toPoint());
    }
    if (t) emit menuAsked(wtng::raw(t->node), at);
}

// One folder deeper, on the way to the tile.
void TreemapWidget::zoom_towards(wtng::NodeId below) {
    while (below != root_ && ep_->parent(below) != root_ && ep_->parent(below) != below) below = ep_->parent(below);
    if (below != root_ && ep_->is_dir(below)) setRoot(below);
}

// ---- the legend ----

TreemapLegend::TreemapLegend(TreemapWidget* map, QWidget* parent) : QWidget(parent), map_(map) {
    QSizePolicy policy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    setAccessibleName("What the colours mean");
    setToolTip("Shares of the folder shown. Grey is also a folder with several kinds of data that is too small to be divided.");
    connect(map_, &TreemapWidget::kindsChanged, this, [this] {
        setAccessibleDescription(entries().join(", "));
        updateGeometry();
        update();
    });
}

QStringList TreemapLegend::entries() const {
    QStringList out;
    for (const TreemapWidget::Kind& k : map_->kinds()) out << to_text(wtng::info(k.category).label) + ' ' + percent(k.share);
    return out;
}

std::vector<QRect> TreemapLegend::places(int width) const {
    std::vector<QRect> out;
    const int line = fontMetrics().height() + 4, swatch = line;
    int x = 0, y = 0;
    for (const QString& text : entries()) {
        const int wide = swatch + fontMetrics().horizontalAdvance(text) + 12;
        if (x > 0 && x + wide > width) { x = 0; y += line; }
        out.emplace_back(x, y, wide, line);
        x += wide;
    }
    return out;
}

int TreemapLegend::heightForWidth(int width) const {
    const auto all = places(width);
    return all.empty() ? fontMetrics().height() + 4 : all.back().y() + all.back().height();
}

void TreemapLegend::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const auto all = places(width());
    const QStringList texts = entries();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const QRect& r = all[i];
        const QColor c = TreemapWidget::colourOf(map_->kinds()[i].category);
        const QRect swatch = QRect(r.x(), r.y(), r.height(), r.height()).adjusted(3, 4, -4, -4);
        p.fillRect(swatch, c);
        p.setPen(palette().color(QPalette::WindowText));
        p.drawText(r.adjusted(r.height(), 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, texts[qsizetype(i)]);
    }
}
