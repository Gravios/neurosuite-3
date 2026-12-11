/*
 * sdiffpatterns.cpp — see sdiffpatterns.h
 *
 * copyright (C) 2026 neurosuite-3 contributors  GPL-3.0-or-later
 */
#include "sdiffpatterns.h"

#include <QCoreApplication>
#include <QPair>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace sdiffpattern {

static QString tr(const char* text) { return QCoreApplication::translate("sdiffpattern", text); }

static const double kEps = 1e-6;       // µm; ndm_sdiffpattern.py uses the same

QList<Preset> presets()
{
    return {
        { QStringLiteral("far"), tr("Sites 40 µm or more away"),
          tr("Each site minus the mean of every site of its group at least 40 µm from it: references "
             "far enough to hold little of the site's own spike."),
          Rule{ true, 40.0, 0.0, 0 } },
        { QStringLiteral("others"), tr("All other sites"),
          tr("Each site minus the mean of all the other sites of its group.  Needs no site positions."),
          Rule{ true, 0.0, 0.0, 0 } },
        { QStringLiteral("skip"), tr("The two nearest sites 30 µm or more away"),
          tr("Each site minus the mean of the two nearest sites that are at least 30 µm from it: "
             "the immediate neighbours are passed over."),
          Rule{ true, 30.0, 0.0, 2 } },
        { QStringLiteral("nearest"), tr("The two nearest sites"),
          tr("Each site minus the mean of its two nearest sites.  They hold much of the site's own spike."),
          Rule{ true, 0.0, 0.0, 2 } },
    };
}

Rule builtinDefault()
{
    return presets().first().rule;
}

QString describe(const Rule& rule)
{
    if (!rule.set) return tr("no pattern");
    auto um = [](double v) { return QString::number(v, 'g', 6); };
    QString range;
    if (rule.minUm > 0 && rule.maxUm > 0) range = tr("%1 to %2 µm away").arg(um(rule.minUm), um(rule.maxUm));
    else if (rule.minUm > 0)              range = tr("%1 µm or more away").arg(um(rule.minUm));
    else if (rule.maxUm > 0)              range = tr("within %1 µm").arg(um(rule.maxUm));
    if (rule.nearest > 0)
        return range.isEmpty() ? tr("the %1 nearest sites").arg(rule.nearest)
                               : tr("the %1 nearest sites %2").arg(rule.nearest).arg(range);
    return range.isEmpty() ? tr("all other sites") : tr("sites %1").arg(range);
}

QList<int> references(const Rule& rule, int i, const QList<QPointF>& positions)
{
    QList<int> refs;
    if (!rule.set || i < 0 || i >= positions.size()) return refs;
    QList<QPair<double, int>> found;
    for (int j = 0; j < positions.size(); ++j) {
        if (j == i) continue;
        const double d = std::hypot(positions[j].x() - positions[i].x(), positions[j].y() - positions[i].y());
        if (rule.minUm > 0 && d < rule.minUm - kEps) continue;
        if (rule.maxUm > 0 && d > rule.maxUm + kEps) continue;
        found.append({ d, j });
    }
    if (rule.nearest > 0) {
        // nearest first; of two equally far, the lower site (distances are
        // compared in steps of kEps, as ndm_sdiffpattern.py does)
        std::stable_sort(found.begin(), found.end(), [](const QPair<double, int>& a, const QPair<double, int>& b) {
            const double qa = std::round(a.first / kEps), qb = std::round(b.first / kEps);
            return qa != qb ? qa < qb : a.second < b.second;
        });
        while (found.size() > rule.nearest) found.removeLast();
    }
    for (const auto& f : found) refs << f.second;
    std::sort(refs.begin(), refs.end());
    return refs;
}

QString generate(const Rule& rule, const QList<QPointF>& positions)
{
    if (!rule.set || positions.size() < 2) return QString();
    QStringList elements;
    for (int i = 0; i < positions.size(); ++i) {
        const QList<int> refs = references(rule, i, positions);
        if (refs.isEmpty()) return QString();
        QStringList names;
        for (int r : refs) names << QStringLiteral("c%1").arg(r);
        elements << (refs.size() == 1
            ? QStringLiteral("c%1 - %2").arg(i).arg(names.first())
            : QStringLiteral("c%1 - (%2)/%3").arg(i).arg(names.join(QStringLiteral(" + "))).arg(refs.size()));
    }
    return elements.join(QStringLiteral(", "));
}

QString generateWithoutGeometry(const Rule& rule, int nChannels)
{
    if (rule.needsGeometry()) return QString();
    QList<QPointF> positions;
    for (int i = 0; i < nChannels; ++i) positions << QPointF(0.0, i);
    return generate(rule, positions);
}

QString probeFileText(const Rule& rule)
{
    if (!rule.set) return QString();
    auto value = [](double v) { return v > 0 ? QString::number(v, 'g', 10) : QStringLiteral("null"); };
    return QStringLiteral("  sdiff:\n    minDistance_um: %1\n    maxDistance_um: %2\n    nearest: %3\n")
        .arg(value(rule.minUm), value(rule.maxUm), rule.nearest > 0 ? QString::number(rule.nearest) : QStringLiteral("null"));
}

}  // namespace sdiffpattern
