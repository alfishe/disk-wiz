#include "simple_view.hpp"
#include "format.hpp"
#include "told_row.hpp"
#include "treemap_widget.hpp"

#include "wtng/disk_space.hpp"
#include "wtng/fs_entry.hpp"
#include "wtng/viewmodel.hpp"

#include <QHBoxLayout>
#include <QVBoxLayout>

SimpleView::SimpleView(QWidget* parent) : QWidget(parent) {
    auto* rows = new QVBoxLayout(this);
    rows->setContentsMargins(24, 16, 24, 12);
    rows->setSpacing(8);

    auto* head = new QHBoxLayout;
    disk_ = new QLabel;
    disk_->setTextFormat(Qt::PlainText);
    QFont large = disk_->font();
    large.setBold(true);
    if (large.pointSizeF() > 0) large.setPointSizeF(large.pointSizeF() * 1.2);
    disk_->setFont(large);
    sizes_ = new QLabel;
    sizes_->setTextFormat(Qt::PlainText);
    head->addWidget(disk_, 1);
    head->addWidget(sizes_);
    rows->addLayout(head);
    full_ = new QProgressBar;
    full_->setRange(0, 1000);
    full_->setTextVisible(false);
    full_->setFixedHeight(10);
    full_->setAccessibleName("How full the disk is");
    rows->addWidget(full_);

    list_ = new QTreeWidget;
    list_->setColumnCount(ColumnCount);
    list_->setRootIsDecorated(false);
    list_->setUniformRowHeights(true);
    tell_rows(list_);
    rows->addWidget(titled("The largest folders and files", "open one to see it in the tree", list_), 1);
    auto* hint = new QLabel("Switch Simple off for the periods, the treemap, the search and the insights.");
    hint->setAlignment(Qt::AlignCenter);
    hint->setEnabled(false);        // dim
    rows->addWidget(hint);

    connect(list_, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        emit opened(item->data(Name, Qt::UserRole).toByteArray());
    });
}

void SimpleView::setEpoch(wtng::EpochPtr ep, EpochTreeModel::Kinds kinds) {
    ep_ = std::move(ep);
    list_->clear();
    if (!ep_ || ep_->node_count() == 0) {
        disk_->clear();
        sizes_->clear();
        full_->setValue(0);
        return;
    }
    const wtng::FileStoreEpoch& e = *ep_;
    const std::filesystem::path place = wtng::utf8_path(e.location());
    disk_->setText(shown_path(place));
    // Of the disk, not of the folder: how full it is is what is asked first.
    if (const auto size = wtng::disk_size(place)) {
        sizes_->setText(QString("%1 used of %2").arg(human_bytes(size->used()), human_bytes(size->total)));
        full_->setValue(int(double(size->used()) * 1000.0 / double(size->total)));
        full_->setVisible(true);
    } else {
        sizes_->setText(human_bytes(e.subtree_allocated(e.root())));
        full_->setVisible(false);
    }
    const std::uint64_t all = e.subtree_allocated(e.root());
    for (const wtng::NodeId node : wtng::largest_children(e, e.root(), kMost, /*on_disk=*/true)) {
        const std::uint64_t bytes = e.subtree_allocated(node);
        auto* row = new QTreeWidgetItem(list_);
        row->setText(Name, to_text(e.name(node)));
        row->setText(Size, human_bytes(bytes));
        row->setData(Name, Qt::UserRole, QByteArray::fromStdString(e.path_of(node)));
        const double share = all ? double(bytes) / double(all) : 0;
        const bool known = kinds && wtng::raw(node) < kinds->size();
        const QString what = e.is_dir(node) ? QString("folder") : QString("file");
        dress(row, QString("%1%2%3 %").arg(what, middle_dot(), QString::number(share * 100, 'f', 1)), human_bytes(bytes),
              known ? TreemapWidget::colourOf((*kinds)[wtng::raw(node)].kind) : QColor(), share);
    }
}
