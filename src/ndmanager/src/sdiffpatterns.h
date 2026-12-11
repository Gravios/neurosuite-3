/*
 * sdiffpatterns.h — spatial difference patterns from a probe's geometry
 *
 * The "Diff pairs" column of the Spike Groups page (sdiffPairs in the session
 * file) holds one expression per channel of the group, over the group's
 * positions c0, c1, ... (the stderiv methods read it; see
 * doc/ndmanager-plugins/commands/spike-detection.md).  A pattern here is each
 * site minus the mean of its reference sites, and a Rule says which sites of
 * the group are a site's references by their distance from it in µm, as the
 * probe file places them.  So one rule serves shanks with any number of sites,
 * and a group that has lost channels.
 *
 * A probe file may carry its default rule (probeFile.sdiff;
 * doc/ndmanager-plugins/formats/probe.md).  The Probes page sets it, new
 * spike groups made for the probe get its pattern, and the Spike Groups
 * page's Diff pattern button applies it or one of the presets.
 * scripts/ndm_sdiffpattern.py is the same rule for ndm_setupgroups.
 *
 * copyright (C) 2026 neurosuite-3 contributors  GPL-3.0-or-later
 */
#ifndef SDIFFPATTERNS_H
#define SDIFFPATTERNS_H

#include <QList>
#include <QPointF>
#include <QString>

namespace sdiffpattern {

/** Which sites of a group are a site's references. */
struct Rule {
    bool   set     = false;  ///< false: no rule, so no pattern
    double minUm   = 0.0;    ///< at least this far away (0: any distance)
    double maxUm   = 0.0;    ///< at most this far away (0: no limit)
    int    nearest = 0;      ///< of those, only this many nearest (0: all)

    bool operator==(const Rule& o) const
    { return set == o.set && (!set || (minUm == o.minUm && maxUm == o.maxUm && nearest == o.nearest)); }
    /** False when every other site is a reference whatever the distances:
     *  the pattern then needs no site positions. */
    bool needsGeometry() const { return set && (minUm > 0 || maxUm > 0 || nearest > 0); }
};

struct Preset {
    QString id;      ///< "far", "others", "nearest", "skip"
    QString label;   ///< menu text
    QString tip;
    Rule    rule;
};

/** The rules offered in the menus, in menu order. */
QList<Preset> presets();

/** The rule a probe without one of its own is given when its default is
 *  asked for: the first preset (sites 40 µm or more away). */
Rule builtinDefault();

/** The rule in words: "sites 40 µm or more away". */
QString describe(const Rule& rule);

/** The reference sites of site @p i among @p positions (the group's sites,
 *  in channel order): indices, ascending. */
QList<int> references(const Rule& rule, int i, const QList<QPointF>& positions);

/** The group's sdiffPairs ("c0 - (c2 + c3)/2, c1 - c3, ..."); empty when the
 *  rule is not set, the group has fewer than two sites, or a site has no
 *  reference. */
QString generate(const Rule& rule, const QList<QPointF>& positions);

/** For a rule that needs no geometry: the pattern for @p nChannels sites. */
QString generateWithoutGeometry(const Rule& rule, int nChannels);

/** The lines of a .probe file's sdiff key for @p rule, indented two spaces
 *  (empty when the rule is not set). */
QString probeFileText(const Rule& rule);

}  // namespace sdiffpattern

#endif
