/***************************************************************************
 * pipelinepalette.cpp
 *
 * See pipelinepalette.h
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "pipelinepalette.h"
#include "pipelinedefs.h"
#include "pipelinetheme.h"
#include "plugincategory.h"

#include <QDrag>
#include <QLabel>
#include <QMimeData>
#include <QPainter>
#include <QShortcut>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace pipelinetheme;

PipelinePalette::PipelinePalette(QWidget* parent) : QWidget(parent)
{
    setFixedWidth(210);
    setAttribute(Qt::WA_StyledBackground, true);   // a QWidget subclass draws its sheet's background only so
    setSheet(this, "background:#0d1117;border-right:1px solid #1e2736;");
    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(0);
    auto* header = new QLabel(tr("  Script Palette"));
    setSheet(header,
        "background:#0d1117;color:#4a5568;font-size:10px;font-weight:bold;"
        "letter-spacing:2px;padding:8px 0 6px;border-bottom:1px solid #1e2736;");
    box->addWidget(header);
    build();
    box->addWidget(tree);
}

void PipelinePalette::activate(QTreeWidgetItem* item)
{
    if (!item) return;
    const QString type = item->data(0, Qt::UserRole).toString();
    if (!type.isEmpty()) emit activated(type);
}

void PipelinePalette::build()
{
    tree = new QTreeWidget;
    tree->setHeaderHidden(true);
    tree->setRootIsDecorated(true);
    tree->setIndentation(12);
    tree->setDragEnabled(true);
    tree->setDragDropMode(QAbstractItemView::DragOnly);
    setSheet(tree,
        "QTreeWidget{background:#0d1117;border:none;outline:none;}"
        "QTreeWidget::item{padding:4px 6px;}"
        "QTreeWidget::item:selected{background:#141c2a;color:#e2e8f0;}"
        "QTreeWidget::item:hover{background:#101624;}");
    tree->setIconSize(QSize(8, 8));

    // One collapsible branch per purpose, in the built-in table's order
    // (plugincategory.h); a category without a style is shown, not dropped.
    // The orchestrator root is never placed from the palette.
    QMap<QString, QVector<const NdmScriptDef*>> bycat;
    QStringList present;
    for (const NdmScriptDef& d : ndmScriptDefs()) {
        if (d.type == kRootType) continue;
        const QString cat = plugincategory::normalize(d.category);
        bycat[cat].append(&d);
        present << cat;
    }

    for (const QString& cat : plugincategory::order(ndmCategoryOrder(), present)) {
        const CategoryStyle cs = catStyle(cat);

        auto* branch = new QTreeWidgetItem(tree, QStringList(ndmCategoryLabel(cat).toUpper()));
        branch->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);   // not draggable
        QFont sepFont = branch->font(0);
        sepFont.setPointSizeF(8.0);
        sepFont.setWeight(QFont::Bold);
        branch->setFont(0, sepFont);

        for (const NdmScriptDef* def : bycat[cat]) {
            auto* item = new QTreeWidgetItem(branch, QStringList(def->label));
            item->setData(0, Qt::UserRole, def->type);
            item->setToolTip(0, def->brief);
            QFont f = item->font(0);
            f.setPointSizeF(8.5);
            item->setFont(0, f);
        }
        branch->setExpanded(true);
    }
    recolour();

    // Double-click adds to the canvas at a default position; so does Enter
    // (a widget shortcut, so a style that activates on a single click does
    // not add a node every time an entry is pressed to drag it).
    connect(tree, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* item, int) { activate(item); });
    for (const int key : { int(Qt::Key_Return), int(Qt::Key_Enter) }) {
        auto* enter = new QShortcut(QKeySequence(key), tree);
        enter->setContext(Qt::WidgetShortcut);
        connect(enter, &QShortcut::activated, this, [this]() {
            QTreeWidgetItem* item = tree->currentItem();
            if (!item) return;
            if (item->childCount() > 0) item->setExpanded(!item->isExpanded());
            else activate(item);
        });
    }

    // Custom drag: write program type as text mime data
    connect(tree, &QTreeWidget::itemPressed, this, [this](QTreeWidgetItem* item, int) {
        const QString type = item->data(0, Qt::UserRole).toString();
        if (type.isEmpty()) return;
        auto* drag = new QDrag(tree);
        auto* mime = new QMimeData;
        mime->setText(type);
        drag->setMimeData(mime);
        // Small drag pixmap
        QPixmap px(120, 28);
        px.fill(tc(QColor(0x13, 0x1e, 0x2d)));
        QPainter pp(&px);
        pp.setRenderHint(QPainter::Antialiasing);
        pp.setPen(tc(QColor(0x4a, 0x9e, 0xff)));
        pp.setFont(tree->font());
        pp.drawText(QRect(6, 4, 108, 20), Qt::AlignLeft | Qt::AlignVCenter, item->text(0));
        drag->setPixmap(px);
        drag->setHotSpot(QPoint(60, 14));
        drag->exec(Qt::CopyAction);
    });
}

void PipelinePalette::recolour()
{
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* branch = tree->topLevelItem(i);
        CategoryStyle cs = catStyle(QStringLiteral("output"));
        for (int k = 0; k < branch->childCount(); ++k) {
            QTreeWidgetItem* item = branch->child(k);
            const NdmScriptDef* def = ndmScriptDef(item->data(0, Qt::UserRole).toString());
            if (def) cs = catStyle(plugincategory::normalize(def->category));
            item->setForeground(0, tc(QColor(0xaa, 0xbb, 0xcc)));
            QPixmap dot(8, 8);
            dot.fill(Qt::transparent);
            QPainter dotP(&dot);
            dotP.setRenderHint(QPainter::Antialiasing);
            dotP.setBrush(cs.accent);
            dotP.setPen(Qt::NoPen);
            dotP.drawEllipse(QRectF(0.5, 0.5, 7, 7));
            item->setIcon(0, QIcon(dot));
        }
        branch->setForeground(0, cs.accent);
    }
}
