/***************************************************************************
 * actionicons.cpp — see actionicons.h.
 *
 * Copyright (C) 2026 neurosuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "actionicons.h"

#include <QColor>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPolygonF>

#include <array>
#include <cmath>

namespace actionicons {

namespace {
using S = ActionIconSpec::Source;

// Grouped by menu, in menu order.  Standard rows give the freedesktop name first;
// a fallback is listed only where the bundled copy has another name.
constexpr std::array<ActionIconSpec, 27> kTable{{
    // File
    { "file.open",            S::Standard, "document-open" },
    { "file.save",            S::Standard, "document-save" },
    { "file.saveAsStage",     S::Standard, "document-save-as" },
    { "file.saveAs",          S::Standard, "document-save-as" },
    { "file.renumberAndSave", S::Standard, "document-save" },
    { "file.print",           S::Standard, "document-print" },
    { "file.close",           S::Standard, "document-close" },
    { "file.quit",            S::Standard, "application-exit", "window-close" },
    // Edit
    { "edit.undo",            S::Standard, "edit-undo" },
    { "edit.redo",            S::Standard, "edit-redo" },
    { "edit.cancelJob",       S::Drawn,    "process-stop" },
    // Actions
    { "action.deleteArtifact",    S::Bundled, "delete-artifact-clusters" },
    { "action.deleteNoisy",       S::Bundled, "delete-noisy-clusters" },
    { "action.groupClusters",     S::Bundled, "group-clusters" },
    { "action.autoMerge",         S::Bundled, "auto-merge" },
    { "action.updateDisplay",     S::Bundled, "update-display" },
    { "action.updateErrorMatrix", S::Bundled, "update-error-matrix" },
    { "sort.bySimilarity",        S::Bundled, "reorder-by-similarity" },
    // Tools
    { "tools.newCluster",            S::Bundled, "new-cluster" },
    { "tools.splitClusters",         S::Bundled, "split-clusters" },
    { "tools.multiLasso",            S::Drawn,   "multi-lasso" },
    { "tools.applyMultiLasso",        S::Drawn,   "split-by-lassos" },
    { "tools.deleteArtifactSpikes", S::Bundled, "delete-artifact-spikes" },
    { "tools.deleteNoisySpikes",    S::Bundled, "delete-noisy-spikes" },
    // Traces
    { "trace.nextSpike",      S::Bundled, "next-spike" },
    { "trace.previousSpike",  S::Bundled, "previous-spike" },
    // Settings
    { "edit.preferences", S::Standard, "configure" },
}};

// The two multi-lasso icons: two overlapping loops, dashed for the tool, filled in
// three colours for the split (one per overlap pattern).  The fills are fixed hues
// (they stand for clusters); the outline is the palette's text colour, so the loops
// read on a light and on a dark toolbar.
QIcon paintLassos(bool filled, const QPalette& palette)
{
    QPixmap pm(44, 44);
    pm.fill(Qt::transparent);
    QPainter ip(&pm);
    ip.setRenderHint(QPainter::Antialiasing);
    const QRectF a(4, 8, 24, 22), b(16, 14, 24, 22);
    if (filled) {
        QPainterPath pa; pa.addEllipse(a);
        QPainterPath pb; pb.addEllipse(b);
        ip.setPen(Qt::NoPen);
        ip.setBrush(QColor(255, 200, 40, 200)); ip.drawPath(pa.subtracted(pb));
        ip.setBrush(QColor(60, 220, 255, 200)); ip.drawPath(pb.subtracted(pa));
        ip.setBrush(QColor(255, 90, 200, 220)); ip.drawPath(pa.intersected(pb));
    }
    QColor outline = palette.color(QPalette::Active, QPalette::WindowText);
    outline.setAlpha(190);
    QPen pen(outline);
    pen.setWidthF(2.5);
    pen.setStyle(filled ? Qt::SolidLine : Qt::DashLine);
    ip.setPen(pen);
    ip.setBrush(Qt::NoBrush);
    ip.drawEllipse(a);
    ip.drawEllipse(b);
    return QIcon(pm);
}

// Cancel Running Job: a stop sign -- a red octagon with a white cross, the
// look of the desktop's process-stop (which no bundled icon set of ours has).
// The red is fixed (it means stop); the rim is the palette's text colour, so the
// sign keeps its edge on a red-ish or dark toolbar.  Greyed by Qt when no job runs.
QIcon paintStop(const QPalette& palette)
{
    QPixmap pm(44, 44);
    pm.fill(Qt::transparent);
    QPainter ip(&pm);
    ip.setRenderHint(QPainter::Antialiasing);
    const double c = 22.0, r = 17.5;
    QPolygonF oct;
    for (int k = 0; k < 8; ++k) {
        const double a = (22.5 + 45.0 * k) * 3.14159265358979 / 180.0;   // no M_PI: MSVC
        oct << QPointF(c + r * std::cos(a), c + r * std::sin(a));
    }
    QColor rim = palette.color(QPalette::Active, QPalette::WindowText);
    rim.setAlpha(150);
    ip.setPen(QPen(rim, 1.5));
    ip.setBrush(QColor(214, 48, 49));
    ip.drawPolygon(oct);
    QPen cross(Qt::white, 4.0, Qt::SolidLine, Qt::RoundCap);
    ip.setPen(cross);
    ip.drawLine(QPointF(15.5, 15.5), QPointF(28.5, 28.5));
    ip.drawLine(QPointF(28.5, 15.5), QPointF(15.5, 28.5));
    return QIcon(pm);
}
} // namespace

std::span<const ActionIconSpec> table()
{
    return kTable;
}

QIcon drawnIcon(const QString& key, const QPalette& palette)
{
    if (key == QLatin1String("multi-lasso"))     return paintLassos(false, palette);
    if (key == QLatin1String("split-by-lassos")) return paintLassos(true, palette);
    if (key == QLatin1String("process-stop"))    return paintStop(palette);
    return QIcon();
}

QString resourcePath(const ActionIconSpec& spec)
{
    switch (spec.source) {
    case S::Standard:
        return QStringLiteral(":/shared-icons/")
             + QLatin1String(spec.fallback ? spec.fallback : spec.name);
    case S::Bundled:
        return QStringLiteral(":/icons/") + QLatin1String(spec.name);
    case S::Drawn:
        break;
    }
    return QString();
}

QIcon load(const ActionIconSpec& spec, const QPalette& palette)
{
    switch (spec.source) {
    case S::Standard:
        return QIcon::fromTheme(QLatin1String(spec.name), QIcon(resourcePath(spec)));
    case S::Bundled:
        return QIcon(resourcePath(spec));
    case S::Drawn:
        return drawnIcon(QLatin1String(spec.name), palette);
    }
    return QIcon();
}

} // namespace actionicons
