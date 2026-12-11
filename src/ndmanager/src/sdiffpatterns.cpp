/*
 * sdiffpatterns.cpp — see sdiffpatterns.h
 *
 * copyright (C) 2026 neurosuite-3 contributors  GPL-3.0-or-later
 */
#include "sdiffpatterns.h"

#include <QCoreApplication>
#include <QStringList>

#include <algorithm>

namespace sdiffpattern {

static QString tr(const char* text) { return QCoreApplication::translate("sdiffpattern", text); }

QList<Kind> kinds()
{
    return {
        { QStringLiteral("far"), tr("Sites two or more positions away"),
          tr("Each site minus the mean of every site of the group at least two positions from it "
             "(40 µm or more on a shank with 20 µm steps).  References far enough to hold little of "
             "the site's own spike.") },
        { QStringLiteral("others"), tr("All other sites"),
          tr("Each site minus the mean of all the other sites of the group.") },
        { QStringLiteral("second"), tr("Second neighbours"),
          tr("Each site minus the mean of the sites two positions before and after it: the "
             "neighbours in its own column on a staggered shank.  At an end of the group, the two "
             "nearest on the one side (c0 - (c2 + c4)/2).") },
        { QStringLiteral("nearest"), tr("Nearest neighbours"),
          tr("Each site minus the mean of the sites just before and after it.  At an end of the "
             "group, the two nearest on the one side (c0 - (c1 + c2)/2).  The references hold much "
             "of the site's own spike.") },
    };
}

// The sites `step` positions before and after i; where only one side has a
// site, the next one further on that side as well, so an end site has two
// references like the others.
static QList<int> stepReferences(int i, int n, int step)
{
    QList<int> refs;
    const int before = i - step, after = i + step;
    if (before >= 0) refs << before;
    if (after < n) refs << after;
    if (refs.size() == 1) {
        const int further = refs.first() < i ? i - 2 * step : i + 2 * step;
        if (further >= 0 && further < n) refs << further;
    }
    std::sort(refs.begin(), refs.end());
    return refs;
}

QList<int> references(const QString& id, int i, int nChannels)
{
    QList<int> refs;
    if (i < 0 || i >= nChannels) return refs;
    if (id == QLatin1String("nearest")) return stepReferences(i, nChannels, 1);
    if (id == QLatin1String("second")) return stepReferences(i, nChannels, 2);
    const bool far = id == QLatin1String("far");
    if (!far && id != QLatin1String("others")) return refs;
    for (int j = 0; j < nChannels; ++j)
        if (j != i && (!far || qAbs(j - i) >= 2)) refs << j;
    return refs;
}

QString generate(const QString& id, int nChannels)
{
    QStringList elements;
    for (int i = 0; i < nChannels; ++i) {
        const QList<int> refs = references(id, i, nChannels);
        if (refs.isEmpty()) return QString();
        QStringList names;
        for (int r : refs) names << QStringLiteral("c%1").arg(r);
        elements << (refs.size() == 1
            ? QStringLiteral("c%1 - %2").arg(i).arg(names.first())
            : QStringLiteral("c%1 - (%2)/%3").arg(i).arg(names.join(QStringLiteral(" + "))).arg(refs.size()));
    }
    return elements.join(QStringLiteral(", "));
}

}  // namespace sdiffpattern
