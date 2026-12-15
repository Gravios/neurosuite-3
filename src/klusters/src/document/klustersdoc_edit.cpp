// klustersdoc_edit.cpp — KlustersDoc cluster-editing operations.
//
// Part of the klustersdoc.cpp decomposition: this translation unit implements the
// interactive cluster mutations of KlustersDoc — group/merge, move-spike-subset,
// delete (clusters / artifact / noise / spikes-to-cluster), and the new-cluster
// creation paths (createNewCluster(s) and their commit helpers).  Declarations
// remain in klustersdoc.h; mechanical relocation, no logic change.  Carries the
// same include preamble as klustersdoc.cpp so every symbol resolves identically.
//
#include <algorithm>
#include <functional>
#include <numeric>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cerrno>          // patch63 — saveDocument errno diagnostics
#include <cstring>         // patch63 — strerror
#include <vector>
#include <stdint.h>
#ifdef _OPENMP
#include <omp.h>            // CPU-fallback realign parallelisation
#endif
#include <QElapsedTimer>    // opt-in per-phase realign timing
#include <chrono>           // inter-cluster gap timestamp (steady_clock)
/***************************************************************************
                          klustersdoc.cpp  -  description
                             -------------------
    begin                : Mon Sep  8 12:06:21 EDT 2003
    copyright            : (C) 2003 by Lynn Hazan
    email                : lynn.hazan@myrealbox.com
 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

// include files for Qt
#include <QDir>
#include <QFile>
#include <QWidget>
#include <QStringList>
#include <QString>
#include <QTimer>
#include <QDateTime>
#include <QApplication>

#include <QList>

#include <QEvent>
#include <QMessageBox>
#include <QDebug>
#include <QAction>
#include <QUrl>
#include <QRegularExpression>
#include <QTextStream>

// application specific includes
#include "processwidget.h"
#include "clustercolor.h"
#include "klusters.h"
#include "klustersdoc.h"
#include "configuration.h"
#include "klustersview.h"
#include <neurosuite/core/watershed2d.hpp>
#include "clusterview.h"
#include "klustersdoc.h"
#include "clusterpalette.h"
#include "types.h"
#include "parameteryamlmodifier.h"
#include <neurosuite/core/dipsplit.hpp>
#include "parameteryamlreader.h"
#include "clusteruserinformation.h"

//C, C++ include files
//#define _LARGEFILE_SOURCE already defined in /usr/include/features.h
#define _FILE_OFFSET_BITS 64
#include <stdio.h>
#include <math.h>
#include <climits>


#include <neurosuite/core/neurofileio.h>  // variant-aware input resolution
#include <neurosuite/core/custody.hpp>     // shared chain-of-custody policy

int KlustersDoc::groupClusters(QList<int> clustersToGroup,KlustersView& activeView){
    // A reserved chunk cluster is never merged: a merge would take its spikes out
    // through something other than reclustering or a feature-space selection.
    if (leaveOutReserved(clustersToGroup, tr("Group")) > 0 && clustersToGroup.size() < 2)
        return -1;

    //Call data to group the clusters
    logBefore(CurationLogger::ActionType::GROUP, clustersToGroup);
    // The decision variables of a merge are PAIR statistics (cross-refractory
    // ratio, template cosine, time overlap); two single-cluster snapshots cannot
    // give them back.  One detail per pair, measured before the merge.
    if (curationLogger && curationLogger->isOpen() && logActionOpen) {
        // All pairs up to six clusters; above that each against the largest, as
        // mergeChildren (every pair carries its matrices, and 55 clusters are 1,485 pairs).
        const bool allPairs = clustersToGroup.size() <= 6;
        int largest = clustersToGroup.first(); long largestN = -1;
        for (int c : clustersToGroup) {
            const long n = static_cast<long>(parentData().nbOfSpikes(c));
            if (n > largestN) { largestN = n; largest = c; }
        }
        for (int i = 0; i < clustersToGroup.size(); ++i)
            for (int j = i + 1; j < clustersToGroup.size(); ++j) {
                if (!allPairs && clustersToGroup[i] != largest && clustersToGroup[j] != largest)
                    continue;
                QMap<QString, QVariant> d = parentData().pairEvidence(clustersToGroup[i], clustersToGroup[j], pairShapeSources());
                d.insert(QStringLiteral("detail"), QStringLiteral("pair"));
                d.insert(QStringLiteral("role"), QStringLiteral("merged"));
                d.insert(QStringLiteral("pairing"), allPairs ? QStringLiteral("all") : QStringLiteral("vs_largest"));
                d.insert(QStringLiteral("n_merged"), static_cast<int>(clustersToGroup.size()));
                // How long the pair was on screen before the merge, and whether the
                // Recommended-merges panel had selected it.
                d.insert(QStringLiteral("dwell_s"),
                         (QDateTime::currentMSecsSinceEpoch() - consideredSinceMs) / 1000.0);
                {
                    QList<int> sorted = clustersToGroup; std::sort(sorted.begin(), sorted.end());
                    d.insert(QStringLiteral("recommended"), sorted == recommendedSel);
                    d.insert(QStringLiteral("selection_matches"), !consideredChildLayer && sorted == consideredSel);
                }
                curationLogger->recordActionDetails(d);
            }
    }
    consideredActed = true;      // the comparison on screen became this merge

    // Supersede in-flight view jobs, without waiting (epoch-snapshot
    // step 6b).  Jobs read the epoch snapshot they captured, so the
    // build-and-swap below cannot tear under them; the bump stops doomed
    // work at its next check and fences its late events behind the
    // generation guards.  The blocking quiesce this replaced — the guard
    // against the historical torn-read segfault on grouping — remains only
    // where the shared mutable data the snapshots do not cover is written
    // (.spk/.fet: the realign paths, klustersdoc_realign)
    // before their in-place Data mutations; group was the one mutating primitive
    // that omitted it.
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();

    // PARENT-layer edit: group() merges parent clusters; the child layer follows
    // through the hierarchy refresh below, it is not the thing being merged.
    idsBelongTo(parentData(), clustersToGroup, "groupClusters");
    // The rows the merge puts under its largest cluster, for the automatic realign
    // (takeMergeParts): read before the merge, while the clusters are still apart.
    MergePart part;
    {
        std::vector<std::vector<int64_t>> rowsOf;
        size_t largest = 0;
        for (int id : clustersToGroup) {
            std::vector<int64_t> rows;
            SortableTable t;
            if (parentData().spikePositions(id, t)) {
                rows.resize(static_cast<size_t>(t.nbOfColumns()));
                for (size_t i = 0; i < rows.size(); ++i)
                    rows[i] = static_cast<int64_t>(t(1, static_cast<dataType>(i + 1))) - 1;
            }
            part.mergedSize += static_cast<qint64>(rows.size());
            rowsOf.push_back(std::move(rows));
            if (rowsOf.back().size() > rowsOf[largest].size()) largest = rowsOf.size() - 1;   // the first, on a tie
        }
        for (size_t k = 0; k < rowsOf.size(); ++k)
            if (k != largest) part.rows.insert(part.rows.end(), rowsOf[k].begin(), rowsOf[k].end());
    }
    // dataType, not float: a float is exact only to 2^24 (the reserved ids sit at its top).
    const dataType newClusterId = parentData().groupClusters(clustersToGroup);
    int newClusterIdint = static_cast<int>(newClusterId);
    if (!part.rows.empty()) mergeParts.insert(newClusterIdint, std::move(part));

    //Prepare the undo
    prepareUndo(newClusterIdint,clustersToGroup);

    //Add the cluster in clusterColors.
    clusterColorList->append(newClusterIdint,clusterHueColor(newClusterIdint));

    //Remove the clusters which were grouped
    QList<int>::iterator clustersToRemove;
    QList<int>::iterator clustersToRemoveEnd(clustersToGroup.end());
    for (clustersToRemove = clustersToGroup.begin(); clustersToRemove != clustersToRemoveEnd; ++clustersToRemove ){
        clusterColorList->remove(*clustersToRemove);
    }

    //Notify all the views of the modification

    for (KlustersView* view : *viewList) {
        const bool isActive = (view == &activeView);
        view->groupedClustersUpdate(clustersToGroup, newClusterIdint, isActive);
        view->updateTraceView(electrodeGroupID, clusterColorList, isActive);
    }

    //Notify the errorMatrixView of the modification
    emit clustersGrouped(clustersToGroup,newClusterIdint);
    updateSimilarityMatrices();   // recompute open error/template/residual matrices

    //Reset the color status in clusterColors if need it
    if(clusterColorList->isColorChanged())
        clusterColorList->resetAllColorStatus();

    //Ask the active view to take the modification into account immediately
    activeView.showAllWidgets();

    //Update the palette of cluster
    QList<int> clustersToShow;
    clustersToShow.append(newClusterIdint);
    refreshActivePalette(clustersToShow);
    // Re-select the merge output after the deferred post-op.  autoPostMerge's
    // realign/renumber pass rebuilds the palette and clears this op-time
    // selection, and applyPendingParentSelection() -- the guaranteed final step
    // -- no-ops on an empty pending set.  Recording the produced parent as the
    // pending selection makes it the landing selection, translated through any
    // renumber (parent scope only, mirroring the delete / split / merge-parent ops).
    if (!childScopeActive) setPendingParentSelection(clustersToShow);
    logAfter(clustersToShow);
    return newClusterIdint;
}


bool KlustersDoc::scopeTraceEnabled()
{
    static const bool on = qEnvironmentVariableIsSet("NS3_TRACE_SCOPE");
    return on;
}

QString KlustersDoc::layerTagsFor(const QList<int>& ids) const
{
    QStringList out;
    for (int id : ids) {
        const bool p = clusteringData && clusteringData->hasCluster(id);
        const bool c = childData && childData->hasCluster(id);
        out << QStringLiteral("%1=%2").arg(id).arg(
                   p && c ? QStringLiteral("PC")
                 : p      ? QStringLiteral("P")
                 : c      ? QStringLiteral("C")
                          : QStringLiteral("-"));
    }
    return out.join(QLatin1Char(' '));
}

QHash<int, KlustersDoc::MergePart> KlustersDoc::takeMergeParts()
{
    QHash<int, MergePart> out;
    out.swap(mergeParts);
    return out;
}

void KlustersDoc::setRealignParts(QHash<int, std::vector<int64_t>> parts)
{
    QMutexLocker lk(&realignPartsMutex);
    realignParts = std::move(parts);
}

qint64 KlustersDoc::parentClusterSize(int clusterId) const
{
    return clusteringData ? static_cast<qint64>(parentData().nbOfSpikes(static_cast<dataType>(clusterId))) : 0;
}

void KlustersDoc::noteModifiedParent(int clusterId)
{
    // The suspect line.  This set feeds the post-edit realign, which is a
    // PARENT-layer operation whose completion lands the selection in the parent
    // palette -- so a child id arriving here is how a child-layer edit could end
    // up flipping the view to parent scope.  childScopeActive is logged beside
    // it because the guards on the callers test that flag, while the builders
    // branch on which layer they actually edited: if those two ever disagree,
    // this is where it shows.
    if (scopeTraceEnabled())
        qDebug().noquote() << QStringLiteral("[scope] noteModifiedParent %1  childScopeActive=%2")
                              .arg(layerTagsFor(QList<int>{clusterId}))
                              .arg(childScopeActive ? "true" : "false");
    if (clusterId > 1 && !modifiedParents.contains(clusterId))
        modifiedParents.append(clusterId);
}

void KlustersDoc::noteModifiedChild(int childId)
{
    if (childId > 1 && !modifiedChildren.contains(childId))
        modifiedChildren.append(childId);
}

QList<int> KlustersDoc::takeModifiedChildren()
{
    QList<int> out = modifiedChildren;
    modifiedChildren.clear();
    return out;
}

qint64 KlustersDoc::childClusterSize(int childId) const
{
    if (!childData || !childToParent.contains(childId)) return 0;
    return static_cast<qint64>(childData->nbOfSpikes(static_cast<dataType>(childId)));
}

QList<int> KlustersDoc::takeModifiedParents()
{
    if (scopeTraceEnabled() && !modifiedParents.isEmpty())
        qDebug().noquote() << QStringLiteral("[scope] takeModifiedParents -> %1")
                              .arg(layerTagsFor(modifiedParents));
    QList<int> out = modifiedParents;
    modifiedParents.clear();
    return out;
}

// ---------------------------------------------------------------------------
// KlustersDoc::neighbourAfterRemoval
//
// The cluster a post-delete selection should land on: the nearest SURVIVING
// cluster above the lowest removed id, or the nearest below it when the removal
// was at the end of the id-ordered palette.  Reserve ids (0 artifact, 1 noise)
// are never returned -- they are where deleted spikes go, so landing there is
// the behaviour this exists to avoid.  Returns -1 when nothing real survives.
//
// Reads the ACTIVE layer, so it answers for children in child scope and parents
// otherwise; the caller decides which palette to apply it to.
// ---------------------------------------------------------------------------
int KlustersDoc::neighbourAfterRemoval(const QList<int>& removed) const
{
    if (removed.isEmpty()) return -1;

    int anchorId = -1;
    for (int r : removed)
        if (anchorId < 0 || r < anchorId) anchorId = r;

    QList<int> survivors;
    for (dataType c : data().clusterIds()) {
        const int id = static_cast<int>(c);
        if (id <= 1) continue;                 // reserve bins are never a landing spot
        if (removed.contains(id)) continue;    // may still be listed mid-edit
        survivors.append(id);
    }
    if (survivors.isEmpty()) return -1;
    std::sort(survivors.begin(), survivors.end());

    for (int id : survivors)                   // nearest above
        if (id > anchorId) return id;
    return survivors.last();                   // nothing above: nearest below
}

void KlustersDoc::setPendingParentSelection(const QList<int>& parents)
{
    // Only ids that hold spikes NOW.  A source the edit emptied (a multi-lasso
    // whose remainder was carved out, a basin split that consumed its cluster) is
    // gone, and the renumber that follows hands its number to the next cluster
    // up: parked, it rode through renumberPendingParentSelection untouched -- no
    // old id to translate -- and the landing then selected that neighbour along
    // with the pieces.  "The landing drops anything emptied" was true only when
    // nothing was renumbered in between.
    pendingParentSelection.clear();
    for (int f : parents)
        if (f > 1 && !pendingParentSelection.contains(f) && clusterHasMembers(f))
            pendingParentSelection.append(f);   // keep order; first stays primary
    if (scopeTraceEnabled())
        qDebug().noquote() << QStringLiteral("[scope] setPendingParentSelection asked=%1 kept=%2 childScope=%3")
                              .arg(layerTagsFor(parents), layerTagsFor(pendingParentSelection),
                                   childScopeActive ? QStringLiteral("true") : QStringLiteral("false"));
}

QList<int> KlustersDoc::takePendingParentSelection()
{
    QList<int> out = pendingParentSelection;
    pendingParentSelection.clear();
    return out;
}

void KlustersDoc::renumberPendingParentSelection(const QMap<int,int>& oldNew)
{
    // The pending landing AND the parents queued for the post-edit realign ride
    // every rename -- the full compaction and a partial one (renumber-to-end, a
    // sort) alike.  A partial rename between an edit and its deferred post-op
    // chain left both on the OLD ids: the realign then aligned whichever parents
    // had inherited those numbers, and the landing selected them -- "a
    // neighbouring cluster added to the selection after a split" in a
    // super-sampled session, where the chain is long enough for a T to land in it.
    for (int& id : pendingParentSelection)
        if (oldNew.contains(id)) id = oldNew.value(id);
    for (int& id : modifiedParents)
        if (oldNew.contains(id)) id = oldNew.value(id);
    // a rename may make two entries equal: keep each once, order kept
    auto dedup = [](QList<int>& l) {
        QList<int> out;
        for (int id : l) if (!out.contains(id)) out.append(id);
        l = out;
    };
    dedup(pendingParentSelection);
    dedup(modifiedParents);
}

void KlustersDoc::renumberHeldScopeParents(const QMap<int,int>& oldNew)
{
    // Same translation as the pending selection above, for the held scope: ids
    // absent from a partial map keep their value.  Translate ONLY -- deliberately
    // no resolveMatrixScope() here.  Both call sites run BEFORE
    // rebuildHierarchyFromData() re-derives the hierarchy maps; resolving
    // against the pre-rebuild maps would hold a transiently wrong answer and
    // emit a second deferred recompute of all four matrices.  The rebuild that
    // follows at each site is the one resolve, from consistent maps.
    if (curatedParentId >= 0 && oldNew.contains(curatedParentId))
        curatedParentId = oldNew.value(curatedParentId);
    for (int& p : curatedParents)
        if (oldNew.contains(p)) p = oldNew.value(p);
}

void KlustersDoc::moveSpikeSubsetToCluster(int fromCluster,
                                            const QVector<int>& spkFileIndices,
                                            int toCluster,
                                            KlustersView& activeView)
{
    if (spkFileIndices.isEmpty()) return;

    // A reserved chunk cluster gains no spikes, and loses them only through
    // reclustering and the feature-space selections -- none of which comes here.
    QList<int> ends{ fromCluster, toCluster };
    if (leaveOutReserved(ends, tr("Move spikes")) > 0) return;

    logBefore(CurationLogger::ActionType::MOVE_SPIKES,
              QList<int>{ fromCluster, toCluster });
    // A move is a partial merge: the pair it joins, measured before it.
    logPairShape(parentData(), fromCluster, toCluster, QStringLiteral("move_from_vs_to"),
                 QStringLiteral("move_spikes"), false,
                 { { QStringLiteral("n_moved"), static_cast<int>(spkFileIndices.size()) } });

    // Convert 0-based .spk indices to 1-based feature-row indices.
    QSet<dataType> featureRowSet;
    featureRowSet.reserve(spkFileIndices.size());
    for (int idx : spkFileIndices)
        featureRowSet.insert(static_cast<dataType>(idx + 1));

    QList<int> fromClusters, emptiedClusters;
    // Supersede in-flight view jobs, without waiting: they read their
    // captured epoch snapshot, so the swap cannot tear under them (see
    // groupClusters; epoch-snapshot step 6b).
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();
    // PARENT-layer edit by design -- see the header: children are moved by
    // re-cutting the child layer afterwards, never by naming child ids here.
    idsBelongTo(parentData(), QList<int>{ fromCluster }, "moveSpikeSubsetToCluster");
    parentData().moveSpikeSubset(fromCluster, featureRowSet,
                                     toCluster, fromClusters, emptiedClusters);

    if (fromClusters.isEmpty()) {
        activeView.showAllWidgets();
        return;
    }

    QList<int> updatedClusters = {fromCluster, toCluster};

    // Ensure cluster 1 (noise) has its grey colour when first receiving spikes,
    // and cluster 0 (artifact) its red -- dropChildrenToBin reaches here with
    // either bin, and a bin without a colour entry is missing from the palette.
    if (toCluster == 1 && !clusterColorList->contains(1)) {
        const QColor grey = noiseClusterColor();
        if (clusterColorList->contains(0)) clusterColorList->insert(1, grey, 1);
        else                               clusterColorList->insert(1, grey, 0);
    }
    if (toCluster == 0 && !clusterColorList->contains(0))
        clusterColorList->insert(0, QColor(Qt::red), 0);     // cluster 0 is always red

    prepareUndo(updatedClusters, emptiedClusters, true);

    // Re-cut before any observer is told about the move: everything below --
    // per-view removal, removeSpikesFromClusters, updateSimilarityMatrices,
    // showAllWidgets, the palette rebuild -- runs synchronously on direct
    // connections, so repairing afterwards means each of them sees a layer whose
    // children straddle, and the repair's own childData mutation then invalidates the
    // caches they just rebuilt.
    // Guarded by an actual straddle rather than applied unconditionally, because
    // the hierarchy operations (promoteChildren / mergeChildren
    // / dropChildToNoise) reach this same function to move WHOLE children: they break
    // nothing, they do their own rebuildHierarchyFromData(), and repairNesting() would
    // additionally clear the child undo/redo history out from under them.  Moving a
    // whole child leaves no remainder, so the check below is false for them and this
    // block is a no-op -- their behaviour is unchanged.
    //
    // The guard used to require BOTH ends to be real parents (`> 1`), which excluded
    // exactly the moves that produce the straddle class repairNesting could not repair
    // until this series fixed it: sending part of a parent to noise, or pulling part
    // of noise back into a parent.  Those are ordinary curation gestures, they clip
    // children just as a parent-to-parent move does, and the reserve bins are parents like
    // any other as far as the nesting invariant is concerned (a child still has to
    // have exactly one owner, and .clp can only record one).  The straddle probe
    // below is what keeps the whole-child hierarchy ops out, so the id test only has
    // to exclude the degenerate self-move.
    if (childData && fromCluster != toCluster) {
        const QVector<dataType> cluByRow   = clusteringData->labelByFeatureRow();
        const QVector<dataType> childByRow = childData->labelByFeatureRow();
        const int n = qMin(cluByRow.size(), childByRow.size());
        // Atoms that contributed spikes to the move.  Atom 0 / child 1 are the
        // reserve children: they are the self children of the artifact and noise
        // parents, so a spike carrying one is already correctly covered wherever it
        // lands in a reserve bin, and collapseToSelfChildren re-cuts them when it
        // does not.  Excluding them here keeps the probe cheap without missing a
        // straddle: any child that can straddle a REAL parent has id > 1.
        QSet<int> movedChildren;
        for (dataType r : featureRowSet)
            if (r >= 1 && static_cast<int>(r) < n && childByRow[static_cast<int>(r)] > 1)
                movedChildren.insert(static_cast<int>(childByRow[static_cast<int>(r)]));
        bool straddles = false;
        for (int r = 1; r < n && !straddles; ++r)
            if (static_cast<int>(cluByRow[r]) == fromCluster
                    && movedChildren.contains(static_cast<int>(childByRow[r])))
                straddles = true;      // a contributing child still has spikes in the source
        if (straddles)
            repairNesting();              // plurality-home re-cut + maps + hierarchyChanged
    }

    QList<int> clustersToShow = {fromCluster, toCluster};
    for (int cid : emptiedClusters) {
        clusterColorList->remove(cid);
        clustersToShow.removeAll(cid);
    }

    for (int i = 0; i < viewList->count(); ++i) {
        KlustersView* v = viewList->at(i);
        const bool isActive = (v == &activeView);
        v->removeSpikesFromClustersInView(fromClusters, toCluster, emptiedClusters, isActive);
        v->updateTraceView(electrodeGroupID, clusterColorList, isActive);
    }

    emit removeSpikesFromClusters(fromClusters, toCluster, emptiedClusters);
    // This always mutates the parent (clusteringData), so from/to are parents: mark
    // them for the post-edit auto-realign (noise/artifact and emptied ids are
    // filtered out downstream by id>1 + clusterHasMembers).
    noteModifiedParent(fromCluster);
    noteModifiedParent(toCluster);
    updateSimilarityMatrices();   // recompute open error/template/residual matrices

    if (clusterColorList->isColorChanged())
        clusterColorList->resetAllColorStatus();

    activeView.showAllWidgets();
    refreshActivePalette(clustersToShow);
    // Land the post-op selection on the move's output parents (surviving source
    // + destination) so the deferred realign/renumber refresh cannot leave them
    // deselected; applyPendingParentSelection() translates it through any renumber.
    if (!childScopeActive) setPendingParentSelection(clustersToShow);
    logAfter(clustersToShow);

    // ── Hierarchical sessions: re-cut children this move left straddling ──────────
    // This is the one parent-layer edit that moves an ARBITRARY SUBSET of a
    // parent's spikes to another parent, and the .clc child layer is not touched by
    // it.  So a child wholly inside `fromCluster` whose spikes were only PARTLY
    // selected now spans two real parents, breaking the nesting invariant (every
    // child owned by exactly one parent -- hierarchical-clustering.md).  The polygon
    // split (createNewCluster/createNewClusters) and the parent recluster already
    // call repairNesting() for exactly this reason; this path was the gap, and it is
    // how a curated g5 triple ended up with children spanning two parents on disk:
    // TemplateMatrixView::onApplyClicked() moves every spike scoring above the
    // similarity threshold into the target parent and leaves the sub-threshold
    // remainder -- a handful of spikes -- behind in the source.
    //
}


void KlustersDoc::deleteClusters(QList<int> clustersToDelete,KlustersView& activeView,int clusterId){
    // Child scope: the ids are ATOMS, and a delete is a RECLASSIFICATION -- the
    // children' spikes leave their parent for the bin and keep their child id
    // (hierarchical-clustering.md).  dropChildrenToBin is that operation, with its
    // gesture, its parent-layer undo and its sibling / next-parent landing.  This
    // function used to carry its own child branch, which ran
    // childData->moveClustersToNoise on the child ids: that relabelled the children to
    // child id 1 INSIDE their real parent -- an "child 1" that is not the noise bin
    // -- and left every spike where it was in the parent layer, which is not a
    // delete in either layer.  The UI no longer reaches it (slotDeleteSelected
    // routes child deletes to dropChildrenToBin directly, and the parent delete
    // forces the parent scope), so a caller landing here in child scope is a
    // programming slip; delegating keeps it a correct one.
    if (childScopeActive && childData) {
        dropChildrenToBin(clustersToDelete, clusterId, activeView);
        return;
    }

    // A reserved chunk cluster is not deleted: only reclustering and the
    // feature-space selections take spikes out of it.
    leaveOutReserved(clustersToDelete, tr("Delete"));
    if (clustersToDelete.isEmpty()) return;

    // Log before the spikes move so we capture the source cluster characteristics.
    logBefore(clusterId == 1 ? CurationLogger::ActionType::DELETE_NOISE
                              : CurationLogger::ActionType::DELETE_ARTEFACT,
              clustersToDelete);

    // Supersede in-flight view jobs, without waiting: they read their
    // captured epoch snapshot, so the swap cannot tear under them (see
    // groupClusters; epoch-snapshot step 6b).
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();


    // Child-primary: a delete is a RECLASSIFICATION -- the parent goes to the bin
    // and every child of it goes with it (the child scope's form is dropChildrenToBin).
    QList<int> modifiedcluster;
    modifiedcluster.append(clusterId);

    //If only one cluster has been deleted, the following cluster on the list, if any, will be selected.
    //Find that following cluster.
    int clusterToSelect;
    bool existNextCluster = false;
    if(clustersToDelete.size() == 1){
        int clusterToDelete =  clustersToDelete[0];
        bool previous = false;
        QList<dataType> clusters = parentData().clusterIds();
        QList<dataType>::iterator clustersIterator;
        for(clustersIterator = clusters.begin(); clustersIterator != clusters.end(); ++clustersIterator){
            if(previous){
                clusterToSelect = static_cast<int>(*clustersIterator);
                existNextCluster = true;
                break;
            }
            if(*clustersIterator == clusterToDelete) previous = true;
        }
    }

    //case where the clusters are moved to the cluster 0 (artifact)
    if(clusterId == 0){
        // Parent scope by construction (the child scope delegated above), so
        // data() is clusteringData.
        data().moveClustersToArtifact(clustersToDelete);
        //Update clusterColors, add cluster 0 if need it
        if(!clusterColorList->contains(0)){
            //Prepare the undo
            prepareUndo(0,modifiedcluster,clustersToDelete);
            QColor color(Qt::red); //Cluster 01 is always red
            clusterColorList->insert(static_cast<int>(0),color,0);
        }
        else
            //Prepare the undo
            prepareUndo(modifiedcluster,clustersToDelete);
    }
    //case where the clusters are moved to the cluster 1 (noise)
    if(clusterId == 1){
        data().moveClustersToNoise(clustersToDelete);
        //Update clusterColors, add cluster 1 if need it
        if(!clusterColorList->contains(1)){
            //Prepare the undo
            prepareUndo(1,modifiedcluster,clustersToDelete);
            const QColor color = noiseClusterColor();   //Cluster 1 is always gray
            if(clusterColorList->contains(0)) clusterColorList->insert(static_cast<int>(1),color,1);
            else clusterColorList->insert(static_cast<int>(1),color,0);
        }
        else
            //Prepare the undo
            prepareUndo(modifiedcluster,clustersToDelete);
    }

    //Update clusterColors,remove the clusters which were deleted
    QList<int>::iterator clustersToRemove;
    for (clustersToRemove = clustersToDelete.begin(); clustersToRemove != clustersToDelete.end(); ++clustersToRemove ){
        if(*clustersToRemove == clusterId) continue;
        clusterColorList->remove(*clustersToRemove);
    }

    //Notify all the views of the modification

    for (KlustersView* view : *viewList) {
        const bool isActive = (view == &activeView);
            view->clustersDeletionUpdate(clustersToDelete,clusterId, isActive);
            view->updateTraceView(electrodeGroupID, clusterColorList, isActive);
    }

    //Notify the errorMatrixView of the modification
    emit clustersDeleted(clustersToDelete,clusterId);
    // The destination parent that absorbed the spikes changed membership.
    noteModifiedParent(clusterId);

    // Land the selection on a NEIGHBOUR of what was deleted, not on the
    // destination bin.
    //
    // The destination is noise or artifact.  Selecting it after a delete drags the
    // palette to the top of the list and puts the user inside the bin they were
    // throwing things into -- so the next gesture starts from the wrong place, and
    // on a long list they have to scroll back to where they were working.  What
    // they want to look at next is whatever sat beside the cluster that just went
    // away.
    //
    // Neighbour means the nearest survivor ABOVE the lowest deleted id, falling back
    // to the nearest below when the deletion was at the end of the list, since the
    // palette is id-ordered.  Reserve ids are never a neighbour: landing on 0 or 1
    // is the same problem as landing on the destination.
    {
        const int land = neighbourAfterRemoval(clustersToDelete);
        if (land > 1) setPendingParentSelection({land});
        // No survivor above 1 means everything real is gone; leave the selection
        // alone rather than forcing it into a reserve bin.
    }
    updateSimilarityMatrices();   // recompute open error/template/residual matrices

    //Reset the color status in clusterColors if need it
    if(clusterColorList->isColorChanged()) clusterColorList->resetAllColorStatus();

    //Ask the active view to take the modification into account immediately
    activeView.showAllWidgets();

    //Update the palette of cluster
    clusterPalette.updateClusterList();

    //If only one cluster has been deleted, select the following cluster on the list if any.
    if(existNextCluster){
        QList<int> clusters;
        clusters.append(clusterToSelect);

        //Update the cluster palette
        clusterPalette.selectItems(clusters);
        activeView.shownClustersUpdate(clusters);

        //update the TraceView if any
        activeView.updateTraceView(electrodeGroupID,clusterColorList,true);
    }
    // Log the resulting state of the destination cluster (noise=1, artifact=0).
    logAfter(QList<int>{ clusterId });

    // Hierarchical mode: deleting WHOLE parents cannot break the nesting invariant --
    // every child inside a deleted parent moves with it, so each still has exactly one
    // owner -- and that is why this path needs no repairNesting().  But the derived maps
    // still name the deleted parents as parents.  (The save used to write the .clp
    // straight out of childToParent, so a stale map reached the disk, mapping children to
    // parents that no longer exist; prepareSave now derives the .clp from the per-spike
    // layers, but the maps still drive the child palette and the scoped views.)
    // Re-derive them (cheap, no re-cut, and it leaves the child undo history alone,
    // which repairNesting would not).
    if (childData) {
        rebuildHierarchyFromData();
        emit hierarchyChanged();
    }
}

void KlustersDoc::deleteArtifact(const SpikeSelection& selection,const QList <int>& clustersOfOrigin){
    QList<int> logIds(clustersOfOrigin.begin(), clustersOfOrigin.end());
    if (childScopeActive && childData) {
        // The lasso ran over CHILD clusters, but the mutation below lands on
        // clusteringData -- the spikes leave their PARENTS -- so snapshot
        // those.  Reserve/unmapped ids keep their own numeral (the reserve
        // parents share it).
        QList<int> parents;
        for (int c : logIds) {
            int p = parentOfChild(c);
            if (p < 0) p = c;
            if (!parents.contains(p)) parents.append(p);
        }
        logIds = parents;
    }
    logBefore(CurationLogger::ActionType::DELETE_REGION_ARTEFACT, logIds);
    // The after-snapshots are taken inside deleteSpikesFromClusters, which
    // knows the surviving sources (fromClusters) this wrapper never sees.
    deleteSpikesFromClusters(0,selection,clustersOfOrigin);
}


void KlustersDoc::deleteNoise(const SpikeSelection& selection,const QList <int>& clustersOfOrigin){
    QList<int> logIds(clustersOfOrigin.begin(), clustersOfOrigin.end());
    if (childScopeActive && childData) {
        // See deleteArtifact: snapshot the parents the child lasso strips.
        QList<int> parents;
        for (int c : logIds) {
            int p = parentOfChild(c);
            if (p < 0) p = c;
            if (!parents.contains(p)) parents.append(p);
        }
        logIds = parents;
    }
    logBefore(CurationLogger::ActionType::DELETE_REGION_NOISE, logIds);
    // After-snapshots inside deleteSpikesFromClusters -- see deleteArtifact.
    deleteSpikesFromClusters(1,selection,clustersOfOrigin);
}

void KlustersDoc::deleteSpikesFromClusters(int destination, const SpikeSelection& selection,const QList <int>& clustersOfOrigin){
    //list which will contain the clusters really having spikes in the region of selection.
    QList <int> fromClusters;
    //list which will contain the clusters which became empty because all their spikes were in the region of selection.
    QList <int> emptyClusters;
    QList<int> clustersToShow(clustersOfOrigin);

    // ── Child scope: translate the request into the parent layer ──────────
    // This is a PARENT-layer edit by design -- the reserve bins, the colours,
    // the palette and the undo below are all the parent clustering's, and the
    // child layer follows through repairNesting().  But clustersOfOrigin holds
    // ATOM ids while the child palette is driving, and they were handed
    // straight to a scan of clusteringData: the scan then walked whichever
    // PARENT clusters happened to carry those numbers.  Two id spaces, one
    // call, no error -- the user's spikes mostly went untouched while
    // unrelated parents were cut.  (createNewCluster, three functions away,
    // routes through data() and has a child branch; this one never did.)
    //
    // Resolve the request into the exact spikes instead: rows that are in the
    // shown children AND in the selection, named by row so the parent scan
    // cannot over-capture.  Translating the children to their parents and
    // scanning those would ALSO cut spikes of the same parent that belong to
    // children the user cannot see, which is not what was drawn.
    QList<int> originClusters(clustersOfOrigin);
    SpikeSelection effectiveSelection(selection);
    if (childScopeActive && childData) {
        const QVector<dataType> childByRow   = childClusterData().labelByFeatureRow();
        const QVector<dataType> parentByRow = parentData().labelByFeatureRow();
        const QSet<int> shownChildren(clustersOfOrigin.begin(), clustersOfOrigin.end());
        const int n = qMin(childByRow.size(), parentByRow.size());
        QSet<dataType> rows;
        QList<int> parents;
        for (dataType r = 1; r < n; ++r) {
            if (!shownChildren.contains(static_cast<int>(childByRow.at(static_cast<int>(r)))))
                continue;
            // Features are the same table in both layers; ask the parent
            // layer so the test matches the scan that follows.
            if (!parentData().selectionContains(selection, r))
                continue;
            rows.insert(r);
            const int p = static_cast<int>(parentByRow.at(static_cast<int>(r)));
            if (!parents.contains(p))
                parents.append(p);
        }
        if (rows.isEmpty()) {
            // Nothing of the shown children was inside the selection.  Report it
            // exactly as the parent path does, and still close the log action.
            if (KlustersView* av = app()->activeView()) {
                av->selectionIsEmpty();
                av->showAllWidgets();
            }
            logAfter(QList<int>{ destination });
            return;
        }
        effectiveSelection = SpikeSelection(rows);
        originClusters     = parents;
    }

    // Supersede in-flight view jobs, without waiting: they read their
    // captured epoch snapshot, so the swap cannot tear under them (see
    // groupClusters; epoch-snapshot step 6b).
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();
    // PARENT-layer edit; in child scope originClusters was translated above
    // from the shown children to the parents those spikes are actually in.
    idsBelongTo(parentData(), originClusters, "deleteSpikesFromClusters");
    parentData().deleteSpikesFromClusters(effectiveSelection,originClusters,destination,fromClusters,emptyClusters);

    //Get the active view.
    KlustersView* activeView = app()->activeView();

    //check if any spikes have been selected
    if(fromClusters.isEmpty()){
        activeView->selectionIsEmpty();
        activeView->showAllWidgets();
    }
    else{
        QList<int> updatedClusters = QList<int>(fromClusters);
        updatedClusters.append(destination);

        //Update clusterColors, add cluster 1 if need it
        if(destination == 1 && !clusterColorList->contains(1)){
            //Prepare the undo
            prepareUndo(1,updatedClusters,emptyClusters,true);
            const QColor color = noiseClusterColor();   //Cluster 1 is always gray
            if(clusterColorList->contains(0)) clusterColorList->insert(static_cast<int>(1),color,1);
            else clusterColorList->insert(static_cast<int>(1),color,0);
        }
        //Update clusterColors, add cluster 0 if need it
        else if(destination == 0 && !clusterColorList->contains(0)){
            //Prepare the undo
            prepareUndo(0,updatedClusters,emptyClusters,true);
            QColor color(Qt::red); //Cluster 01 is always red
            clusterColorList->insert(static_cast<int>(0),color,0);
        }
        else
            //Prepare the undo
            prepareUndo(updatedClusters,emptyClusters,true);

        //Remove all the empty clusters from clusterColors and clustersToShow
        if(!emptyClusters.isEmpty()){
            QList<int>::iterator clustersToRemove;
            for (clustersToRemove = emptyClusters.begin(); clustersToRemove != emptyClusters.end(); ++clustersToRemove ){
                clusterColorList->remove(*clustersToRemove);
                // emptyClusters are PARENT ids.  In child scope clustersToShow
                // holds child ids, so removing by value there would drop
                // whichever child happens to share an emptied parent's number.
                if (!childScopeActive)
                    clustersToShow.removeAll(*clustersToRemove);
            }
        }

        // Hierarchical mode: this moves an ARBITRARY SUBSET out of one or more source
        // parents into a reserve bin, and never touches the .clc child layer -- so any
        // child the region only partly covers is left spanning its source parent and the
        // reserve bin.  This is how ordinary curation -- lasso the bad spikes, send
        // them to noise -- accumulates straddlers.
        //
        // Re-cut HERE, immediately after the parent mutation and before anything is
        // told about it.  Everything below is an observer -- the per-view removal,
        // removeSpikesFromClusters, updateSimilarityMatrices, showAllWidgets, the
        // palette rebuild, spikesDeleted -- and Qt delivers direct connections
        // synchronously, so repairing afterwards means each of them runs against a
        // layer whose children straddle.  updateSimilarityMatrices in particular kicks
        // off matrix recomputes, and the repair's own childData mutation then
        // invalidates the caches they were computed from.
        // childData-guarded, so flat sessions are untouched.
        if (childData) repairNesting();

        //Notify all the views of the modification

        for (KlustersView* view : *viewList) {
            const bool isActive = (view == activeView);
                view->removeSpikesFromClustersInView(fromClusters,destination,emptyClusters, isActive);
                view->updateTraceView(electrodeGroupID, clusterColorList, isActive);
        }

        //Notify the errorMatrixView of the modification
        emit removeSpikesFromClusters(fromClusters,destination,emptyClusters);
        updateSimilarityMatrices();   // recompute open error/template/residual matrices

        //Reset the color status in clusterColors if need it
        if(clusterColorList->isColorChanged()) clusterColorList->resetAllColorStatus();

        activeView->showAllWidgets();

        //Update the palette of cluster
        refreshActivePalette(clustersToShow);
        // Land the post-op selection on the surviving source parents so the
        // deferred realign/renumber refresh cannot leave them deselected.
        if (!childScopeActive) setPendingParentSelection(clustersToShow);

        //Notify the application that spikes have been deleted.
        emit spikesDeleted();
    }

    // Curation log: the action's results are the destination bin AND every
    // surviving source the region actually cut spikes from -- mirroring
    // MOVE_SPIKES, which records both ends of the transfer.  The wrappers
    // used to log only the bin, so the interesting result -- the cleaned
    // source -- had no after line to join against.  Emptied sources no
    // longer exist to snapshot.  Runs on both branches (spikes found or
    // not); with nothing cut, fromClusters is empty and this reduces to
    // the bin snapshot the wrappers logged before.
    QList<int> afterIds{ destination };
    for (int src : fromClusters)
        if (!emptyClusters.contains(src) && !afterIds.contains(src))
            afterIds.append(src);
    logAfter(afterIds);
}


// ---------------------------------------------------------------------------
// KlustersDoc::commitClusterCreation
//
// Shared post-mutation UI plumbing for any operation that produces ONE new
// cluster derived from existing ones.  Used by createNewCluster (polygon
// selection) and dipSplitApply (bimodality split commit).  Keeping this in
// one place ensures these paths can't drift apart and re-introduce bugs
// like the missing palette refresh that hid DipSplit's freshly-created
// cluster.
// ---------------------------------------------------------------------------
void KlustersDoc::commitClusterCreation(int newId,
                                         QList<int>& fromClusters,
                                         QList<int>& emptiedClusters,
                                         KlustersView* activeView)
{
    // Undo bookkeeping FIRST — before mutating clusterColorList.
    //
    // prepareUndo() deep-copies the current clusterColorList onto the undo
    // stack and swaps in a fresh copy as the new "current".  If we append
    // the new cluster's colour BEFORE this snapshot, both the snapshot AND
    // the new current contain the new cluster — so when the user later
    // undoes the action, the colour-list rolls back to a state that still
    // has the new cluster's entry, even though Data::undo has rolled the
    // spike table back to a state where the new cluster has no spikes.
    // The palette then renders an icon for a cluster that no longer
    // exists in Data; clicking it dereferences nothing → segfault.
    //
    // The matching pattern in groupClusters (line 1032) gets this right:
    // prepareUndo is called BEFORE clusterColorList->append.
    prepareUndo(newId, fromClusters, emptiedClusters);

    // Register colour AFTER the snapshot is captured — this puts newId
    // into the post-action clusterColorList, which is what the view
    // notifications below need to look up its colour.
    clusterColorList->append(newId, clusterHueColor(newId));

    // Build clustersToShow: active view's current set + new cluster −
    // emptied clusters.
    QList<int> clustersToShow;
    if (activeView) {
        const QList<int>& cur = activeView->clusters();
        for (int c : cur) clustersToShow.append(c);
    }
    if (!clustersToShow.contains(newId)) clustersToShow.append(newId);

    // Drop emptied clusters from the colour list and to-show list.
    for (int cid : emptiedClusters) {
        clusterColorList->remove(cid);
        clustersToShow.removeAll(cid);
    }

    // Per-view notification.
    for (int i = 0; i < viewList->count(); ++i) {
        KlustersView* view = viewList->at(i);
        const bool isActive = (view == activeView);
        view->addNewClusterToView(fromClusters, newId,
                                  emptiedClusters, isActive);
        view->updateTraceView(electrodeGroupID, clusterColorList, isActive);
    }

    // Notify the error-matrix / template-matrix views.
    // Child-primary: a PARENT-scope split -- the only operation that can straddle
    // a child, and the only one that has to decide how to divide it.
    //
    // The rule is the one the model was tested on: a child whose spikes moved
    // WHOLLY keeps its id and is simply reparented onto the new parent; a child
    // genuinely divided is not resolvable here, because commitClusterCreation sees
    // only the parent-level result.  The straddling case is therefore left to
    // collapseToSelfChildren, and the divergence report names it -- which is the
    // measurement worth having, since that repair is what the migration removes.
    // Child-primary: nothing is predicted here.
    //
    // A parent-level cut that divides a child produces NEW children, one per side,
    // and which side keeps the original id is decided by collapseToSelfChildren --
    // with the coverage table in hand, via the self-child, sole-source and plurality
    // rules.  Reimplementing that here would be the same policy written twice, and
    // the first attempt did exactly that: it reparented only the wholly-moved
    // children and left the divided ones to the repair, which then minted 18 ids the
    // map knew nothing about (measured on a single manual cut on g5: 18
    // derived-only, 11 disagreeing).
    //
    // The repair now publishes its own decision instead, so the map records the same
    // answer rather than a second guess at it.

    emit newClusterAdded(fromClusters, newId, emptiedClusters);
    updateSimilarityMatrices();   // recompute open error/template/residual matrices

    if (clusterColorList->isColorChanged())
        clusterColorList->resetAllColorStatus();

    // Refresh active view widgets + cluster palette.
    if (activeView) activeView->showAllWidgets();
    refreshActivePalette(clustersToShow);

    // Invalidate waveform + correlogram caches for every source cluster
    // that lost spikes — the cached mean waveform / correlogram histogram
    // no longer matches the on-disk spike list.  Also tell every view to
    // re-draw these clusters so any cached pixmaps are dropped and the
    // worker threads re-launch.  The new cluster itself has no caches yet,
    // so invalidation isn't required for it; its waveform thread is
    // launched by addNewClusterToView above.
    //
    // Data::createNewCluster does equivalent invalidation internally;
    // Data::moveSpikeSubset does not, so DipSplit needs it here.  Running
    // both for createNewCluster's path is idempotent — invalidate on an
    // empty cache is a no-op.
    for (int cid : fromClusters) {
        if (emptiedClusters.contains(cid)) continue;   // already removed
        invalidateWaveformCache(cid);
        invalidateCorrelogramCache(cid);
    }
    for (int i = 0; i < viewList->count(); ++i) {
        KlustersView* v = viewList->at(i);
        for (int cid : fromClusters) {
            if (emptiedClusters.contains(cid)) continue;
            v->invalidateClusterDisplay(cid);
        }
    }
}

// ---------------------------------------------------------------------------
// KlustersDoc::commitTwoClusterCreation
//
// Sibling of commitClusterCreation for paths that produce TWO new clusters
// from one (or more) source clusters in a single atomic Data mutation.
// Used by dipSplitApply.
//
// Architecturally this is the recluster pattern (as used by watershed):
//   - prepareReclusteringUndo(newClusterList, inputs)  — single doc-side
//     undo entry covering N source clusters dissolving into M new
//     clusters.
//   - addNewClustersToView(inputs, newClusterList, …) — single view-side
//     undo entry; the recluster-variant primitive does all source-removal
//     and new-cluster registration in one bookkeeping pass.
//   - emit newClustersAdded(inputs)                   — recluster-shaped
//     signal for matrix views (single, takes only the dissolved-sources
//     list).
//
// Three-stack symmetry: KlustersDoc undo, Data undo (already pushed by
// splitClusterTwoWays), and KlustersView undo all get exactly ONE entry.
// One Ctrl+Z fully reverts; one Ctrl+Y fully replays.  Matches the
// watershed precedent verbatim.
// ---------------------------------------------------------------------------
void KlustersDoc::commitTwoClusterCreation(int leftId,
                                            int rightId,
                                            QList<int>& fromClusters,
                                            QList<int>& emptiedClusters,
                                            KlustersView* activeView)
{
    QList<int> newClusterList;
    newClusterList.append(leftId);
    newClusterList.append(rightId);

    // ── Doc-level undo: prepareReclusteringUndo treats the operation
    // ── as N→M (sources dissolving, new clusters appearing).  Single
    // ── doc-side entry.
    prepareReclusteringUndo(newClusterList, emptiedClusters);

    // ── Colour palette update: build clustersToShow exactly like
    // ── watershed's main branch: start from "currently shown except
    // ── the dissolved sources", then append the new IDs.
    QList<int> clustersToShow;
    if (activeView) {
        const QList<int> currentlyShown = activeView->clusters();
        for (int c : currentlyShown)
            if (!emptiedClusters.contains(c)) clustersToShow.append(c);
    }
    QColor color;
    for (int newId : newClusterList) {
        color = clusterHueColor(newId);
        clusterColorList->append(newId, color);
        clustersToShow.append(newId);
    }
    for (int oldId : emptiedClusters)
        clusterColorList->remove(oldId);

    // ── View notification: one call per view, recluster-variant
    // ── primitive — single view-side undo entry per view.
    for (KlustersView* v : *viewList) {
        const bool isActive = (v == activeView);
        v->addNewClustersToView(emptiedClusters, newClusterList, isActive);
        v->updateTraceView(electrodeGroupID, clusterColorList, isActive);
    }
    // Recluster-shaped matrix-view notification: takes only the
    // sources-dissolved list, not per-cluster from-list.
    emit newClustersAdded(emptiedClusters);
    updateSimilarityMatrices();   // recompute open error/template/residual matrices

    if (clusterColorList->isColorChanged())
        clusterColorList->resetAllColorStatus();

    if (activeView) activeView->showAllWidgets();

    refreshActivePalette(clustersToShow);

    // Caches: source clusters' caches are stale (they're gone), but the
    // dissolved-cluster entries vanish with the cluster itself.  No-op
    // loop kept for symmetry with commitClusterCreation in case a
    // future caller passes a non-emptied modifier in fromClusters.
    for (int cid : fromClusters) {
        if (emptiedClusters.contains(cid)) continue;
        invalidateWaveformCache(cid);
        invalidateCorrelogramCache(cid);
    }
    for (int i = 0; i < viewList->count(); ++i) {
        KlustersView* v = viewList->at(i);
        for (int cid : fromClusters) {
            if (emptiedClusters.contains(cid)) continue;
            v->invalidateClusterDisplay(cid);
        }
    }
}


int KlustersDoc::partitionClusterByTime(int clusterId, double blockSeconds)
{
    Data& d = data();                       // active layer: a parent or a child
    const double fs = d.getSamplingRate();  // Hz
    if (blockSeconds <= 0.0 || fs <= 0.0)
        return 0;
    // A reserved chunk cluster is not cut (a child is: it stays in its parent).
    QList<int> asked{ clusterId };
    if (d.protectsReservedClusters() && leaveOutReserved(asked, tr("Partition by time")) > 0)
        return 0;

    // Blocks are anchored at the session ORIGIN, not at the cluster's first
    // spike: block k spans k*L up to but excluding k+1 times L in recording
    // units, so the same
    // boundaries fall on every cluster and the pieces of two clusters line up
    // in time.  Anchoring on the first spike would make each cluster's grid
    // its own and the pieces incomparable, which is the opposite of what a
    // drift-tracking partition is for.
    const long blockSamples = static_cast<long>(llround(blockSeconds * fs));
    if (blockSamples < 1)
        return 0;

    SortableTable spikes;
    if (!d.spikePositions(clusterId, spikes))
        return 0;
    const int timeDim = d.timeDimension();

    // Collect every occupied block first.  The edits below can renumber
    // clusters (the post-edit cycle) but never move a spike to a different
    // FEATURE ROW, so a row set computed here stays valid across them while a
    // cluster id would not.
    QMap<long, QSet<dataType>> blocks;       // block index -> feature rows
    const dataType n = spikes.nbOfColumns();
    for (dataType i = 1; i <= n; ++i) {
        const dataType row = spikes(1, i);
        const long t = static_cast<long>(d.featureValue(row, timeDim));
        blocks[t / blockSamples].insert(row);
    }
    if (blocks.size() < 2)
        return 0;                            // one block or none: nothing to cut

    // The earliest occupied block stays in the original cluster; every later
    // one is carved off in chronological order, so the original keeps the
    // identity a curator has already been working with.
    int created = 0;
    QMap<long, QSet<dataType>>::const_iterator it = blocks.constBegin();
    ++it;                                    // skip the earliest block
    for (; it != blocks.constEnd(); ++it) {
        if (it.value().isEmpty())
            continue;
        // Re-read the source id from the layer for each block rather than
        // trusting clusterId: an auto-renumber between blocks renames
        // clusters, and a stale id makes the builder scan the wrong cluster
        // and silently drop the whole block.
        const QVector<dataType> labelByRow = d.labelByFeatureRow();
        const dataType probe = *it.value().constBegin();
        if (probe <= 0 || probe >= labelByRow.size())
            continue;
        const int source = static_cast<int>(labelByRow.at(static_cast<int>(probe)));
        createNewCluster(SpikeSelection(it.value(), QStringLiteral("time_partition")),
                         QList<int>{ source });
        ++created;
    }
    return created;
}

int KlustersDoc::createNewCluster(const SpikeSelection& selection, const QList <int>& clustersOfOrigin){
    // ACTIVE-layer edit: this is the one builder that legitimately runs on
    // either clustering -- on children it carries a full child branch below.  The
    // ids must therefore name the layer that is active right now.
    idsBelongTo(data(), clustersOfOrigin, "createNewCluster");
    //list which will contain the clusters really having spikes in the region of selection.
    QList <int> fromClusters;
    //list which will contain the clusters which became empty because all their spikes were in the region of selection.
    QList <int> emptyClusters;
    //Get the active view.
    KlustersView* activeView = app()->activeView();

    // Snapshot source clusters before the data mutation
    // Route through the ACTIVE clustering: childData when a child is selected (the
    // split becomes a new sibling child under the same parent), clusteringData
    // otherwise -- data() == clusteringData then, so the parent path is unchanged.
    Data& targetData = data();
    const bool onChild = (&targetData == childData);

    // Parent scope only.  A child split mutates childData and reverts on the
    // ATOM timeline, which never notifies the logger; and child ids collide
    // with parent numerals, so snapshotClusters (which reads clusteringData)
    // would describe unrelated parent clusters.  The parent-stage log records
    // parent mutations; the child layer is out of its scope by design.
    if (!onChild)
        logBefore(CurationLogger::ActionType::SPLIT,
                  QList<int>(clustersOfOrigin.begin(), clustersOfOrigin.end()));
    else   // child layer: snapshots on childData with layer=child; not undo-paired (child stack)
        logChildBefore(CurationLogger::ActionType::SPLIT,
                       QList<int>(clustersOfOrigin.begin(), clustersOfOrigin.end()));

    // Supersede in-flight view jobs, without waiting: they read their
    // captured epoch snapshot, so the swap cannot tear under them (see
    // groupClusters; epoch-snapshot step 6b).
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();
    const dataType newClusterId = targetData.createNewCluster(selection,clustersOfOrigin,fromClusters,emptyClusters);

    //Check if a new cluster has been created
    if(newClusterId == 0){
        activeView->selectionIsEmpty();
        activeView->showAllWidgets();
        // Nothing moved and nothing was pushed on the undo stack: close the log
        // entry logBefore opened (before-only, not undo-paired) -- left open, the
        // guard swallowed the NEXT action's after-snapshots.
        if (!onChild)
            logAfterNotUndoable(QList<int>(clustersOfOrigin.begin(), clustersOfOrigin.end()));
        else
            logChildAfter(QList<int>(clustersOfOrigin.begin(), clustersOfOrigin.end()));
    }
    else if(onChild){
        // Child split: the drawn spikes are a subset of one child, so the new
        // child is a sibling under the SAME parent.  Refresh the child layer and let
        // the child palette select + focus the new sibling.
        const int newChild = static_cast<int>(newClusterId);
        // What was taken off against what it was taken from (a strip's spikes
        // against the kept cluster): the aligned medians and residuals behind the cut.
        for (int src : fromClusters)
            if (!emptyClusters.contains(src))
                logPairShape(targetData, newChild, src, QStringLiteral("split_off_vs_source"),
                             selection.algorithm(), true);
        {
            QList<int> res = fromClusters; res.append(newChild);
            logChildAfter(res);
        }
        // Child split is one self-snapshotting childData edit (Data::createNewCluster
        // calls prepareUndo once) -> one ChildEdit on the child-undo timeline, so
        // Ctrl+Shift+Z reverts it: 'added' is removed and the sources restored.
        ChildEdit e; e.added = { newChild }; e.modified = fromClusters; e.deleted = emptyClusters;
        recordChildEdit(e);

        // Child-primary: a child split.  The new child is a sibling under the SAME
        // parent -- a split within the child layer cannot move spikes between
        // parents -- so the map gains one entry and loses any source consumed
        // entirely.  This is the only class of operation that changes child
        // MEMBERSHIP rather than just parentage.
        syncChildColors();
        rebuildHierarchyFromData();
        emit hierarchyChanged();
        // Select ALL the children the split produced, not just the new one.  A split
        // yields at least the surviving source and the new sibling, and since the
        // per-source re-cut a cut crossing several children yields a descendant for
        // each -- so landing on the new child alone hides most of what just
        // happened, and the obvious next gesture (compare the halves, merge two
        // back) starts from an incomplete selection.  fromClusters is the set the
        // spikes were drawn out of and is exactly the surviving side; emptyClusters
        // are the sources the split consumed entirely and no longer exist, so they
        // are excluded.
        QList<int> resulting;
        resulting.append(newChild);
        for (int src : fromClusters)
            if (src > 1 && src != newChild && !emptyClusters.contains(src)
                    && !resulting.contains(src))
                resulting.append(src);
        // PARK the landing as well as emitting it.  The emit selects these children
        // now, but the automation scheduled off hierarchyChanged repopulates the
        // child palette again afterwards and the last rebuild wins -- which is
        // why the n-way branch below already parks its landing, and why this one
        // lost its selection on every split.  repopulateChildPalette drains the
        // parked request after whichever rebuild turns out to be last.
        for (int c : resulting) noteModifiedChild(c);     // every piece, for the automatic realign
        setPendingChildSelection(resulting);
        emit hierarchyChildrenCreated(resulting);
        modified = true;
    }
    else{
        const int newClusterIdint = static_cast<int>(newClusterId);

        // All UI plumbing — colour registration, undo, view notifications,
        // palette refresh — is in the shared helper.
        commitClusterCreation(newClusterIdint, fromClusters, emptyClusters,
                              activeView);
        // Parent-scope split.  Queue every piece for the post-op auto-realign, as a
        // recluster does with its outputs: the split-off parent carries a new template,
        // and so does a source that lost its spurious spikes or its outliers -- what
        // was taken out is what was pulling its template.  (Until 2026-12-15 only the
        // split-off parent was queued, to keep a manual split from re-extracting a
        // large source from .fil; the size limit of the automatic realign,
        // Preferences > Realignment, now leaves such a source as it is.)
        // noteModifiedParent feeds ONLY the realign (nothing else drains
        // takeModifiedParents): the matrices/renumber on the batch finish cover every
        // cluster either way.
        // Hierarchical mode: the split leaves the children where they were, so the new
        // parent has no covering child and the source parent's child now straddles both.
        // Re-cut HERE, immediately after the parent mutation and before anything is
        // told about it.  Everything below is an observer, and Qt delivers direct
        // connections synchronously, so repairing afterwards means each of them runs
        // against a layer whose children straddle -- and the repair's own childData
        // mutation then invalidates the caches they just rebuilt.
        // childData-guarded; flat sessions are untouched.
        if (childData) repairNesting();

        noteModifiedParent(newClusterIdint);
        for (int src : fromClusters)                    // the sources that still hold spikes
            if (src > 1 && src != newClusterIdint && !emptyClusters.contains(src))
                noteModifiedParent(src);

        // The clusters this split produced: the new one first, so it stays the
        // primary selection, then every source that still holds spikes.  The
        // curator's next judgement is whether the cut was right, and that is a
        // comparison between the pieces -- landing on the split-off half alone
        // hid the other half of the evidence and had to be re-selected by hand.
        QList<int> resultIds;
        resultIds.append(newClusterIdint);
        for (int id : fromClusters)
            if (id > 1 && id != newClusterIdint && !emptyClusters.contains(id)
                    && !resultIds.contains(id))
                resultIds.append(id);
        setPendingParentSelection(resultIds);

        // (resultIds is also the log's "after" set below: same clusters.)
        // Manual-split detail: label this polygon split like the algorithmic
        // ones (KNN/watershed) and, crucially, preserve the projection
        // (dimensionX, dimensionY) the curator drew it in — the discriminating
        // view that separated the sub-units, otherwise lost.
        if (curationLogger && curationLogger->isOpen()) {
            QStringList srcList;
            for (int id : fromClusters) srcList << QString::number(id);
            QMap<QString, QVariant> details;
            // Provenance: a cut drawn in the t-SNE embedding is NOT a
            // feature-space polygon, and a reader of the log must be able to
            // tell them apart.  The projection fields carry -1 there because
            // the embedding's axes are not feature dimensions.
            details.insert(QStringLiteral("algorithm"), selection.algorithm());
            details.insert(QStringLiteral("status"),        QStringLiteral("accepted"));
            details.insert(QStringLiteral("source_cluster"),
                           fromClusters.size() == 1 ? fromClusters.first() : -1);
            details.insert(QStringLiteral("source_clusters"), srcList.join(QLatin1Char(',')));
            details.insert(QStringLiteral("n_source_clusters"), static_cast<int>(fromClusters.size()));
            details.insert(QStringLiteral("new_cluster"),    newClusterIdint);
            details.insert(QStringLiteral("n_new_clusters"),  1);
            details.insert(QStringLiteral("dimension_x"),
                           selection.byRows() ? -1 : selection.dimensionX());
            details.insert(QStringLiteral("dimension_y"),
                           selection.byRows() ? -1 : selection.dimensionY());
            details.insert(QStringLiteral("n_emptied_sources"), static_cast<int>(emptyClusters.size()));
            curationLogger->recordActionDetails(details);
        }
        // The cut's evidence, as on the child layer: new cluster against each source it left.
        for (int src : resultIds)
            if (src != newClusterIdint)
                logPairShape(targetData, newClusterIdint, src, QStringLiteral("split_off_vs_source"),
                             selection.algorithm(), false);
        logAfter(resultIds);
    }
    //One return for all three branches: 0 when nothing was created, the new
    //child's id on a child split, the new parent's id otherwise.
    return static_cast<int>(newClusterId);
}

QList<int> KlustersDoc::createNewClusters(const SpikeSelection& selection, const QList <int>& clustersOfOrigin){
    idsBelongTo(data(), clustersOfOrigin, "createNewClusters");   // ACTIVE layer, as above
    //list which will contain the clusters really having spikes in the region of selection.
    QList <int> fromClusters;
    //list which will contain the clusters which became empty because all their spikes were in the region of selection.
    QList <int> emptyClusters;
    QList<int> clustersToShow(clustersOfOrigin);
    //Get the active view.
    KlustersView* activeView = app()->activeView();

    QList <int> newClusters;
    // Route through the ACTIVE clustering (childData when a child is selected ->
    // the new clusters are sibling children under the same parent; clusteringData
    // otherwise, unchanged parent path).
    Data& targetData = data();
    const bool onChild = (&targetData == childData);

    // Parent scope only -- see the SPLIT rationale above: the child timeline
    // never notifies the logger, and child ids collide with parent numerals.
    if (!onChild)
        logBefore(CurationLogger::ActionType::SPLIT_N,
                  QList<int>(clustersOfOrigin.begin(), clustersOfOrigin.end()));
    else
        logChildBefore(CurationLogger::ActionType::SPLIT_N,
                       QList<int>(clustersOfOrigin.begin(), clustersOfOrigin.end()));

    // Supersede in-flight view jobs, without waiting: they read their
    // captured epoch snapshot, so the swap cannot tear under them (see
    // groupClusters; epoch-snapshot step 6b).
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();
    QMap<int,int> fromToNewClusterIds = targetData.createNewClusters(selection,clustersOfOrigin,emptyClusters);
    newClusters = fromToNewClusterIds.values();
    fromClusters = fromToNewClusterIds.keys();

    //Check if at least one new cluster has been created
    if(newClusters.size() == 0){
        activeView->selectionIsEmpty();
        activeView->showAllWidgets();
        if (!onChild)   // as createNewCluster: close the entry, not undo-paired
            logAfterNotUndoable(QList<int>(clustersOfOrigin.begin(), clustersOfOrigin.end()));
        else
            logChildAfter(QList<int>(clustersOfOrigin.begin(), clustersOfOrigin.end()));
    }
    else if(onChild){
        // Child split: the new children are siblings under the same parent(s).
        // Refresh the child layer and let the child palette select + focus them.
        std::sort(newClusters.begin(), newClusters.end());
        for (auto it = fromToNewClusterIds.constBegin(); it != fromToNewClusterIds.constEnd(); ++it)
            if (!emptyClusters.contains(it.key()))
                logPairShape(targetData, it.value(), it.key(), QStringLiteral("split_off_vs_source"),
                             selection.algorithm(), true);
        {
            QList<int> res = fromClusters; res += newClusters;
            logChildAfter(res);
        }
        // Child split: one self-snapshotting childData edit (Data::createNewClusters
        // calls prepareUndo once, even for several new children) -> one ChildEdit, so
        // Ctrl+Shift+Z reverts the whole split in a single step.
        ChildEdit e; e.added = newClusters; e.modified = fromClusters; e.deleted = emptyClusters;
        recordChildEdit(e);
        syncChildColors();
        rebuildHierarchyFromData();
        emit hierarchyChanged();
        for (int c : newClusters) noteModifiedChild(c);       // every piece, for the automatic realign
        for (int c : fromClusters)
            if (!emptyClusters.contains(c)) noteModifiedChild(c);
        // Same settled-point landing as the single child split above.
        setPendingChildSelection(newClusters);
        emit hierarchyChildrenCreated(newClusters);
        modified = true;
    }
    else{
        //Prepare the undo
        prepareUndo(newClusters,fromClusters,emptyClusters);

        //Add the clusters in clusterColors and clustersToShow.
        QColor color;
        QList<int>::iterator clustersToCreate;
        std::sort(newClusters.begin(), newClusters.end());
        for (clustersToCreate = newClusters.begin(); clustersToCreate != newClusters.end(); ++clustersToCreate ){
            color = clusterHueColor(*clustersToCreate);
            clusterColorList->append(*clustersToCreate,color);
            clustersToShow.append(*clustersToCreate);
        }
        //Remove all the empty clusters
        if(!emptyClusters.isEmpty()){
            QList<int>::iterator clustersToRemove;
            for (clustersToRemove = emptyClusters.begin(); clustersToRemove != emptyClusters.end(); ++clustersToRemove ){
                clusterColorList->remove(*clustersToRemove);
                clustersToShow.removeAll(*clustersToRemove);
            }
        }

        // Hierarchical mode: the split leaves the children where they were, so each new
        // parent has no covering child and the source parents' children now straddle.
        // Re-cut HERE, immediately after the parent mutation and before anything is
        // told about it.  Everything below is an observer, and Qt delivers direct
        // connections synchronously, so repairing afterwards means each of them runs
        // against a layer whose children straddle -- and the repair's own childData
        // mutation then invalidates the caches they just rebuilt.
        // childData-guarded; flat sessions are untouched.
        if (childData) repairNesting();

        //Notify all the views of the modification

        for (KlustersView* view : *viewList) {
            const bool isActive = (view == activeView);
                view->addNewClustersToView(fromToNewClusterIds,emptyClusters, isActive);
                view->updateTraceView(electrodeGroupID, clusterColorList, isActive);
        }

        //Notify the errorMatrixView of the modification
        emit newClustersAdded(fromToNewClusterIds,emptyClusters);
        // Parent-scope multi-split.  Queue the new parents (values) and the source
        // parents that still hold spikes (keys) for the post-op auto-realign, as the
        // single split does: every piece has a template of its own now.  The size limit
        // of the automatic realign leaves a large source as it is.  noteModifiedParent
        // feeds only the realign (nothing else drains takeModifiedParents), so
        // matrices/renumber on the batch finish still cover every cluster.  In child
        // scope these are children, so guard.
        if (!childScopeActive) {
            for (int nf : fromToNewClusterIds.values()) noteModifiedParent(nf);
            for (int src : fromToNewClusterIds.keys())
                if (src > 1 && !emptyClusters.contains(src)) noteModifiedParent(src);
            // Every piece of the split: the new clusters, then the sources that
            // survived it.  Same reasoning as the single split -- the pieces are
            // only judgeable against each other.
            QList<int> landing = fromToNewClusterIds.values();
            for (int src : fromToNewClusterIds.keys())
                if (src > 1 && !emptyClusters.contains(src) && !landing.contains(src))
                    landing.append(src);
            setPendingParentSelection(landing);
        }
        updateSimilarityMatrices();   // recompute open error/template/residual matrices


        //Reset the color status in clusterColors if need it
        if(clusterColorList->isColorChanged()) clusterColorList->resetAllColorStatus();

        activeView->showAllWidgets();

        //Update the palette of cluster
        refreshActivePalette(clustersToShow);

        // Log after: surviving sources + all newly created clusters
        {
            QList<int> resultIds;
            for (int id : fromClusters)
                if (!emptyClusters.contains(id))
                    resultIds.append(id);
            for (int id : newClusters)
                resultIds.append(id);

            // Manual SPLIT_N detail: per-source→new mapping and the projection
            // the curator drew it in (see createNewCluster for rationale).
            if (curationLogger && curationLogger->isOpen()) {
                QStringList srcList, newList, pairList;
                for (int id : fromClusters) srcList << QString::number(id);
                for (int id : newClusters)  newList << QString::number(id);
                for (auto it = fromToNewClusterIds.constBegin();
                          it != fromToNewClusterIds.constEnd(); ++it)
                    pairList << (QString::number(it.key()) + QLatin1Char(':')
                                 + QString::number(it.value()));
                QMap<QString, QVariant> details;
                details.insert(QStringLiteral("algorithm"),
                               selection.algorithm() + QStringLiteral("_n"));
                details.insert(QStringLiteral("status"),          QStringLiteral("accepted"));
                details.insert(QStringLiteral("source_clusters"), srcList.join(QLatin1Char(',')));
                details.insert(QStringLiteral("n_source_clusters"), static_cast<int>(fromClusters.size()));
                details.insert(QStringLiteral("new_clusters"),    newList.join(QLatin1Char(',')));
                details.insert(QStringLiteral("n_new_clusters"),  static_cast<int>(newClusters.size()));
                details.insert(QStringLiteral("from_to"),         pairList.join(QLatin1Char(',')));
                details.insert(QStringLiteral("dimension_x"),
                               selection.byRows() ? -1 : selection.dimensionX());
                details.insert(QStringLiteral("dimension_y"),
                               selection.byRows() ? -1 : selection.dimensionY());
                details.insert(QStringLiteral("n_emptied_sources"), static_cast<int>(emptyClusters.size()));
                curationLogger->recordActionDetails(details);
            }
            for (auto it = fromToNewClusterIds.constBegin(); it != fromToNewClusterIds.constEnd(); ++it)
                if (!emptyClusters.contains(it.key()))
                    logPairShape(targetData, it.value(), it.key(), QStringLiteral("split_off_vs_source"),
                                 selection.algorithm() + QStringLiteral("_n"), false);
            logAfter(resultIds);
        }
    }
    //One return for all three branches: empty when nothing was created, the
    //new child ids on a child split, the new parent ids otherwise.
    return newClusters;
}
