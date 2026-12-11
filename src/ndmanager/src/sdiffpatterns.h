/*
 * sdiffpatterns.h — ready-made spatial difference patterns for a spike group
 *
 * The "Diff pairs" column of the Spike Groups page (sdiffPairs in the session
 * file) holds one expression per channel of the group, over the group's
 * positions c0, c1, ... (the stderiv method reads it; see
 * doc/ndmanager-plugins/commands/spike-detection.md).  These are the patterns
 * the page's Diff pattern button offers: each site minus the mean of a set
 * of reference sites, the sets chosen by position in the group.
 *
 * copyright (C) 2026 neurosuite-3 contributors  GPL-3.0-or-later
 */
#ifndef SDIFFPATTERNS_H
#define SDIFFPATTERNS_H

#include <QList>
#include <QString>

namespace sdiffpattern {

struct Kind {
    QString id;      ///< "nearest", "second", "far", "others"
    QString label;   ///< menu text
    QString tip;     ///< what the references are
};

/** The patterns offered, in menu order. */
QList<Kind> kinds();

/** The reference positions of site @p i in a group of @p nChannels for the
 *  pattern @p id; empty when the pattern has none for that site. */
QList<int> references(const QString& id, int i, int nChannels);

/** The pattern @p id for a group of @p nChannels channels, as sdiffPairs
 *  expressions ("c0 - (c1 + c2)/2, c1 - (c0 + c2)/2, ..."); empty when the
 *  group is too small for it (a site would have no reference) or @p id is
 *  not a pattern. */
QString generate(const QString& id, int nChannels);

}  // namespace sdiffpattern

#endif
