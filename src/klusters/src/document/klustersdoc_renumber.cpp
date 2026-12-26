// klustersdoc_renumber.cpp — KlustersDoc cluster renumbering / reordering.
//
// Part of the klustersdoc.cpp decomposition: this translation unit implements the
// cluster id remapping methods of KlustersDoc — renumberClusters, applyClusterRename,
// renumberClustersToEnd, and reorderClustersByPermutation.  Declarations remain in
// klustersdoc.h; mechanical relocation, no logic change.  Carries the same include
// preamble as klustersdoc.cpp so every symbol resolves identically.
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
#include "hierarchyfiles.h"
#include "processwidget.h"
#include "klusters.h"
#include "reservedclusters.h"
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

void KlustersDoc::renumberClusters(){
    //Get the active view.
    KlustersView* activeView = app()->activeView();

    QMap<int,int> clusterIdsOldNew;
    QMap<int,int> clusterIdsNewOld;

    // Quiesce worker threads before mutating the shared cluster layout, mirroring
    // the group/delete/undo/realign paths: renumber rebuilds spikesByCluster and
    // swaps clusterInfoMap, which a concurrent correlogram/matrix reader would
    // torn-read.  (Data::renumber early-returns on already-compact ids, so this is
    // a no-op stop in that common case.)
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();

    clusteringData->renumber(clusterIdsOldNew,clusterIdsNewOld);

    // A no-op renumber (ids already compact -- the usual case right after a manual
    // split, which appends a contiguous id) comes back with empty maps from
    // Data::renumber.  Nothing changed, so skip the undo entry and, the reason this
    // matters, the updateClusterList() rebuild below: the triggering edit already
    // rebuilt the palette this same event-loop turn, and on a large hierarchical
    // session that second full rebuild is pure redundant cost (and a stray undo step).
    if(clusterIdsOldNew.isEmpty()) return;

    prepareUndo(clusterIdsOldNew,clusterIdsNewOld);

    // Curation-log pairing: this push has no logged action (a full renumber
    // is curation-neutral, and logging every auto-renumber would drown the
    // decision stream), so hand the ring a hidden undo-stack twin.  Without
    // it, undoing the renumber flips the PREVIOUS logged action to "bad".
    if (curationLogger && curationLogger->isOpen())
        curationLogger->notePlaceholderUndoable();

    //Update the clusterColorList: keep each cluster's colour, only relabel its
    //stored id through the old->new map the renumber just produced.
    //
    //This previously walked clusterColorList positionally --
    //  for (i in 0..clusteringData->clusterIds().size())
    //      clusterColorList->changeItemId(i, clusterIds[i]);
    //which assumes the colour list holds exactly one entry per data cluster, in the
    //same order.  In the hierarchy paths the parent colour list can end up with
    //fewer entries than clusteringData has clusters (clusters exist in the data with
    //no colour entry), so the positional walk ran past the end of itemList.  Because
    //ItemColors::changeItemId does an unchecked QList::at(), that dereferenced a
    //garbage pointer -> the SIGSEGV seen via the deferred autoPostClusterEdit ->
    //renumberClusters after grouping two parent parents.
    //
    //Resolve every colour entry's position by its OLD id up front, then apply the
    //new ids.  All lookups happen by old id BEFORE any mutation, so a freshly written
    //new id can't alias an as-yet-unprocessed old id; the resolved indices stay valid
    //through the apply loop because changeItemId only rewrites the id field, never
    //reorders.  Clusters without a colour entry (and colour entries without a data
    //cluster) are simply skipped instead of crashing.
    //ItemColors::renameItems does exactly that, and also replaces an entry already holding a
    //new id (a stale one, of a cluster that is gone): renamed in place, a cluster moved onto
    //such an id held it twice, and the palette drew it twice in two colours.
    clusterColorList->renameItems(clusterIdsOldNew);

    // Translate S-pinned cluster ids through the rename so any
    // pinning the user established before R survives the renumber.
    clusterPalette.renumberPinnedIds(clusterIdsOldNew);
    // Translate a pending post-edit parent selection through the same map so it still
    // lands on the produced parents after the ids are compacted.
    renumberPendingParentSelection(clusterIdsOldNew);
    renumberHeldScopeParents(clusterIdsOldNew);

    //Notify all the views of the modification
    const int numberOfView(viewList->count());
    for(int i =0; i<numberOfView;++i)
    {
        KlustersView* view = viewList->at(i);
        if (view != activeView){
            view->renumberClusters(clusterIdsOldNew,false);
            //update the TraceView if any
            view->updateTraceView(electrodeGroupID,clusterColorList,false);
        } else {
            view->renumberClusters(clusterIdsOldNew,true);
            //update the TraceView if any
            view->updateTraceView(electrodeGroupID,clusterColorList,true);
        }
    }

    //Notify the errorMatrixView of the modification
    emit renumber(clusterIdsOldNew);

    //Reset the color status in clusterColors if need it
    if(clusterColorList->isColorChanged()) clusterColorList->resetAllColorStatus();

    activeView->showAllWidgets();

    //Update the palette of cluster
    // FIBER palette, unconditionally: this pipeline renames parents and knows nothing
    // about children, so routing it by the current scope would hand parent ids to the
    // child palette and match nothing.
    // NEVER activeView->clusters() here.  That is the FIBER selection only while
    // the views are showing parents; in child scope they show the selected CHILDREN,
    // so it returns ATOM ids, and handing those to the parent palette selects
    // whatever parents carry the same numbers.  The child palette repopulates from
    // the parent selection, so it then switches to an unrelated parent and the user's
    // children vanish -- parentSlotA jumping 1983 -> 39, then 1983 -> 96.
    //
    // Conditioning that on childScopeActive was not enough, and the trace shows why:
    // slotChildSelectionChanged() sets it FALSE whenever the rebuilt child palette
    // comes up with nothing selected, which is exactly the moment the automatic
    // renumber runs.  The flag is false while the views are still showing children,
    // so the guard fell through to the very call it was added to avoid.
    //
    // The parent palette's own selection is the parent selection in BOTH scopes, by
    // definition, so take it unconditionally and map it through the rename.  No flag
    // to be wrong about.
    // A renumber changes ids, not which clusters are selected.  The list still has
    // to be refreshed either way -- the ids on it have moved.
    QList<int> activeClusters;
    for (int id : clusterPalette.selectedClusters())
        activeClusters.append(clusterIdsOldNew.value(id, id));
    clusterPalette.updateClusterList();
    clusterPalette.selectItems(activeClusters);
    shownClustersUpdate(activeClusters,*activeView);
    // Hierarchical: the renumber compacts parent ids but leaves child->parent
    // pointing at the old ids, orphaning every renamed parent's children.  Re-derive
    // the map from the (renumbered) parent spike labels.  No hierarchyChanged emit
    // here: renumberClusters runs inside the deferred post-edit flow and that signal
    // would re-enter it (see scheduleAutoPostClusterEdit, which deliberately hooks
    // only renumber()).  The child palette refreshes on the post-edit parent
    // selection (applyPendingParentSelection) or the next user selection.
    // The self children are named after their parent (parent + 10000): they follow.
    if (childData) {
        normaliseChildIds();
        rebuildHierarchyFromData();
    }
}

// ---------------------------------------------------------------------------
// KlustersDoc::applyClusterRename
//
// Single primitive for "rename a set of clusters" actions.  Used by:
//   - renumberClustersToEnd (T key)        — partial rename to tail
//   - renumberClusters (full sequential)   — TODO Phase 2.5 plumbing below
//   - watershed residual cleanup           — folded into integrateBasinLabeling
//
// The mutation runs across THREE state tables and the GUI signal bus,
// in the order required for consistency:
//
//   1. Data layer (renumberPartial) — the spike table + clusterInfoMap
//      get the new IDs; old IDs vanish.  This pushes its own data-side
//      undo entry.
//   2. Colour list — each renamed cluster's ItemColor entry is
//      relabelled in place via changeItemId so the colour persists.
//   3. Each KlustersView — shownClusters list rewrites its old IDs to
//      new IDs via changeClusterIds (called inside renumberClusters).
//   4. Errormatrix / template-matrix — receive the rename via the
//      KlustersDoc::renumber() Qt signal.
//
// Caller is responsible for the doc-level UNDO snapshot (`prepareUndo` /
// `prepareReclusteringUndo` / etc.) and any logBefore/logAfter pairs;
// this helper does only the apply.
//
// `partialOldToNew` lists ONLY the renamed clusters.  `fullOldToNew` is
// a covering map (every existing cluster ID maps to its post-rename ID,
// identity for unchanged) — required because KlustersView::renumberClusters
// calls changeClusterIds, which historically expected a covering map
// (since fixed to be partial-safe, but covering callers are still safer).
// Pass nullptr for `fullOldToNew` to have it built automatically.
// ---------------------------------------------------------------------------
void KlustersDoc::applyClusterRename(const QMap<int,int>& partialOldToNew,
                                      const QMap<int,int>* fullOldToNewOpt)
{
    if (partialOldToNew.isEmpty()) return;

    KlustersView* activeView = app()->activeView();
    if (!activeView) return;

    // Build a covering map if the caller didn't supply one.
    QMap<int,int> fullOwned;
    const QMap<int,int>* full = fullOldToNewOpt;
    if (!full) {
        const QList<dataType> existing = clusteringData->clusterIds();
        for (dataType eid : existing) {
            const int iid = static_cast<int>(eid);
            fullOwned.insert(iid, partialOldToNew.value(iid, iid));
        }
        full = &fullOwned;
    }

    // Child-primary: a parent renumber changes the map's VALUES -- every child
    // keeps its own id and follows its parent to the new number.

    // 1. Data layer — pushes its own data-side undo entry.
    clusteringData->renumberPartial(partialOldToNew);

    // 2. Colour list — rename in place so colours persist.
    //    (ItemColors::renameItems: all at once, a stale entry at a new id replaced, re-sorted.)
    clusterColorList->renameItems(partialOldToNew);
    // changeItemId mutates IDs in-place without re-ordering the
    // underlying itemList, so a partial rename like the T-key
    // "renumber to end" leaves the renamed entry sitting at its old
    // storage position.  The palette renders in storage order, so the
    // icon would still appear where the OLD ID lived.  Re-sort by
    // itemId so the palette layout matches the new ID ordering.
    //
    // Safe to do here because (a) the renumber-undo snapshot was
    // taken before this — prepareClusterColorUndo deep-copies via
    // ItemColors's copy ctor, and the snapshot is immutable from this
    // point — and (b) Data::renumberPartial now re-packs the spike
    // table in ascending-id order, so highestClusterId() and friends
    // report correct values for all subsequent renumbers.
    clusterColorList->sortByItemId();

    // 2b. Translate S-pinned cluster ids through the rename so a
    // pinned cluster keeps its pin under its new id.  Without this,
    // pins would be silently dropped on the next palette refresh
    // (updateClusterList prunes pinned ids whose cluster no longer
    // exists, and after a rename the OLD id is gone).
    clusterPalette.renumberPinnedIds(partialOldToNew);

    // 2c. The held matrix-scope parents ride the same rename: a scope left on
    // the OLD ids after a partial rename (renumber-to-end, Shift+S reorder)
    // would compare whichever parents inherited those numbers.
    renumberHeldScopeParents(partialOldToNew);
    // 2d. So do the pending post-edit landing and the parents queued for the
    // post-edit realign (renumberClusters translates them through its full map;
    // a partial rename did not, and left them on the old ids).
    renumberPendingParentSelection(partialOldToNew);

    // 3. Each view — rewrites shownClusters; emits its own clustersRenumbered.
    for (KlustersView* v : *viewList) {
        const bool isActive = (v == activeView);
        // Cast the const-ref to a non-const ref for the legacy view API.
        // changeClusterIds inside renumberClusters does not mutate it.
        v->renumberClusters(const_cast<QMap<int,int>&>(*full), isActive);
        v->updateTraceView(electrodeGroupID, clusterColorList, isActive);
    }

    // 4. Errormatrix / template-matrix.
    emit renumber(const_cast<QMap<int,int>&>(*full));

    if (clusterColorList->isColorChanged())
        clusterColorList->resetAllColorStatus();

    activeView->showAllWidgets();

    // Refresh palette.
    // FIBER palette, unconditionally: this pipeline renames parents and knows nothing
    // about children, so routing it by the current scope would hand parent ids to the
    // child palette and match nothing.
    // NEVER activeView->clusters() here.  That is the FIBER selection only while
    // the views are showing parents; in child scope they show the selected CHILDREN,
    // so it returns ATOM ids, and handing those to the parent palette selects
    // whatever parents carry the same numbers.  The child palette repopulates from
    // the parent selection, so it then switches to an unrelated parent and the user's
    // children vanish -- parentSlotA jumping 1983 -> 39, then 1983 -> 96.
    //
    // Conditioning that on childScopeActive was not enough, and the trace shows why:
    // slotChildSelectionChanged() sets it FALSE whenever the rebuilt child palette
    // comes up with nothing selected, which is exactly the moment the automatic
    // renumber runs.  The flag is false while the views are still showing children,
    // so the guard fell through to the very call it was added to avoid.
    //
    // The parent palette's own selection is the parent selection in BOTH scopes, by
    // definition, so take it unconditionally and map it through the rename.  No flag
    // to be wrong about.
    // A renumber changes ids, not which clusters are selected.  The list still has
    // to be refreshed either way -- the ids on it have moved.
    QList<int> activeClusters;
    for (int id : clusterPalette.selectedClusters())
        activeClusters.append(full->value(id, id));
    clusterPalette.updateClusterList();
    clusterPalette.selectItems(activeClusters);
    // Hierarchical: a parent rename (T-key renumber-to-end, Shift+S reorder,
    // watershed) leaves child->parent pointing at the dead old id, so the renamed
    // parent's children orphan and vanish from the child palette.  Re-derive the map
    // from the renamed parent spike labels and refresh the child palette.  Unlike
    // renumberClusters, this path is a direct user action (not the deferred post-edit
    // flow), so emitting hierarchyChanged here cannot re-enter that flow.
    if (childData) {
        normaliseChildIds();              // a renamed parent's self child takes the new parent + 10000
        rebuildHierarchyFromData();
        emit hierarchyChanged();
    }
}

// ---------------------------------------------------------------------------
// KlustersDoc::renumberClustersToEnd
//
// Targeted rename: each cluster in `clustersToRenumber` gets a new ID
// greater than the current global maximum, so they end up at the end of
// the (sorted-by-ID) palette.  Triggered by the palette T shortcut.
//
// Selection ordering: clusters are renamed in ascending order so the
// lowest-numbered selected cluster gets the lowest new ID
// (currentMax+1), preserving relative order at the tail.
//
// Edge cases handled by the caller (slotMoveSelectedClustersToEnd):
//   - global-max cluster filtered out (already at end)
//   - 0 / 1 (artifact / noise) filtered out
//
// Single undo entry covers the whole batch — Ctrl+Z reverts all renames
// in one step, matching the user's mental model of T as a single action.
// ---------------------------------------------------------------------------
void KlustersDoc::renumberClustersToEnd(QList<int> clustersToRenumber)
{
    // A reserved chunk cluster keeps its id.
    leaveOutReserved(clustersToRenumber, tr("Renumber to end"));
    if (clustersToRenumber.isEmpty()) return;
    if (!app()->activeView()) return;

    const QList<dataType> existing = clusteringData->clusterIds();
    if (existing.isEmpty()) return;
    int nextNewId = static_cast<int>(clusteringData->nextFreeClusterId());

    // Build the partial old→new map AND a full coverage map.
    QMap<int,int> partialOldToNew;
    QMap<int,int> fullOldToNew;
    QMap<int,int> fullNewToOld;
    for (dataType eid : existing) {
        fullOldToNew.insert(static_cast<int>(eid), static_cast<int>(eid));
        fullNewToOld.insert(static_cast<int>(eid), static_cast<int>(eid));
    }
    std::sort(clustersToRenumber.begin(), clustersToRenumber.end());
    for (int oldId : clustersToRenumber) {
        if (oldId == 0 || oldId == 1) continue;            // never rename specials
        if (!fullOldToNew.contains(oldId))     continue;   // skip missing
        const int newId = nextNewId++;
        partialOldToNew.insert(oldId, newId);
        fullOldToNew.insert(oldId, newId);
        fullNewToOld.insert(newId, oldId);
        fullNewToOld.remove(oldId);
    }
    if (partialOldToNew.isEmpty()) return;

    // Quiesce worker threads before mutating the shared cluster layout, mirroring
    // the group/delete/undo/realign paths: the id-remap rebuilds spikesByCluster
    // and swaps clusterInfoMap, which a concurrent correlogram/matrix reader would
    // torn-read.
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();

    // ── Curation log: this is a renumber, not a group ──
    logBefore(CurationLogger::ActionType::RENUMBER_PARTIAL, clustersToRenumber);

    // ── Doc-level undo snapshot (uses the renumber-specific stack so
    //    KlustersDoc::undo can detect this as a renumber action).
    prepareUndo(fullOldToNew, fullNewToOld);

    // ── Apply.
    applyClusterRename(partialOldToNew, &fullOldToNew);

    // Log post-rename.
    QList<int> newIds;
    for (int oldId : clustersToRenumber)
        newIds.append(partialOldToNew.value(oldId, oldId));
    logAfter(newIds);
}

// ---------------------------------------------------------------------------
// KlustersDoc::renumberChildrenToEnd
//
// The child-palette T: give each selected child an id above the current child
// maximum so it sorts to the end of the id-ordered child palette.
//
// This is deliberately NOT applyClusterRename() with a different pointer.  That
// pipeline shares only about three of its eight steps with a child rename, and
// the rest would actively corrupt: it drives every view's renumberClusters()
// (rewriting FIBER shownClusters through an ATOM map), renames entries in the
// parent clusterColorList, and renumbers the parent palette's S-pins.  None of
// those describe what happened when a child changes id.  Parameterising the
// shared pipeline would have meant guarding most of its body -- a shared policy
// re-expressed with exceptions, which is how this codebase's worst bugs start.
//
// What a child rename actually needs is: the child layer's own renumber, its own
// colour list kept in step, the parent<-child map re-derived because the rename
// changes childToParent's KEYS, and the child palette told to refresh and land
// on the moved children.
// ---------------------------------------------------------------------------
void KlustersDoc::renumberChildrenToEnd(QList<int> childrenToRenumber)
{
    if (!childData || childrenToRenumber.isEmpty()) return;

    // Reserve children are the artifact/noise self children; renaming them would
    // break the same special-cluster semantics the parent path protects.
    childrenToRenumber.removeAll(0);
    childrenToRenumber.removeAll(1);
    if (childrenToRenumber.isEmpty()) return;

    const QList<dataType> existing = childData->clusterIds();
    if (existing.isEmpty()) return;

    // Ascending, so a multi-child selection keeps its relative order at the end.
    std::sort(childrenToRenumber.begin(), childrenToRenumber.end());
    int nextNewId = static_cast<int>(childData->nextFreeClusterId());

    QMap<int,int> partialOldToNew;
    for (int oldId : childrenToRenumber) {
        if (!existing.contains(static_cast<dataType>(oldId))) continue;
        partialOldToNew.insert(oldId, nextNewId++);
    }
    if (partialOldToNew.isEmpty()) return;

    // renumberPartial refuses a non-injective map and one touching 0/1; the two
    // filters above and the strictly increasing nextNewId satisfy both, so a
    // refusal here would mean the child layer's map was already inconsistent.
    // Child-primary: a child renumber changes the map's KEYS, not its values --
    // the parent of each renamed child is unchanged.
    childData->renumberPartial(partialOldToNew);

    // The joint working set names ATOMS, and this is the child layer's own
    // rename, so its map is the right one to translate the held set through
    // (the parent-layer maps in renumberHeldScopeParents are the wrong id
    // space for it).  Without this the moved children drop out of the joint
    // palette at the landing below, which selects them at their NEW ids.
    for (int& c : jointChildren)
        if (partialOldToNew.contains(c)) c = partialOldToNew.value(c);
    for (int& c : scopeSortOrder)                     // same id space, same map
        if (partialOldToNew.contains(c)) c = partialOldToNew.value(c);

    // Colours follow their child, then re-sort: changeItemId mutates ids in place
    // without reordering, and the palette renders in storage order, so without the
    // sort a renamed child would still draw where its OLD id sat.
    childClusterColors().renameItems(partialOldToNew);

    // The rename changes childToParent's keys, so the derived maps must be
    // re-derived rather than patched; hierarchyChanged then makes the app
    // repopulate the child palette for the current parent.
    rebuildHierarchyFromData();
    emit hierarchyChanged();

    // Land on the children that just moved, at their new ids.
    QList<int> moved;
    for (auto it = partialOldToNew.constBegin(); it != partialOldToNew.constEnd(); ++it)
        moved.append(it.value());
    emit hierarchyChildSelectionRequested(moved);

    setModified(true);
}

// ---------------------------------------------------------------------------
// KlustersDoc::sortChildrenByExchange
//
// A sort under the child scope.  The sorted children exchange their ids among
// themselves: the set of ids stays, no spike changes parent, and no child outside
// the scope is touched.  (The parents' sort hands out 2, 3, ...; children cannot do
// that, their ids are disjoint from the parents' and shared by the whole session.)
//
// Like renumberChildrenToEnd this is not applyClusterRename() on the other layer;
// see there.
// ---------------------------------------------------------------------------
int KlustersDoc::sortChildrenByExchange(const QList<int>& order, const QString& sortName, const QString& detail)
{
    if (!childData || !matrixScopeActive() || order.isEmpty()) return -1;

    // Every entry a child in scope, named once.
    const QList<int> scopeList = matrixScopeClusters();
    const QSet<int> scope(scopeList.constBegin(), scopeList.constEnd());
    QSet<int> ids;
    for (const int c : order) {
        if (c <= 1 || ids.contains(c) || !scope.contains(c) || !childToParent.contains(c)) return -1;
        ids.insert(c);
    }

    // Who takes which id.  A self child's id goes to the first of that parent's children
    // in the order, all others in ascending order to the rest.  With one parent in scope
    // that is ascending ids throughout: self ids are below the other children's.
    QMap<int, int> to;                                  // child -> the id it takes
    QSet<int> taken;
    for (const int c : order) {
        const int p = childToParent.value(c);
        if (!hierarchyfiles::hasOffsetSelfChild(p)) continue;
        const int self = static_cast<int>(hierarchyfiles::selfChildOf(p));
        if (!ids.contains(self) || taken.contains(self) || childToParent.value(self) != p) continue;
        to.insert(c, self);
        taken.insert(self);
    }
    QList<int> free;
    for (const int id : std::as_const(ids))
        if (!taken.contains(id)) free.append(id);
    std::sort(free.begin(), free.end());
    int next = 0;
    QMap<int, int> rename;                              // only the children whose id changes
    QList<int> newOrder;                                // the order, in the new ids
    for (const int c : order) {
        if (!to.contains(c)) to.insert(c, free.at(next++));
        newOrder.append(to.value(c));
        if (to.value(c) != c) rename.insert(c, to.value(c));
    }
    const QList<int> held = std::is_sorted(newOrder.constBegin(), newOrder.constEnd()) ? QList<int>() : newOrder;
    if (rename.isEmpty()) { setScopeSortOrder(held); return 0; }

    // The rename rebuilds the child layer's row table under any reader.
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();

    const QVector<dataType> before = childData->labelByFeatureRow();
    childData->renumberPartial(rename);
    if (childData->labelByFeatureRow() == before) return -1;      // refused (it said why)

    // One SORT_ALL entry with the id of every sorted child before and after.  No cluster
    // snapshots, as for the parents' sort: no spike moves.  Its undo step is a child entry,
    // so its status is flipped by index (logChildUndoRedo).
    int logIdx = -1;
    if (curationLogger && curationLogger->isOpen()) {
        QVariantMap oldToNew;
        for (auto it = to.constBegin(); it != to.constEnd(); ++it)
            oldToNew.insert(QString::number(it.key()), it.value());
        QList<int> sortedParents = matrixScopeParents();
        std::sort(sortedParents.begin(), sortedParents.end());
        QVariantList parents;
        for (const int p : std::as_const(sortedParents)) parents << p;
        logIdx = lastLoggedActionIdx =
            curationLogger->beginAction(CurationLogger::ActionType::SORT_ALL, QList<ClusterSnapshot>());
        curationLogger->recordActionDetails({
            { QStringLiteral("layer"),      QStringLiteral("child") },
            { QStringLiteral("parents"),    parents },
            { QStringLiteral("sort"),       sortName },
            { QStringLiteral("detail"),     detail },
            { QStringLiteral("n_clusters"), static_cast<int>(order.size()) },
            { QStringLiteral("n_renamed"),  static_cast<int>(rename.size()) },
            { QStringLiteral("old_to_new"), oldToNew },
        });
        curationLogger->markCurrentActionRevertedByIndex();
    }

    UndoEntry u;
    u.child       = true;
    u.childLabels = before;
    u.childRename = rename;
    u.childOrder  = held;
    u.edit.logIdx = logIdx;
    pushUndoEntry(u);

    carryChildRename(rename);
    rebuildHierarchyFromData();                         // the maps are keyed by child id
    setScopeSortOrder(held);
    emit childPaletteRefreshRequested();                // not hierarchyChanged: no edit to follow up
    showRenamedChildren(rename);
    updateSimilarityMatrices();                         // their rows are under the old ids
    setModified(true);
    return static_cast<int>(rename.size());
}

void KlustersDoc::showRenamedChildren(const QMap<int, int>& rename)
{
    // Child ids and parent ids are disjoint, so a display that shows parents holds none
    // of these.  The ids are taken out and put back: a swap leaves the same SET of ids
    // shown, and the display would keep what it drew for the other child.
    KlustersView* active = app()->activeView();
    for (KlustersView* view : *viewList) {
        QList<int> shown = view->clusters();
        bool hit = false;
        for (int& c : shown)
            if (rename.contains(c)) { c = rename.value(c); hit = true; }
        if (!hit) continue;
        view->shownClustersUpdate(QList<int>());
        view->shownClustersUpdate(shown);
        if (view == active && childScopeActive) emit hierarchyChildSelectionRequested(shown);
    }
}

// ---------------------------------------------------------------------------
// KlustersDoc::reorderClustersByPermutation
//
// Drives the rename pipeline (SORT_ALL log entry + prepareUndo +
// applyClusterRename) from an externally-supplied cluster order.  Used by
// every renumbering sort (Shift+S and the Sort Clusters menu): the slot
// computes the order and hands it here, so all the undo/log/palette/view
// bookkeeping stays inside the doc layer where it belongs.
//
// New IDs start at 2; clusters 0 (artifact) and 1 (noise) are untouched and
// stay at the front of the palette.  Any newOrder entry referencing 0, 1,
// or a missing cluster makes the whole call a no-op (returns -1) so we never
// half-apply a rename.
// ---------------------------------------------------------------------------
int KlustersDoc::reorderClustersByPermutation(const QList<int>& requestedOrder,
                                              const QString& sortName)
{
    // A reserved chunk cluster keeps its id and takes no place in the order.  It is
    // left out of the permutation, so a sort that listed one still orders the rest:
    // a cluster the permutation does not list keeps its id (see below).
    const QList<int> newOrder = reservedclusters::withoutReserved(requestedOrder);
    if (newOrder.isEmpty()) return 0;
    if (!app()->activeView()) return -1;

    // Backstop, the doc cannot assume its caller: this is the PARENT renumber,
    // and under a child scope every sort's order names ATOMS.  The existence
    // check below cannot catch that -- after a compaction most child numerals
    // exist as parents too -- so a child-derived permutation would rename
    // unrelated parents, entirely plausibly.  Every scoped caller routes to
    // sortChildrenByExchange before reaching here; refusing is for the one
    // that forgets.
    if (matrixScopeActive()) {
        qWarning("reorderClustersByPermutation: refused under a child scope "
                 "-- the order would name atoms, not parents.");
        return -1;
    }

    const QList<dataType> existing = clusteringData->clusterIds();
    if (existing.isEmpty()) return -1;

    QSet<int> existingSet;
    for (dataType eid : existing) existingSet.insert(static_cast<int>(eid));

    // Validate: every newOrder entry must be a real, non-special cluster.
    QSet<int> seen;
    for (int cid : newOrder) {
        if (cid <= 1) return -1;
        if (!existingSet.contains(cid)) return -1;
        if (seen.contains(cid)) return -1;       // duplicates not allowed
        seen.insert(cid);
    }

    // Build maps.  We rename the listed clusters to consecutive IDs
    // starting at 2; any existing cluster NOT in newOrder keeps its
    // current ID — that's an artifact of the slot only handing us
    // clusters present in the similarity matrix, and is fine because
    // applyClusterRename uses Data::renumberPartial which preserves
    // unlisted IDs.
    QMap<int,int> partialOldToNew;
    QMap<int,int> fullOldToNew;
    QMap<int,int> fullNewToOld;
    for (dataType eid : existing) {
        const int iid = static_cast<int>(eid);
        fullOldToNew.insert(iid, iid);
        fullNewToOld.insert(iid, iid);
    }
    int nextNewId = 2;
    for (int oldId : newOrder) {
        const int newId = nextNewId++;
        if (oldId == newId) continue;          // already in target slot
        partialOldToNew.insert(oldId, newId);
        fullOldToNew.insert(oldId, newId);
        fullNewToOld.remove(oldId);
        fullNewToOld.insert(newId, oldId);
    }

    if (partialOldToNew.isEmpty()) return 0;   // already in order

    // Reject if the rename would map two old IDs to the same new ID.
    // This shouldn't happen given the per-newOrder uniqueness check
    // above PLUS the consecutive-from-2 assignment, but applyClusterRename
    // doesn't validate this, so we defend before mutating state.
    QSet<int> targets;
    for (auto it = fullOldToNew.constBegin();
         it != fullOldToNew.constEnd(); ++it)
    {
        if (targets.contains(it.value())) return -1;
        targets.insert(it.value());
    }

    // Quiesce worker threads before mutating the shared cluster layout, mirroring
    // the group/delete/undo/realign paths: the id-remap rebuilds spikesByCluster
    // and swaps clusterInfoMap, which a concurrent correlogram/matrix reader would
    // torn-read.
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();

    // The curation log gets one SORT_ALL entry holding the old -> new id map
    // of every sorted cluster.  No cluster snapshots: a sort moves no spikes,
    // so each cluster's metrics are the same before and after, and computing
    // them (two full passes over the group's spikes per cluster, before and
    // after) took most of a sort's time.  The entry is undo-paired with the
    // prepareUndo below, like any other logged action.
    if (curationLogger && curationLogger->isOpen()) {
        QVariantMap oldToNew;
        for (int i = 0; i < newOrder.size(); ++i)
            oldToNew.insert(QString::number(newOrder.at(i)), i + 2);
        lastLoggedActionIdx =
            curationLogger->beginAction(CurationLogger::ActionType::SORT_ALL,
                                        QList<ClusterSnapshot>());
        curationLogger->recordActionDetails({
            { QStringLiteral("sort"),       sortName },
            { QStringLiteral("n_clusters"), static_cast<int>(newOrder.size()) },
            { QStringLiteral("n_renamed"),  static_cast<int>(partialOldToNew.size()) },
            { QStringLiteral("old_to_new"), oldToNew },
        });
    }
    prepareUndo(fullOldToNew, fullNewToOld);
    applyClusterRename(partialOldToNew, &fullOldToNew);

    // The rename left every open curation matrix out of date (its rows are under the old
    // ids): update them, as an edit does, in every display.  Nothing launches where no
    // matrix is open.  Every sort comes through here, so none has to ask for it.
    updateSimilarityMatrices();

    return partialOldToNew.size();
}
