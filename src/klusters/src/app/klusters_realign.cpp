/* klusters_realign.cpp -- KlustersApp spike-realignment UI / batch driver.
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
#include <QTimer>

extern int nbUndo;

void KlustersApp::slotRealignSpikes()
{
    // Another space shown: refused only with the "from any space" preference
    // off; otherwise startRealignForCluster swaps to the .clu's own space.
    if (realignBlockedHere(tr("Realign"))) return;

    // Don't allow a second realignment while one is running.
    if (realignRunning) {
        // Status bar, not a modal.
        //
        // This guard fires overwhelmingly from the post-mutation automation, which
        // schedules a realignment after every edit and can reach here while the
        // previous one is still running.  A QMessageBox for that is wrong twice
        // over: the user did not ask for the realignment, so being interrupted to
        // acknowledge that it was skipped is noise; and the modal takes focus and
        // does not give it back, which is where the child palette's focus has been
        // going.  The focus trace showed it directly -- two
        // QPushButton[qt_msgbox_buttonbox < QMessageBox] hops and then (none),
        // after which nothing in the palette had focus or selection.
        //
        // A user who invokes a realignment manually while one is running gets the
        // same information without losing their place.
        statusBar()->showMessage(
            tr("A realignment is already running — Edit > Cancel Running Job (Ctrl+.) stops a batch."),
            4000);
        return;
    }

    // Use the first cluster currently shown in the active view; the noise (0) or
    // artifact (1) cluster when no other is shown and the preference aligns them.
    const QList<int>& shown = activeView()->clusters();
    int clusterId = -1;
    for (int c : shown) {
        if (c > 1) { clusterId = c; break; }
    }
    if (clusterId < 0 && configuration().getRealignNoiseArtifact())
        for (int c : shown)
            if ((c == 0 || c == 1) && doc->clusterHasMembers(c)) { clusterId = c; break; }
    if (clusterId < 0) {
        QMessageBox::information(this, tr("Realign Spikes"),
            configuration().getRealignNoiseArtifact()
                ? tr("Please select a cluster in the active display first.")
                : tr("Please select a cluster (cluster > 1) in the active display first.  "
                     "The noise and artifact clusters are aligned only with Preferences > Realignment > "
                     "\"Also align the noise and artifact clusters\" on."));
        return;
    }

    // Run directly with the current saved settings — no pre-flight dialog.
    startRealignForCluster(clusterId);
}

// ---------------------------------------------------------------------------
// startRealignForCluster
//
// Locks the UI and launches the background realignment worker for one cluster,
// using the current saved settings
// (buildRealignArgs() — post-alignment mode incl. --pca-refine and the top-ch
// gate are all encoded there).  No dialog is shown; this is invoked directly
// by slotRealignSpikes and by the auto-align-after-merge path in
// slotGroupClusters.  Callers must ensure doc != nullptr and
// realignRunning == false.
// ---------------------------------------------------------------------------
// Traced: the realign is a PARENT-layer operation and its completion selects its
// cluster in the parent palette, so a child id reaching it is the shortest route
// from a child-layer edit to a parent-view flip.
void KlustersApp::startRealignForCluster(int clusterId, std::vector<int64_t> partRows)
{
    // The noise (0) and artifact (1) clusters only with the preference on.
    if (clusterId <= 1 && !configuration().getRealignNoiseArtifact()) {
        statusBar()->showMessage(tr("The noise and artifact clusters are aligned only with Preferences > Realignment > "
                                    "\"Also align the noise and artifact clusters\" on."), 6000);
        return;
    }
    // The shown space's working copies in place, right before the job starts
    // (after any confirmation): realign runs IN the shown space; every other
    // space follows when it is done (returnFromRealignSpace).
    if (!enterClusterSpaceForRealign(tr("Realign"))) return;
    // The part to align to the rest of the cluster (the automatic realign after a
    // merge into a large cluster), or none: set for this job only.
    {
        QHash<int, std::vector<int64_t>> parts;
        if (!partRows.empty()) parts.insert(clusterId, std::move(partRows));
        doc->setRealignParts(std::move(parts));
    }
    realignArgs = buildRealignArgs();   // saved mode + top-ch gate
    // The noise (0) and artifact (1) clusters: each spike on its own peak.
    const QString jobArgs = clusterId <= 1 ? buildRealignNoiseArgs() : realignArgs;
    // A child (the child view is showing it): remember so the completion lands
    // in the child palette and the extrema pass takes its PARENT (the doc's
    // refeaturize is parent-keyed).  The doc side resolves the id in the active
    // layer (data()), which is the child layer right now.
    realignTargetIsChild = doc->isChildClusteringActive() && doc->parentOfChild(clusterId) > 0;
    realignTargetParent  = realignTargetIsChild ? doc->parentOfChild(clusterId) : -1;
    if (KlustersDoc::scopeTraceEnabled())
        qDebug().noquote() << QStringLiteral("[scope] realign start id=%1 child=%2 parent=%3")
                              .arg(clusterId).arg(realignTargetIsChild ? "true" : "false").arg(realignTargetParent);

    // ── Lock UI exactly as reclustering does ─────────────────────────────────
    realignRunning = true;
    slotStateChanged(QStringLiteral("realignState"));

    // ── Launch background worker ──────────────────────────────────────────────
    // Clean up any leftover thread from a previous run.
    if (realignThread) {
        realignThread->quit();
        realignThread->wait(2000);
        delete realignThread;
        realignThread = nullptr;
    }
    if (realignWorker) {
        delete realignWorker;
        realignWorker = nullptr;
    }

    enqueueRealignJob(clusterId, jobArgs);
}

// ---------------------------------------------------------------------------
// enqueueRealignJob
//
// The single-cluster realign runs through a SerialJobQueue as a RealignJob —
// the one and only single-cluster path (the legacy direct startRealignWorker
// spin-up has been removed).
//
// The RealignJob owns the worker/thread lifecycle; the finished callback here
// clears the UI-lock flag and then runs applyRealignResult (the result-handling
// body).  Because the job holds the queue's lane for the whole realign, a
// renumber/matrix step queued after it cannot touch Data until the realignment
// has settled — the serialisation the merge race needed.
//
// The batch path (Clusters > Realign) is separate: startRealignBatchWorker /
// slotRealignBatchFinished, which still use realignThread/realignWorker.
//
// The legacy guards (realignRunning, autoPostMerge hand-off,
// processWidget->isRunning()) are still in place; retiring them is a separate
// step (the post-merge renumber/matrix work has to move onto the queue first).
// ---------------------------------------------------------------------------
void KlustersApp::enqueueRealignJob(int clusterId, const QString& args)
{
    if (!realignQueue) {
        realignQueue = new SerialJobQueue(this);
        // A realign started from another feature space returns to it once the
        // lane (the job and anything queued behind it) has drained.
        connect(realignQueue, &SerialJobQueue::queueLengthChanged, this, [this](int total) {
            if (total == 0) QTimer::singleShot(0, this, &KlustersApp::returnFromRealignSpace);
        });
    }

    // applyRealignResult reads realignClusterId for the view refresh.
    realignClusterId = clusterId;

    auto* job = new RealignJob(
        this, doc, clusterId, args,
        // onFinished: clear the UI-lock flag, then run the result-handling body.
        [this](bool ok, int nShifted,
               QVector<float> meanBefore, QVector<float> meanAfter,
               QString backupBase, int nChan, int nSamp) {
            realignRunning = false;
            if (doc) doc->setLogTrigger(QStringLiteral("manual"));   // an automatic realign is over
            // The realign is an undo step; after a merge, a part of the merge's step
            // (a failed one left no rows: nothing is recorded then).
            if (doc) doc->recordRealignUndo(/*joinPrevious*/ realignFollowsEdit);
            realignFollowsEdit = false;
            updateUndoRedoDisplay();
            selfTestNoteRealign(ok, nShifted);           // the headless self-test's record
            applyRealignResult(ok, nShifted, meanBefore, meanAfter,
                               backupBase, nChan, nSamp);
        },
        // the realign's log lines, for the headless self-test's report
        [this](const QString& line, bool) { if (selfTestTimer_) selfTestRealignLog_ += line; });
    job->setVerbose(configuration().getRealignVerbose());

    realignQueue->enqueue(job);
}

void KlustersApp::startRealignBatchWorker(const QList<int>& clusterIds,
                                          const QString& launchArgs,
                                          const QString& noiseArgs)
{
    // One worker, batch mode: it loops realignSpikes over the whole list in
    // this single thread (see RealignWorker::setBatch / run).  The clusterId
    // ctor arg is unused in batch mode.
    auto* worker = new RealignWorker(doc, /*clusterId*/-1, launchArgs);
    worker->setVerbose(configuration().getRealignVerbose());
    worker->setBatch(clusterIds);
    worker->setNoiseArgs(noiseArgs);
    auto* thread = new QThread(this);
    worker->moveToThread(thread);

    // Per-cluster progress (progress bar + counters) and the one-time finalise.
    connect(worker, &RealignWorker::clusterDone,
            this, &KlustersApp::slotRealignClusterDone,
            Qt::QueuedConnection);
    connect(worker, &RealignWorker::finished,
            this, &KlustersApp::slotRealignBatchFinished,
            Qt::QueuedConnection);

    connect(thread, &QThread::finished, worker, &QObject::deleteLater);
    connect(thread, &QThread::started, worker, &RealignWorker::run);

    realignWorker    = worker;
    realignThread    = thread;
    realignClusterId = -1;
    thread->start();
}

// Per-cluster progress for the single batch worker.  The realignSpikes call
// already streamed this cluster's log lines via logLine; here we only update
// the counters / progress bar and record the cluster for the deferred refresh.
void KlustersApp::slotRealignClusterDone(int pos, int /*total*/, int clusterId,
                                         bool ok, int nShifted)
{
    if (ok) {
        doc->setModified(true);
        realignBatchTouched.append(clusterId);   // refresh deferred to batch end
        realignBatchAccepted++;
        realignBatchShiftedTotal += nShifted;
    } else {
        realignBatchFailed++;
    }
    if (realignProgressBar)
        realignProgressBar->setValue(pos);
    slotStatusMsg(tr("Realign: %1 / %2 clusters …")
                  .arg(pos).arg(realignBatchTotal));
}

// One-time finalise when the single batch worker has processed the whole list.
void KlustersApp::slotRealignBatchFinished(bool /*ok*/, int /*nShifted*/,
                                           QVector<float> /*meanBefore*/,
                                           QVector<float> /*meanAfter*/,
                                           QString /*backupBase*/,
                                           int /*nChan*/, int /*nSamp*/)
{
    realignRunning = false;
    if (doc) doc->setLogTrigger(QStringLiteral("manual"));
    if (doc) doc->setRealignParts({});              // none is left for a later realign (a cancelled batch)

    if (realignThread) {
        realignThread->quit();
        realignThread->wait(2000);
        delete realignThread;
        realignThread = nullptr;
    }
    realignWorker = nullptr;   // already deleteLater'd

    // Defensive: only finalise once (the worker emits finished exactly once).
    if (!realignBatchActive)
        return;
    realignBatchActive = false;

    doc->endRealignBatchLog();    // commit the single batch "after" snapshot
    // The batch is one undo step; after a merge, a part of the merge's step.
    doc->recordRealignUndo(/*joinPrevious*/ realignPostOpRenumberMatrix);
    // End-of-cycle refeaturization: one extrema pass over every touched
    // cluster (parent + mirrored child layer), BEFORE the flush below whose
    // reprojected signals make the feature views re-derive their world from
    // exactly these extrema.  Pre-renumber ids are correct here -- the
    // extrema are id-independent and the renumber follows.
    doc->refeaturizeRealignedClusters(realignBatchTouched);
    flushRealignBatchRefresh();   // one deferred view refresh for all clusters

    if (realignProgressBar) realignProgressBar->hide();
    slotStatusMsg(tr("Realign complete: %1 accepted, %2 failed, "
                     "%3 spike(s) shifted total.")
                  .arg(realignBatchAccepted)
                  .arg(realignBatchFailed)
                  .arg(realignBatchShiftedTotal));
    slotStateChanged(QStringLiteral("noRealignState"));
    // Post-edit auto-realign only: reapply the renumber the inline path would
    // otherwise have done.  A manual Clusters > Realign does not renumber.
    if (realignPostOpRenumberMatrix) {
        realignPostOpRenumberMatrix = false;
        if (realignPostOpSetChanged && configuration().getAutoRenumberAfterMerge()) {
            doc->joinNextUndoLevel();          // Klusters' own renumbering: undone with the edit
            doc->renumberClusters();
            doc->joinNextUndoLevel(false);     // (it pushed nothing when the ids were consecutive)
        }
    }
    // The batch realign shifted spikes, so waveforms and the reprojected features
    // changed and the error / template / residual matrices are now stale.
    // Recompute them when the "auto-update matrices after cluster edits"
    // preference is on — for a manual Clusters > Realign as well as a post-op
    // realign, mirroring the inline-edit path.  slotUpdateErrorMatrix() also
    // refreshes the template matrix (view->updateTemplateMatrix) and no-ops for
    // any matrix view that isn't open.
    if (configuration().getAutoUpdateMatricesAfterMerge())
        slotUpdateErrorMatrix();
    // Switch back to the Overview Display so the user can immediately
    // arrow-key through clusters and see updated waveforms.
    if (tabsParent) {
        for (int i = 0; i < tabsParent->count(); ++i) {
            if (tabsParent->tabText(i).contains(tr("Overview"),
                                                Qt::CaseInsensitive)) {
                tabsParent->setCurrentIndex(i);
                break;
            }
        }
    }
    updateUndoRedoDisplay();
    // Authoritative final step: land on the parents the op produced (ids already
    // translated through the renumber above).  No-op if nothing is pending.
    applyPendingParentSelection();
    // As the single-cluster path does when its queue drains: the other feature
    // spaces follow the moved spikes (followMovedSpikes re-cuts and re-projects
    // them at the new times), and a batch started from another space goes back
    // to it.  Without this a Clusters > Realign, or a post-edit auto realign, left every
    // other space at the old spike times and the display in the .clu's space
    // (or, switched back by hand, showing the unfollowed old waveforms).
    QTimer::singleShot(0, this, &KlustersApp::returnFromRealignSpace);
}

// ---------------------------------------------------------------------------
// startPostOpRealign
//
// Launch a batch realign of the parent parents an edit just created/modified.
// Mirrors the slotPcaAlignAllClusters launch (args derivation, progress widget,
// batch-state init, realign lock, worker start) but scoped to the given parents
// and with no confirm dialog.  Sets realignPostOpRenumberMatrix so the batch
// finish handler runs the renumber + matrix recompute.
//
// Preconditions (checked by the caller, autoPostClusterEdit): doc valid, parents
// non-empty and already filtered to existing members with id>1, and the realign
// lane idle (!realignRunning && !realignBatchActive).
// ---------------------------------------------------------------------------
void KlustersApp::startPostOpRealign(const QList<int>& parents, bool setChanged,
                                     QHash<int, std::vector<int64_t>> parts)
{
    if (parents.isEmpty()) return;
    // From another feature space the automatic post-edit realign runs in the
    // .clu's own space too (when the preference allows; skipped silently
    // otherwise), and the other spaces follow the moved spikes.
    if (realignBlockedHere(tr("Realign"), /*silent=*/true)) return;
    // The same realignment as the single-cluster command: its saved settings
    // (threshold, iterations, max shift, top-channels gate, post-alignment
    // mode).  The batch used to replace the mode with a forced --pca-refine,
    // so an automatic realign moved spikes differently from a manual one.
    realignArgs = buildRealignArgs();
    realignBatchArgs = realignArgs;
    // Status-bar progress widget (the same one Align-All uses).
    if (!realignProgressBar) {
        realignProgressBar = new QProgressBar(this);
        realignProgressBar->setObjectName(QStringLiteral("realignProgress"));
        realignProgressBar->setTextVisible(true);
        realignProgressBar->setMaximumWidth(280);
        statusBar()->addPermanentWidget(realignProgressBar);
    }
    realignProgressBar->setRange(0, parents.size());
    realignProgressBar->setValue(0);
    realignProgressBar->setFormat(tr("Auto-realign: %v / %m parent(s)"));
    realignProgressBar->show();
    // Clean up any leftover thread / worker from a prior single-cluster run.
    if (realignThread) {
        realignThread->quit();
        realignThread->wait(2000);
        delete realignThread;
        realignThread = nullptr;
    }
    if (realignWorker) {
        delete realignWorker;
        realignWorker = nullptr;
    }
    // The shown space's working copies in place right before the batch starts.
    if (!enterClusterSpaceForRealign(tr("Realign"), /*silent=*/true)) return;
    doc->setRealignParts(std::move(parts));         // for this batch only (cleared when it is over)
    // Initialise batch state and launch ONE worker for the whole list.
    realignBatchActive          = true;
    realignBatchTotal           = parents.size();
    realignBatchAccepted        = 0;
    realignBatchFailed          = 0;
    realignBatchShiftedTotal    = 0;
    realignBatchTouched.clear();
    realignPostOpRenumberMatrix = true;       // run renumber+matrix on batch finish
    realignPostOpSetChanged     = setChanged;
    doc->setLogTrigger(QStringLiteral("after_edit"));     // reset in slotRealignBatchFinished
    doc->beginRealignBatchLog(parents);
    realignRunning = true;
    slotStateChanged(QStringLiteral("realignState"));
    slotStatusMsg(tr("Auto-realign: 0 / %1 parent(s) …").arg(parents.size()));
    startRealignBatchWorker(parents, realignBatchArgs);
}

// ---------------------------------------------------------------------------
// startChildPostOpRealign / childRealignNext
//
// The automatic realign after a CHILD-layer split or recluster.  The batch worker
// realigns parents; a child is realigned by the single-cluster job, which resolves
// its id in the active (child) layer.  So the children are taken one at a time:
// each job is followed on the realign lane by a step that starts the next one.
// Each realign joins the undo step before it, so the edit and the realigns that
// follow it are undone and redone as one step, as after a merge of parents.
//
// Preconditions (autoPostClusterEdit): the option on, the lane idle, `children`
// existing children below the size limit.
// ---------------------------------------------------------------------------
bool KlustersApp::startChildPostOpRealign(const QList<int>& children, bool setChanged)
{
    if (children.isEmpty() || !doc) return false;
    if (realignBlockedHere(tr("Realign"), /*silent=*/true)) return false;
    childRealignQueue_      = children;
    childRealignLanding_    = children;
    childRealignSetChanged_ = setChanged;
    childRealignActive_     = true;
    childRealignNext();
    return true;        // started, or already ended through childRealignNext's tail
}

void KlustersApp::childRealignNext()
{
    while (doc && !childRealignQueue_.isEmpty()) {
        const int child = childRealignQueue_.takeFirst();
        if (doc->parentOfChild(child) <= 0 || doc->childClusterSize(child) <= 0) continue;   // gone meanwhile
        if (realignRunning || realignBatchActive) break;            // the lane was taken: stop here
        // The realign resolves its id in the active layer: the layer the edit was made
        // in.  (The post-edit refreshes may have handed the views back to the parents.)
        if (!doc->isChildClusteringActive()) doc->setActiveClustering(true);
        doc->setLogTrigger(QStringLiteral("after_edit"));           // reset when the job is done
        realignFollowsEdit = true;                                   // undone with the edit, as one step
        startRealignForCluster(child);
        if (!realignRunning) {                                       // refused (the space, the preference)
            realignFollowsEdit = false;
            doc->setLogTrigger(QStringLiteral("manual"));
            break;
        }
        realignQueue->enqueue(new LambdaJob(                         // strictly after that realign
            [this]() { QTimer::singleShot(0, this, [this]() { childRealignNext(); }); },
            QStringLiteral("child realign: next")));
        return;
    }
    // The end of the chain (or it was cut short): the children the edit produced are
    // the selection again -- each realign landed on its own child -- and the post-edit
    // tail that waited runs now.
    childRealignQueue_.clear();
    const QList<int> landing = childRealignLanding_;
    childRealignLanding_.clear();
    const bool setChanged = childRealignSetChanged_;
    childRealignSetChanged_ = false;
    childRealignActive_ = false;
    if (doc && doc->isChildClusteringActive() && activeView()
            && childPanel && childPanel->isVisible() && childPaletteA) {
        QList<int> alive;
        for (int c : landing)
            if (doc->parentOfChild(c) > 0 && doc->childClusterSize(c) > 0) alive.append(c);
        if (!alive.isEmpty()) {
            childPaletteA->selectItems(alive);
            doc->shownClustersUpdate(alive, *activeView());
            childPaletteA->setFocusToList();
        }
    }
    autoPostClusterEdit(setChanged);
}

// ---------------------------------------------------------------------------
// applyPendingParentSelection
//
// Last step of the post-edit flow: land the selection on the parents the
// operation produced/kept, in parent scope.  Runs after the async realign +
// renumber, so the doc's pending ids have already been translated through the
// renumber map and point at the final parents.  Mirrors the selection path
// renumberClusters uses (palette selectItems + shownClustersUpdate).
//
// Atom-only ops leave the pending set empty and select their new children via the
// hierarchyChildrenCreated handler at op time instead.
// ---------------------------------------------------------------------------
void KlustersApp::applyPendingParentSelection()
{
    // The settled point.
    //
    // Three things run automatically after every edit -- a realign, a renumber and
    // a matrix update -- and this is the last step of both paths that carry them:
    // the inline one in autoPostClusterEdit(), and slotRealignBatchFinished() when
    // the realign goes async.  Deriving the child->parent map inside the edit, as
    // rebuildHierarchyFromData did, produced a map from a state the automation then
    // changed: renumberClusters() rewrites every id afterwards, and on the async
    // path the realign had not even started.  That is the 3714-versus-3710 gap seen
    // in the logs -- not two builders disagreeing, one deriving before the renumber
    // and the other after.
    //
    // childToParent still rebuilds mid-edit, because the palette and the matrices
    // read it during the operation.  Only the child-primary derivation moves here,
    // where the arrays have stopped changing.
    if (doc) doc->deriveStoredMap();
    // A recluster against references named its pieces before the renumber: name them again.
    if (doc && reclusterAgainstSettlePending) showReclusterAgainstSummary(true);

    if (!activeView()) return;
    const QList<int> pending = doc->takePendingParentSelection();
    // Consumed whether or not a parent landing follows: the flag describes THIS
    // operation, and a child-only edit (no parent pending) must not leave it set
    // for the next parent edit to read.
    const bool childLanding = doc->takeChildLandingParked();
    if (KlustersDoc::scopeTraceEnabled() && !pending.isEmpty())
        qDebug().noquote() << QStringLiteral("[scope] applyPendingParentSelection pending=%1 childLanding=%2")
                              .arg(doc->layerTagsFor(pending)).arg(childLanding ? "true" : "false");
    if (pending.isEmpty()) return;
    QList<int> parents;
    for (int f : pending)
        if (f > 1 && doc->clusterHasMembers(f))
            parents.append(f);
    if (parents.isEmpty()) return;
    doc->setActiveClustering(false);                 // parent scope
    if (clusterPalette)
        clusterPalette->selectItems(parents);         // first id is the primary
    // An operation that landed in the CHILD palette (a child delete onto its
    // surviving sibling, a child-scope move) also parks the parent it stays under,
    // so the parent palette follows.  That parent selection must not then pull the
    // shown clustering and the keyboard focus back up to the parent: the children the
    // landing selected are what the curator is looking at, and taking focus here
    // was what broke arrow-key navigation in the child palette after every child
    // delete.  Keep the child scope when the drained landing is still selected
    // under one of these parents.
    if (childLanding && childPanel && childPanel->isVisible() && childPaletteA) {
        QList<int> kids;
        for (int c : childPaletteA->selectedClusters())
            if (c > 1 && parents.contains(doc->parentOfChild(c))) kids.append(c);
        if (!kids.isEmpty()) {
            doc->setActiveClustering(true);
            doc->shownClustersUpdate(kids, *activeView());
            childPaletteA->setFocusToList();
            return;
        }
    }
    if (clusterPalette) clusterPalette->setFocusToList();
    // selectItems is silent -- it never reaches slotUpdateShownClusters, the
    // only place a parent selection adopted the curated parent -- so the child
    // palette kept listing the PREVIOUS parent's children after every parent
    // split, recluster or watershed (or nothing, when the operation had
    // consumed that parent).  The landing is the curator's own output: adopt it
    // as a click would, and rebuild the child palette for it.
    if (childPanel && childPanel->isVisible()) {
        adoptCuratedParents(parents);
        repopulateChildPalette(parents);
    }
    doc->shownClustersUpdate(parents, *activeView());
}

// ---------------------------------------------------------------------------
// flushRealignBatchRefresh
//
// One-shot view refresh for all clusters accepted during a PCA-Center Align
// All batch.  During the batch each cluster's refresh is deferred (only its id
// is recorded) because forceClusterRefresh emits spikesAddedToCluster, which
// puts every shown sub-view into REDRAW and launches waveform/correlogram
// threads against the .spk.pending — doing that per cluster across ~1000
// clusters was the dominant inter-cluster cost.  Invalidate all caches first,
// then fire one refresh pass so the views re-read the committed data once.
// ---------------------------------------------------------------------------
void KlustersApp::flushRealignBatchRefresh()
{
    if (realignBatchTouched.isEmpty())
        return;
    for (int id : realignBatchTouched) {
        doc->invalidateWaveformCache(id);
        doc->invalidateCorrelogramCache(id);
        // Same as the single-cluster path: each batch-realigned cluster's
        // features were reprojected, so mark it changed for the error matrix.
        doc->notifyClusterFeaturesReprojected(id);
    }
    // The realigned rows were re-cut and their units' waveforms moved: the corrected
    // collision rows -- theirs, and other units' rows that name them -- are rebuilt, or, where a
    // preference keeps each partner's fit, the moved ones are corrected again as fitted.
    doc->collisionRowsMoved();
    if (doc->collisionRowsOutdated()) doc->refreshCollisionRows();
    for (int id : realignBatchTouched)
        doc->forceClusterRefresh(id);
    realignBatchTouched.clear();
}

// ---------------------------------------------------------------------------
// The parents whose children Clusters > Realign takes in the child view: the
// parents selected in the cluster palette.  With none selected there (the
// palette's selection can be empty while children are shown), the parents of
// the children the view shows; *fromShown says so.  Parents without spikes and
// the reserved chunk clusters (no unit to align to) are left out.  Ascending.
// ---------------------------------------------------------------------------
static QList<int> childViewRealignParents(KlustersDoc* doc, ClusterPalette* parentPalette,
                                          KlustersView* view, bool* fromShown)
{
    QList<int> parents;
    *fromShown = false;
    const auto take = [&](int p) {
        if (p >= 0 && !isReservedClusterId(p) && doc->clusterHasMembers(p) && !parents.contains(p))
            parents.append(p);
    };
    if (parentPalette)
        for (int p : parentPalette->selectedClusters()) take(p);
    if (parents.isEmpty() && view) {
        for (int c : view->clusters()) take(doc->parentOfChild(c));
        *fromShown = !parents.isEmpty();
    }
    std::sort(parents.begin(), parents.end());
    return parents;
}

// ---------------------------------------------------------------------------
// slotPcaAlignAllClusters
//
// Iterates every cluster ID > 1 (noise=0 and artifact=1 only with the preference
// "Also align the noise and artifact clusters", each spike on its own peak) and runs
// PCA-centered spike realignment on each, sequentially, using the channel count
// from the Top-Channels spin box (--topchannels N; 0 = all channels).
// In the parent view these are all the parents; in the child view, the children
// of the selected parents (childViewRealignParents) and no other child.
// A single batch worker loops over the list (startRealignBatchWorker); here we
// only set up state and launch it.
// ---------------------------------------------------------------------------
void KlustersApp::slotPcaAlignAllClusters()
{
    if (realignBlockedHere(tr("Realign"))) return;

    if (realignRunning) {
        // Status bar, not a modal.
        //
        // This guard fires overwhelmingly from the post-mutation automation, which
        // schedules a realignment after every edit and can reach here while the
        // previous one is still running.  A QMessageBox for that is wrong twice
        // over: the user did not ask for the realignment, so being interrupted to
        // acknowledge that it was skipped is noise; and the modal takes focus and
        // does not give it back, which is where the child palette's focus has been
        // going.  The focus trace showed it directly -- two
        // QPushButton[qt_msgbox_buttonbox < QMessageBox] hops and then (none),
        // after which nothing in the palette had focus or selection.
        //
        // A user who invokes a realignment manually while one is running gets the
        // same information without losing their place.
        statusBar()->showMessage(
            tr("A realignment is already running — Edit > Cancel Running Job (Ctrl+.) stops a batch."),
            4000);
        return;
    }

    // Build the cluster list — skip 0 (noise) and 1 (artifact) (added below, aligned per
    // spike, when the preference says so), and the reserved
    // chunk clusters of a fiber-kit chunk run: each holds every spike of a chunk the
    // run left unsorted, so there is no unit to align them to.  clusterIds()
    // returns a QMap key list, so it's already sorted ascending; we iterate in
    // that order to give the user a predictable progression in the log.
    //
    // The child view: the children of the selected parents, and no other child.
    // The curator is looking at one parent's children (or a few parents'), and
    // the batch used to take every child of every parent of the session.
    QList<int> clusters;
    const bool childView = doc->isChildClusteringActive();
    bool parentsFromShown = false;
    QList<int> scopeParents;            // child view: the parents whose children are taken
    QString scopeNames;                 // ... as the question and the messages name them
    if (childView) {
        scopeParents = childViewRealignParents(doc, clusterPalette, activeView(), &parentsFromShown);
        for (int kid : doc->childrenOf(scopeParents))
            if (kid > 1 && !isReservedClusterId(kid)) clusters.append(kid);
        QStringList names;
        for (int p : scopeParents) names << clusterLabel(p);
        const int named = 12;
        if (names.size() > named) {
            const int more = names.size() - named;
            names = names.mid(0, named);
            names << tr("… and %1 more").arg(more);
        }
        scopeNames = names.join(QStringLiteral(", "));
    } else {
        const QList<dataType> ids = doc->data().clusterIds();
        for (dataType id : ids) {
            if (id > 1 && !isReservedClusterId(id)) clusters.append(static_cast<int>(id));
        }
    }
    // The noise and artifact clusters, first, with the preference on: each spike on its own peak.
    // (In the child view only when they are among the selected parents; their one child
    // carries the cluster's id.)
    const bool withNoise = configuration().getRealignNoiseArtifact();
    const QString noiseArgs = withNoise ? buildRealignNoiseArgs() : QString();
    int nNoise = 0;
    if (withNoise)
        for (int id : { 1, 0 })
            if (doc->clusterHasMembers(id) && (!childView || scopeParents.contains(id))) { clusters.prepend(id); ++nNoise; }
    if (clusters.isEmpty()) {
        QMessageBox::information(this, tr("Realign"),
            !childView ? tr("No clusters with id > 1 found in the current document.")
            : scopeParents.isEmpty()
                ? tr("In the child view Realign takes the children of the parents selected in the "
                     "cluster palette.  Select a parent first.")
                : tr("Parent(s) %1: no children that Realign takes.  The noise and artifact "
                     "clusters are aligned only with Preferences > Realignment > "
                     "\"Also align the noise and artifact clusters\" on.").arg(scopeNames));
        return;
    }

    // The same realignment as Realign Spikes, cluster by cluster: its saved
    // settings (threshold, iterations, max shift, the Top-Channels gate and the
    // post-alignment mode).  This batch used to drop the mode and force
    // --pca-refine on every cluster, so the batch moved spikes differently from
    // the single-cluster command (the README describes them as the same).  For
    // the PCA refine, choose it as the post-alignment mode in the preferences.
    realignArgs = buildRealignArgs();
    realignBatchArgs = realignArgs;

    // Confirm — this commits a pending change to every cluster.  No per-cluster
    // review dialog is shown during the batch, so we want the user to opt in
    // up front rather than discover the commit mid-flight.
    const QString what = !childView
        ? tr("Realign %1 cluster(s) with the Realign Spikes settings (%2)?")
              .arg(clusters.size()).arg(realignBatchArgs)
        : (parentsFromShown
               ? tr("Realign the %1 child cluster(s) of the parent(s) of the children shown (%2) "
                    "with the Realign Spikes settings (%3)?")
               : tr("Realign the %1 child cluster(s) of the selected parent(s) (%2) "
                    "with the Realign Spikes settings (%3)?"))
              .arg(clusters.size()).arg(scopeNames, realignBatchArgs);
    const QString question = what + tr(
        "\n\n"
        "Each cluster's result is auto-accepted as a pending change. "
        "Save the document to commit or close without saving to discard "
        "the batch.  Edit > Cancel Running Job (Ctrl+.) stops it after the cluster in progress.")
        + (nNoise > 0 ? tr("\n\nThe noise and artifact clusters (%1 of them) are aligned spike by spike "
                           "on each spike's largest channels (%2).").arg(nNoise).arg(noiseArgs)
                      : QString());
    if (QMessageBox::question(this, tr("Realign"),
                              question,
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No) != QMessageBox::Yes) {
        return;
    }

    // ── Status-bar progress widget ───────────────────────────────────────────
    // Always-visible feedback so the user can see batch progress while on the
    // Overview display, watching waveforms update in place as each cluster
    // completes its forceClusterRefresh.
    if (!realignProgressBar) {
        realignProgressBar = new QProgressBar(this);
        realignProgressBar->setObjectName(QStringLiteral("realignProgress"));
        realignProgressBar->setTextVisible(true);
        realignProgressBar->setMaximumWidth(280);
        // Permanent widget on the right of the status bar so it isn't
        // displaced by transient slotStatusMsg() updates.
        statusBar()->addPermanentWidget(realignProgressBar);
    }
    realignProgressBar->setRange(0, clusters.size());
    realignProgressBar->setValue(0);
    realignProgressBar->setFormat(tr("Realign: %v / %m clusters"));
    realignProgressBar->show();

    // Clean up any leftover thread / worker from a prior single-cluster run.
    if (realignThread) {
        realignThread->quit();
        realignThread->wait(2000);
        delete realignThread;
        realignThread = nullptr;
    }
    if (realignWorker) {
        delete realignWorker;
        realignWorker = nullptr;
    }

    // Initialise batch state and launch ONE worker for the whole list.  The
    // worker loops realignSpikes internally (RealignWorker batch mode) and
    // reports per-cluster progress via slotRealignClusterDone, so the
    // per-cluster thread-spawn + GUI round-trip is paid once for the batch.
    // The shown space's working copies in place right before the batch starts
    // (after the confirmation above).
    if (!enterClusterSpaceForRealign(tr("Realign"))) return;
    doc->setRealignParts({});                       // whole clusters
    realignBatchActive       = true;
    realignBatchTotal        = clusters.size();
    realignBatchAccepted     = 0;
    realignBatchFailed       = 0;
    realignBatchShiftedTotal = 0;
    realignBatchTouched.clear();

    // Enable the batch-scoped centroid cache for the run: each cluster's
    // per-cluster realign logBefore/logAfter then reuses one computeAllCentroids()
    // pass instead of recomputing the full-dataset centroids twice per cluster.
    doc->setLogTrigger(QStringLiteral("align_all"));      // reset in slotRealignBatchFinished
    doc->beginRealignBatchLog(clusters);

    realignRunning = true;
    slotStateChanged(QStringLiteral("realignState"));
    slotStatusMsg(tr("Realign: 0 / %1 clusters …").arg(clusters.size()));
    startRealignBatchWorker(clusters, realignBatchArgs, noiseArgs);
}

void KlustersApp::applyRealignResult(bool ok, int /*nShifted*/,
                                     QVector<float> /*meanBefore*/,
                                     QVector<float> /*meanAfter*/,
                                     QString /*backupBase*/,
                                     int /*nChan*/, int /*nSamp*/)
{
    // (The batch, Clusters > Realign, completes via slotRealignClusterDone +
    // slotRealignBatchFinished, not through here; applyRealignResult is the
    // single-cluster result handler.)

    // Unlock the UI.
    slotStateChanged(QStringLiteral("noRealignState"));
    if (doc) doc->setRealignParts({});              // none is left for a later realign

    if (ok) {
        // Auto-accept the realignment.  The accept/reject review popup has
        // been removed: the pending .spk/.res files are kept and flushed on
        // the next Save (deferred writes).  To discard a realignment, use
        // Undo, or File > Close without saving.
        doc->setModified(true);

        // Invalidate both caches so views re-read from the pending .spk
        // and recompute correlograms from the updated in-memory timestamps.
        if (realignClusterId >= 0) {
            // Single job = a one-cluster mutation cycle: same end-of-cycle
            // extrema pass, before the notify below reads them.  The pass is
            // parent-keyed (it translates parents to their children): a child's
            // realign hands it the child's parent, not the child's number.
            doc->refeaturizeRealignedClusters(QList<int>{ realignTargetIsChild ? realignTargetParent : realignClusterId });
            doc->invalidateWaveformCache(realignClusterId);
            doc->invalidateCorrelogramCache(realignClusterId);
            // Re-cut rows, moved templates: the corrected collision rows are rebuilt -- once, by the
            // idle poll, after the last of the realigns an edit queued (a new child realigns its
            // source and its neighbours too), not after each of them.
            doc->collisionRowsMoved();
            doc->forceClusterRefresh(realignClusterId);
            // Realign reprojected this cluster's .fet features (membership
            // unchanged), so no group/split/renumber signal fires for it.  Tell
            // the error matrix so the incremental path treats it as changed and
            // refreshes its row instead of reusing stale probabilities -- the
            // child's row in a child-scoped matrix, its parent's in the parent one.
            doc->notifyClusterFeaturesReprojected(realignClusterId);
            if (realignTargetIsChild) doc->notifyClusterFeaturesReprojected(realignTargetParent);
        }

        // Switch to the Overview tab so the user immediately sees the
        // updated waveforms and auto-correlogram.
        if (tabsParent) {
            for (int i = 0; i < tabsParent->count(); ++i) {
                if (tabsParent->tabText(i).contains(tr("Overview"),
                                                    Qt::CaseInsensitive)) {
                    tabsParent->setCurrentIndex(i);
                    break;
                }
            }
        }

        // Select the realigned cluster in the palette and put focus there
        // so the user can immediately use arrow keys for further work.
        // (No activeView()->focusClusterView() — that would steal focus
        // from the palette and silently break arrow-key navigation.)
        //
        // An ATOM was realigned: the landing is the child palette, on that
        // child, with its parent selected in the parent palette (silently) and
        // the child scope kept -- selecting the child's NUMBER in the parent
        // palette picked whichever parent carried it and flipped the views and
        // the focus to the parent layer, which is where the curator was not.
        if (realignTargetIsChild && realignClusterId >= 0 && activeView()) {
            const int child = realignClusterId, parent = realignTargetParent;
            if (clusterPalette && parent > 1 && doc->clusterHasMembers(parent))
                clusterPalette->selectItems(QList<int>{parent});
            if (childPanel && childPanel->isVisible() && childPaletteA) {
                if (doc->curatedParent() != parent) {
                    doc->setCuratedParent(parent);
                    repopulateChildPalette(QList<int>{parent});
                }
                childPaletteA->selectItems(QList<int>{child});
                doc->setActiveClustering(true);
                doc->shownClustersUpdate(QList<int>{child}, *activeView());
                childPaletteA->setFocusToList();
            }
        } else if (clusterPalette && realignClusterId >= 0) {
            clusterPalette->selectItems(QList<int>{realignClusterId});
            clusterPalette->setFocusToList();
        }

        realignClusterId = -1;
        realignTargetIsChild = false;
        realignTargetParent = -1;
    } else {
        // The realign refused or failed: no feature row was touched (the doc
        // side now refuses BEFORE writing anything it cannot reproject), but
        // the cycle around it -- the post-merge renumber, matrices, selection
        // -- continues, so without this line the only trace was a line in the
        // realign output panel and the user just saw "features not updating".
        slotStatusMsg(tr("Realign of cluster %1 FAILED — features unchanged; "
                         "see the realign output panel for the reason.")
                      .arg(clusterLabel(realignClusterId)));
        realignClusterId = -1;
        realignTargetIsChild = false;
        realignTargetParent = -1;
    }

    // Restore undo/redo state correctly.
    updateUndoRedoDisplay();
}
