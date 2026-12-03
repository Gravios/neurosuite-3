/***************************************************************************
    klusters_featurespace.cpp
    -------------------------
    KlustersApp feature-space switcher: the combo at the far right of the
    Parameters toolbar.  It shows the method space whose .fet/.spk are loaded
    (standard, stderiv_C5, a _D lag space, ...) and lists every space the open
    group has on disk; picking another loads it under the same .clu, so one
    curation can be examined through several feature spaces.  The .clu is
    always saved under the method it was opened with (KlustersDoc::cluMethod).

    Copyright (C) 2026  neurosuite-3 contributors
    SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/

#include "klusters.h"
#include "klustersdoc.h"
#include "klustersdoc_internal.h"   // featureMethod: the token of a .pending working copy
#include "klustersview.h"
#include "clusterpalette.h"            // the child palette's selection (the local PCA space)
#include "data.h"
#include "configuration.h"
#include "savethread.h"
#include "serialjobqueue.h"

#include <QApplication>
#include <QComboBox>
#include <QDebug>
#include <QEventLoop>
#include <QFileInfo>
#include <QFont>
#include <QDir>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>
#include <iterator>

void KlustersApp::populateFeatureSpaceCombo()
{
    if (!featureSpaceCombo) return;
    const QSignalBlocker block(featureSpaceCombo);
    featureSpaceCombo->clear();
    if (!doc || doc->url().isEmpty()) return;

    auto* model = qobject_cast<QStandardItemModel*>(featureSpaceCombo->model());
    for (const KlustersDoc::FeatureSpace& s : doc->availableFeatureSpaces()) {
        QString label = s.method;
        const bool isClu = s.method == doc->cluMethod();
        const qint64 behind = isClu ? doc->cluSpaceBehindRes() : doc->spikesBehind(s.method);
        if (isClu) label += behind > 0 ? tr("  (.clu, behind the .res)") : tr("  (.clu)");
        else if (behind > 0) label += tr("  (behind)");
        featureSpaceCombo->addItem(label, s.method);
        const int row = featureSpaceCombo->count() - 1;
        QString tip = s.usable
            ? tr("Features: %1\nWaveforms: %2")
                  .arg(QFileInfo(s.fetPath).fileName(), QFileInfo(s.spkPath).fileName())
            : tr("Not available: %1").arg(s.reason);
        if (s.usable && !s.projection)
            tip += tr("\nDetached: no basis (.pca) -- a per-spike feature table, not a projection of the waveforms. "
                      "Its features keep their values when spikes move (only the time column follows); "
                      "realign and nudge do not run in it.");
        if (s.usable && !doc->featureSpaceHeld(s))
            tip += tr("\nNot in memory: a super-sampled space is read from disk when it is first shown.");
        if (s.synced)
            tip += s.syncStale
                ? tr("\nSynced this session, but spike times have changed since: "
                     "sync again (Spikes > Sync Feature Spaces).")
                : tr("\nSynced to the current spike times this session (written by Save).");
        if (behind > 0)
            tip += isClu
                ? tr("\nBehind the .res: %n spike(s) have another time in the .res than in this space's "
                     "features, so its waveforms and features are those of the old times. It cannot be "
                     "synced while it is the .clu's own space: open the group through a space that is "
                     "current and show this one there, or extract and project it again.", nullptr, static_cast<int>(behind))
                : tr("\nBehind the spike times: %n spike(s) moved since its features were computed. "
                     "It is synced when you show it (Spikes > Sync Feature Spaces syncs every space).",
                     nullptr, static_cast<int>(behind));
        featureSpaceCombo->setItemData(row, tip, Qt::ToolTipRole);
        if (!s.usable && model)
            if (QStandardItem* item = model->item(row)) item->setEnabled(false);
    }
    // The local PCA space has no file: it is in the box only while it is shown.
    if (doc->isLocalPcaSpace()) {
        QStringList ids;
        for (int c : doc->localPcaClusters()) ids << QString::number(c);
        const QString shownIds = ids.size() > 4 ? QStringList(ids.mid(0, 4)).join(QStringLiteral(", ")) + QStringLiteral(", …")
                                                : ids.join(QStringLiteral(", "));
        const int64_t node = doc->localPcaNode();
        featureSpaceCombo->addItem(node >= 0 ? tr("local PCA  (node %1: %2)").arg(node).arg(shownIds.isEmpty() ? tr("group") : shownIds)
                                             : tr("local PCA  (%1)").arg(shownIds),
                                   KlustersDoc::localPcaMethod());
        featureSpaceCombo->setItemData(featureSpaceCombo->count() - 1,
            tr("A per-channel PCA fitted on %1 %2 alone and applied to every spike.\n"
               "In memory only; pick another space, or press the key again, to leave it.")
                .arg(doc->localPcaOnChildren() ? tr("children") : tr("clusters"), ids.join(QStringLiteral(", "))),
            Qt::ToolTipRole);
    }
    const int current = featureSpaceCombo->findData(doc->activeFeatureMethod());
    if (current >= 0) featureSpaceCombo->setCurrentIndex(current);

    // Bold while another method's space is loaded: a visible reminder that the
    // scatter is not the .clu's own feature space.
    QFont f = featureSpaceCombo->font();
    f.setBold(doc->isBorrowedSpace());
    featureSpaceCombo->setFont(f);
}

bool KlustersApp::fileJobRunning() const
{
    // Also while a realign lane still drains (the post-merge step) or a return
    // to the space a realign / nudge started from is pending: the follow then
    // runs in the .clu's own space, which must stay the shown one until then.
    return realignRunning || realignBatchActive || nudgeInProgress || mPluginRunning
        || (saveThread && saveThread->isRunning())
        || (realignQueue && realignQueue->isBusy())
        || !realignReturnSpace.isEmpty();
}

void KlustersApp::preloadFeatureSpaces()
{
    if (!doc || doc->url().isEmpty()) return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    slotStatusMsg(tr("Loading feature spaces into memory…"));
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    const qint64 held = doc->preloadFeatureSpaces();
    doc->checkSpikeTimes();                        // which of them are behind (the Space box marks them)
    QApplication::restoreOverrideCursor();
    statusBar()->showMessage(tr("Feature spaces in memory: %1 MB.")
                                 .arg(static_cast<double>(held) / (1024.0 * 1024.0), 0, 'f', 0),
                             4000);
}

void KlustersApp::announceSpacesBehind()
{
    if (!doc || doc->url().isEmpty()) return;
    if (const qint64 n = doc->cluSpaceBehindRes(); n > 0) {
        const QString msg = tr("The %1 space (the .clu's own) is behind the .res: %n spike(s) have another time there, "
                               "so its waveforms and features are those of the old times. Open the group through a "
                               "space that is current, or extract and project %1 again.", nullptr, static_cast<int>(n))
                                .arg(doc->cluMethod());
        qWarning().noquote() << "[spaces]" << msg;
        statusBar()->showMessage(msg, 20000);
        return;
    }
    QStringList behind;
    for (const KlustersDoc::FeatureSpace& s : doc->availableFeatureSpaces())
        if (s.method != doc->cluMethod() && doc->spikesBehind(s.method) > 0)
            behind << tr("%1 (%n spike(s))", nullptr, static_cast<int>(doc->spikesBehind(s.method))).arg(s.method);
    if (behind.isEmpty()) return;
    const QString msg = tr("Behind the spike times: %1. Each is synced when it is shown; "
                           "Spikes > Sync Feature Spaces syncs them all.").arg(behind.join(QStringLiteral(", ")));
    qInfo().noquote() << "[spaces]" << msg;
    statusBar()->showMessage(msg, 12000);
}

void KlustersApp::slotFeatureSpaceActivated(int index)
{
    if (!doc || !featureSpaceCombo) return;
    const QString method = featureSpaceCombo->itemData(index).toString();
    if (method.isEmpty() || method == doc->activeFeatureMethod()) return;

    if (fileJobRunning() || !featureSpaceCombo->isEnabled()) {
        statusBar()->showMessage(tr("Wait for the running job (save, realignment or plugin) "
                                    "to finish before switching feature space."), 5000);
        populateFeatureSpaceCombo();
        return;
    }

    // A space that is behind the spike times is brought to them first (its
    // features and waveforms would be those of the old times); so is any space
    // when the preference asks for it.  Not while the .clu's own space is itself
    // behind the .res: the session's times are then the old ones, and a sync
    // would take a current space back to them.
    qint64 behind = 0;
    if (method != doc->cluMethod() && method != KlustersDoc::localPcaMethod()) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        doc->checkSpikeTimes(method);              // reads it when it is not held (a super-sampled space)
        QApplication::restoreOverrideCursor();
        behind = doc->spikesBehind(method);
    }
    const bool cluBehind = doc->cluSpaceBehindRes() > 0;
    const bool sync = method != doc->cluMethod() && !cluBehind
                      && (behind > 0 || configuration().getSyncFeatureSpaceOnSwitch());
    if (!showFeatureSpace(method, sync)) return;
    if (behind > 0 && !cluBehind && doc->spikesBehind(method) == 0) {
        slotStatusMsg(tr("%1 was behind the spike times (%n spike(s) had moved): synced, then shown. Save writes it.",
                         nullptr, static_cast<int>(behind)).arg(method));
        return;
    }

    slotStatusMsg(doc->isBorrowedSpace()
        ? tr("Showing the %1 feature space (%2 dimensions).  The .clu stays %3; "
             "%4 until you switch back.")
              .arg(method).arg(doc->nbDimensions() - 1).arg(doc->cluMethod())
              .arg(configuration().getRealignFromAnySpace()
                       ? tr("realign and nudge work from here; Save As is off")
                       : tr("realign, nudge and Save As are off"))
        : tr("Back in the .clu's own %1 feature space.").arg(method));
}

void KlustersApp::slotToggleLocalPca()
{
    if (!doc || doc->url().isEmpty()) return;
    if ((featureSpaceCombo && !featureSpaceCombo->isEnabled()) || fileJobRunning()) {
        statusBar()->showMessage(tr("Wait for the running job to finish before changing the feature space."), 5000);
        return;
    }
    // Shown: the key leaves it, for the space it was entered from.
    if (doc->isLocalPcaSpace()) {
        const QString back = doc->localPcaReturnMethod();
        if (showFeatureSpace(back, /*syncFirst*/ false))
            slotStatusMsg(tr("Left the local PCA space: the %1 features are shown again.").arg(back));
        return;
    }
    KlustersView* view = activeView();
    if (!view) return;
    // The selection, in the layer on screen: the child palette's while the child view is
    // active, the parent clusters shown otherwise.
    const bool childScope = doc->isChildClusteringActive();
    QList<int> selected = (childScope && childPaletteA) ? childPaletteA->selectedClusters() : view->clusters();
    if (selected.isEmpty()) {
        statusBar()->showMessage(tr("Local PCA: select the clusters to fit it on first."), 5000);
        return;
    }
    // One cluster the curation has a node of: its stored space (formats/pct.md).
    if (selected.size() == 1) {
        const int64_t node = doc->pcaTreeNodeOf(selected.first(), childScope);
        if (node >= 0) { showPcaTreeNodeSpace(node); return; }
    }
    const int oldDims = doc->nbDimensions();
    const QString from = doc->activeFeatureMethod();
    QString log, err;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    slotStatusMsg(tr("Fitting a per-channel PCA on the selection…"));
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    const bool ok = doc->showLocalPcaSpace(selected, childScope, log, &err);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        statusBar()->showMessage(tr("Local PCA: %1").arg(err), 8000);
        // A refusal after the views' jobs were stopped: ask for what they showed again.
        KlustersView* active = activeView();
        for (KlustersView* v : doc->viewListCopy())
            if (v) v->reloadWaveformsAndCorrelograms(v == active);
        return;
    }
    if (!log.trimmed().isEmpty()) qInfo().noquote() << "[local PCA]" << log.trimmed();
    refreshAfterFeatureSpaceSwitch(oldDims);
    populateFeatureSpaceCombo();
    applyFeatureSpaceLocks();
    slotStatusMsg(tr("Local PCA of %1 %2 (fitted on them, every spike projected), in place of the %3 features.  "
                     "Shift+Y or another space leaves it; nothing is written.")
                      .arg(selected.size()).arg(childScope ? tr("children") : tr("clusters"), from));
}

bool KlustersApp::showPcaTreeNodeSpace(int64_t id)
{
    if (!doc || doc->url().isEmpty()) return false;
    if ((featureSpaceCombo && !featureSpaceCombo->isEnabled()) || fileJobRunning()) {
        statusBar()->showMessage(tr("Wait for the running job to finish before changing the feature space."), 5000);
        return false;
    }
    // A local PCA shown is left first, for the space it was entered from: the node's is shown in its place.
    QString from = doc->activeFeatureMethod();
    if (doc->isLocalPcaSpace()) {
        from = doc->localPcaReturnMethod();
        if (!showFeatureSpace(from, /*syncFirst*/ false)) return false;
    }
    const int oldDims = doc->nbDimensions();
    QString log, err;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    const bool ok = doc->showPcaTreeNode(id, log, &err);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        statusBar()->showMessage(tr("Local PCA: %1").arg(err), 8000);
        KlustersView* active = activeView();
        for (KlustersView* v : doc->viewListCopy())
            if (v) v->reloadWaveformsAndCorrelograms(v == active);
        return false;
    }
    if (!log.trimmed().isEmpty()) qInfo().noquote() << "[local PCA]" << log.trimmed();
    refreshAfterFeatureSpaceSwitch(oldDims);
    populateFeatureSpaceCombo();
    applyFeatureSpaceLocks();
    const neurosuite::pcatree::Node* n = doc->pcaTreeNode(id);
    const QString what = !n ? QString() : n->cluster < 0 ? tr("the whole group")
        : tr("%1 of %2 %3, %4 spikes").arg(QString::fromStdString(n->action), n->layer == 1 ? tr("child") : tr("cluster"))
              .arg(n->cluster).arg(n->nSpikes);
    slotStatusMsg(tr("Local PCA of node %1 (%2), in place of the %3 features.  View > Local PCA: Up / Down the Tree, "
                     "Next Sibling move in the tree; Shift+Y or another space leaves it.").arg(id).arg(what, from));
    return true;
}

int64_t KlustersApp::currentPcaTreeNode()
{
    if (!doc) return -1;
    if (doc->isLocalPcaSpace() && doc->localPcaNode() >= 0) return doc->localPcaNode();
    KlustersView* view = activeView();
    const bool childScope = doc->isChildClusteringActive();
    const QList<int> selected = (childScope && childPaletteA) ? childPaletteA->selectedClusters()
                                                              : (view ? view->clusters() : QList<int>());
    return selected.size() == 1 ? doc->pcaTreeNodeOf(selected.first(), childScope) : -1;
}

void KlustersApp::slotLocalPcaUp()
{
    const int64_t at = currentPcaTreeNode();
    const neurosuite::pcatree::Node* n = at >= 0 ? doc->pcaTreeNode(at) : nullptr;
    if (!n) { statusBar()->showMessage(tr("Local PCA: no node of the tree here -- select one cluster the curation has a node of."), 6000); return; }
    // From another space the selected cluster's own node is the first step.
    if (!doc->isLocalPcaSpace() || doc->localPcaNode() < 0) { showPcaTreeNodeSpace(at); return; }
    if (n->parents.empty()) { statusBar()->showMessage(tr("Local PCA: node %1 is the top of the tree.").arg(at), 5000); return; }
    showPcaTreeNodeSpace(n->parents.front());
}

void KlustersApp::slotLocalPcaDown()
{
    const int64_t at = currentPcaTreeNode();
    if (at < 0 || !doc->pcaTreeNode(at)) { statusBar()->showMessage(tr("Local PCA: no node of the tree here -- select one cluster the curation has a node of."), 6000); return; }
    if (!doc->isLocalPcaSpace() || doc->localPcaNode() < 0) { showPcaTreeNodeSpace(at); return; }
    const std::vector<int64_t> kids = doc->pcaTreeNodes().childrenOf(at);
    int64_t next = -1;
    for (auto it = kids.rbegin(); it != kids.rend() && next < 0; ++it)
        if (doc->pcaTreeNodeKept(*it)) next = *it;               // the newest step still kept
    if (next < 0 && !kids.empty()) next = kids.back();
    if (next < 0) { statusBar()->showMessage(tr("Local PCA: nothing was made from node %1.").arg(at), 5000); return; }
    showPcaTreeNodeSpace(next);
}

void KlustersApp::slotLocalPcaSibling()
{
    const int64_t at = currentPcaTreeNode();
    const neurosuite::pcatree::Node* n = at >= 0 ? doc->pcaTreeNode(at) : nullptr;
    if (!n) { statusBar()->showMessage(tr("Local PCA: no node of the tree here -- select one cluster the curation has a node of."), 6000); return; }
    if (!doc->isLocalPcaSpace() || doc->localPcaNode() < 0) { showPcaTreeNodeSpace(at); return; }
    if (n->parents.empty()) { statusBar()->showMessage(tr("Local PCA: the top of the tree has no sibling."), 5000); return; }
    const std::vector<int64_t> sibs = doc->pcaTreeNodes().childrenOf(n->parents.front());
    const auto it = std::find(sibs.begin(), sibs.end(), at);
    if (sibs.size() < 2 || it == sibs.end()) { statusBar()->showMessage(tr("Local PCA: node %1 has no sibling.").arg(at), 5000); return; }
    showPcaTreeNodeSpace(std::next(it) == sibs.end() ? sibs.front() : *std::next(it));
}

void KlustersApp::slotCycleFeatureSpace(int step)
{
    if (!doc || doc->url().isEmpty() || !featureSpaceCombo) return;
    auto* model = qobject_cast<QStandardItemModel*>(featureSpaceCombo->model());
    const int n = featureSpaceCombo->count();
    const int current = featureSpaceCombo->findData(doc->activeFeatureMethod());
    if (n < 2 || current < 0) {
        statusBar()->showMessage(tr("This group has only one feature space."), 3000);
        return;
    }
    // The next item the box would let you pick (greyed-out spaces are skipped).
    for (int k = 1; k < n; ++k) {
        const int i = ((current + step * k) % n + n) % n;
        const QStandardItem* item = model ? model->item(i) : nullptr;
        if (item && !item->isEnabled()) continue;
        slotFeatureSpaceActivated(i);
        return;
    }
    statusBar()->showMessage(tr("No other feature space of this group can be loaded."), 3000);
}

bool KlustersApp::showFeatureSpace(const QString& method, bool syncFirst)
{
    const int oldDims = doc->nbDimensions();
    QString err;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    // A failed sync still switches (to the space's current files) and says why.
    QString syncLog;
    bool syncFailed = false;
    if (syncFirst && method != doc->cluMethod()) {
        slotStatusMsg(tr("Syncing the %1 feature space to the current spike times…").arg(method));
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        syncFailed = !doc->syncFeatureSpace(method, syncLog);
    }
    // A super-sampled space is not preloaded: its first show reads its files.
    for (const KlustersDoc::FeatureSpace& s : doc->availableFeatureSpaces())
        if (s.method == method && s.usable && !doc->featureSpaceHeld(s)) {
            slotStatusMsg(tr("Reading the %1 feature space into memory…").arg(method));
            QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            break;
        }
    const bool ok = doc->switchFeatureSpace(method, err);
    QApplication::restoreOverrideCursor();
    if (syncFailed)
        QMessageBox::warning(this, tr("Feature space"),
                             tr("Could not sync %1 to the current spike times; showing its "
                                "existing files.\n\n%2").arg(method, syncLog.trimmed()));
    if (!ok) {
        QMessageBox::warning(this, tr("Feature space"), err);
        // The switch stopped the views' jobs before it was refused: request
        // the loaded space's waveforms and correlograms again.
        KlustersView* active = activeView();
        for (KlustersView* v : doc->viewListCopy())
            if (v) v->reloadWaveformsAndCorrelograms(v == active);
        populateFeatureSpaceCombo();               // back to the loaded space
        return false;
    }

    refreshAfterFeatureSpaceSwitch(oldDims);
    preloadFeatureSpaces();                        // a sync may have written new files
    populateFeatureSpaceCombo();

    // Locks on (borrowed) or each action back to what the state machine last
    // asked for (leaving a borrowed space).
    applyFeatureSpaceLocks();
    return true;
}

void KlustersApp::updateSupersampleActions()
{
    if (!mSupersampleX2 || !mSupersampleX4) return;
    const bool gate = configuration().getSupersampleEnabled();
    const bool open = doc && !doc->url().isEmpty() && doc->data().totalNbOfSpikes() > 0;
    const bool already = open && doc->supersampleFactor() > 1;
    for (QAction* a : {mSupersampleX2, mSupersampleX4}) {
        a->setEnabled(gate && open && !already);
        a->setStatusTip(!gate ? tr("Enable super-sampling in Preferences > Realignment first (high-end machines).")
                        : already ? tr("The shown space is already super-sampled (x%1).").arg(doc->supersampleFactor())
                        : tr("Build the super-sampled space over the shown one and show it."));
    }
    // The export needs the .clu itself in a _U space (not merely a _U space shown).
    if (mExportBaseRate) {
        const bool cluSuper = open && neurosuite::custody::supersampleOf(doc->cluMethod().toStdString()) > 1;
        mExportBaseRate->setEnabled(cluSuper);
        mExportBaseRate->setStatusTip(cluSuper
            ? tr("Copy the saved .clu under %1, beside the base-rate .res/.spk/.fet.")
                  .arg(QString::fromStdString(neurosuite::custody::baseRateToken(doc->cluMethod().toStdString())))
            : tr("Open a .clu saved under a super-sampled (_U) token first."));
    }
}

void KlustersApp::slotExportBaseRate()
{
    if (!doc || doc->url().isEmpty()) return;
    if (fileJobRunning()) {
        statusBar()->showMessage(tr("Wait for the running job to finish before exporting."), 5000);
        return;
    }
    if (doc->isModified()) {
        QMessageBox::information(this, tr("Export at the recording's sampling"),
                                 tr("Save the session first: the export copies the saved files."));
        return;
    }
    QStringList written;
    QString err;
    if (!doc->exportAtBaseRate(&written, &err)) {
        QMessageBox::warning(this, tr("Export at the recording's sampling"), err);
        return;
    }
    QMessageBox::information(this, tr("Export at the recording's sampling"),
                             tr("Written under the base-rate token:\n\n%1\n\nThe base-rate spike times are the shared .res "
                                "(whole samples; the sub-sample phase stays in this space's .fet column and its tick .res). "
                                "The base-rate .spk/.fet are re-cut at the realigned times by the realign-from-any-space "
                                "sync; run Sync Feature Spaces and Save first if that was off.")
                                 .arg(written.join(QLatin1Char('\n'))));
    statusBar()->showMessage(tr("Exported at the recording's sampling: %1").arg(QFileInfo(written.value(0)).fileName()), 6000);
}

QString KlustersApp::buildAndShowSupersampledSpace(int factor, bool quiet, bool show, bool* declined)
{
    if (declined) *declined = false;
    if (!doc || doc->url().isEmpty()) return QString();
    if ((featureSpaceCombo && !featureSpaceCombo->isEnabled()) || fileJobRunning()) {
        statusBar()->showMessage(tr("Wait for the running job to finish before super-sampling."), 5000);
        return QString();
    }
    // The space is built over the .clu's OWN waveforms (predictable, and the
    // phase column refers to the .clu's spike times): leave a borrowed space first.
    if (doc->isBorrowedSpace() && !showFeatureSpace(doc->cluMethod(), /*syncFirst*/ false))
        return QString();
    const Data& d = doc->data();
    // The shown .spk is a .pending working copy: its token is the file's it stands
    // for (featureMethod strips the suffix; an untagged legacy .spk is standard).
    const std::string spkTok = klustersdoc_internal::featureMethod(doc->activeSpkFilePath()).toStdString();
    const QString token = QString::fromStdString(neurosuite::custody::supersampledToken(spkTok, factor));
    if (token.isEmpty() || token == QString::fromStdString(spkTok)) return QString();

    // Already there (built earlier, or shipped): nothing to build.
    const QString dir  = QFileInfo(doc->url()).absolutePath();
    const std::string stem = (dir + QDir::separator() + doc->documentBaseName()).toStdString();
    const int group = doc->currentElectrodeGroupID().toInt();
    const bool exists = QFileInfo::exists(QString::fromStdString(neurosuite::custody::methodPath(stem, "fet", token.toStdString(), group)))
                     && QFileInfo::exists(QString::fromStdString(neurosuite::custody::methodPath(stem, "spk", token.toStdString(), group)));
    if (!exists) {
        const qint64 nSpikes = static_cast<qint64>(d.totalNbOfSpikes());
        const qint64 spkBytes = nSpikes * d.nbOfChannels() * static_cast<qint64>(d.baseNbSamplesPerWaveform()) * factor * 2;
        const QString rec = doc->recordingPath();
        const bool haveRec = QFileInfo::exists(rec);
        const bool haveSpk = QFileInfo::exists(QString::fromStdString(neurosuite::custody::methodPath(stem, "spk", token.toStdString(), group)));
        if (!quiet) {
            const QString how = haveSpk
                ? tr("the waveforms exist already (%1, built elsewhere -- ndm_extractspikes --supersample); the basis and the .fet are fitted on them")
                      .arg(QFileInfo(QString::fromStdString(neurosuite::custody::methodPath(stem, "spk", token.toStdString(), group))).fileName())
                : haveRec
                ? tr("every spike re-cut from %1 and interpolated (%2)").arg(QFileInfo(rec).fileName(),
                      interpLabel(configuration().getSupersampleInterp()))
                : tr("no recording found: the stored windows are interpolated (the last ticks of each window clamp to its final sample)");
            const auto answer = QMessageBox::question(this, tr("Super-sample ×%1").arg(factor),
                tr("Build the super-sampled space <b>%1</b> over the .clu's space (%2)?<br><br>"
                   "%3 spikes × %4 channels × %5 ticks: a new .spk of <b>%6 MB</b>, a PCA basis fitted on it and a "
                   ".fet with %7 columns (PCA, phase, time).  %8.")
                    .arg(token, doc->cluMethod()).arg(nSpikes).arg(d.nbOfChannels()).arg(d.baseNbSamplesPerWaveform() * factor)
                    .arg(spkBytes / (1024 * 1024)).arg(d.nbOfChannels() * d.nbOfFeaturesByChannel() + 2).arg(how),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
            if (answer != QMessageBox::Yes) return QString();
        }
        // Super-sample MODE (the preference) on a session without the waveforms: the build
        // writes a .spk `factor` times the size of the session's, so it is asked for.  With
        // the .spk there already only the basis and the .fet are fitted: not asked.
        if (quiet && declined && !haveSpk) {
            const QString back = mSupersampleReopenUrl.isEmpty() ? QString()
                : tr("<br><br>%1 was opened through its base clustering (%2); with No the session stays there.")
                      .arg(QFileInfo(mSupersampleReopenUrl).fileName(), QFileInfo(doc->url()).fileName());
            const auto answer = QMessageBox::question(this, tr("Super-sample ×%1").arg(factor),
                tr("Super-sampling ×%1 is selected in the preferences, but this session has no super-sampled "
                   "waveforms (<b>%2</b>).<br><br>Build them now?  %3 spikes × %4 channels × %5 ticks: a new .spk of "
                   "<b>%6 MB</b>, with its PCA basis and .fet -- %7.<br><br>"
                   "No turns super-sampling off in the preferences and continues at the recording's sampling.%8")
                    .arg(factor).arg(QFileInfo(QString::fromStdString(neurosuite::custody::methodPath(stem, "spk", token.toStdString(), group))).fileName())
                    .arg(nSpikes).arg(d.nbOfChannels()).arg(d.baseNbSamplesPerWaveform() * factor).arg(spkBytes / (1024 * 1024))
                    .arg(haveRec ? tr("every spike re-cut from %1 and interpolated (%2)").arg(QFileInfo(rec).fileName(),
                                       interpLabel(configuration().getSupersampleInterp()))
                                 : tr("no recording found, so the stored windows are interpolated"), back),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
            if (answer != QMessageBox::Yes) { *declined = true; return QString(); }
        }
        QString log, err, newToken;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        slotStatusMsg(tr("Super-sampling ×%1 (%2 MB of waveforms%3)…").arg(factor).arg(spkBytes / (1024 * 1024))
                          .arg(haveRec ? tr(", re-cut from the recording") : QString()));
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        const bool ok = doc->buildSupersampledSpace(factor, &newToken, log, &err);
        QApplication::restoreOverrideCursor();
        if (!ok) {
            QMessageBox::warning(this, tr("Super-sample ×%1").arg(factor),
                                 tr("The space was not built: %1\n\n%2").arg(err, log.trimmed()));
            return QString();
        }
        NS3_DIAG() << "[supersample]" << newToken << ":" << log.trimmed();
        slotStatusMsg(tr("Super-sampled space %1 built.").arg(newToken));
        // Shown next: the waveforms the build just read are used by the switch,
        // which runs the preload itself.  Not shown: the preload drops them.
        if (!show) preloadFeatureSpaces();
        populateFeatureSpaceCombo();
    }
    if (!show) return token;                       // left on disk: read when it is first shown
    if (!showFeatureSpace(token, /*syncFirst*/ false)) return QString();
    slotStatusMsg(tr("Super-sampled space %1 shown.").arg(token));
    return token;
}

void KlustersApp::slotSupersample(int factor)
{
    if (!doc || doc->url().isEmpty()) return;
    if (!configuration().getSupersampleEnabled()) {
        QMessageBox::information(this, tr("Super-sample"),
            tr("Super-sampling is off: choose a mode in Preferences > Realignment > Super-sampling (high-end machines)."));
        return;
    }
    const QString token = buildAndShowSupersampledSpace(factor, /*quiet*/ false);
    if (token.isEmpty() || neurosuite::custody::supersampleOf(doc->cluMethod().toStdString()) > 1) return;

    // Realign / nudge run in the .clu's own space: offer to make this one that.
    const QString dir = QFileInfo(doc->url()).absolutePath();
    const QString newClu = dir + QDir::separator() + doc->documentBaseName() + QStringLiteral(".clu.") + token
                         + QLatin1Char('.') + doc->currentElectrodeGroupID();
    const auto adopt = QMessageBox::question(this, tr("Super-sample ×%1").arg(factor),
        tr("Save the clustering as <b>%1</b> now, so realign and nudge run in the super-sampled space?  "
           "(The current .clu stays as it is; the session reopens there.)").arg(QFileInfo(newClu).fileName()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (adopt == QMessageBox::Yes) {
        // Save As is refused in a borrowed space: back to the .clu's own space for it.
        if (doc->isBorrowedSpace()) showFeatureSpace(doc->cluMethod(), false);
        startSave(newClu, true);
    }
}

void KlustersApp::applySupersampleMode()
{
    const int mode = configuration().getSupersampleMode();
    if (mode <= 0 || !doc || doc->url().isEmpty() || doc->data().totalNbOfSpikes() <= 0) return;
    if (doc->supersampleFactor() > 1) return;                       // already in a super-sampled space
    if ((featureSpaceCombo && !featureSpaceCombo->isEnabled()) || fileJobRunning() || saveThread->isRunning()) return;
    // The .clu's own space is super-sampled already: nothing to build, and the
    // space the user chose to look at stays shown.
    if (neurosuite::custody::supersampleOf(doc->cluMethod().toStdString()) > 1) return;
    // Built if missing, NOT shown: the base-rate space stays on screen and the
    // super-sampled files are read when the user switches to them (Space box,
    // Ctrl+Tab, Spikes > Super-sample).
    bool declined = false;
    const QString token = buildAndShowSupersampledSpace(mode, /*quiet*/ true, /*show*/ false, &declined);
    if (declined) {
        // Not built: the preference goes off (and is saved), so the question is not asked
        // again at every open, and the session carries on at the recording's sampling.
        configuration().setSupersampleMode(0);
        configuration().write();
        mSupersampleReopenUrl.clear();
        updateSupersampleActions();
        statusBar()->showMessage(tr("Super-sampling turned off in the preferences (Preferences > Realignment > Super-sampling turns it back on)."), 10000);
        return;
    }
    if (token.isEmpty()) return;
    const bool adopt = configuration().getSupersampleAdopt() || !mSupersampleReopenUrl.isEmpty();
    if (!adopt) return;
    const QString dir = QFileInfo(doc->url()).absolutePath();
    QString newClu = mSupersampleReopenUrl;
    if (newClu.isEmpty())
        newClu = dir + QDir::separator() + doc->documentBaseName() + QStringLiteral(".clu.") + token
               + QLatin1Char('.') + doc->currentElectrodeGroupID();
    mSupersampleReopenUrl.clear();
    if (QFileInfo::exists(newClu) && doc->isModified()) {
        statusBar()->showMessage(tr("%1 exists: not saved over it in super-sample mode (Save As yourself).")
                                     .arg(QFileInfo(newClu).fileName()), 8000);
        return;
    }
    if (doc->isBorrowedSpace()) showFeatureSpace(doc->cluMethod(), false);
    slotStatusMsg(tr("Super-sample mode: saving the clustering as %1 and reopening it there…").arg(QFileInfo(newClu).fileName()));
    startSave(newClu, true);
}

bool KlustersApp::enterClusterSpaceForRealign(const QString& what, bool silent)
{
    if (doc && !doc->url().isEmpty()) {
        // a session opened without working copies (Add Residual Spikes' working stage) makes them now
        QString err;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const bool copies = doc->ensureWorkingCopies(&err);
        QApplication::restoreOverrideCursor();
        if (!copies) {
            if (!silent) statusBar()->showMessage(tr("%1: %2").arg(what, err), 8000);
            return false;
        }
    }
    if (!doc || !doc->isBorrowedSpace()) return true;
    // The local PCA space is a view of the selection, not a space with files: realign and
    // nudge leave it for the space it was entered from, and run as they would have there.
    if (doc->isLocalPcaSpace()) {
        const QString back = doc->localPcaReturnMethod();
        if (!showFeatureSpace(back, /*syncFirst*/ false)) return false;
        if (!silent)
            statusBar()->showMessage(tr("%1: left the local PCA space for %2.").arg(what, back), 6000);
        if (!doc->isBorrowedSpace()) return true;
    }
    if (!configuration().getRealignFromAnySpace())
        return !refuseInBorrowedSpace(what, silent);
    // Realign and nudge run IN THE SHOWN SPACE: they align on its waveforms and
    // basis and rewrite its working copies and the shared .res; every other
    // space -- the .clu's own included -- follows the moved spikes when the
    // job is done (returnFromRealignSpace).  The shown space only needs its
    // working copies in place and loaded (a copy of its files the first time,
    // a sync when it was behind).  No swap, nothing to return to.
    QString err;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ready = doc->prepareShownSpaceForRealign(&err);
    QApplication::restoreOverrideCursor();
    if (!ready) {
        if (!silent) statusBar()->showMessage(tr("%1: %2").arg(what, err), 8000);
        return false;
    }
    realignReturnSpace.clear();
    slotStatusMsg(tr("%1 in the %2 feature space (shown); the .clu's own %3 space and every other follow when it is done.")
                      .arg(what, doc->activeFeatureMethod(), doc->cluMethod()));
    return true;
}

bool KlustersApp::realignBlockedHere(const QString& what, bool silent)
{
    if (!doc || !doc->isBorrowedSpace() || configuration().getRealignFromAnySpace()) return false;
    if (doc->isLocalPcaSpace()) return false;                // left by enterClusterSpaceForRealign
    return refuseInBorrowedSpace(what, silent);
}

void KlustersApp::returnFromRealignSpace()
{
    if (!doc || doc->url().isEmpty()) return;
    // Wait until everything that moves spikes or reads the files is idle: a
    // realign job, the batch worker, anything queued behind them (the
    // post-merge step), a nudge, a save, a plugin.  Each of their ends
    // triggers this again.
    if (realignRunning || realignBatchActive || nudgeInProgress || mPluginRunning
        || (saveThread && saveThread->isRunning())
        || (realignQueue && realignQueue->isBusy()))
        return;

    // Every other space follows the spikes that moved.
    if (configuration().getRealignFromAnySpace()) {
        QString log;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const bool ok = doc->followMovedSpikes(log);
        QApplication::restoreOverrideCursor();
        if (!log.trimmed().isEmpty()) qInfo().noquote() << "[follow]" << log.trimmed();
        if (!ok)
            statusBar()->showMessage(tr("Some feature spaces could not follow the moved spikes "
                                        "and keep their old spike times (see the log; Sync "
                                        "Feature Spaces retries)."), 8000);
    } else {
        doc->dropMovedSpikes();
    }

    doc->checkSpikeTimes();                         // a space that did not follow is behind now
    if (realignReturnSpace.isEmpty()) {
        populateFeatureSpaceCombo();                // behind / stale / synced marks
        return;
    }
    const QString method = realignReturnSpace;
    realignReturnSpace.clear();
    if (method == doc->activeFeatureMethod()) return;
    // The follow brought it to the new spike times (or synced it in full).
    if (showFeatureSpace(method, /*syncFirst*/ false))
        slotStatusMsg(tr("Back in the %1 feature space, at the new spike times.").arg(method));
}

void KlustersApp::refreshAfterFeatureSpaceSwitch(int oldNbDimensions)
{
    const int newDims = doc->nbDimensions();

    // Keep every display's projection valid.  The last dimension is time in
    // every space, so an axis on time stays on time; an axis past the new
    // feature count falls back to the first features.
    auto remap = [&](int d) -> int {
        if (d == oldNbDimensions) return newDims;                // time
        return (d >= 1 && d < newDims) ? d : 0;                  // 0 = needs a default
    };
    for (KlustersView* v : doc->viewListCopy()) {
        if (!v || !v->containsClusterView()) continue;
        const int x = v->abscissaDimension(), y = v->ordinateDimension();
        int nx = remap(x), ny = remap(y);
        if (nx == 0) nx = 1;
        if (ny == 0) ny = (nx == 2 || newDims < 3) ? 1 : 2;
        // Always: rebuilds the scatter from the new features and resets its
        // world to the new space's extrema (the old zoom means nothing here).
        v->updateDimensions(nx, ny);
    }

    // Spin boxes: new range, values of the active display (no re-trigger).
    isInit = true;
    dimensionX->setRange(1, newDims);
    dimensionY->setRange(1, newDims);
    if (KlustersView* av = activeView()) {
        dimensionX->setValue(av->abscissaDimension());
        dimensionY->setValue(av->ordinateDimension());
    }
    isInit = false;

    // Every cluster's features changed (membership did not).  The reprojection
    // notice marks each cluster changed for the error matrix, stales the
    // template / residual / drift matrices and drops a t-SNE embedding.
    const QList<dataType> ids = doc->data().clusterIds();
    for (dataType id : ids)
        doc->notifyClusterFeaturesReprojected(static_cast<int>(id));

    // Waveforms come from the newly installed .spk: reload every display's
    // waveform and correlogram views in one pass (the active display now, the
    // others when they are next shown).  The data layer's caches were already
    // emptied by the reader change.
    KlustersView* active = activeView();
    for (KlustersView* v : doc->viewListCopy())
        if (v) v->reloadWaveformsAndCorrelograms(v == active);

    // Refresh automatically on a swap, whatever the "auto-update matrices after
    // edits" preference says: every matrix value depends on the space.
    slotUpdateErrorMatrix();
    scheduleRefreshMergeRecommendations();
}

void KlustersApp::applyFeatureSpaceLocks()
{
    const QList<QAction*> actions{ mRealignSpikes, mPcaAlignAllClusters,
                                   nudgeMinusAction, nudgePlusAction, mSaveAsAction };
    if (!featureSpaceTracking) {
        // First call (startup, initState): from now on record every enable /
        // disable the state machine makes, so the lock can be undone exactly.
        featureSpaceTracking = true;
        for (QAction* a : actions) {
            if (!a) continue;
            featureSpaceDesiredEnabled.insert(a, a->isEnabled());
            connect(a, &QAction::changed, this, [this, a]() {
                // (nor the edit lock's: it holds the action off over this lock, and puts it back)
                if (!featureSpaceLocking && !editLockApplying) featureSpaceDesiredEnabled[a] = a->isEnabled();
            });
        }
    }
    const bool borrowed = doc && doc->isBorrowedSpace();
    // Realign, Clusters > Realign and nudge run from any space when the preference is
    // on (enterClusterSpaceForRealign); Save As always needs the .clu's own.
    const bool anySpace = configuration().getRealignFromAnySpace();
    featureSpaceLocking = true;
    for (QAction* a : actions) {
        if (!a) continue;
        // (Realign and nudge stay on in the local PCA space: they leave it first.)
        const bool locked = borrowed && (a == mSaveAsAction || (!anySpace && !doc->isLocalPcaSpace()));
        a->setEnabled(!locked && featureSpaceDesiredEnabled.value(a, a->isEnabled()));
    }
    featureSpaceLocking = false;
}

bool KlustersApp::enterCluSpace(const QString& what, QString* shownBefore, bool silent)
{
    if (shownBefore) shownBefore->clear();
    if (!doc || !doc->isBorrowedSpace()) return true;
    // (the local PCA is a view of the selection: the space to come back to is the one it was entered from)
    const QString was = doc->isLocalPcaSpace() ? doc->localPcaReturnMethod() : doc->activeFeatureMethod();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = showFeatureSpace(doc->cluMethod(), /*syncFirst*/ false) && !doc->isBorrowedSpace();
    QApplication::restoreOverrideCursor();
    if (!ok) {
        if (!silent)
            statusBar()->showMessage(tr("%1: could not show the .clu's own %2 feature space, where it runs.")
                                         .arg(what, doc->cluMethod()), 6000);
        return false;
    }
    if (shownBefore) *shownBefore = was;
    if (!silent)
        slotStatusMsg(tr("%1 runs in the .clu's own %2 feature space: switched from %3.").arg(what, doc->cluMethod(), was));
    return true;
}

bool KlustersApp::refuseInBorrowedSpace(const QString& what, bool silent)
{
    if (!doc || !doc->isBorrowedSpace()) return false;
    if (!silent)
        statusBar()->showMessage(
            tr("%1 works in the .clu's own %2 feature space; switch back to it first "
               "(the %3 space is loaded).")
                .arg(what, doc->cluMethod(), doc->activeFeatureMethod()), 6000);
    return true;
}

void KlustersApp::slotSyncFeatureSpaces()
{
    if (!doc || doc->url().isEmpty()) return;
    // The combo is locked during save / realign / recluster: same busy test.
    if ((featureSpaceCombo && !featureSpaceCombo->isEnabled()) || fileJobRunning()) {
        statusBar()->showMessage(tr("Wait for the running job to finish before syncing "
                                    "feature spaces."), 5000);
        return;
    }
    // The session's times are the .clu space's: when that space is behind the
    // .res, a sync would take every other space back to its old times.
    doc->checkSpikeTimes();
    if (const qint64 n = doc->cluSpaceBehindRes(); n > 0) {
        QMessageBox::warning(this, tr("Sync Feature Spaces"),
            tr("Nothing was synced: the %1 space (the .clu's own) is itself behind the .res (%n spike(s) have "
               "another time there), and a sync brings the other spaces to this space's times.\n\n"
               "Open the group through a space that is current and sync from there, or extract and "
               "project %1 again.", nullptr, static_cast<int>(n)).arg(doc->cluMethod()));
        return;
    }
    const int oldDims = doc->nbDimensions();
    const bool shownWasBorrowed = doc->isBorrowedSpace();
    QString log;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    slotStatusMsg(tr("Syncing feature spaces to the current spike times…"));
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    const bool ok = doc->syncAllFeatureSpaces(log);
    QApplication::restoreOverrideCursor();

    // A borrowed space being shown was reloaded by the sync.
    if (shownWasBorrowed) refreshAfterFeatureSpaceSwitch(oldDims);
    preloadFeatureSpaces();                        // hold the synced copies
    populateFeatureSpaceCombo();

    const QString summary = log.trimmed().isEmpty()
        ? tr("This group has no other feature space.") : log.trimmed();
    if (ok) {
        slotStatusMsg(tr("Feature spaces synced to the current spike times (written by Save)."));
        QMessageBox::information(this, tr("Sync Feature Spaces"), summary);
    } else {
        QMessageBox::warning(this, tr("Sync Feature Spaces"),
                             tr("Some spaces were not synced:\n\n%1").arg(summary));
    }
}
