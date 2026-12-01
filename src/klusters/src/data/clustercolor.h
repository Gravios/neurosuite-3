// clustercolor.h — the colour Klusters gives a cluster id.
//
// Cluster 1 (noise) is grey; every other id has the hue 10 * ((7 * id) mod 36) degrees, at
// saturation 200 and value 255: a cluster keeps its colour across splits, merges and reloads, and
// consecutive ids are 70 degrees apart.  The one place the rule is written (it was spelt out at
// each place a cluster is made: open, split, merge, recluster, watershed, dip split, children).
//
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef KLUSTERS_CLUSTERCOLOR_H
#define KLUSTERS_CLUSTERCOLOR_H

#include <QColor>
#include <cmath>

/** The hue of cluster @p clusterId, in degrees (0..350 in steps of 10). */
inline int clusterHue(int clusterId)
{
    return static_cast<int>(std::fmod(static_cast<double>(clusterId) * 7.0, 36.0)) * 10;
}

/** Cluster @p clusterId's colour by its hue alone (the colour of a cluster made by an edit). */
inline QColor clusterHueColor(int clusterId)
{
    return QColor::fromHsv(clusterHue(clusterId), 200, 255);
}

/** The noise cluster's (1) grey. */
inline QColor noiseClusterColor()
{
    return QColor::fromHsv(0, 0, 220);
}

/** Cluster @p clusterId's colour when a clustering is opened: grey for 1, its hue otherwise. */
inline QColor defaultClusterColor(int clusterId)
{
    return clusterId == 1 ? noiseClusterColor() : clusterHueColor(clusterId);
}

#endif // KLUSTERS_CLUSTERCOLOR_H
