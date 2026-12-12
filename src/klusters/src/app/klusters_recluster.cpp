/* klusters_recluster.cpp -- KlustersApp reclustering / process execution.
 * Split out of klusters.cpp (one KlustersApp class, many .cpp files; the
 * Q_OBJECT lives in klusters.h so moc is unaffected).  Same include set as
 * klusters.cpp; static members are defined once there. */

#include <algorithm>
#include <cmath>
#include <memory>     // std::make_shared — used by Shift+S stale-matrix wait
/***************************************************************************
                          klusters.cpp  -  description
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
#include "config-klusters.h"
// application specific includes
#include "klusters.h"
#include "pluginsettings.h"
#include "channelmask.h"
#include "clusterview.h"
#include "klustersdoc.h"
#include "clusterlabel.h"
#include <neurosuite/core/custody.hpp>   // shared chain-of-custody type policy (clu/clc/...)
#include "clusterpalette.h"
#include "automerge.h"      // patch 0069
#include "savethread.h"
#include "prefdialog.h"
#include "configuration.h"  // class Configuration
#include "processwidget.h"
#include "realignworker.h"
#include "serialjobqueue.h"
#include "realignjob.h"
#include "qhelpviewer.h"
// For the Shift+S reorder action: needs the public accessors + signals
// added to these view classes.
#include "errormatrixview.h"
#include "templatematrixview.h"
#include "residualmatrixview.h"
#include "array.h"



// include files for QT
#include <QDir>
#include <QTabBar>

#include <QToolTip>
#include <QToolButton>
#include <QString>
#include <QImage>
#include <QSet>
#include <QHash>
#include <QIcon>  
#include <QCursor>
#include <QFileInfo> 
#include <QApplication>
#include <QInputDialog>
#include <QActionGroup>
#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QProgressBar>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QFormLayout>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QSlider>
#include <QGridLayout>
#include <QImage>
#include <QPixmap>
#include <QFrame>
#include <QMenu>
#include <QAction>
#include "plugindialog.h"
#include <QMessageBox>
#include <QLabel>
#include <QPrinter>
#include <QSplitter>
#include <qrecentfileaction.h>
#include <qextendtabwidget.h>
#include <dockarea.h>
#include <QPrintDialog>

#include <QLabel>
#include <QPixmap>
#include <QList>
#include <QEvent>
#include <QKeyEvent>
#include <QAbstractSpinBox>
#include <QPointer>   // QPointer guard for the Shift+S stale-matrix wait
#include "spinbox.h"

#include <QDebug>
#include <QStatusBar>
#include <QProcess>
#include <QMenuBar>
#include <QMessageBox>
#include <QToolBar>
#include <QKeySequence>
#include <QShortcut>  // (kept for potential future use; J/K/X removed 2026-04)
#include <QFileDialog>
#include <QSignalBlocker>
#include <QTime>
#include <QSettings>

extern int nbUndo;

// KlustaKwik's model file (<base>.model.<group>: the fitted Gaussians as text, with
// -fSaveModel 1) is of no use to a recluster: it is written under the temporary base name
// and nothing reads it.  The classic KlustaKwik writes it by default.  A recluster says
// -fSaveModel 0 unless the argument template names the flag itself.
QStringList KlustersApp::reclusterModelArguments(const QString& executable, const QStringList& args)
{
    if (!QFileInfo(executable).completeBaseName().contains(QLatin1String("KlustaKwik"), Qt::CaseInsensitive))
        return {};
    for (const QString& a : args)
        if (a.compare(QLatin1String("-fSaveModel"), Qt::CaseInsensitive) == 0) return {};
    return {QStringLiteral("-fSaveModel"), QStringLiteral("0")};
}

void KlustersApp::slotReclusterMedianResidual(){
    // Mirror recluster availability (no document / job in flight); the guard
    // also protects slotRecluster's activeView() access when invoked by key.
    if(!mReCluster->isEnabled()) return;
    reclusterOnce = ReclusterOnce::MedianResidual;
    slotRecluster();
}

void KlustersApp::slotReclusterChannelVariance(){
    if(!mReCluster->isEnabled()) return;
    reclusterOnce = ReclusterOnce::ChannelVariance;
    slotRecluster();
}

void KlustersApp::slotReclusterAgainstReferences(){
    if(!mReCluster->isEnabled() || !activeView()) return;
    const QList<int> selected = activeView()->clusters();
    if (selected.size() < 2) {
        QMessageBox::information(this, tr("Recluster Against References"),
            tr("Select the mixed cluster together with the clusters it is a mixture of (two or more "
               "clusters; %1 selected).").arg(selected.size()));
        return;
    }
    // Which one is the mixture cannot be read off the selection: ask.
    QStringList items;
    for (const int id : selected)
        items << tr("%1   (%2 spikes)").arg(clusterLabel(id)).arg(doc->data().clusterSpkIndices(id).size());
    bool ok = false;
    const QString picked = QInputDialog::getItem(this, tr("Recluster Against References"),
        tr("Which of the selected clusters is the MIXED one?\n\n"
           "It is sorted pooled with the others and replaced by its pieces.\n"
           "The others are references: they are not changed."),
        items, 0, false, &ok);
    if (!ok) return;
    startReclusterAgainstReferences(selected.value(items.indexOf(picked), -1));
}

bool KlustersApp::startReclusterAgainstReferences(int mixed){
    if(!mReCluster->isEnabled() || !activeView()) return false;
    const QList<int> selected = activeView()->clusters();
    if (selected.size() < 2 || !selected.contains(mixed)) {
        statusBar()->showMessage(tr("Recluster Against References: select the mixed cluster and at least one reference."), 8000);
        return false;
    }
    reclusterAgainstMixed = mixed;
    reclusterOnce = ReclusterOnce::AgainstReferences;
    slotRecluster();
    return true;
}

QStringList KlustersApp::reclusterAgainstSummary() const{
    const Data::ReclusterAgainstReport& r = doc->reclusterAgainstReport();
    QStringList lines;
    lines << tr("Recluster against references: cluster %1 (%2 spikes) is now %3 cluster(s); the references are unchanged.")
                 .arg(clusterLabel(r.mixed)).arg(r.mixedSpikes).arg(r.pieces.size());
    for (auto it = r.pieces.constBegin(); it != r.pieces.constEnd(); ++it) {
        const int now = doc->reclusterAgainstCurrentId(it.key());      // after any renumber
        QStringList with;
        for (const Data::ReclusterAgainstReport::Reference& ref : r.references) {
            const qint64 n = ref.byPiece.value(it.key(), 0);
            if (ref.pooled > 0 && 20 * n >= ref.pooled)          // 5 % of the reference or more
                with << tr("%1 % of reference %2").arg(qRound(100.0 * static_cast<double>(n) / static_cast<double>(ref.pooled)))
                                                 .arg(clusterLabel(ref.id));
        }
        lines << tr("  new cluster %1: %2 spikes, sorted with %3").arg(clusterLabel(now)).arg(it.value())
                     .arg(with.isEmpty() ? tr("no reference (under 5 % of each)") : with.join(tr(", ")));
    }
    for (const Data::ReclusterAgainstReport::Reference& ref : r.references) {
        QString line = tr("  reference %1: %2 of its %3 spikes pooled").arg(clusterLabel(ref.id)).arg(ref.pooled).arg(ref.spikes);
        if (ref.pooled > 0 && 10 * ref.largest < 9 * ref.pooled)
            line += tr("; the sorter SPLIT it (its largest part holds %1 %): the pool may not be separable")
                        .arg(qRound(100.0 * static_cast<double>(ref.largest) / static_cast<double>(ref.pooled)));
        lines << line;
    }
    if (r.ignored > 0)
        lines << tr("  %1 cluster(s) of the sorter held no spike of the mixed cluster and were ignored.").arg(r.ignored);
    if (r.pieces.size() == 1)
        lines << tr("  The sorter did not separate the mixed cluster: it came back in one piece (Undo restores its id).");
    return lines;
}

void KlustersApp::showReclusterAgainstSummary(bool settled){
    const QStringList summary = reclusterAgainstSummary();
    if (settled) {
        reclusterAgainstSettlePending = false;
        if (summary == reclusterAgainstShown) return;                   // no id changed
    }
    if (processWidget) {
        if (settled) processWidget->addItem(tr("After the automatic renumbering:"));
        for (const QString& line : summary) processWidget->addItem(line);
    }
    statusBar()->showMessage(summary.value(0), 15000);
    reclusterAgainstShown = summary;
}

void KlustersApp::slotReclusterFiberKit(){
    if(!mReCluster->isEnabled()) return;
    // The shipped fiber-kit descriptor (fiber-kit-recluster, installed by `fk install klusters-plugin`)
    // when present -- its parameters are the Preferences > Plugins defaults -- else the preferences'
    // fiber-kit command.
    if (mPluginRegistry.plugins().isEmpty()) mPluginRegistry.reload();
    for (const KlustersPlugin& p : mPluginRegistry.plugins()) {
        if (p.name == QLatin1String("fiber-kit-recluster") && p.runsOnSubsession()) {
            startSubsessionRecluster(p, PluginSettings::values(p));
            return;
        }
    }
    reclusterPluginSet = false;
    reclusterOnce = ReclusterOnce::Subsession;
    slotRecluster();
}

void KlustersApp::startSubsessionRecluster(const KlustersPlugin& plugin, const QMap<QString, QString>& params){
    if(!mReCluster->isEnabled()) {
        QMessageBox::information(this, tr("Plugins"),
                                 tr("Select the cluster(s) to recluster first (a recluster plugin runs on the selection)."));
        return;
    }
    reclusterPlugin = plugin;
    reclusterPluginParams = params;
    reclusterPluginSet = true;
    reclusterOnce = ReclusterOnce::Subsession;
    slotRecluster();
}

// The chunking flag a KlustaKwik recluster adds to its command line.  Nothing
// when the program is not KiloKlustaKwik (the classic KlustaKwik has no such
// flag and would stop on it), when the argument template already says how to
// chunk, or when the preference leaves it to the sorter.
QStringList KlustersApp::reclusterChunkArguments(const QString& executable, const QStringList& args,
                                                 int chunking, double minutes)
{
    if (!QFileInfo(executable).completeBaseName().startsWith(QLatin1String("KiloKlustaKwik"), Qt::CaseInsensitive))
        return {};
    for (const QString& a : args)
        if (a.compare(QLatin1String("-ChunkMinutes"), Qt::CaseInsensitive) == 0
            || a.compare(QLatin1String("-ChunkFile"), Qt::CaseInsensitive) == 0)
            return {};
    switch (chunking) {
    case Configuration::ReclusterChunkWholeSelection:
        // Longer than any recording: the chunked sorter with a single chunk.
        return {QStringLiteral("-ChunkMinutes"), QStringLiteral("1000000")};
    case Configuration::ReclusterChunkMinutes:
        return {QStringLiteral("-ChunkMinutes"), QString::number(minutes > 0.0 ? minutes : 7.0, 'g', 6)};
    case Configuration::ReclusterChunkOff:
        return {QStringLiteral("-ChunkMinutes"), QStringLiteral("0")};
    default:
        return {};
    }
}

void KlustersApp::slotRecluster(){
    // If a recluster job is still in flight, schedule a retry and return.
    // We use a single stoppable QTimer rather than repeated QTimer::singleShot,
    // so we can cancel all pending retries the moment the job finishes — preventing
    // stale timer firings from re-launching KlustaKwik after the job completes.
    if(!(processFinished && processOutputsFinished)) {
        if(!reclusterRetryTimer){
            reclusterRetryTimer = new QTimer(this);
            reclusterRetryTimer->setSingleShot(false);
            reclusterRetryTimer->setInterval(2000);
            connect(reclusterRetryTimer, &QTimer::timeout, this, &KlustersApp::slotRecluster);
        }
        if(!reclusterRetryTimer->isActive())
            reclusterRetryTimer->start();
        return;
    }

    // Job is done. Stop and destroy the retry timer so it cannot fire again.
    if(reclusterRetryTimer){
        reclusterRetryTimer->stop();
        delete reclusterRetryTimer;
        reclusterRetryTimer = nullptr;
    }

    // The ACTIVE ENGINE: a plain Recluster (Shift+R, the wheel, the menu) runs whatever
    // Recluster > Engine has checked.  The one-shot modes (Shift+M / Shift+C: KlustaKwik on other
    // features; Shift+Q: fiber-kit explicitly; a plugin's own entry) carry their engine themselves.
    if (reclusterOnce == ReclusterOnce::None) {
        const QString engine = activeReclusterEngine();
        if (engine == QLatin1String("fiber-kit")) {
            slotReclusterFiberKit();                     // sets Subsession and comes back here
            return;
        }
        if (engine.startsWith(QLatin1String("plugin:"))) {
            const QString name = engine.mid(7);
            if (mPluginRegistry.plugins().isEmpty()) mPluginRegistry.reload();
            for (const KlustersPlugin& p : mPluginRegistry.plugins()) {
                if (p.name == name && p.runsOnSubsession()) {
                    startSubsessionRecluster(p, PluginSettings::values(p));
                    return;
                }
            }
            QMessageBox::warning(this, tr("Recluster"),
                                 tr("The active recluster engine \"%1\" is not installed (Plugins > Reload Plugins, or "
                                    "choose another engine under Recluster > Engine).  Running KlustaKwik.").arg(name));
        }
    }

    // Consume any one-shot mode requested by Shift+M / Shift+C.  We are now
    // past the busy-retry guard, so a retry preserved the request; clear it
    // here so it applies to exactly this run and a later manual recluster is
    // unaffected.
    const ReclusterOnce reclusterOnceMode = reclusterOnce;
    reclusterOnce = ReclusterOnce::None;

    // Clean up the previous recluster output tab if it still exists.
    if(processWidget != nullptr){
        int tabIndex = tabsParent->indexOf(processWidget);
        if(tabIndex != -1){
            tabsParent->removeTab(tabIndex);
            displayCount--;
        }
        delete processWidget;
        processWidget = nullptr;
    }
    processKilled = false;

    //Get the clusters to recluster (those selected in the active display)
    const QList<int>& currentClusters = activeView()->clusters();
    if(currentClusters.isEmpty()){
        QMessageBox::critical (this,tr("Error !"),tr("No clusters have been selected to be reclustered."));
        return;
    }

    clustersToRecluster.clear();
    QList<int>::const_iterator shownClustersIterator;
    for(shownClustersIterator = currentClusters.begin(); shownClustersIterator != currentClusters.end(); ++shownClustersIterator)
        clustersToRecluster.append(*shownClustersIterator);
    std::sort(clustersToRecluster.begin(), clustersToRecluster.end());

    // Against references: the selection is the pool; one of it is the mixed cluster.
    reclusterAgainstRun = (reclusterOnceMode == ReclusterOnce::AgainstReferences);
    if (reclusterAgainstRun && (clustersToRecluster.size() < 2 || !clustersToRecluster.contains(reclusterAgainstMixed))) {
        reclusterAgainstRun = false;
        statusBar()->showMessage(tr("Recluster Against References: the selection changed; nothing was run."), 8000);
        return;
    }

    // ── Pre-launch desync check ──────────────────────────────────────────
    // The cluster palette reads its membership counts from spikesByCluster
    // (a row → cluster table) while createFeatureFile reads from
    // clusterInfoMap.  Under normal operation these are kept in sync, but
    // there are paths where they desync — most notably:
    //
    //   • A curation-log replay that rebuilds spikesByCluster but skips
    //     the clusterInfoMap pass.
    //   • An aborted merge / split / reorder where the row-table commit
    //     landed but the clusterInfoMap rebuild didn't fire.
    //   • A reclustered-cluster IDs collision that consumes a stale key
    //     during integrateReclusteredClusters without restoring it.
    //
    // Note that nudge does NOT directly desync the map — it only touches
    // feature rows and timestamps via updateFeatureRow / updateTimestamp,
    // never the map.  If recluster fails immediately after a nudge, the
    // desync was already present BEFORE the nudge (typically from an
    // earlier merge/split/undo); nudge just happens to be the last
    // operation the user remembers performing.
    //
    // When desynced, createFeatureFile sizes its output from a default-
    // constructed ClusterInfo (nbSpikes=0) and writes a header-only .fet.
    // KK then aborts with "Array::SetSize: n < 1 (n=0, tag=Data
    // (nPoints*nDims))" — a cryptic exception that gives the user no
    // hint why their visibly-1500-spike cluster failed to recluster.
    //
    // Catch the desync here, refuse to launch, and tell the user what
    // recovery action will fix it.  Save+reopen IS safe: the save
    // writes .clu from spikesByCluster (the source of truth), and the
    // load path rebuilds clusterInfoMap from .clu — so the in-memory
    // desync does not survive a round-trip through disk.
    //
    // Apply to every selected ID including 0 (artifact) and 1 (MUA):
    // both can be legitimately reclustered, and both can in principle
    // desync the same way.  Skipping them would only mask the bug.
    {
        QStringList emptyIds;
        for (int id : clustersToRecluster) {
            if (!doc->activeClusterHasMembers(id))
                emptyIds.append(clusterLabel(id));
        }
        if (!emptyIds.isEmpty()) {
            // The row table is the source of truth and clusterInfoMap is wholly
            // derivable from it, so try the save+reopen repair in memory first:
            // resync the map from the row table and re-test.  A partial-commit
            // desync (cluster present in the row table, stale 0 count in the
            // map) self-heals here without a disk round-trip.  Only the ids
            // that are STILL empty afterwards are genuinely empty in the row
            // table too, and those keep the original guidance below.
            doc->resyncActiveClusterInfoMap();
            emptyIds.clear();
            for (int id : clustersToRecluster) {
                if (!doc->activeClusterHasMembers(id))
                    emptyIds.append(clusterLabel(id));
            }
        }
        if (!emptyIds.isEmpty()) {
            QMessageBox::critical(this, tr("Recluster aborted"),
                tr("Cluster(s) %1 appear in the palette but have zero "
                   "spikes registered in the clusterInfoMap — this is a "
                   "desync between the row table and the cluster map. "
                   "It is typically caused by an earlier merge, split, "
                   "or undo that committed partially; nudge is not the "
                   "source even when it is the most recent action.\n\n"
                   "An in-memory resync was attempted and did not resolve "
                   "it, so %1 has no spikes in the row table either. "
                   "Save the session and re-open before reclustering. "
                   "Saving writes .clu from the row table (the source "
                   "of truth) and reopening rebuilds the cluster map "
                   "from .clu, so the in-memory desync does not "
                   "survive a disk round-trip.").arg(emptyIds.join(", ")));
            return;
        }
    }

    //Build the command line to launch the reclustering

    //Create the fet file name: baseName + -- + -clusterIDs -- + timestamp + .fet + .electrodeGroupID
    QString fileBaseName = doc->documentBaseName();
    fileBaseName.append("--");

    // At most 12 ids in the name (a child-scope selection can be hundreds of children, and a file name
    // is 255 bytes): the first 12, then "-and<N>more".
    const int shown = std::min(12, static_cast<int>(clustersToRecluster.size()));
    for (int i = 0; i < shown; ++i) {
        if (i) fileBaseName.append("-");
        fileBaseName.append(QString::number(clustersToRecluster[i]));
    }
    if (clustersToRecluster.size() > shown)
        fileBaseName.append(QStringLiteral("-and%1more").arg(clustersToRecluster.size() - shown));

    QString date = QDate::currentDate().toString("--MM.dd.yyyy-");
    QString time = QTime::currentTime().toString("hh.mm");
    fileBaseName.append(date);
    fileBaseName.append(time);

    const bool fiberKit = (reclusterOnceMode == ReclusterOnce::Subsession);   // an engine on the sub-session
    // A REFINE plugin (fiber-kit-manifold): the run is on the child layer whatever the scope.  From the
    // parent scope the selected parents become their children (the parents themselves are what the engine
    // sees, through the seed .clu); the finish path installs the engine's .clc as the new children of those
    // parents.  Nothing is renumbered at the parent level.
    reclusterRefine = fiberKit && reclusterPluginSet && reclusterPlugin.refines();
    if (reclusterRefine) {
        if (!doc->hasChildClustering()) {
            QMessageBox::information(this, tr("Refine"),
                tr("\"%1\" refines a unit into children, which needs a hierarchical session (.clc/.clp): "
                   "Hierarchy > Promote to Hierarchical Session first.").arg(reclusterPlugin.name));
            reclusterRefine = false;
            return;
        }
        if (!doc->isChildClusteringActive()) {
            const QList<int> children = doc->childrenOf(clustersToRecluster);
            if (children.isEmpty()) {
                QMessageBox::information(this, tr("Refine"), tr("The selected cluster(s) have no atoms to refine."));
                reclusterRefine = false;
                return;
            }
            NS3_DIAG() << "[recluster] refine: parents" << clustersToRecluster << "->" << children.size() << "atoms";
            clustersToRecluster = children;
        }
    }

    // Build the argument list by substituting tokens in reclusteringArgs.
    // We operate on individual QStringList tokens (not a flat string) so that:
    //   1. reclusteringExecutable is cleanly separated for Qt6 QProcess::start()
    //   2. fileBaseName is always a single opaque token even if it contains
    //      characters that would confuse shell-style splitting.
    QString electrodeGroupID = doc->currentElectrodeGroupID();
    if(electrodeGroupID.isEmpty())
        electrodeGroupID = QLatin1String("1");

    // Compute %features value: auto-variance when checkbox on + 1 cluster selected,
    // otherwise original behaviour (PCA cols ON, extra cols OFF, timestamp ON).
    QString features;
    if(reclusteringArgs.contains(QLatin1String("%features"))){
        int totalNbOfPCAs   = doc->totalNbOfPCAs();
        int nbDimensions    = doc->nbDimensions();
        int nbExtraFeatures = nbDimensions - totalNbOfPCAs - 1;
        int nFeatureCols    = nbDimensions - 1; // all cols except timestamp

        bool usedAutoSelect = false;
        if(autoSelectFeatures || reclusterOnceMode==ReclusterOnce::ChannelVariance){
            // Gather the currently-selected clusters from the active view.
            // Works for any number of selected clusters (>= 1).
            QList<int> sel;
            if(activeView())
                sel = activeView()->clusters();

            // Remove noise/artifact pseudo-clusters (0 and 1) — they have no
            // meaningful feature spread and would dilute the variance estimate.
            sel.removeAll(0);
            sel.removeAll(1);

            if(!sel.isEmpty()){
                // Pool spikes across all selected clusters for variance computation.
                QVector<double> variances = (sel.size() == 1)
                    ? doc->computeFeatureVariancesForCluster(sel.first())
                    : doc->computeFeatureVariancesForClusters(sel);

                if(!variances.isEmpty()){
                    // Sort feature indices by descending variance.
                    QVector<QPair<int,double>> iv;
                    iv.reserve(variances.size());
                    for(int fi = 0; fi < variances.size() && fi < nFeatureCols; ++fi)
                        iv.append(qMakePair(fi, variances[fi]));
                    std::sort(iv.begin(), iv.end(),
                        [](const QPair<int,double>& a, const QPair<int,double>& b){
                            return a.second > b.second;
                        });

                    // ── Channel restriction ──────────────────────────────────
                    // Ctrl+click on the waveform view picks channels.  An explicit
                    // pick beats an automatic ranking, so the selection restricts
                    // the CANDIDATE POOL and everything below then works within it:
                    // the variance ranking still chooses, it just no longer gets to
                    // choose channels the curator has ruled out.
                    //
                    // The .fet layout is channel-major, so channel c owns PCA
                    // columns [c*featPerCh, (c+1)*featPerCh).  Extra (non-PCA)
                    // columns sit past totalNbOfPCAs and belong to no channel; they
                    // are left out of a restricted pool, since "only these channels"
                    // cannot sensibly admit a column that is not a channel's.
                    const int nChTotal  = doc->nbOfchannels();
                    const int featPerChSel = (nChTotal > 0) ? totalNbOfPCAs / nChTotal : 0;
                    QSet<int> allowedCols;          // empty == no restriction
                    std::vector<int> keepCh;
                    {
                        std::vector<int> rawSel;
                        rawSel.reserve(doc->selectedChannels().size());
                        for(int c : doc->selectedChannels()) rawSel.push_back(c);
                        keepCh = cmResolveMask(rawSel, nChTotal);   // all-or-none == no restriction
                        if(!keepCh.empty() && featPerChSel > 0)
                            for(int ch : keepCh)
                                for(int p = 0; p < featPerChSel; ++p)
                                    allowedCols.insert(ch * featPerChSel + p);
                    }
                    if(!allowedCols.isEmpty()){
                        QVector<QPair<int,double>> ivKeep;
                        ivKeep.reserve(allowedCols.size());
                        for(const QPair<int,double>& e : iv)
                            if(allowedCols.contains(e.first)) ivKeep.append(e);
                        iv = ivKeep;
                    }

                    // nSelect is a ceiling, not a target: stop early if variance
                    // drops below 5 % of the top feature (noise-floor trim).
                    int    nSelect  = qBound(1, autoSelectNFeatures, nFeatureCols);

                    // The "time" checkbox spends one of the N slots rather than
                    // adding a dimension on top.  N is what the curator asked the
                    // reclusterer to work in; ticking time should change what fills
                    // it, not silently widen it to N+1.
                    const bool inclTimeSel = configuration().getIncludeTimeInAutoSelect();
                    if(inclTimeSel) nSelect = std::max(1, nSelect - 1);

                    // Asking for more features than the selected channels can supply
                    // means take all of them -- there is nothing else to give, and
                    // reaching outside the selection to make up the number would
                    // defeat the point of having made one.
                    if(!allowedCols.isEmpty())
                        nSelect = std::min(nSelect,
                                           static_cast<int>(allowedCols.size()));

                    double topVar   = iv.isEmpty() ? 0.0 : iv[0].second;
                    double minVar   = topVar * 0.05;

                    QSet<int> selected;

                    // Channel-level selection (patch): rank whole channels by
                    // aggregate feature variance and keep every PCA column of
                    // the top channels, so a high-variance channel's components
                    // are never split across the kept/dropped boundary.
                    // autoSelectNFeatures (the N-features spin box) sets the
                    // number of channels kept.
                    if(configuration().getReclusterChannelVariance()
                       || reclusterOnceMode==ReclusterOnce::ChannelVariance){
                        const int nCh    = doc->nbOfchannels();
                        const int totPca = doc->totalNbOfPCAs();
                        const int featPerCh = (nCh > 0) ? totPca / nCh : 0;
                        if(featPerCh > 0){
                            // Aggregate the per-column variance into per-channel
                            // totals over the PCA columns only (col j → channel
                            // j / featPerCh; channel-major .fet layout).
                            QVector<double> chVar(nCh, 0.0);
                            for(int j = 0; j < variances.size() && j < totPca; ++j)
                                chVar[j / featPerCh] += variances[j];

                            QVector<QPair<int,double>> cv;
                            cv.reserve(nCh);
                            for(int c = 0; c < nCh; ++c){
                                // Rank only the channels the curator left in.  An
                                // empty keepCh means no selection, i.e. all of them.
                                if(!keepCh.empty()
                                   && std::find(keepCh.begin(), keepCh.end(), c) == keepCh.end())
                                    continue;
                                cv.append(qMakePair(c, chVar[c]));
                            }
                            std::sort(cv.begin(), cv.end(),
                                [](const QPair<int,double>& a, const QPair<int,double>& b){
                                    return a.second > b.second;
                                });

                            // The N-features spin box (autoSelectNFeatures)
                            // sets the number of channels selected directly:
                            // take exactly the top nChSel channels by variance,
                            // with no noise-floor trim, so the spin box value is
                            // authoritative.
                            // In this mode the spin box counts CHANNELS, so the
                            // time checkbox does not spend a slot here -- a
                            // timestamp is not a channel and dropping a whole
                            // channel to pay for it would be a much bigger price
                            // than the curator asked.  It still sets the timestamp
                            // column below.  The cap is the number of channels
                            // actually available after the selection, not nCh.
                            const int nChAvail = static_cast<int>(cv.size());
                            const int nChSel = qBound(1, autoSelectNFeatures,
                                                      std::max(1, nChAvail));
                            for(int c = 0; c < cv.size() && c < nChSel; ++c){
                                const int ch = cv[c].first;
                                for(int p = 0; p < featPerCh; ++p)
                                    selected.insert(ch * featPerCh + p);
                            }
                        }
                    }

                    // Per-feature-column selection (default / fallback when the
                    // channel-level path produced nothing).
                    if(selected.isEmpty()){
                        for(int k = 0; k < nSelect && k < iv.size(); ++k){
                            if(topVar > 0.0 && iv[k].second < minVar)
                                break;   // remaining features are at noise level
                            selected.insert(iv[k].first);
                        }
                        // Always keep at least the single most-informative feature.
                        if(selected.isEmpty() && !iv.isEmpty())
                            selected.insert(iv[0].first);
                    }

                    // patch75 — Build bit-string; timestamp column is set
                    // OFF when auto-selecting features.  Including the
                    // normalised timestamp as a clustering dimension
                    // makes the reclusterer over-fit to within-session
                    // drift: spikes from the same unit that fired at
                    // different times in the recording get separated by
                    // when they fired rather than by waveform shape.
                    // Auto-select picks variance-ranked PCA features
                    // precisely because they capture shape variance —
                    // tacking the timestamp on undoes that intent.
                    //
                    // The manual / fallback path below still appends '1'
                    // for the timestamp to preserve the historical
                    // default behaviour when auto-select is off (that path
                    // is not affected by the checkbox).
                    for(int fi = 0; fi < nFeatureCols; ++fi)
                        features.append(selected.contains(fi) ? QLatin1Char('1') : QLatin1Char('0'));
                    // Timestamp column: OFF by default (see above), unless the user
                    // ticks the "time" checkbox next to the N-feat spin box.
                    features.append(configuration().getIncludeTimeInAutoSelect()
                                        ? QLatin1Char('1') : QLatin1Char('0'));
                    usedAutoSelect = true;
                }
            }
        }
        if(!usedAutoSelect){
            // Fallback: all PCA dims ON, extra dims OFF, timestamp ON.
            for(int j = 0; j < totalNbOfPCAs; ++j)   features.append(QLatin1Char('1'));
            for(int j = 0; j < nbExtraFeatures; ++j)  features.append(QLatin1Char('0'));
            features.append(QLatin1Char('1'));
        }
    }

    // Split the args template into tokens then substitute each independently.
    // Note: %features is NOT replaced here — its value depends on whether the
    // subdim path below succeeds (which writes a small-nFeatures .fet and
    // needs a matching short UseFeatures string).  Doing the replacement
    // here would commit to the auto-select pattern before the subdim path
    // decides, and the override at the end of the subdim block would then
    // become a no-op (the token would already be gone), causing KK to
    // launch with a long UseFeatures against a short .fet → nDims=0 →
    // "Array::SetSize: n < 1 (n=0, tag=Data (nPoints*nDims))" abort.
    // The single deferred replacement happens at the unified site below.
    // Recluster with fiber-kit runs the preferences' fiber-kit command (program + args in one string,
    // default `fk run %electrodeGroupID --session %fileBaseName --final-clu ...`) on the sub-session
    // instead of the KlustaKwik executable + args.
    QString runExecutable = reclusteringExecutable;
    QStringList argList;
    if (fiberKit && reclusterPluginSet) {
        // A `recluster` plugin: its command template (or positional form) with the sub-session as the context --
        // %base is the sub-session's base name (relative: the job runs in the session directory), %final
        // the .clu Klusters reads back, %group the group; %selection the ids it was asked to recluster.
        QMap<QString, QString> ctx = pluginContext();
        ctx.insert(QStringLiteral("base"), fileBaseName);
        ctx.insert(QStringLiteral("groupbase"), fileBaseName);   // the sub-session is flat, in the group's directory
        ctx.insert(QStringLiteral("layout"), QStringLiteral("flat"));
        ctx.insert(QStringLiteral("dir"), doc->documentDirectory());
        ctx.insert(QStringLiteral("final"), fileBaseName + QLatin1String(".clu.klusters.") + electrodeGroupID);
        argList = PluginRegistry::buildArgv(reclusterPlugin, reclusterPluginParams, ctx, clustersToRecluster);
        if (argList.isEmpty()) {
            QMessageBox::critical(this, tr("Plugins"), tr("\"%1\" has no command.").arg(reclusterPlugin.name));
            return;
        }
        runExecutable = argList.takeFirst();
    } else {
        argList = QProcess::splitCommand(fiberKit ? configuration().getFiberKitReclusterCommand() : reclusteringArgs);
        if (fiberKit) {
            if (argList.isEmpty()) {
                QMessageBox::critical(this, tr("Recluster with fiber-kit"),
                                      tr("The fiber-kit recluster command (preferences: fiberKitReclusterCommand) is empty."));
                return;
            }
            runExecutable = argList.takeFirst();
        }
        for(QString &arg : argList){
            arg.replace(QLatin1String("%fileBaseName"),     fileBaseName);
            arg.replace(QLatin1String("%electrodeGroupID"), electrodeGroupID);
        }
        // KlustaKwik: the time chunking chosen in Preferences > Reclustering.
        if (!fiberKit) {
            argList += reclusterChunkArguments(reclusteringExecutable, argList, configuration().getReclusterChunking(),
                                               configuration().getReclusterChunkMinutes());
            argList += reclusterModelArguments(reclusteringExecutable, argList);   // no <base>.model.<group>
        }
    }

    // The temporary feature file goes where the reclustering program reads it.
    // KiloKlustaKwik reads <base>.fet.<Method>.N and writes <base>.clu.<Method>.N
    // (chain of custody; Method is "standard" unless -Method is passed); the
    // original KlustaKwik reads <base>.fet.N and writes <base>.clu.N.  The .clu
    // is found by replacing ".fet." with ".clu." in this name, so both work.
    reclusterSubsessionBase.clear();
    {
        const QString dirBase = doc->documentDirectory() + QLatin1Char('/') + fileBaseName;
        const bool kilo = QFileInfo(reclusteringExecutable).completeBaseName()
                              .startsWith(QLatin1String("KiloKlustaKwik"), Qt::CaseInsensitive);
        // Recluster with fiber-kit: the .fet carries the variant token `klusters` (no stage reads a
        // variant of that name, so the engine never mistakes it for one of the session's feature
        // files), and its clu twin <tmp>.clu.klusters.N is what --final-clu asks the engine to deliver.
        reclusteringFetFileName = dirBase + QLatin1String(".fet.")
            + (fiberKit ? QLatin1String("klusters.")
                        : kilo ? QLatin1String(neurosuite::custody::kDefaultMethod()) + QLatin1Char('.')
                               : QString())
            + electrodeGroupID;
    }

    // patch81 — Make the session YAML reachable from the recluster temp
    // basename.
    //
    // KlustaKwikYaml.cpp:34 only looks for "<fileBase>.yaml" (then .yml).
    // Klusters reinvents fileBaseName per-recluster as
    //   <origBaseName>--<clusterIDs>--<MM.dd.yyyy-hh.mm>
    // so the temp basename never has a matching YAML and KKExp falls
    // back to its hard-coded SamplingRate=20000 default.  At 32 kHz
    // that mis-tunes every duration-derived parameter (chunk count,
    // dead time, refractory windows), and at the very least surfaces
    // as:
    //   KlustaKwik: SamplingRate defaulting to 20000 Hz
    //               (no YAML found and -SamplingRate not given)
    //
    // Fix: copy the original session YAML to the temp basename before
    // launching, so KKExp's tryPath("<tempBase>", ".yaml") finds it.
    // The temp YAML goes with the other temporary files on every way the
    // recluster ends: in KlustersDoc::integrateReclusteredClusters once the
    // program has written its result (or failed to), and in
    // removeReclusterTempFiles() otherwise.
    //
    // Order matters: this happens AFTER reclusteringFetFileName is
    // computed (so the path-derivation in cleanupTempYaml stays
    // consistent), but BEFORE the feature-file creation calls, so
    // even if createFeatureFile fails the cleanup logic still finds
    // and removes the staged YAML.
    {
        const QString origYaml = doc->parameterBase() + QLatin1String(".yaml");   // the session's (databank.hpp; a cleaned round's root's)
        const QString tempYaml = doc->documentDirectory()
                               + QLatin1Char('/')
                               + fileBaseName
                               + QLatin1String(".yaml");
        if (QFile::exists(origYaml)) {
            if (!QFile::exists(tempYaml)) {
                if (!QFile::copy(origYaml, tempYaml)) {
                    qWarning() << "[recluster] patch81: could not copy"
                               << origYaml << "to" << tempYaml
                               << "— KlustaKwik will fall back to "
                                  "default sampling rate";
                } else {
                    KlustersDoc::markYamlCopyFlat(tempYaml);   // a session of its own beside the group's files
                }
            }
        } else {
            // .yml fallback (KKExp tries both extensions)
            const QString origYml = doc->parameterBase() + QLatin1String(".yml");
            const QString tempYml = doc->documentDirectory()
                                  + QLatin1Char('/')
                                  + fileBaseName
                                  + QLatin1String(".yml");
            if (QFile::exists(origYml) && !QFile::exists(tempYml))
                QFile::copy(origYml, tempYml);
        }
    }

    // patch76 — Mean-subtracted sub-dimensional path takes precedence
    // when the user has opted into it AND exactly one non-noise cluster
    // is being reclustered.  Generates a small K-component residual-PCA
    // feature file in place of the canonical full-feature .fet, and
    // overrides %features to match (K '1's + '0' for time).  For all
    // other cases (multi-cluster recluster, or mode off) we fall through
    // to the original createFeatureFile path below.
    //
    // patch78 — return value is now an OpenSaveCreateReturnMessage enum
    // (OK / OPEN_ERROR / CREATION_ERROR); the actual dim count comes
    // back via the out-parameter.  Previously the function returned
    // K+1 directly, which collided with enum codes for many K values
    // (e.g. K=7 → 8 == CREATION_ERROR, falsely tripping the IO Error
    // dialog even though the file had been written successfully).
    bool usedSubdim = false;

    // Median-waveform residual path (raw .spk, per-(channel,sample) median).
    // Pools the spikes of all selected non-noise clusters, takes one median
    // waveform over the pool, and clusters the residuals — so it works on a
    // single cluster or on several pooled together (re-merge then re-split on
    // residual structure).  Takes precedence over the mean-subtracted subdim
    // path when both are enabled.  Writes a small K-component residual-PCA .fet
    // and overrides %features to match.  (clustersToRecluster is sorted, so
    // first() > 1 means the selection contains no noise/artifact pseudo-cluster.)
    if ((reclusterOnceMode==ReclusterOnce::MedianResidual ||
         (reclusterOnceMode==ReclusterOnce::None &&
          configuration().getReclusterMedianWaveformResidual())) &&
        !clustersToRecluster.isEmpty() &&
        clustersToRecluster.first() > 1) {
        const int K = qBound(1, autoSelectNFeatures, doc->nbDimensions() - 1);
        QVector<double> eigvals;
        int dimsWritten = 0;
        const int rc = doc->createMedianWaveformResidualFeatureFile(
            clustersToRecluster, K, reclusteringFetFileName, &dimsWritten, &eigvals);
        if (rc == KlustersDoc::OPEN_ERROR) {
            QMessageBox::critical(this,tr("Error !"),
                tr("The reclustering feature file cannot be created (median-"
                   "waveform residual path). Falling back to standard "
                   "feature file."));
        } else if (rc != KlustersDoc::OK || dimsWritten <= 0) {
            QMessageBox::critical(this,tr("IO Error !"),
                tr("Median-waveform residual feature-file creation failed. "
                   "Falling back to standard feature file."));
        } else {
            QString fMed;
            for (int j = 0; j < dimsWritten - 1; ++j)
                fMed.append(QLatin1Char('1'));
            // Timestamp column.  medianWaveformResidualImpl writes K residual
            // components AND the timestamp (it returns K + 1), so the column is
            // present in this .fet exactly as it is in the canonical one -- it
            // was just being masked off unconditionally here, which silently
            // discarded the "include time" checkbox whenever this path ran.
            // The auto-select string built above already honours the checkbox;
            // this override replaced it wholesale, so the setting never reached
            // KlustaKwik's UseFeatures for any residual recluster.
            fMed.append(configuration().getIncludeTimeInAutoSelect()
                            ? QLatin1Char('1') : QLatin1Char('0'));
            features = fMed;
            QStringList cidStrs;
            for (int cid : clustersToRecluster) cidStrs << QString::number(cid);
            QString evMsg = QString("[recluster] median-waveform residual: "
                "cluster(s) %1, K=%2 residual-PCA components; eigenvalues:")
                .arg(cidStrs.join(QLatin1Char(','))).arg(dimsWritten - 1);
            for (double e : eigvals)
                evMsg.append(QString(" %1").arg(e, 0, 'g', 4));
            qDebug() << evMsg;
            usedSubdim = true;
        }
    }

    if (reclusterOnceMode==ReclusterOnce::None &&
        configuration().getReclusterMeanSubtractedSubdim() && !usedSubdim &&
        clustersToRecluster.size() == 1 &&
        clustersToRecluster.first() > 1) {
        const int singleCid = clustersToRecluster.first();
        const int K = qBound(1, autoSelectNFeatures, doc->nbDimensions() - 1);
        QVector<double> eigvals;
        int dimsWritten = 0;
        const int rc = doc->createMeanSubtractedSubdimFeatureFile(
            singleCid, K, reclusteringFetFileName, &dimsWritten, &eigvals);
        if (rc == KlustersDoc::OPEN_ERROR) {
            QMessageBox::critical(this,tr("Error !"),
                tr("The reclustering feature file cannot be created (mean-"
                   "subtracted subdim path). Falling back to standard "
                   "feature file."));
            // fall through to the standard path
        } else if (rc != KlustersDoc::OK || dimsWritten <= 0) {
            QMessageBox::critical(this,tr("IO Error !"),
                tr("Mean-subtracted subdim feature-file creation failed. "
                   "Falling back to standard feature file."));
            // fall through
        } else {
            // Success — override %features.  dimsWritten == K + 1; bit
            // string is K '1's (residual PCA components) then the timestamp
            // column, which follows the "include time" checkbox for the same
            // reason as the median-residual path above: the column is written,
            // and hardcoding it off here discarded the setting.  The
            // replacement itself is deferred to the unified site after this
            // block so it can't be shadowed by an earlier replacement.
            QString fSubdim;
            for (int j = 0; j < dimsWritten - 1; ++j)
                fSubdim.append(QLatin1Char('1'));
            fSubdim.append(configuration().getIncludeTimeInAutoSelect()
                               ? QLatin1Char('1') : QLatin1Char('0'));
            features = fSubdim;             // overrides the auto-select string
            // Log the eigenvalues so the user can see how the cluster's
            // residual structure decomposes.
            QString evMsg = QString("[recluster] mean-subtracted "
                "subdim: cluster %1, K=%2 residual-PCA components; "
                "eigenvalues:")
                .arg(singleCid).arg(dimsWritten - 1);
            for (double e : eigvals)
                evMsg.append(QString(" %1").arg(e, 0, 'g', 4));
            qDebug() << evMsg;
            usedSubdim = true;
        }
    }

    // ── Deferred %features replacement ────────────────────────────────────
    // Single point of truth for the UseFeatures bit-string.  By this point
    // `features` is either the original auto-select / fallback pattern (if
    // subdim was off or fell through) or the subdim K-ones-plus-trailing-0
    // override (if subdim succeeded).  Either way the .fet on disk and the
    // command-line UseFeatures string now agree on nFeatures, so KK's nDims
    // computation
    //     nDims += (UseFeatures[i] == '1') for i in [0, nFeatures)
    // produces the right answer and Data.SetSize(nPoints * nDims) doesn't
    // get a zero.
    if (!features.isEmpty()) {
        for (QString &arg : argList)
            arg.replace(QLatin1String("%features"), features);
    }

    //Create the feature file for the selected clusters and get its name.
    int returnStatus = KlustersDoc::OK;
    if (fiberKit) {
        // The whole sub-session: the selection's rows of every .res/.spk/.fet variant, the seed .clu,
        // the parameter files, the links -- and the .fet above.  The engine reads the files ON DISK,
        // so the spike set must be the saved one; the clustering (which spikes are selected, the seed
        // ids) is the live one, as for any recluster.
        const QMap<QString, QString> ctx = pluginContext();
        QStringList written; QString why;
        reclusterSubsessionBase = doc->documentDirectory() + QLatin1Char('/') + fileBaseName;
        returnStatus = doc->createReclusterSubsession(clustersToRecluster, reclusterSubsessionBase,
                                                      reclusteringFetFileName, ctx.value(QStringLiteral("variant")),
                                                      ctx.value(QStringLiteral("tag")), &written, &why, reclusterRefine);
        if (returnStatus != KlustersDoc::OK) {
            QMessageBox::critical(this, tr("Recluster with fiber-kit"),
                                  tr("The sub-session could not be written: %1").arg(why));
            removeReclusterTempFiles();
            return;
        }
        NS3_DIAG() << "[recluster] fiber-kit sub-session" << fileBaseName << ":" << written.size() << "files";
    } else if (reclusterAgainstRun) {
        QList<int> references = clustersToRecluster;
        references.removeAll(reclusterAgainstMixed);
        returnStatus = doc->createFeatureFileAgainst(reclusterAgainstMixed, references, reclusteringFetFileName);
    } else if (!usedSubdim) {
        returnStatus = doc->createFeatureFile(clustersToRecluster,reclusteringFetFileName);
    }
    if(returnStatus == KlustersDoc::OPEN_ERROR){
        QMessageBox::critical (this,tr("Error !"),tr("The reclustering feature file cannot be created (possibly because of insufficient file access permissions).\n Reclustering can not be done."));
        removeReclusterTempFiles();
        return;
    } else if(returnStatus == KlustersDoc::CREATION_ERROR) {
        QMessageBox::critical (this,tr("IO Error !"),tr("An error happened while creating the reclustering feature file.\n Reclustering can not be done."));
        removeReclusterTempFiles();
        return;
    }

    if(processWidget == nullptr){

        processWidget = new ProcessWidget(this);
        processWidget->setFocusPolicy(Qt::NoFocus);
        connect(processWidget,&ProcessWidget::finished, this, &KlustersApp::slotProcessExited);
        // slotOutputTreatmentOver is driven by processOutputsFinished (emitted by ProcessWidget
        // after all stdout/stderr has been drained), NOT by finished — connecting it to both
        // caused a double-invocation: slotProcessExited did the integrate+update work, then
        // slotOutputTreatmentOver fired on the same signal and corrupted processOutputsFinished
        // state, causing the next recluster to skip the processWidget cleanup guard and segfault.
        connect(processWidget,&ProcessWidget::processOutputsFinished, this, &KlustersApp::slotOutputTreatmentOver);
        connect(processWidget,&ProcessWidget::processNotStarted, this, &KlustersApp::slotOutputTreatmentOver);
        //Connect the change tab signal to slotTabChange(QWidget* widget) to trigger updates when
        //the active display changes.  Unique: createDisplay connects it too, and a plain
        //connect here added one more call of slotTabChange per tab change with every recluster.
        connect(tabsParent, &QTabWidget::currentChanged, this, &KlustersApp::slotTabChange,
                Qt::UniqueConnection);

        if(configuration().getSuppressReclusterOutputTab()){
            // Held back: no tab unless the recluster fails
            // (showHeldReclusterOutput); the status bar reports instead.
            processWidget->hide();
            heldReclusterOutput = processWidget;
        } else {
            tabsParent->addTab(processWidget,tr("Recluster output"));

            //Keep track of the number of displays
            displayCount++;
        }

    }

    //Rest the different variables.
    clustersFromReclustering.clear();
    processFinished = false;
    processOutputsFinished = false;
    processKilled = false;
    slotStateChanged("reclusterState");

    //Start the process
    bool status;
    status = processWidget->startJob(doc->documentDirectory(), runExecutable, argList);

    if(!status){
        removeReclusterTempFiles();
        showHeldReclusterOutput();     // its log holds the command and the error
        QMessageBox::critical (this,tr("Error !"),tr("The reclustering program could not be started.\n"
                                                     "One possible reason is that the automatic reclustering program could not be found."));
        processFinished = true;
        processKilled = false;
        slotStateChanged("noReclusterState");
        updateUndoRedoDisplay();
    } else if(heldReclusterOutput){
        statusBar()->showMessage(tr("Reclustering %1…")
                                 .arg(clusterLabels(clustersToRecluster).join(QStringLiteral(", "))));
    }
}

// The current recluster's temporary files: the feature file, the cluster file
// the program writes beside it, and the session YAML staged under the same
// base name (patch81).  Once the program has ended normally,
// KlustersDoc::integrateReclusteredClusters removes them instead.
void KlustersApp::removeReclusterTempFiles(){
    reclusterRefine = false;
    if (!reclusterSubsessionBase.isEmpty()) {       // the sub-session and whatever the engine wrote under it
        KlustersDoc::removeReclusterSubsession(reclusterSubsessionBase);
        reclusterSubsessionBase.clear();
    }
    if(QFileInfo(reclusteringFetFileName).isFile() && !QFile::remove(reclusteringFetFileName))
        QMessageBox::critical(nullptr,tr("Warning !"),tr("Could not delete the temporary feature file used by the reclustering program."));
    const int dotFet = reclusteringFetFileName.lastIndexOf(QLatin1String(".fet."));
    if(dotFet < 0) return;
    QString cluFileName(reclusteringFetFileName);
    cluFileName.replace(dotFet, 5, QLatin1String(".clu."));
    QFile::remove(cluFileName);
    const QString base = reclusteringFetFileName.left(dotFet);
    QFile::remove(base + QLatin1String(".yaml"));
    QFile::remove(base + QLatin1String(".yml"));
    // A model file under the temporary name (a template that asks for one, or a sorter that
    // writes it regardless): the name it was written under is gone with the run.
    QFile::remove(base + QLatin1String(".model.") + reclusteringFetFileName.mid(reclusteringFetFileName.lastIndexOf(QLatin1Char('.')) + 1));
}

void KlustersApp::showHeldReclusterOutput(){
    if(heldReclusterOutput.isNull()) return;
    statusBar()->clearMessage();       // "Reclustering …"
    tabsParent->addTab(heldReclusterOutput,tr("Recluster output"));
    heldReclusterOutput = nullptr;

    //Keep track of the number of displays
    displayCount++;
}

void KlustersApp::slotProcessExited(int exitCode, QProcess::ExitStatus status){
    //Check if the process has exited "voluntarily" and if so if it was successful
    if(!(status == QProcess::NormalExit) || (status == QProcess::NormalExit && exitCode)){
        if(status == QProcess::NormalExit || (status != QProcess::NormalExit  && !processKilled)){
            showHeldReclusterOutput();
            QMessageBox::critical (this,tr("Error !"),tr("The reclustering program did not finish normally.\n"
                                                         "Check the Recluster output tab for more information."));
        } else if(heldReclusterOutput){
            statusBar()->clearMessage();   // stopped by a close: drop "Reclustering …"
        }

        removeReclusterTempFiles();

        processFinished = true;
        processOutputsFinished = true;
        processKilled = false;
        slotTabChange(tabsParent->currentIndex());
        return;
    }

    QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));

    // Stop any pending retry timer immediately.  Without this, timers queued
    // while the process was running fire after we set processFinished=true and
    // see processWidget==0L — causing them to fall through and re-launch KlustaKwik.
    if(reclusterRetryTimer){
        reclusterRetryTimer->stop();
        delete reclusterRetryTimer;
        reclusterRetryTimer = nullptr;
    }

    // A refine run: the engine's final .clc (its children) is what the child-layer recluster integrates.
    if (reclusterRefine && !reclusterSubsessionBase.isEmpty()) {
        QString why;
        if (!doc->stageRefinedChildren(reclusteringFetFileName, &why)) {
            QApplication::restoreOverrideCursor();
            showHeldReclusterOutput();
            QMessageBox::critical(this, tr("Refine"), tr("The refine plugin's result could not be used: %1").arg(why));
            removeReclusterTempFiles();
            KlustersDoc::removeReclusterSubsession(reclusterSubsessionBase);
            reclusterSubsessionBase.clear();
            reclusterRefine = false;
            processFinished = true;
            processOutputsFinished = true;
            processKilled = false;
            slotTabChange(tabsParent->currentIndex());
            return;
        }
        NS3_DIAG() << "[recluster] refine: the engine's .clc staged as the .clu to integrate (atom layer)";
    }
    const bool againstRun = reclusterAgainstRun;
    reclusterAgainstRun = false;
    doc->setReclusterAgainst(againstRun);       // only the mixed cluster changes; the list is narrowed to it
    int returnStatus = doc->integrateReclusteredClusters(clustersToRecluster,clustersFromReclustering,reclusteringFetFileName);
    reclusterRefine = false;
    // A hierarchical plan's children: --final-clu copied the final .clc beside the .clu; in a hierarchical
    // session's parent-scope recluster they become the new parents' children (child scope: the .clu's units
    // are the children, the .clc is not used).
    if (returnStatus == KlustersDoc::OK && !reclusterSubsessionBase.isEmpty()) {
        // Feature spaces the engine wrote in the sub-session (parent-manifold's .fet.manifold.<g>, say)
        // become session-level spaces the Space selector lists.  Before the children: that call drops
        // the row map both use.
        {
            QStringList created; QString why;
            const int nFet = doc->carryBackSubsessionFeatures(reclusterSubsessionBase, &created, &why);
            if (nFet > 0) {
                NS3_DIAG() << "[recluster] engine feature space(s) carried back:" << created;
                slotStatusMsg(tr("Recluster: %n feature space(s) written by the engine added to the Space list.", "", nFet));
                populateFeatureSpaceCombo();
            } else if (nFet < 0) { NS3_DIAG() << "[recluster] engine feature space not carried back:" << why; }
        }
        QString clc = reclusteringFetFileName;
        clc.replace(QLatin1String(".fet."), QLatin1String(".clc."));
        QString why;
        const int nChildren = doc->integrateReclusteredChildren(clc, &why);
        if (nChildren > 0) { NS3_DIAG() << "[recluster] fiber-kit: installed" << nChildren << "atoms from" << QFileInfo(clc).fileName(); }
        else if (nChildren < 0) { NS3_DIAG() << "[recluster] fiber-kit: the final .clc was not used:" << why; }
    }
    // integrateReclusteredClusters removed its three temp files (fet, clu, yaml); a fiber-kit run left
    // the rest of the sub-session and its stage outputs under the same base -- remove them whatever the
    // outcome, the result (if any) is in memory now.
    if (!reclusterSubsessionBase.isEmpty()) {
        KlustersDoc::removeReclusterSubsession(reclusterSubsessionBase);
        reclusterSubsessionBase.clear();
    }

    switch(returnStatus){
    case KlustersDoc::DOWNLOAD_ERROR:
        QApplication::restoreOverrideCursor();
        showHeldReclusterOutput();
        QMessageBox::critical(this,tr("Error !"),tr("Could not download the temporary file containing the new clusters."));
        processFinished = true;
        processOutputsFinished = true;
        processKilled = false;
        slotTabChange(tabsParent->currentIndex());
        return;
    case KlustersDoc::OPEN_ERROR:
        QApplication::restoreOverrideCursor();
        showHeldReclusterOutput();
        QMessageBox::critical (this,tr("Error !"),tr("Could not open the temporary file containing the new clusters."));
        processFinished = true;
        processOutputsFinished = true;
        processKilled = false;
        slotTabChange(tabsParent->currentIndex());
        return;
    case KlustersDoc::INCORRECT_CONTENT:
        QApplication::restoreOverrideCursor();
        showHeldReclusterOutput();
        QMessageBox::critical (this,tr("Error !"),tr("The temporary file containing the new clusters contains incorrect data."));
        processFinished = true;
        processOutputsFinished = true;
        processKilled = false;
        slotTabChange(tabsParent->currentIndex());
        return;
        return;
    case KlustersDoc::OK:
        break;
    }

    // Log what happened — the ProcessWidget output tab already shows the
    // KlustaKwik run log; a modal dialog here only pumps the event loop
    // while processFinished is still false, which lets stale retry timers
    // re-queue and eventually re-launch KlustaKwik spuriously.
    {
        QString info = tr("Reclustering of ");
        if(clustersToRecluster.size() > 1) info.append("clusters "); else info.append("cluster ");
        QList<int>::iterator it;
        for(it = clustersToRecluster.begin(); it != clustersToRecluster.end(); ++it){
            info.append(QString::number(*it)); info.append(" ");
        }
        info.append("complete. New clusters: ");
        for(it = clustersFromReclustering.begin(); it != clustersFromReclustering.end(); ++it){
            info.append(QString::number(*it)); info.append(" ");
        }
        NS3_DIAG() << info;
    }

    const bool childRecluster = doc->reclusterTargetIsChild();   // capture before the pin is consumed
    // The parent that owns the reclustered child, captured before reclusteringUpdate
    // rebuilds the hierarchy.  slotTabChange (below) clears the parent palette when
    // the recluster-output tab is active, so we re-select this afterward to keep the
    // parent highlighted under the freshly split children.  (-1 for a parent recluster.)
    const int reclusteredParent = (childRecluster && !clustersToRecluster.isEmpty())
                                  ? doc->parentOfChild(clustersToRecluster.first()) : -1;
    doc->reclusteringUpdate(clustersToRecluster,clustersFromReclustering);

    // Restore focus to the palette rather than the 2D ClusterView.  After a
    // recluster the user's natural next step is usually to pick one of the
    // new clusters and inspect it — that requires arrow-key navigation in
    // the palette, which needs iconView focus.  focusClusterView() here
    // would silently break arrow-key nav (and force a Tab press to recover).
    if (childRecluster) {
        // Child recluster: parent selection is untouched (reclusteringUpdate's
        // child branch leaves it), so keep the parent selected and land focus on
        // the freshly split children in the child palette — clustersFromReclustering
        // are the new child ids, and hierarchyChanged already repopulated the
        // child palette for the parent.
        ClusterPalette* cp = focusedChildPalette() ? focusedChildPalette() : childPalette;
        if (cp) {
            cp->selectItems(clustersFromReclustering);
            cp->setFocusToList();
        }
    } else if (clusterPalette) {
        clusterPalette->setFocusToList();
    }
    processFinished = true;
    processKilled = false;
    // Re-run the full tab-change logic so that every action disabled by
    // reclusterState is restored to the correct enabled/disabled state for
    // whichever views are currently open.  A bare noReclusterState only
    // re-enables mReCluster and leaves everything else locked.
    slotTabChange(tabsParent->currentIndex());
    // slotTabChange's recluster-output branch deselects the parent palette; for a
    // child recluster restore the owning parent's highlight.  selectItems is silent
    // (no scope switch), so the child scope and the new-child selection in the child
    // palette are preserved.  For a case-3 child recluster (spans >= 2 parents) the
    // deferred applyPendingParentSelection later selects the synthesised parent, which
    // correctly overrides this.
    if (childRecluster && reclusteredParent > 1 && clusterPalette)
        clusterPalette->selectItems({reclusteredParent});
    // slotTabChange's deselect above may have emptied the child palette (no
    // parent selected -> no children listed); the parked landing then had nothing
    // to land on.  Rebuild it for the restored parent: repopulateChildPalette
    // reads the curated parent from the doc and drains the parked landing, so the
    // new children end up selected and focused however many rebuilds ran before.
    if (childRecluster && childPanel && childPanel->isVisible()) {
        repopulateChildPalette(clusterPalette ? clusterPalette->selectedClusters() : QList<int>());
        if (childPalette && !clustersFromReclustering.isEmpty()) {
            QList<int> live;
            for (int c : clustersFromReclustering)
                if (doc->parentOfChild(c) >= 0) live.append(c);
            if (!live.isEmpty()) {
                childPalette->selectItems(live);
                childPalette->setFocusToList();
            }
        }
    }
    // Recluster emits no renumber() (so the renumber() view-refresh hook does not
    // cover it) and the selectItems calls above are silent (no updateShownClusters),
    // so in hierarchical mode the dependent views (waveform / feature / ...) would
    // show the pre-recluster state until the next manual selection change.  The child
    // palette is already repopulated (via hierarchyChanged); re-drive the child-scope
    // view refresh for the settled selection (the new children if any, else the parent).
    if (childPanel && childPanel->isVisible())
        slotChildSelectionChanged({});
    if (againstRun) {
        // The report: in the Recluster output tab under the sorter's own lines, its first line
        // in the status bar.
        showReclusterAgainstSummary(false);
        reclusterAgainstSettlePending = true;
    } else if(heldReclusterOutput){
        const QString reclustered = clusterLabels(clustersToRecluster).join(QStringLiteral(", "));
        const qsizetype made = clustersFromReclustering.size();
        statusBar()->showMessage(made == 1
                                 ? tr("Reclustering of %1 done: 1 new cluster.").arg(reclustered)
                                 : tr("Reclustering of %1 done: %2 new clusters.").arg(reclustered).arg(made),
                                 10000);
    }
    QApplication::restoreOverrideCursor();
}



void KlustersApp::slotOutputTreatmentOver(){
    processOutputsFinished = true;
    // Re-run full tab-change logic to restore all actions locked by reclusterState.
    slotTabChange(tabsParent->currentIndex());
}
