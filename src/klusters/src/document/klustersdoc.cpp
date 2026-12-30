#include <algorithm>
#include <utility>          // std::as_const (replaces qAsConst, deprecated in Qt 6.6)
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
#include <QThreadPool>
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
#include <QFileInfo>
#include <QStatusBar>

// application specific includes
#include "processwidget.h"
#include "klusters.h"
#include "klustersdoc.h"
#include "klustersjobpool.h"
#include "configuration.h"
#include "klustersview.h"
#include "clusterview.h"
#include "klustersdoc.h"
#include "clusterpalette.h"
#include "reservedclusters.h"
#include "clusterlabel.h"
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
#include "klustersdoc_internal.h"  // shared custody path helpers (split TUs)

extern int nbUndo;

// Chain-of-custody path helpers now live in klustersdoc_internal.h so the split
// klustersdoc_*.cpp translation units share one definition instead of each
// carrying a private anonymous-namespace copy.  Pull the three names into this TU.
using klustersdoc_internal::featureMethod;
using klustersdoc_internal::resolveFeature;
using klustersdoc_internal::stripFeatureSuffix;

KlustersDoc::KlustersDoc(QWidget* parentWin,ClusterPalette& palette,bool autoSaveOn,int interval)
    : clusterColorListUndoList(),clusterColorListRedoList(),modified(false),docUrl(),parent(parentWin),clusterPalette(palette)
  ,autoSave(autoSaveOn),savingInterval(interval),tracesProvider(nullptr),clustersProvider(nullptr),channelColorList(nullptr)
{
    // Child-primary backend, chosen per session rather than per build.  Read once
    // here so it cannot change under a running document -- the two models disagree
    // about which layer is authoritative, and switching mid-session would leave the
    // maps describing one model and the arrays the other.
    childPrimaryOn = qEnvironmentVariableIsSet("NS3_CHILD_PRIMARY");
    if (childPrimaryOn)
        qDebug().noquote() << "[childprimary] backend ENABLED: the stored child->parent "
                              "map is authoritative; .clu is its projection.";

    viewList = new QList<KlustersView*>();
    clusterColorList = nullptr;
    // Crash recovery runs on the GUI thread from a timer: it snapshots the ids
    // (as a save does) instead of letting a thread read the live Data.
    autoSaveTimer = new QTimer(this);
    connect(autoSaveTimer, &QTimer::timeout, this, &KlustersDoc::autoSaveTick);
}

KlustersDoc::~KlustersDoc(){
    NS3_DIAG() << "~KlustersDoc()";

    // Disconnect all signals between KlustersDoc and KlustersViews before
    // any object starts being destroyed.  Views are parented to Qt widgets
    // and deleted later by the parent-child hierarchy; if doc signals are
    // still connected when those deletions run, Qt dispatches into a dead
    // object and asserts "class destructor may have already run".
    for (KlustersView* v : std::as_const(*viewList)) {
        if (v) {
            QObject::disconnect(this, nullptr, v, nullptr);
            QObject::disconnect(v,    nullptr, this, nullptr);
        }
    }
    delete viewList;

    // The PCA tree's fits read the waveforms and report back to this document: let them finish.
    pcaTreeReset();

    // Pool jobs hold references to the Data objects: let every queued and
    // running job retire before Data is destroyed.  The views superseded
    // their jobs when they were torn down (and canCloseDocument() refused to
    // get here while any were active), so this normally returns at once; it
    // is the backstop for jobs orphaned by a view that died just before the
    // close.
    KlustersJobPool::drain();

    if(clusterColorList != nullptr){
        delete clusteringData;
        delete clusterColorList;
    }

    // Drop the .pending scratch copies now that nothing reads them (clusteringData, which had its
    // spk reader redirected there, is gone).  Anything worth keeping was committed to the originals
    // by Save; a close without saving discards them by design.
    removePendingFiles();
    // ... and the merged files of a stage that keeps only its added rows (rebuilt at the next open).
    removeAddedRowsFiles();

    // The rescue copies belong to a session that ended normally.  (The old
    // AutoSaveThread teardown busy-waited here for an event that could not be
    // delivered from a destructor.)
    if (autoSaveTimer) autoSaveTimer->stop();
    if (!docUrl.isEmpty()) removeRescueFiles();
}

bool KlustersDoc::idsBelongTo(const Data& layer, const QList<int>& ids,
                              const char* where) const
{
    QList<int> strangers;
    for (int id : ids)
        if (!layer.hasCluster(id))
            strangers.append(id);
    if (strangers.isEmpty())
        return true;

    // Name which layer was asked: "does not exist" reads very differently
    // depending on whether the caller meant parents or children.
    const char* layerName = (&layer == clusteringData) ? "parent"
                          : (childData && &layer == childData) ? "child"
                          : "unknown";
    QStringList shown;
    for (int i = 0; i < strangers.size() && i < 8; ++i)
        shown << QString::number(strangers.at(i));
    // qsizetype, not int: %d against a 64-bit size is undefined and prints
    // whatever happens to sit in the register.
    qWarning("%s: %d of %d cluster id(s) do not exist in the %s clustering (%s%s)"
             " - check the layer this operation names",
             where, static_cast<int>(strangers.size()),
             static_cast<int>(ids.size()), layerName,
             qPrintable(shown.join(QStringLiteral(", "))),
             strangers.size() > shown.size() ? ", ..." : "");
    return false;
}

int KlustersDoc::leaveOutChildrenOfReserved(QList<int>& children, const QString& operation) const
{
    QList<int> kept, reservedParents;
    for (int c : children) {
        const int parentId = childToParent.value(c, -1);
        if (!isReservedClusterId(parentId)) {
            kept.append(c);
        } else if (!reservedParents.contains(parentId)) {
            reservedParents.append(parentId);
        }
    }
    const int removed = static_cast<int>(children.size() - kept.size());
    if (removed > 0) {
        leaveOutReserved(reservedParents, operation);   // names the parents
        children = kept;
    }
    return removed;
}

int KlustersDoc::leaveOutReserved(QList<int>& ids, const QString& operation) const
{
    const QList<int> reserved = reservedclusters::reservedOf(ids);
    if (reserved.isEmpty()) return 0;
    ids = reservedclusters::withoutReserved(ids);
    QStringList shown;
    for (int i = 0; i < reserved.size() && i < 4; ++i)
        shown << clusterLabel(reserved.at(i));
    if (reserved.size() > shown.size()) shown << QStringLiteral("…");
    const QString note = tr("%1: left out %n reserved chunk cluster(s) (%2). Only Recluster and the "
                            "feature-space selections take spikes out of one, and nothing adds any.",
                            nullptr, static_cast<int>(reserved.size()))
                             .arg(operation, shown.join(QStringLiteral(", ")));
    qInfo().noquote() << note;
    // Shown once the operation's slot has returned: the slots end on "Ready.",
    // which would replace a note shown now.
    if (KlustersApp* mainWindow = app())
        QTimer::singleShot(0, mainWindow, [mainWindow, note] {
            mainWindow->statusBar()->showMessage(note, 8000);
        });
    return static_cast<int>(reserved.size());
}

void KlustersDoc::addView(KlustersView *view)
{
    viewList->append(view);
}

void KlustersDoc::removeView(KlustersView *view){
    viewList->removeAll(view);
}



void KlustersDoc::forceClusterRefresh(int clusterId)
{
    for (int i = 0; i < viewList->count(); ++i)
        viewList->at(i)->forceClusterRefresh(clusterId);

    // Hierarchical (.clc child layer): a parent-parent realign shifts spikes that
    // also belong to the parent's children.  A child-scoped view will NOT
    // refresh on the parent id -- KlustersView::forceClusterRefresh() only acts
    // when the id is in that view's shownClusters, which for a selected child is
    // the child ids -- so it keeps drawing pre-realign waveforms.  Mirror the
    // child propagation already done in invalidateWaveformCache(): refresh the
    // parent's children, plus the parent when clusterId is itself a child.
    // The per-view guard makes this a no-op for any view not showing the id, so
    // it costs nothing outside hierarchical mode.
    if (childData) {
        for (int kid : childrenOf(QList<int>{ clusterId }))
            for (int i = 0; i < viewList->count(); ++i)
                viewList->at(i)->forceClusterRefresh(kid);
        const int parentId = parentOfChild(clusterId);
        if (parentId > 0)
            for (int i = 0; i < viewList->count(); ++i)
                viewList->at(i)->forceClusterRefresh(parentId);
    }
}

void KlustersDoc::updateSimilarityMatrices()
{
    if (matrixHoldDepth > 0) { matrixUpdateDeferred = true; return; }   // one launch at the release
    // updateErrorMatrix()/updateTemplateMatrix()/updateResidualMatrix() each emit
    // the view's compute signal; Qt delivers it only when a matrix dock is
    // connected, so this is a no-op when none is open and a full recompute when
    // one is.  Same effect as slotUpdateErrorMatrix (the U key) but across all
    // views and driven by the atomic cluster edits rather than a manual keypress.
    for (int i = 0; i < viewList->count(); ++i) {
        KlustersView* view = viewList->at(i);
        view->updateErrorMatrix();
        view->updateTemplateMatrix();
        view->updateResidualMatrix();
        view->updateDriftMatrix();
    }
}

void KlustersDoc::setSelectedChannels(const QList<int>& channels)
{
    // Normalise first: callers hand us raw click order, possibly with repeats,
    // and a stale index if the group changed under them.  Comparing normalised
    // lists is what makes an unchanged commit free -- the waveform view commits
    // on every Ctrl release, whether or not anything actually moved.
    const int nbChannels = clusteringData ? clusteringData->nbOfchannels() : 0;
    QList<int> normalised;
    for (int c : channels) {
        if (c >= 0 && c < nbChannels && !normalised.contains(c))
            normalised.append(c);
    }
    std::sort(normalised.begin(), normalised.end());

    if (normalised == channelSelection)
        return;

    channelSelection = normalised;
    emit selectedChannelsChanged(channelSelection);
}

QList<int> KlustersDoc::getSiblingElectrodeGroups(int groupId) const
{
    QList<int> result;
    if (parameterFile.isEmpty()) return result;

    ParameterYamlReader reader;
    if (!reader.parseFile(parameterFile)) return result;
    return reader.getSiblingElectrodeGroups(groupId);
}

void KlustersDoc::setGain(int newGain){
    //Notify all the views of the modification
    for(int i =0; i<viewList->count();++i) {
        KlustersView *view = viewList->at(i);
        view->setGain(newGain);
    }

    //Get the active view.
    KlustersView* activeView = app()->activeView();

    //Ask the active view to take the modification into account immediately
    activeView->showAllWidgets();
}

void KlustersDoc::setBackgroundColor(const QColor &backgroundColor){
    //Notify all the views of the modification
    for(int i =0; i<viewList->count();++i) {
        KlustersView *view = viewList->at(i);
        view->updateBackgroundColor(backgroundColor);
    }

    //Get the active view.
    KlustersView* activeView = app()->activeView();

    //Ask the active view to take the modification into account immediately
    activeView->showAllWidgets();
}

void KlustersDoc::setMarkerSize(int size){
    for(int i = 0; i < viewList->count(); ++i){
        const QList<ViewWidget*>& views = viewList->at(i)->getViewList();
        for(ViewWidget* w : views){
            ClusterView* cv = qobject_cast<ClusterView*>(w);
            if(cv) cv->setPointSize(size);
        }
    }
}

void KlustersDoc::setSelectionLineWidth(int w){
    for(int i = 0; i < viewList->count(); ++i){
        const QList<ViewWidget*>& views = viewList->at(i)->getViewList();
        for(ViewWidget* vw : views){
            ClusterView* cv = qobject_cast<ClusterView*>(vw);
            if(cv) cv->setSelectionLineWidth(w);
        }
    }
}

void KlustersDoc::setTimeStepInSecond(int step){
    //Get the active view.
    KlustersView* activeView = app()->activeView();

    //Notify all the views of the modification
    for (KlustersView* view : *viewList)
        view->setTimeStepInSecond(step, view == activeView);

    //Ask the active view to take the modification into account immediately
    activeView->showAllWidgets();
}

void KlustersDoc::setChannelPositions(QList<int>& positions){
    //Notify all the views of the modification

    for(int i =0; i<viewList->count();++i) {
        KlustersView *view = viewList->at(i);
        view->setChannelPositions(positions);
    }

    //Get the active view.
    KlustersView* activeView = app()->activeView();

    //Ask the active view to take the modification into account immediately
    activeView->showAllWidgets();
}

void KlustersDoc::singleColorUpdate(int clusterId,KlustersView& activeView){
    //Notify all the views of the modification

    for (KlustersView* view : *viewList)
        view->singleColorUpdate(clusterId, view == &activeView);

    //Ask the active view to take the modification into account immediately
    activeView.showAllWidgets();
}

// ---------------------------------------------------------------------------
// KlustersDoc::refreshActivePalette
//
// Refresh the palette the edit actually happened in, and land the selection on
// @p toSelect.
//
// Every post-edit path used to write the pair
//
//     clusterPalette.updateClusterList();
//     clusterPalette.selectItems(...);
//
// inline -- about twenty copies, each one deciding for itself which palette to
// touch, and all but one of them naming the FIBER palette unconditionally.  In
// child scope that is the wrong palette: it rebuilds the parent list and moves the
// selection a level above the children the user just edited.  The same shape landed
// focus on the parent after a child split until it was guarded at the one handler
// that showed it; the other copies are the same bug waiting for a path that
// reaches them.
//
// The doc does not own the child palette -- the app rebuilds it from
// hierarchyChanged, which the hierarchy edits already emit -- so in child scope
// this asks for the landing and leaves the rebuild to that existing signal,
// rather than emitting hierarchyChanged from a generic helper and risking
// re-entry into the deferred post-edit flow.
// ---------------------------------------------------------------------------
void KlustersDoc::refreshActivePalette(const QList<int>& toSelect)
{
    if (childScopeActive) {
        // Rebuild, THEN land.  The first version of this helper emitted only the
        // landing and assumed the caller had emitted hierarchyChanged to rebuild.
        // That holds for the hierarchy edits, which do, and not for the nine other
        // converted paths, which do not -- so they selected children in a list that had
        // never been repopulated: the merged-away child still listed, a split's new
        // children missing, the landing pointing at stale rows.  The parent branch below
        // rebuilds for itself; this one has to as well, and the asymmetry was the bug.
        emit childPaletteRefreshRequested();
        if (!toSelect.isEmpty())
            emit hierarchyChildSelectionRequested(toSelect);
        return;
    }
    clusterPalette.updateClusterList();
    clusterPalette.selectItems(toSelect);
}

void KlustersDoc::shownClustersUpdate(const QList<int>& clustersToShow,KlustersView& activeView){
    // Use the colours of whichever clustering is active (parent or child).
    ItemColors* colors = activeColorList ? activeColorList : clusterColorList;
    if(colors->isColorChanged()){
        //Notify all the views of the modification

        for (KlustersView* view : *viewList)
            view->updateColors(view == &activeView);

        //Reset the color status in clusterColors
        colors->resetAllColorStatus();

        //Update the palette of clusters -- only for the parent clustering; the
        //child palette is rebuilt explicitly by the app, never from here (which
        //would otherwise overwrite the parent palette with child data).
        if(!childScopeActive){
            clusterPalette.updateClusterList();
            clusterPalette.selectItems(clustersToShow);
        }
    }

    //The new selection of clusters only means for the active view
    activeView.shownClustersUpdate(clustersToShow);

    //update the TraceView if any
    activeView.updateTraceView(electrodeGroupID,colors,true);

    // Curation log: the comparison that was on screen ends here.  The child palette's
    // selection arrives through this same call, with the child layer active.
    noteShownParents(clustersToShow, childScopeActive && childData);
}

void KlustersDoc::shownClustersUpdate(const QList<int>& clustersToShow){
    //Update the palette of cluster
    clusterPalette.selectItems(clustersToShow);

    //Get the active view.
    KlustersView* activeView = app()->activeView();

    //The new selection of clusters only means for the active view
    activeView->shownClustersUpdate(clustersToShow);

    //update the TraceView if any
    activeView->updateTraceView(electrodeGroupID,clusterColorList,true);
}

// ── cluster masking ─────────────────────────────────────────────────────────

void KlustersDoc::setMaskKeeping(const QList<int>& clustersToKeep){
    const QSet<int> keep(clustersToKeep.constBegin(),clustersToKeep.constEnd());
    maskedClusters.clear();
    const QList<dataType> all = clusteringData->clusterIds();
    for(dataType id : all){
        const int cid = static_cast<int>(id);
        if(!keep.contains(cid))
            maskedClusters.insert(cid);
    }
    applyMask();
}

void KlustersDoc::clearMask(){
    if(maskedClusters.isEmpty())
        return;
    maskedClusters.clear();
    applyMask();
}

void KlustersDoc::applyMask(){
    //Palette: rebuild so the active list omits masked clusters.
    clusterPalette.updateClusterList();

    //Views: drop any masked cluster that is currently shown (foreground only
    //unmasked clusters).  We do NOT force-show the rest — focusing the view on
    //a subset (e.g. a time chunk) is the caller's decision via shownClustersUpdate.
    KlustersView* activeView = app() ? app()->activeView() : nullptr;
    if(activeView){
        const QList<int> shown = activeView->clusters();
        QList<int> kept;
        kept.reserve(shown.size());
        for(int id : shown)
            if(!maskedClusters.contains(id))
                kept.append(id);
        if(kept.size() != shown.size())
            shownClustersUpdate(kept);
    }
}

int KlustersDoc::setReservedClustersShown(bool shown){
    reservedShown = shown;
    if(!clusteringData)
        return 0;                                  // no document: the next one opens with it

    int count = 0;
    for(dataType id : clusteringData->clusterIds())
        if(isReservedClusterId(id)) ++count;

    // The parent palette lists them or not (ClusterPalette::updateClusterList).  Its
    // selection stays, less the clusters now hidden.
    const QList<int> selected = clusterPalette.selectedClusters();
    clusterPalette.updateClusterList();
    clusterPalette.selectItems(shown ? selected : reservedclusters::withoutReserved(selected));
    // Nothing to take out of the displays when they come back, or while the
    // displays show children (the child scope: a child is not a reserved cluster).
    if(shown || childScopeActive)
        return count;

    // Hidden: no display keeps showing one.
    KlustersView* activeView = app() ? app()->activeView() : nullptr;
    ItemColors* colors = activeColorList ? activeColorList : clusterColorList;
    for(KlustersView* view : *viewList){
        const QList<int> kept = reservedclusters::withoutReserved(view->clusters());
        if(kept.size() == view->clusters().size())
            continue;
        view->shownClustersUpdate(kept);
        if(view == activeView)
            view->updateTraceView(electrodeGroupID, colors, true);
    }
    return count;
}

// ── time-chunk curation ─────────────────────────────────────────────────────
void KlustersDoc::enterChunkMode(double chunkMinutes, double overlapMinutes, int minSpikes){
    const double fs = clusteringData->getSamplingRate();   // Hz (samples per second)
    if(chunkMinutes <= 0.0 || fs <= 0.0)
        return;
    const double samplesPerMinute = 60.0 * fs;
    chunkLenSamples     = static_cast<long>(chunkMinutes   * samplesPerMinute);
    chunkOverlapSamples = static_cast<long>(overlapMinutes * samplesPerMinute);
    chunkMinSpikes      = (minSpikes < 1) ? 1 : minSpikes;
    sessionMaxSamples   = clusteringData->maxTimeInRecordingUnits();
    nbChunks = (chunkLenSamples > 0)
               ? static_cast<int>((sessionMaxSamples + chunkLenSamples - 1) / chunkLenSamples)
               : 0;
    if(nbChunks < 1)
        nbChunks = 1;
    chunkMode = true;
    currentChunkIndex = 0;
    applyChunkWindow();
}

void KlustersDoc::exitChunkMode(){
    if(!chunkMode)
        return;
    chunkMode = false;
    clearMask();
}

bool KlustersDoc::nextChunk(){
    if(!chunkMode || currentChunkIndex + 1 >= nbChunks)
        return false;
    ++currentChunkIndex;
    applyChunkWindow();
    return true;
}

bool KlustersDoc::prevChunk(){
    if(!chunkMode || currentChunkIndex <= 0)
        return false;
    --currentChunkIndex;
    applyChunkWindow();
    return true;
}

void KlustersDoc::chunkTimeWindow(int index, long& t0, long& t1) const{
    t0 = static_cast<long>(index) * chunkLenSamples - chunkOverlapSamples;
    t1 = static_cast<long>(index + 1) * chunkLenSamples + chunkOverlapSamples;
    if(t0 < 0)
        t0 = 0;
}

void KlustersDoc::applyChunkWindow(){
    long t0, t1;
    chunkTimeWindow(currentChunkIndex, t0, t1);
    const QList<int> present = clusteringData->clustersInTimeWindow(t0, t1, chunkMinSpikes);
    setMaskKeeping(present);        // mask everything not in this chunk (rebuilds palette, drops masked from view)
    shownClustersUpdate(present);   // foreground the chunk's clusters
}

void KlustersDoc::shownClustersUpdate(const QList<int>& clustersToShow,const QList<int>& previousSelectedClusterPairs){
    //Get the clusters currently selected
    QList<int> currentShownClusters = clusterPalette.selectedClusters();

    //Add the clusters which were shown and not part of the previous selected cluster pairs
    QList<int> mergedClusters = clustersToShow;
    for (int c : currentShownClusters)
        if (!previousSelectedClusterPairs.contains(c)) mergedClusters.append(c);

    //Update the palette of cluster
    clusterPalette.selectItems(mergedClusters);

    //Get the active view.
    KlustersView* activeView = app()->activeView();

    //The new selection of clusters only means for the active view
    activeView->shownClustersUpdate(mergedClusters);

    //update the TraceView if any
    activeView->updateTraceView(electrodeGroupID,clusterColorList,true);
}

void KlustersDoc::showAllClustersExcept(const QList<int>& clustersToHide){

    QList<dataType> clusterList = clusteringData->clusterIds();
    QList<int> clustersToShow;

    QList<dataType>::iterator clustersToAdd;
    for(clustersToAdd = clusterList.begin(); clustersToAdd != clusterList.end(); ++clustersToAdd ){
        const int id = static_cast<int>(*clustersToAdd);
        if(clustersToHide.contains(id)) continue;
        if(!reservedShown && isReservedClusterId(id)) continue;   // hidden (View menu)
        clustersToShow.append(id);
    }

    //Update the palette of cluster
    clusterPalette.selectItems(clustersToShow);

    //Get the active view.
    KlustersView* activeView = app()->activeView();

    //The new selection of clusters only means for the active view
    activeView->shownClustersUpdate(clustersToShow);

    //update the TraceView if any
    activeView->updateTraceView(electrodeGroupID,clusterColorList,true);
}

void KlustersDoc::addClustersToActiveView(const QList<int>& clustersToShow){
    //Get the clusters currently selected
    QList<int> currentShownClusters = clusterPalette.selectedClusters();

    QList<int> mergedClusters = clustersToShow;
    for (int v : currentShownClusters)
        mergedClusters.append(v);

    //Update the palette of cluster
    clusterPalette.selectItems(mergedClusters);

    //Get the active view.
    KlustersView* activeView = app()->activeView();

    //The new selection of clusters only means for the active view
    activeView->shownClustersUpdate(mergedClusters);

    //update the TraceView if any
    activeView->updateTraceView(electrodeGroupID,clusterColorList,true);
}

void KlustersDoc::createProviders(){
    const QString datUrl = sessionBase() + QStringLiteral(".dat");

    int resolution = clusteringData->getResolution();
    int voltageRange = clusteringData->getVoltageRange();
    double samplingRate = clusteringData->getSamplingRate();
    int channelNb = clusteringData->getTotalNbChannels();

    //Create the tracesProviders
    tracesProvider = new TracesProvider(datUrl,channelNb,
                                        resolution,samplingRate,clusteringData->getOffset());


    acquisitionGain = static_cast<int>(0.5 +
                                       static_cast<float>(pow(static_cast<double>(2),static_cast<double>(resolution))
                                                          / static_cast<float>(voltageRange * 1000))
                                       * clusteringData->getAmplification());

    //the screen grain is fixed to 0.2
    float screenGain = 0.2;
    gain = static_cast<int>(0.5 + screenGain * static_cast<float>(acquisitionGain));

    //Create the colorlist
    //Constructs the channelColorList, assign to all the channels the same blue color.
    //Put all the channels of the spike group corresponding to the open file in the same group(the electrodeGroupID)
    channelColorList = new ChannelColors();
    QColor color;
    QList<int> group;
    color.setHsv(210,200,255);

    QList<int>& currentChannels =  clusteringData->getCurrentChannels();
    QList<int>::const_iterator iterator;
    for(iterator = currentChannels.begin(); iterator != currentChannels.end(); ++iterator){
        channelColorList->append(*iterator,color);
        displayChannelsGroups.insert(*iterator,electrodeGroupID.toInt());
        channelsSpikeGroups.insert(*iterator,electrodeGroupID.toInt());
        group.append(*iterator);
    }

    displayGroupsChannels.insert(electrodeGroupID.toInt(),group);
    spikeGroupsChannels.insert(electrodeGroupID.toInt(),group);

    ////Put all the other channels in the trash group (group 0).
    QList<int> trashGroup;
    for(int i = 0; i < channelNb; ++i){
        if(!currentChannels.contains(i)){
            channelColorList->append(i,color);
            displayChannelsGroups.insert(i,0);
            channelsSpikeGroups.insert(i,0);
            trashGroup.append(i);
        }
    }

    displayGroupsChannels.insert(0,trashGroup);
    spikeGroupsChannels.insert(0,trashGroup);

    clustersProvider = new ClustersProvider(docUrl,samplingRate,samplingRate,*clusteringData,tracesProvider->getTotalNbSamples());
    // The trace view draws the collision rows' partners too: the provider asks the document.
    clustersProvider->setPartnerSource([this](dataType start, dataType end, bool withFit) {
        std::vector<ClustersProvider::Partner> out;
        for (CollisionPartnerMark& m : collisionPartnersBetween(start, end, withFit)) {
            ClustersProvider::Partner p;
            p.index = static_cast<long>(m.time - start); p.rowIndex = static_cast<long>(m.rowTime - start);
            p.cluster = m.partnerCluster; p.rowCluster = m.rowCluster;
            p.part = std::move(m.part); p.nSamp = m.nSamp; p.nChan = m.nChan; p.peak = m.peak;
            out.push_back(std::move(p));
        }
        return out;
    }, currentChannels);

    //The current cluster file contains the data for the unique display group.
    QList<int> list;
    list.append(electrodeGroupID.toInt());
    displayGroupsClusterFile.insert(electrodeGroupID.toInt(),list);
}


void KlustersDoc::showUserClusterInformation(){
    clusterPalette.showUserClusterInformation(electrodeGroupID.toInt());
}

// ============================================================================
// Curation logger helpers
// ============================================================================

void KlustersDoc::logBefore(CurationLogger::ActionType action,
                             const QList<int>& clusterIds)
{
    if (!curationLogger || !curationLogger->isOpen() || clusterIds.isEmpty())
        return;

    QList<ClusterSnapshot> snaps = snapshotClusters(clusterIds);

    // Stamp each snapshot with this cluster's prior action count, then increment.
    for (ClusterSnapshot& s : snaps) {
        s.actionHistoryDepth = clusterActionCount.value(s.clusterId, 0);
        clusterActionCount[s.clusterId]++;
    }

    lastLoggedActionIdx = curationLogger->beginAction(action, snaps);
    logActionOpen = true;
    pcaTreeBefore(action, clusterIds, 0);
}

void KlustersDoc::logAfter(const QList<int>& clusterIds)
{
    if (!curationLogger || !curationLogger->isOpen())
        return;
    // Without an open block there is nothing to commit onto: committing
    // anyway would attach these snapshots to some PREVIOUS action's entry
    // (commitAction targets the newest entry unconditionally).  This arises
    // when the matching logBefore was skipped -- logger toggled, empty id
    // list, or a scope-gated call site.
    if (!logActionOpen)
        return;
    logActionOpen = false;
    if (clusterIds.isEmpty())
        return;   // block closed; the entry keeps its before-only records

    QList<ClusterSnapshot> snaps = snapshotClusters(clusterIds);
    // Preserve action_history_depth for result clusters (they were just created
    // or modified, so their count is the depth inherited from the action).
    for (ClusterSnapshot& s : snaps)
        s.actionHistoryDepth = clusterActionCount.value(s.clusterId, 0);

    curationLogger->commitAction(snaps);
    pcaTreeAfter(clusterIds);
}

void KlustersDoc::logAfterNotUndoable(const QList<int>& clusterIds)
{
    if (!curationLogger || !curationLogger->isOpen() || !logActionOpen)
        return;
    logAfter(clusterIds);
    // The entry just committed has no Data-undo twin; exempt it from the
    // undo/redo status walk (see CurationLogger::markCurrentActionNotUndoable).
    curationLogger->markCurrentActionNotUndoable();
}

void KlustersDoc::logChildBefore(CurationLogger::ActionType action, const QList<int>& childIds)
{
    if (!curationLogger || !curationLogger->isOpen() || childIds.isEmpty() || !childData)
        return;
    QList<ClusterSnapshot> snaps = snapshotClusters(childIds, 3.0, /*childLayer=*/true);
    lastLoggedActionIdx = curationLogger->beginAction(action, snaps);
    childEditLogIdx = lastLoggedActionIdx;
    logActionOpen = true;
    pcaTreeBefore(action, childIds, 1);
}

void KlustersDoc::logChildAfter(const QList<int>& childIds)
{
    if (!curationLogger || !curationLogger->isOpen() || !logActionOpen)
        return;
    logActionOpen = false;
    if (!childIds.isEmpty() && childData) {
        curationLogger->commitAction(snapshotClusters(childIds, 3.0, /*childLayer=*/true));
        pcaTreeAfter(childIds);
    }
    // Its step of the undo history is a child entry, not a level of the parent Data:
    // the entry is flipped by index when that step is undone (logChildUndoRedo).
    curationLogger->markCurrentActionRevertedByIndex();
}

void KlustersDoc::logChildUndoRedo(bool redo, const QList<int>& added, const QList<int>& modified_,
                                   const QList<int>& deleted, int revertsActionIdx)
{
    if (!curationLogger || !curationLogger->isOpen())
        return;
    auto lst = [](const QList<int>& l) { QVariantList v; for (int x : l) v << x; return v; };
    curationLogger->beginAction(redo ? CurationLogger::ActionType::REDO : CurationLogger::ActionType::UNDO,
                                QList<ClusterSnapshot>());
    curationLogger->recordActionDetails({
        { QStringLiteral("layer"),    QStringLiteral("child") },
        { QStringLiteral("added"),    lst(added) },
        { QStringLiteral("modified"), lst(modified_) },
        { QStringLiteral("deleted"),  lst(deleted) },
        // The child edit this reverts or replays (-1: that edit was not logged).  Its own
        // entry is flipped below while it is still buffered; this link holds either way.
        { QStringLiteral("reverts_action_idx"), revertsActionIdx },
    });
    curationLogger->markCurrentActionNotUndoable();
    curationLogger->setUndone(revertsActionIdx, !redo);
}

void KlustersDoc::setLogTrigger(const QString& trigger)
{
    if (curationLogger && curationLogger->isOpen())
        curationLogger->setTrigger(trigger);
}

void KlustersDoc::noteLogContext(const QMap<QString, QVariant>& context)
{
    if (curationLogger && curationLogger->isOpen())
        curationLogger->noteContext(context);
}

void KlustersDoc::closeUnappliedRealignLog()
{
    if (!curationLogger || !curationLogger->isOpen() || !logActionOpen)
        return;
    curationLogger->recordActionDetails({ { QStringLiteral("edit"),    QStringLiteral("realign") },
                                          { QStringLiteral("outcome"), QStringLiteral("not_applied") } });
    logActionOpen = false;                             // before-only: nothing changed
    curationLogger->markCurrentActionNotUndoable();
}

void KlustersDoc::noteShownParents(const QList<int>& shown, bool childLayer)
{
    QList<int> now = shown;
    std::sort(now.begin(), now.end());
    if (now == consideredSel && childLayer == consideredChildLayer)
        return;                       // a redraw of the same comparison: the clock keeps running
    const qint64 t = QDateTime::currentMSecsSinceEpoch();
    const double dwell = (t - consideredSinceMs) / 1000.0;
    // The comparison that just ended.  Logged when it was a real one: two to four
    // clusters of one layer (not the bins), on screen long enough to have been
    // looked at, and not merged or taken apart -- those are logged as the edits
    // they are.  Skipped while another action's block is open (the selection moves
    // during an edit).
    const bool onChild = consideredChildLayer && childData;
    QList<int> was;
    for (int c : consideredSel) {
        if (c <= 1) continue;
        if (onChild ? childToParent.contains(c) : (clusteringData && clusterHasMembers(c))) was.append(c);
    }
    if (curationLogger && curationLogger->isOpen() && !logActionOpen && !consideredActed
            && consideredChildLayer == onChild
            && was.size() >= 2 && was.size() <= 4 && was.size() == consideredSel.size()
            && dwell >= consideredMinDwellS) {
        curationLogger->beginAction(CurationLogger::ActionType::CONSIDERED, QList<ClusterSnapshot>());
        const bool recommended = !onChild && (was == recommendedSel);
        const Data& d0 = onChild ? *childData : parentData();
        for (int i = 0; i < was.size(); ++i)
            for (int j = i + 1; j < was.size(); ++j) {
                QMap<QString, QVariant> d = d0.pairEvidence(was[i], was[j], pairShapeSources());
                d.insert(QStringLiteral("detail"), QStringLiteral("pair"));
                d.insert(QStringLiteral("layer"), onChild ? QStringLiteral("child") : QStringLiteral("parent"));
                d.insert(QStringLiteral("role"), QStringLiteral("considered"));
                d.insert(QStringLiteral("dwell_s"), dwell);
                d.insert(QStringLiteral("n_shown"), static_cast<int>(was.size()));
                d.insert(QStringLiteral("recommended"), recommended);
                if (onChild) {
                    // Children are compared inside a parent as a rule; across parents the
                    // question is a different one (should the parents be one).
                    const int pa = childToParent.value(was[i], -1), pb = childToParent.value(was[j], -1);
                    d.insert(QStringLiteral("parent_a"), pa);
                    d.insert(QStringLiteral("parent_b"), pb);
                    d.insert(QStringLiteral("same_parent"), pa == pb);
                }
                curationLogger->recordActionDetails(d);
            }
        curationLogger->markCurrentActionNotUndoable();
    }
    consideredSel = now;
    consideredChildLayer = childLayer;
    consideredSinceMs = t;
    consideredActed = false;
    if (childLayer || now != recommendedSel) recommendedSel.clear();
}

void KlustersDoc::logChildSeparation(const QList<int>& leaving)
{
    if (!curationLogger || !curationLogger->isOpen() || !childData)
        return;
    const double dwell = (QDateTime::currentMSecsSinceEpoch() - consideredSinceMs) / 1000.0;
    QList<int> sorted = leaving; std::sort(sorted.begin(), sorted.end());
    const bool wasShown = consideredChildLayer && sorted == consideredSel;
    int written = 0;
    for (int c : leaving) {
        if (written >= 12) break;                      // a mass move is not a judgement per child
        const int parentId = childToParent.value(c, -1);
        if (c <= 1 || parentId < 0) continue;
        int stay = -1; long stayN = 0;
        for (int s : parentToChildren.value(parentId)) {
            if (leaving.contains(s)) continue;
            const long n = static_cast<long>(childData->nbOfSpikes(s));
            if (n > stayN) { stayN = n; stay = s; }
        }
        if (stay < 0) continue;                        // the whole parent leaves: nothing it left
        QMap<QString, QVariant> d = childData->pairEvidence(c, stay, pairShapeSources());
        d.insert(QStringLiteral("detail"), QStringLiteral("pair"));
        d.insert(QStringLiteral("layer"), QStringLiteral("child"));
        d.insert(QStringLiteral("role"), QStringLiteral("leaving_vs_largest_staying"));
        d.insert(QStringLiteral("parent"), parentId);
        d.insert(QStringLiteral("n_leaving"), static_cast<int>(leaving.size()));
        d.insert(QStringLiteral("dwell_s"), dwell);
        d.insert(QStringLiteral("selection_matches"), wasShown);
        curationLogger->recordActionDetails(d);
        ++written;
    }
    if (consideredChildLayer) consideredActed = true;  // the children on screen were acted on
}

void KlustersDoc::logPairShape(Data& d, int a, int b, const QString& role, const QString& edit,
                               bool onChild, const QMap<QString, QVariant>& extra)
{
    if (!curationLogger || !curationLogger->isOpen() || !logActionOpen)
        return;
    if (a <= 1 || b <= 1 || a == b || d.nbOfSpikes(a) == 0 || d.nbOfSpikes(b) == 0)
        return;
    QMap<QString, QVariant> r = d.pairEvidence(a, b, pairShapeSources());
    r.insert(QStringLiteral("detail"), QStringLiteral("pair"));
    r.insert(QStringLiteral("role"), role);
    r.insert(QStringLiteral("edit"), edit);
    r.insert(QStringLiteral("layer"), onChild ? QStringLiteral("child") : QStringLiteral("parent"));
    for (auto it = extra.constBegin(); it != extra.constEnd(); ++it) r.insert(it.key(), it.value());
    curationLogger->recordActionDetails(r);
}

void KlustersDoc::logPieceShapes(Data& d, QList<int> pieces, const QString& edit, bool onChild,
                                 int kMax)
{
    if (!curationLogger || !curationLogger->isOpen() || !logActionOpen)
        return;
    pieces.erase(std::remove_if(pieces.begin(), pieces.end(),
                                [&](int c) { return c <= 1 || d.nbOfSpikes(c) == 0; }), pieces.end());
    std::sort(pieces.begin(), pieces.end());
    pieces.erase(std::unique(pieces.begin(), pieces.end()), pieces.end());
    std::stable_sort(pieces.begin(), pieces.end(),
                     [&](int x, int y) { return d.nbOfSpikes(x) > d.nbOfSpikes(y); });
    while (pieces.size() > kMax) pieces.removeLast();
    for (int i = 0; i < pieces.size(); ++i)
        for (int j = i + 1; j < pieces.size(); ++j)
            logPairShape(d, pieces[i], pieces[j], QStringLiteral("split_parts"), edit, onChild,
                         { { QStringLiteral("n_pieces"), static_cast<int>(pieces.size()) } });
}

void KlustersDoc::beginGesture(const QString& kind, const QMap<QString, QVariant>& plan)
{
    // One command, one undo step: every undo level pushed until the matching
    // endGesture (nested commands included) carries this group.
    undoHistory.beginGroup();
    if (curationLogger && curationLogger->isOpen())
        curationLogger->beginGesture(kind, plan);
}

void KlustersDoc::endGesture(const QMap<QString, QVariant>& outcome)
{
    undoHistory.endGroup();
    if (curationLogger && curationLogger->isOpen())
        curationLogger->endGesture(outcome);
}

void KlustersDoc::beginRealignBatchLog(const QList<int>& /*clusterIds*/)
{
    // Enable the batch-scoped centroid cache.  Per-cluster realign logging stays
    // ON; each cluster's logBefore/logAfter reuses one computeAllCentroids()
    // pass (populated lazily on the first snapshot, inside the realign worker)
    // instead of recomputing the full-dataset centroids twice per cluster.
    centroidCache.clear();
    centroidCacheValid   = false;
    centroidCacheEnabled = true;
}

void KlustersDoc::endRealignBatchLog()
{
    // Tear down the batch cache so subsequent snapshots are exact again.
    centroidCacheEnabled = false;
    centroidCacheValid   = false;
    centroidCache.clear();
}

int KlustersDoc::clusterOfSpikeNearestTime(long recordingSample, long* outNearestTime,
                                           long* outDelta, long* outScanned) const
{
    // Search the ACTIVE clustering layer so the returned id is in the same space the selection
    // primitives (selectFromMatrix / addFromMatrix) expect, and so the spike times read belong to
    // those clusters.  Time is the feature table's last dimension, stored in recording units.
    Data& d = data();
    const int timeDim = d.nbOfDimensions();
    long bestTime = 0, bestDelta = -1, scanned = 0;
    int  bestCluster = -1;
    const QList<dataType> ids = d.clusterIds();
    for(int c = 0; c < ids.size(); ++c){
        const dataType cid = ids.at(c);
        Data::Iterator it = d.iterator(cid);
        for(; it.hasNext(); it.next()){
            const long t = static_cast<long>(it(timeDim));
            const long delta = (t >= recordingSample) ? (t - recordingSample) : (recordingSample - t);
            ++scanned;
            if(bestDelta < 0 || delta < bestDelta){
                bestDelta   = delta;
                bestTime    = t;
                bestCluster = static_cast<int>(cid);
            }
        }
    }
    if(outNearestTime) *outNearestTime = bestTime;
    if(outDelta)       *outDelta       = bestDelta;
    if(outScanned)     *outScanned     = scanned;
    return bestCluster;
}

long KlustersDoc::nextSpikeTimeAfter(long recordingSample) const
{
    // Scan the ACTIVE layer's full spike set for the smallest time strictly greater than
    // recordingSample (time is the feature table's last dimension, recording units).
    Data& d = data();
    const int timeDim = d.nbOfDimensions();
    long best = -1;
    const QList<dataType> ids = d.clusterIds();
    for(int c = 0; c < ids.size(); ++c){
        Data::Iterator it = d.iterator(ids.at(c));
        for(; it.hasNext(); it.next()){
            const long t = static_cast<long>(it(timeDim));
            if(t > recordingSample && (best < 0 || t < best)) best = t;
        }
    }
    return best;
}

long KlustersDoc::previousSpikeTimeBefore(long recordingSample) const
{
    // Mirror of nextSpikeTimeAfter: the largest spike time strictly less than recordingSample.
    Data& d = data();
    const int timeDim = d.nbOfDimensions();
    long best = -1;
    const QList<dataType> ids = d.clusterIds();
    for(int c = 0; c < ids.size(); ++c){
        Data::Iterator it = d.iterator(ids.at(c));
        for(; it.hasNext(); it.next()){
            const long t = static_cast<long>(it(timeDim));
            if(t < recordingSample && t > best) best = t;
        }
    }
    return best;
}
