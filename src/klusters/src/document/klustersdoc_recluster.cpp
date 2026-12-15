// klustersdoc_recluster.cpp — KlustersDoc reclustering subsystem.
//
// Part of the klustersdoc.cpp decomposition: this translation unit implements the
// feature-file creation and reclustering-integration methods of KlustersDoc (the
// declarations remain in klustersdoc.h; this is a mechanical relocation, no logic
// change).  Carries the same include preamble as klustersdoc.cpp so every symbol
// the moved code uses resolves identically.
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

// ─────────────────────────────────────────────────────────────────────────
// Reclustering: feature-file creation + reclustered-cluster integration.
// (moved verbatim from klustersdoc.cpp)
// ─────────────────────────────────────────────────────────────────────────

int KlustersDoc::createFeatureFile(QList<int>& clustersToRecluster,const QString& reclusteringFetFileName){
    QFile fetFile(reclusteringFetFileName);
    if(!fetFile.open(QIODevice::WriteOnly))
        return OPEN_ERROR;

    //Create the file
    // Route through the ACTIVE clustering and pin it for the async integrate.
    // data() == clusteringData when no child is active (parent path unchanged),
    // == childData in hierarchical mode (recluster the selected child).
    reclusterTarget = &data();
    reclusterTarget->createFeatureFile(clustersToRecluster,fetFile);
    fetFile.close();
    if(fetFile.error() == QFile::NoError)
        return OK;
    else
        return CREATION_ERROR;
}

int KlustersDoc::createFeatureFileAgainst(int mixed, const QList<int>& references, const QString& reclusteringFetFileName){
    QFile fetFile(reclusteringFetFileName);
    if(!fetFile.open(QIODevice::WriteOnly))
        return OPEN_ERROR;
    reclusterTarget = &data();                         // pinned for the async integrate, as createFeatureFile does
    const qint64 nMixed = static_cast<qint64>(reclusterTarget->clusterSpkIndices(mixed).size());
    const qint64 cap = reclusterReferenceCapOverride > 0 ? reclusterReferenceCapOverride : reclusterReferenceCap(nMixed);
    reclusterReferenceCapOverride = 0;
    reclusterTarget->createFeatureFileAgainst(mixed, references, static_cast<dataType>(cap), fetFile);
    fetFile.close();
    // Header only (4 bytes) or nothing: the pool could not be written.
    if(fetFile.error() != QFile::NoError || QFileInfo(reclusteringFetFileName).size() <= 4)
        return CREATION_ERROR;
    return OK;
}

// patch78 — wrapper for the mean-subtracted sub-dimensional path.
// Returns one of the standard enum values (OK / OPEN_ERROR /
// CREATION_ERROR) to avoid colliding the success path's K+1 dim count
// with the enum codes (CREATION_ERROR=8, SAVE_ERROR=5, UPLOAD_ERROR=6,
// INCORRECT_CONTENT=7, etc.).  The actual number of dimensions written
// is returned via the *nDimWritten out-parameter so the caller can
// build the right %features bit-string.
int KlustersDoc::createMeanSubtractedSubdimFeatureFile(
        int clusterId, int K,
        const QString& reclusteringFetFileName,
        int* nDimWritten,
        QVector<double>* eigvalsOut)
{
    if (nDimWritten) *nDimWritten = 0;
    QFile fetFile(reclusteringFetFileName);
    if (!fetFile.open(QIODevice::WriteOnly)) return OPEN_ERROR;
    reclusterTarget = &data();
    const int nDim = reclusterTarget->createMeanSubtractedSubdimFeatureFile(
        clusterId, K, fetFile, eigvalsOut);
    // createMeanSubtractedSubdimFeatureFile closes fetFile internally
    // (it re-opens via fopen for binary I/O).
    if (nDim <= 0) return CREATION_ERROR;
    if (nDimWritten) *nDimWritten = nDim;
    return OK;
}

// Wrapper for the raw-waveform median-residual path.  Same enum/out-parameter
// contract as createMeanSubtractedSubdimFeatureFile.  Pools the spikes of all
// @p clusterIds before taking the median waveform.
int KlustersDoc::createMedianWaveformResidualFeatureFile(
        const QList<int>& clusterIds, int K,
        const QString& reclusteringFetFileName,
        int* nDimWritten,
        QVector<double>* eigvalsOut)
{
    if (nDimWritten) *nDimWritten = 0;
    QFile fetFile(reclusteringFetFileName);
    if (!fetFile.open(QIODevice::WriteOnly)) return OPEN_ERROR;
    reclusterTarget = &data();
    const int nDim = reclusterTarget->createMedianWaveformResidualFeatureFile(
        clusterIds, K, fetFile, eigvalsOut);
    if (nDim <= 0) return CREATION_ERROR;
    if (nDimWritten) *nDimWritten = nDim;
    return OK;
}

// patch81 — Remove the staged YAML (and .yml fallback) that
// KlustersApp::slotRecluster copied next to the temp .fet so that
// KlustaKwikYaml.cpp's tryPath("<fileBase>", ".yaml") would find it.
//
// The temp YAML lives next to reclusteringFetFileName with the same
// basename but a different extension.  Strip ".fet.<elecID>" off the
// end and try .yaml + .yml.  Failures are silent: the file may not
// exist (orig YAML was missing, or this is a second-attempt cleanup
// where a prior call already removed it), and either case is fine.
static void patch81_cleanupTempYaml(const QString& reclusteringFetFileName)
{
    const int dotFet = reclusteringFetFileName.lastIndexOf(
        QLatin1String(".fet."));
    if (dotFet < 0) return;
    const QString base = reclusteringFetFileName.left(dotFet);
    const QString yamlPath = base + QLatin1String(".yaml");
    const QString ymlPath  = base + QLatin1String(".yml");
    if (QFile::exists(yamlPath)) QFile::remove(yamlPath);
    if (QFile::exists(ymlPath))  QFile::remove(ymlPath);
    // KlustaKwik's model file under the temporary name (<base>.model.<group>, written with
    // -fSaveModel 1): nothing reads it and the name it carries is gone with the run.
    QFile::remove(base + QLatin1String(".model.")
                  + reclusteringFetFileName.mid(reclusteringFetFileName.lastIndexOf(QLatin1Char('.')) + 1));
}

int KlustersDoc::integrateReclusteredClusters(QList<int>& clustersToRecluster,QList<int>& reclusteredClusterList,QString reclusteringFetFileName){

    // A recluster against references changes the mixed cluster only: for the log, the undo
    // step and every view this is a recluster of that one cluster.
    const bool against = reclusterAgainst;
    reclusterAgainst = false;
    if (against) {
        const Data* pinned = reclusterTarget ? reclusterTarget : clusteringData;
        clustersToRecluster = QList<int>{ pinned->reclusterAgainstReport().mixed };
    }

    // Capture cluster state before KlustaKwik's output is integrated
    // Parent scope only: a hierarchical recluster pins childData as its
    // target (reclusterTarget), pushes onto CHILDDATA's stack, and its ids
    // are child ids -- same three reasons the split/delete sites gate.  The
    // bracket guard turns the error-path and success logAfter calls into
    // no-ops when this begin is skipped.
    const bool onChild = reclusterTargetIsChild();
    if (!onChild)
        logBefore(CurationLogger::ActionType::RECLUSTER, clustersToRecluster);
    else   // child layer: snapshots on childData with layer=child, not undo-paired
        logChildBefore(CurationLogger::ActionType::RECLUSTER, clustersToRecluster);
    // Close the entry by the scope it was opened in.
    auto closeLog = [&](const QList<int>& ids, bool mutated) {
        if (onChild)        logChildAfter(ids);
        else if (mutated)   logAfter(ids);
        else                logAfterNotUndoable(ids);
    };

    QString cluFileName(reclusteringFetFileName);
    NS3_DIAG()<<"reclusteringFetFileName "<<reclusteringFetFileName;
    cluFileName.replace(".fet.",".clu.");

    QString cluFileUrl(cluFileName);
    QString cluFilePath = cluFileUrl;
    if(!QFile::exists(cluFileUrl)) {
        // The program wrote no cluster file (KlustersApp says so): remove the
        // files it was given, as the read errors below do.
        if(!QFile::remove(reclusteringFetFileName))
            QMessageBox::critical(nullptr,tr("Warning !"),tr("Could not delete the temporary feature file used by the reclustering program.") );
        patch81_cleanupTempYaml(reclusteringFetFileName);
        // Aborted before any mutation: close the log block (no undo twin).
        closeLog(clustersToRecluster, false);
        return DOWNLOAD_ERROR;
    }

    NS3_DIAG()<<" cluFilePath"<<cluFilePath;
    QFile cluFile(cluFilePath);

    if(!cluFile.open(QIODevice::ReadOnly)){
        if(!QFile::remove(reclusteringFetFileName))
            QMessageBox::critical(nullptr,tr("Warning !"),tr("Could not delete the temporary feature file used by the reclustering program.") );
        if(!QFile::remove(cluFileName))
            QMessageBox::critical(nullptr,tr("Warning !"),tr("Could not delete the temporary cluster file used by the reclustering program.") );
        patch81_cleanupTempYaml(reclusteringFetFileName);
        closeLog(clustersToRecluster, false);       // aborted, nothing mutated
        return OPEN_ERROR;
    }

    //Actually integrate the new clusters.
    // Use the Data pinned when the .fet was built (childData in hierarchical
    // mode), not the current active one -- selection may have changed during the
    // async KlustaKwik run.  integrateReclusteredClusters offsets the new ids by
    // this Data's highestClusterId(), so children land above the highest
    // child id and cannot collide with parent (or existing child) ids.
    Data* rt = reclusterTarget ? reclusterTarget : clusteringData;
    if(!rt->integrateReclusteredClusters(clustersToRecluster,reclusteredClusterList,cluFile,against)){
        cluFile.close();
        if(!QFile::remove(reclusteringFetFileName))
            QMessageBox::critical(nullptr,tr("Warning !"),tr("Could not delete the temporary feature file used by the reclustering program.") );
        if(!QFile::remove(cluFileName))
            QMessageBox::critical(nullptr,tr("Warning !"),tr("Could not delete the temporary cluster file used by the reclustering program.") );
        patch81_cleanupTempYaml(reclusteringFetFileName);
        closeLog(clustersToRecluster, false);       // aborted, nothing mutated
        return INCORRECT_CONTENT;
    }
    cluFile.close();

    //Suppress the fet and clu files.
    if(!QFile::remove(reclusteringFetFileName))
        QMessageBox::critical(nullptr,tr("Warning !"),tr("Could not delete the temporary feature file used by the reclustering program.") );
    if(!QFile::remove(cluFileName))
        QMessageBox::critical(nullptr,tr("Warning !"),tr("Could not delete the temporary cluster file used by the reclustering program.") );
    patch81_cleanupTempYaml(reclusteringFetFileName);

    if (against) {
        lastReclusterAgainst = rt->reclusterAgainstReport();
        lastReclusterAgainstOnChild = onChild;
    }

    // What the run was and what came back: the snapshots give the pieces, not how the
    // source divided.
    if (curationLogger && curationLogger->isOpen() && logActionOpen) {
        QVariantList srcIds, outIds, outSizes;
        for (int c : clustersToRecluster) srcIds << c;
        qlonglong largest = 0, total = 0;
        for (int c : reclusteredClusterList) {
            const qlonglong n = static_cast<qlonglong>(rt->nbOfSpikes(c));
            outIds << c; outSizes << n; total += n; largest = std::max(largest, n);
        }
        curationLogger->recordActionDetails({
            { QStringLiteral("edit"),             QStringLiteral("recluster") },
            { QStringLiteral("mode"),             against ? QStringLiteral("against_references") : QStringLiteral("plain") },
            { QStringLiteral("layer"),            onChild ? QStringLiteral("child") : QStringLiteral("parent") },
            { QStringLiteral("source_clusters"),  srcIds },
            { QStringLiteral("n_source_clusters"), static_cast<int>(clustersToRecluster.size()) },
            { QStringLiteral("result_clusters"),  outIds },
            { QStringLiteral("result_sizes"),     outSizes },
            { QStringLiteral("n_result_clusters"), static_cast<int>(reclusteredClusterList.size()) },
            { QStringLiteral("largest_share"),    total > 0 ? static_cast<double>(largest) / static_cast<double>(total) : 0.0 },
            { QStringLiteral("unchanged"),        reclusteredClusterList.size() <= clustersToRecluster.size() },
        });
        // The waveforms behind the result, as for a merge (Data::pairEvidence, compute/mergeshape.h):
        // one `pair` record per pair of the largest pieces ("recluster_pieces": would putting them
        // back together cost them?), and against references, per piece and reference
        // ("piece_vs_reference": is the piece the reference?).  Undoing the recluster marks them bad.
        constexpr int kMaxPieces = 6, kMaxRefs = 6;
        QList<int> pieces = reclusteredClusterList;
        std::sort(pieces.begin(), pieces.end(), [&](int x, int y) { return rt->nbOfSpikes(x) > rt->nbOfSpikes(y); });
        if (against) {                                  // the pieces of the mixed cluster only
            const auto& rep = rt->reclusterAgainstReport();
            pieces.erase(std::remove_if(pieces.begin(), pieces.end(),
                                        [&](int c) { return !rep.pieces.contains(c); }), pieces.end());
        }
        while (pieces.size() > kMaxPieces) pieces.removeLast();
        const QString mode = against ? QStringLiteral("against_references") : QStringLiteral("plain");
        auto record = [&](int a, int b, const QString& role, QVariantMap extra) {
            extra.insert(QStringLiteral("mode"), mode);
            logPairShape(*rt, a, b, role, QStringLiteral("recluster"), onChild, extra);
        };
        for (int i = 0; i < pieces.size(); ++i)
            for (int j = i + 1; j < pieces.size(); ++j)
                record(pieces[i], pieces[j], QStringLiteral("recluster_pieces"), {});
        if (against) {
            const auto& rep = rt->reclusterAgainstReport();
            int nr = 0;
            for (const auto& ref : rep.references) {
                if (nr++ >= kMaxRefs) break;
                for (int pc : pieces)
                    record(pc, ref.id, QStringLiteral("piece_vs_reference"),
                           { { QStringLiteral("reference"), ref.id },
                             { QStringLiteral("reference_pooled_in_piece"), ref.byPiece.value(pc, 0) },
                             { QStringLiteral("reference_pooled"), ref.pooled } });
            }
        }
    }

    // Log the newly created clusters — reclusteredClusterList is populated by
    // integrateReclusteredClusters() above and contains the KlustaKwik outputs.
    closeLog(reclusteredClusterList, true);

    return OK;
}

int KlustersDoc::reclusterAgainstCurrentId(int piece) const{
    const Data* layer = (lastReclusterAgainstOnChild && childData) ? childData : clusteringData;
    if (!layer || !lastReclusterAgainst.pieceRow.contains(piece)) return piece;
    const QVector<dataType> labels = layer->labelByFeatureRow();
    const dataType row = lastReclusterAgainst.pieceRow.value(piece);
    return (row >= 1 && row < labels.size()) ? static_cast<int>(labels[static_cast<int>(row)]) : piece;
}

void KlustersDoc::reclusteringUpdate(QList<int>& clustersToRecluster,QList<int>& reclusteredClusterList){
    // Consume the pin set when the .fet was built.  If the recluster targeted the
    // child (child) layer, the new sub-children were already integrated into childData
    // by integrateReclusteredClusters (ids offset above the highest child id ->
    // no parent/child collision; childData->prepareUndo captured the edit on its
    // own stack).  Refresh the child layer with the same known-good sequence the
    // other hierarchy edits use and return: rebuildHierarchyFromData re-derives
    // each new child's parent (their spikes still belong to the original parent),
    // and hierarchyChanged repopulates the child palette.  The parent-oriented
    // body below (undo, parent palette/colours/views) must NOT run for a child
    // recluster.
    const bool reclusterWasChild = (reclusterTarget && reclusterTarget == childData);
    reclusterTarget = nullptr;
    if (reclusterWasChild){
        // integrateReclusteredClusters self-snapshotted childData once -> one
        // ChildEdit so Ctrl+Shift+Z reverts the child recluster: the new children are
        // removed and the reclustered source children restored from the snapshot.
        ChildEdit e; e.added = reclusteredClusterList; e.deleted = clustersToRecluster;
        recordChildEdit(e);

        // The recluster pooled the selected children' spikes and re-split them, so a new child can
        // span several parents.  Rather than invent a parent for it (which created spurious new
        // parents), nest each new child under the parent its spikes belong to: collapseToSelfChildren
        // keeps a child that lands wholly inside one parent and collapses any straddling portion
        // into that parent's self child.  No new parent, and every parent keeps a covering child.
        collapseToSelfChildren();
        // PARK the landing as well as emitting it (the same fix the child split
        // needed): the emit selects the new children now, but the automation that
        // hierarchyChanged schedules repopulates the child palette again afterwards
        // and the last rebuild wins -- so the recluster's output was selected and
        // then dropped, and focus went nowhere.  repopulateChildPalette drains the
        // park after whichever rebuild turns out to be last, keeping the children that
        // still exist (collapseToSelfChildren may have folded a straddler away).
        for (int c : reclusteredClusterList) noteModifiedChild(c);   // the outputs, for the automatic realign
        setPendingChildSelection(reclusteredClusterList);
        emit hierarchyChildrenCreated(reclusteredClusterList);   // select the new children after the rebuild
        modified = true;
        return;
    }

    //Prepare the undo
    prepareReclusteringUndo(reclusteredClusterList,clustersToRecluster);
    // Parent-scope recluster: the freshly created parents need realign.  (The child branch
    // returned above, nesting its new children under the existing parents via collapseToSelfChildren.)
    for (int nf : reclusteredClusterList) noteModifiedParent(nf);
    setPendingParentSelection(reclusteredClusterList);   // land on the reclustered parents

    //Check if the active view is a ProcessWidget
    bool isProcessWidget = dynamic_cast<KlustersApp*>(parent)->doesActiveDisplayContainProcessWidget();

    if(!isProcessWidget){
        //Get the active view.
        KlustersView* activeView = app()->activeView();

        QList<int> clustersToShow;
        QList<int>::const_iterator iterator;
        QList<int> const clusters = activeView->clusters();
        for(iterator = clusters.begin(); iterator != clusters.end(); ++iterator)
            clustersToShow.append(*iterator);

        //Add the new clusters in clusterColors and clustersToShow.
        QColor color;
        QList<int>::iterator clustersToCreate;
        for(clustersToCreate = reclusteredClusterList.begin(); clustersToCreate != reclusteredClusterList.end(); ++clustersToCreate ){
            color = clusterHueColor(*clustersToCreate);
            clusterColorList->append(*clustersToCreate,color);
            clustersToShow.append(*clustersToCreate);
        }

        //Remove all the reclustered clusters from clusterColors and clustersToShow.
        QList<int>::iterator clustersToRemove;
        for (clustersToRemove = clustersToRecluster.begin(); clustersToRemove != clustersToRecluster.end(); ++clustersToRemove ){
            clusterColorList->remove(*clustersToRemove);
            clustersToShow.removeAll(*clustersToRemove);
        }

        //Notify all the views of the modification
        for (KlustersView* view : *viewList) {
            const bool isActive = (view == activeView);
                view->addNewClustersToView(clustersToRecluster,reclusteredClusterList, isActive);
                view->updateTraceView(electrodeGroupID, clusterColorList, isActive);
        }

        //Notify the errorMatrixView of the modification
        emit newClustersAdded(clustersToRecluster);

        activeView->showAllWidgets();

        //Update the palette of cluster
        refreshActivePalette(clustersToShow);
    }
    else{//processWidget
        //Add the new clusters in clusterColors.
        QColor color;
        QList<int>::iterator clustersToCreate;
        for(clustersToCreate = reclusteredClusterList.begin(); clustersToCreate != reclusteredClusterList.end(); ++clustersToCreate ){
            color = clusterHueColor(*clustersToCreate);
            clusterColorList->append(*clustersToCreate,color);
        }

        //Remove all the reclustered clusters from clusterColors and clustersToShow.
        QList<int>::iterator clustersToRemove;
        for (clustersToRemove = clustersToRecluster.begin(); clustersToRemove != clustersToRecluster.end(); ++clustersToRemove ){
            clusterColorList->remove(*clustersToRemove);
        }

        //Notify all the views of the modification
        for(int i =0; i<viewList->count();++i) {
	    KlustersView* view = viewList->at(i);
            if(!qobject_cast<ProcessWidget*>(view)){
                view->addNewClustersToView(clustersToRecluster,reclusteredClusterList,false);
                //update the TraceView if any
                view->updateTraceView(electrodeGroupID,clusterColorList,false);
            }
	}

        //Notify the errorMatrixView of the modification
        emit newClustersAdded(clustersToRecluster);

        //Update the palette of cluster
        QList<int> emptyList;
        refreshActivePalette(emptyList);
    }

    // Hierarchical mode: a PARENT recluster re-draws the parent's spikes across the new
    // parents without touching the child layer, so the source parent's child(s) now straddle them
    // -- and a recluster of the artifact bin leaves the new parents carrying only the reserve
    // child.  repairNesting re-cuts the straddlers AND mints a covering child per new parent (incl.
    // the artifact-derived ones), so each new parent gets its own microfiber child instead of
    // several parents sharing one child (or none).  It also rebuilds child->parent and emits
    // hierarchyChanged to repopulate the child palette.  childData-guarded; flat sessions are
    // untouched.
    if (childData)
        repairNesting();
}
