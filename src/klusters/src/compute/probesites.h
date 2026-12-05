/***************************************************************************
 * probesites.h
 *
 * Where each channel of a spike group sits on its probe: the probe, the
 * shank, the site and its (x, y) in µm, read from the session YAML `probes:`
 * section and each probe's `.probe` file (doc/ndmanager-plugins/formats/
 * probe.md).  The curation log writes it once per session, so the matrices
 * of its pair records (one column per channel) can be laid out on the probe.
 *
 * Unlike loadGroupChannelDepths (driftgeometry.h), a site's channel follows
 * the file's `channelMap.map` when there is one, and the shanks follow
 * `count_per_shank`.
 *
 * Copyright (C) 2026 neurosuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#ifndef PROBESITES_H
#define PROBESITES_H

#include <QList>
#include <QString>
#include <QVariant>
#include <QVariantMap>

namespace probesites {

/// One channel of the group, in the group's channel order.
struct ChannelSite {
    int    channel = -1;    ///< global ADC channel
    int    probeId = -1;    ///< the session's probeId, -1 = on no probe with a readable file
    int    shank   = -1;    ///< 0-based shank of that probe
    int    site    = -1;    ///< 0-based index into the file's sites.geometry
    double x = 0.0, y = 0.0;
    bool   known   = false; ///< x, y read from the file
};

/// One probe the group's channels lie on, as its file describes it.
struct ProbeInfo {
    int     id = -1;
    QString label, file, path, vendor, model, layout, plane;
    QString sha256;                 ///< of the .probe file read, hex
    QVariant content;               ///< the whole probeFile node, as JSON-ready maps and lists
    /// Every site of the probe, file order: absolute channel, shank, x, y (NaN when not given).
    QList<int> siteChannel, siteShank;
    QList<double> siteX, siteY;
    int     channelOffset = 0;
    int     nShanks = 0;
    double  shankSpacingUm = -1.0;  ///< < 0 = not given
    double  siteAreaUm2    = -1.0;
};

struct GroupSites {
    QList<ChannelSite> channels;
    QList<ProbeInfo>   probes;      ///< only those holding at least one channel of the group
    QString            error;       ///< why some or all channels have no site
    bool allKnown() const;
};

/** Sites of @p groupChannels (global ADC channels, the group's order) from the
 *  session YAML @p yamlPath.  Each probe holding one of them is copied whole
 *  (ProbeInfo::content and the resolved site lists), so the log stands alone.  A .probe file is found next to the session first,
 *  then under probeLibraryPath.  Never throws. */
GroupSites load(const QString& yamlPath, const QList<int>& groupChannels);

/** The JSON-ready form the curation log writes (see doc/klusters/README.md). */
QVariantMap toVariant(const GroupSites& g);

}  // namespace probesites

#endif // PROBESITES_H
