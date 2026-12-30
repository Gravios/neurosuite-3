/* klusters_state.cpp -- KlustersApp action-state machine (slotStateChanged).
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

void KlustersApp::slotStateChanged(const QString& state)
{
    if(state == QLatin1String("initState")) {
        viewClusterInfo->setEnabled(false);
        if (mShowChildPalette) mShowChildPalette->setEnabled(false);   // no document
        if (mPromoteToHierarchy) mPromoteToHierarchy->setEnabled(false);   // no document
        mDeleteNoisySpikes->setEnabled(false);
        mOpenAction->setEnabled(true);
        nudgeMinusAction->setEnabled(false);
        nudgePlusAction->setEnabled(false);
        mFileOpenRecent->setEnabled(false);
        mSaveAction->setEnabled(false);
        mSaveAsAction->setEnabled(false);
        mRenumberAndSave->setEnabled(false);
        mPrintAction->setEnabled(false);
        mCloseAction->setEnabled(false);
        mImportFile->setEnabled(false);
        mUndo->setEnabled(false);
        mRedo->setEnabled(false);
        mSelectAllAction->setEnabled(false);
        mSelectAllExceptAction->setEnabled(false);
        mNewCluster->setEnabled(false);
        newClusterDisplay->setEnabled(false);
        newGroupingAssistantDisplay->setEnabled(false);
        newWaveformDisplay->setEnabled(false);
        newOverViewDisplay->setEnabled(false);
        mNewTraceDisplay->setEnabled(false);
        newCrosscorrelationDisplay->setEnabled(false);

        mIncreaseAmplitudeCorrelation->setEnabled(false);
        mDecreaseAmplitudeCorrelation->setEnabled(false);
        mCloseActiveDisplay->setEnabled(false);
        mRenameActiveDisplay->setEnabled(false);
        mDeleteNoisy->setEnabled(false);
        mDeleteArtifact->setEnabled(false);

        mGroupeClusters->setEnabled(false);

        mAutoMerge->setEnabled(false);
        mChunkMode->setEnabled(false);

        mSortClustersBySpikeCount->setEnabled(false);
        mSortClustersByTime->setEnabled(false);
        mSortClustersByContamination->setEnabled(false);
        mSortClustersBySnr->setEnabled(false);
        mSortClustersByAmplitude->setEnabled(false);
        mSortClustersByAmplitudeByChannel->setEnabled(false);
        mSortClustersByErrorPval->setEnabled(false);

        mPurgeSmallClusters->setEnabled(false);
        mUpdateDisplay->setEnabled(false);
        mUpdateErrorMatrix->setEnabled(false);
        mNewCluster->setEnabled(false);
        mSplitClusters->setEnabled(false);

        mDeleteNoisy->setEnabled(false);
        mDeleteArtifactSpikes->setEnabled(false);
        mReCluster->setEnabled(false);
        mReclusterMedian->setEnabled(false);
        if(mReclusterFiberKit) mReclusterFiberKit->setEnabled(false);
        mReclusterChannelVar->setEnabled(false);
        mSplitByKnn->setEnabled(false);	
        mStripByTemplate->setEnabled(false);
        mRealignSpikes->setEnabled(false);
        mPcaAlignAllClusters->setEnabled(false);
        mSyncFeatureSpaces->setEnabled(false);
        updateSupersampleActions();
        mSortSpikesByTime->setEnabled(false);
        mNextFeatureSpace->setEnabled(false);
        mPreviousFeatureSpace->setEnabled(false);
        mLocalPcaSpace->setEnabled(false);
        mLocalPcaUp->setEnabled(false);
        mLocalPcaDown->setEnabled(false);
        mLocalPcaSibling->setEnabled(false);
        mMarkCollisions->setEnabled(false);
        mAddResidualSpikes->setEnabled(false);
        mRebuildExtendedRecords->setEnabled(false);
        mRemoveDuplicateSpikes->setEnabled(false);
        mResidualWaveforms->setEnabled(false);
        mResidualWaveforms->setChecked(false);       // a new session shows its rows as they are
        mOnlyCollisions->setEnabled(false);
        mOnlyCollisions->setChecked(false);          // ... and all of them
        mCollisionRowsToChild->setEnabled(false);
        mRemoveCollisionMarks->setEnabled(false);
        mRemoveUnconfirmedMarks->setEnabled(false);
        mFitCollisionRows->setEnabled(false);
        nudgeMinusAction->setEnabled(false);
        nudgePlusAction->setEnabled(false);
        mGenerateProbeDrift->setEnabled(false);
        mApplyDriftSiblings->setEnabled(false);
        scaleByShouler->setEnabled(false);
        timeFrameMode->setEnabled(false);
        mRenumberClusters->setEnabled(false);
        overlayPresentation->setEnabled(false);
        meanPresentation->setEnabled(false);

        noScale->setEnabled(false);

        scaleByMax->setEnabled(false);

        shoulderLine->setEnabled(false);

        mIncreaseAmplitude->setEnabled(false);
        mDecreaseAmplitude->setEnabled(false);

        mIncreaseChannelAmplitudes->setEnabled(false);
        mDecreaseChannelAmplitudes->setEnabled(false);

        mNextSpike->setEnabled(false);
        mPreviousSpike->setEnabled(false);

        showHideLabels->setEnabled(false);
        mOpenAction->setEnabled(true);
        mFileOpenRecent->setEnabled(true);

    } else if(state == QLatin1String("documentState")) {
        viewClusterInfo->setEnabled(true);
        mIncreaseAmplitudeCorrelation->setEnabled(true);
        mDecreaseAmplitudeCorrelation->setEnabled(true);

        mDeleteNoisySpikes->setEnabled(true);
        mSaveAction->setEnabled(true);
        mSaveAsAction->setEnabled(true);
        mPrintAction->setEnabled(true);
        mRenumberAndSave->setEnabled(true);
        mCloseAction->setEnabled(true);
        mSelectAllAction->setEnabled(true);
        mSelectAllExceptAction->setEnabled(true);
        newClusterDisplay->setEnabled(true);
        mCloseActiveDisplay->setEnabled(true);
        mNewCluster->setEnabled(true);
        mSplitClusters->setEnabled(true);
        mGroupeClusters->setEnabled(true);
        mAutoMerge->setEnabled(true);
        mChunkMode->setEnabled(true);
        mSortClustersBySpikeCount->setEnabled(true);
        mSortClustersByTime->setEnabled(true);
        mSortClustersByContamination->setEnabled(true);
        mSortClustersBySnr->setEnabled(true);
        mSortClustersByAmplitude->setEnabled(true);
        mSortClustersByAmplitudeByChannel->setEnabled(true);
        mSortClustersByErrorPval->setEnabled(true);
        mPurgeSmallClusters->setEnabled(true);
        mDeleteNoisy->setEnabled(true);
        mDeleteArtifact->setEnabled(true);
        newGroupingAssistantDisplay->setEnabled(true);
        mDeleteArtifactSpikes->setEnabled(true);
        mReCluster->setEnabled(true);
        mReclusterMedian->setEnabled(true);
        if(mReclusterFiberKit) mReclusterFiberKit->setEnabled(true);
        mReclusterChannelVar->setEnabled(true);
        mSplitByKnn->setEnabled(true);	
        mStripByTemplate->setEnabled(true);
        mRealignSpikes->setEnabled(true);
        mPcaAlignAllClusters->setEnabled(true);
        mSyncFeatureSpaces->setEnabled(true);
        updateSupersampleActions();
        mSortSpikesByTime->setEnabled(true);
        mNextFeatureSpace->setEnabled(true);
        mPreviousFeatureSpace->setEnabled(true);
        mLocalPcaSpace->setEnabled(true);
        mLocalPcaUp->setEnabled(true);
        mLocalPcaDown->setEnabled(true);
        mLocalPcaSibling->setEnabled(true);
        mMarkCollisions->setEnabled(true);
        mAddResidualSpikes->setEnabled(true);
        mRebuildExtendedRecords->setEnabled(true);
        mRemoveDuplicateSpikes->setEnabled(true);
        mResidualWaveforms->setEnabled(true);
        mResidualWaveforms->setChecked(doc && doc->residualsShown());
        mOnlyCollisions->setEnabled(true);
        mOnlyCollisions->setChecked(doc && doc->collisionsOnly());
        mCollisionRowsToChild->setEnabled(true);
        mRemoveCollisionMarks->setEnabled(true);
        mRemoveUnconfirmedMarks->setEnabled(true);
        mFitCollisionRows->setEnabled(true);
        nudgeMinusAction->setEnabled(true);
        nudgePlusAction->setEnabled(true);
        mGenerateProbeDrift->setEnabled(true);
        mApplyDriftSiblings->setEnabled(true);
        scaleByShouler->setEnabled(true);
        timeFrameMode->setEnabled(true);
        mDeleteNoisy->setEnabled(true);
        mRenumberClusters->setEnabled(true);
        newCrosscorrelationDisplay->setEnabled(true);
        overlayPresentation->setEnabled(true);
        newWaveformDisplay->setEnabled(true);
        noScale->setEnabled(true);
        newOverViewDisplay->setEnabled(true);
        meanPresentation->setEnabled(true);

        scaleByMax->setEnabled(true);
        shoulderLine->setEnabled(true);

        mIncreaseAmplitude->setEnabled(true);
        mDecreaseAmplitude->setEnabled(true);
        mRenameActiveDisplay->setEnabled(true);
        nudgeMinusAction->setEnabled(true);
        nudgePlusAction->setEnabled(true);
    } else if(state == QLatin1String("traceDisplayState")) {
        mNewTraceDisplay->setEnabled(true);
    } else if(state == QLatin1String("noTraceDisplayState")) {
        mNewTraceDisplay->setEnabled(false);
    } else if(state == QLatin1String("immediateSelectionState")) {
        mUpdateDisplay->setEnabled(false);
    } else if(state == QLatin1String("delaySelectionState")) {
        mUpdateDisplay->setEnabled(true);
    } else if(state == QLatin1String("SavingState")) {
        if (featureSpaceCombo) featureSpaceCombo->setEnabled(false);
        mSaveAction->setEnabled(false);
        mSaveAsAction->setEnabled(false);
        mRenumberAndSave->setEnabled(false);
        nudgeMinusAction->setEnabled(false);
        nudgePlusAction->setEnabled(false);
    } else if(state == QLatin1String("SavingDoneState")) {
        if (featureSpaceCombo) featureSpaceCombo->setEnabled(true);
        preloadFeatureSpaces();          // Save rewrote files; Save As moved them
        QTimer::singleShot(0, this, &KlustersApp::returnFromRealignSpace);   // waited for the save
        populateFeatureSpaceCombo();     // Save As may have changed the .clu's method
        mSaveAction->setEnabled(true);
        mSaveAsAction->setEnabled(true);
        mRenumberAndSave->setEnabled(true);
        nudgeMinusAction->setEnabled(true);
        nudgePlusAction->setEnabled(true);
    } else if(state == QLatin1String("undoState")) {
        mUndo->setEnabled(true);
        mRedo->setEnabled(true);
    } else if(state == QLatin1String("emptyRedoState")) {
        mRedo->setEnabled(false);
    } else if(state == QLatin1String("emptyUndoState")) {
        mUndo->setEnabled(false);
        mRedo->setEnabled(true);
    } else if(state == QLatin1String("noWaveformsViewState")) {
        timeFrameMode->setEnabled(false);
        overlayPresentation->setEnabled(false);
        mDecreaseAmplitude->setEnabled(false);
        mIncreaseAmplitude->setEnabled(false);
        meanPresentation->setEnabled(false);

    } else if(state == QLatin1String("waveformsViewState")) {
        mDeleteArtifact->setEnabled(true);
        timeFrameMode->setEnabled(true);
        mRenumberClusters->setEnabled(true);
        overlayPresentation->setEnabled(true);
        mIncreaseAmplitude->setEnabled(true);
        meanPresentation->setEnabled(true);

        mDecreaseAmplitude->setEnabled(true);

        mDeleteNoisy->setEnabled(true);

        mGroupeClusters->setEnabled(true);

        mAutoMerge->setEnabled(true);
        mChunkMode->setEnabled(true);

        mSortClustersBySpikeCount->setEnabled(true);
        mSortClustersByTime->setEnabled(true);
        mSortClustersByContamination->setEnabled(true);
        mSortClustersBySnr->setEnabled(true);
        mSortClustersByAmplitude->setEnabled(true);
        mSortClustersByAmplitudeByChannel->setEnabled(true);
        mSortClustersByErrorPval->setEnabled(true);

        mPurgeSmallClusters->setEnabled(true);
    } else if(state == QLatin1String("noClusterViewState")) {
        mDeleteNoisy->setEnabled(false);
        mNewCluster->setEnabled(false);
        mSplitClusters->setEnabled(false);
        mDeleteNoisy->setEnabled(false);
        mDeleteArtifactSpikes->setEnabled(false);

    } else if(state == QLatin1String("clusterViewState")) {
        mDeleteNoisy->setEnabled(true);
        mNewCluster->setEnabled(true);
        mSplitClusters->setEnabled(true);
        mDeleteArtifact->setEnabled(false);
        mDeleteArtifactSpikes->setEnabled(true);
        mRenumberClusters->setEnabled(true);
        mDeleteNoisy->setEnabled(true);
        mGroupeClusters->setEnabled(true);
        mAutoMerge->setEnabled(true);
        mChunkMode->setEnabled(true);
        mSortClustersBySpikeCount->setEnabled(true);
        mSortClustersByTime->setEnabled(true);
        mSortClustersByContamination->setEnabled(true);
        mSortClustersBySnr->setEnabled(true);
        mSortClustersByAmplitude->setEnabled(true);
        mSortClustersByAmplitudeByChannel->setEnabled(true);
        mSortClustersByErrorPval->setEnabled(true);
        mPurgeSmallClusters->setEnabled(true);
    } else if(state == QLatin1String("noCorrelationViewState")) {
        scaleByMax->setEnabled(false);
        scaleByShouler->setEnabled(false);
        noScale->setEnabled(false);
        mIncreaseAmplitudeCorrelation->setEnabled(false);
        mDecreaseAmplitudeCorrelation->setEnabled(false);
        shoulderLine->setEnabled(false);
    } else if(state == QLatin1String("correlationViewState")) {
        mIncreaseAmplitudeCorrelation->setEnabled(true);
        mDecreaseAmplitudeCorrelation->setEnabled(true);
        shoulderLine->setEnabled(true);
        mDeleteArtifact->setEnabled(true);
        scaleByMax->setEnabled(true);
        scaleByShouler->setEnabled(true);
        noScale->setEnabled(true);
        mDeleteNoisy->setEnabled(true);
        mRenumberClusters->setEnabled(true);
        mGroupeClusters->setEnabled(true);
        mAutoMerge->setEnabled(true);
        mChunkMode->setEnabled(true);
        mSortClustersBySpikeCount->setEnabled(true);
        mSortClustersByTime->setEnabled(true);
        mSortClustersByContamination->setEnabled(true);
        mSortClustersBySnr->setEnabled(true);
        mSortClustersByAmplitude->setEnabled(true);
        mSortClustersByAmplitudeByChannel->setEnabled(true);
        mSortClustersByErrorPval->setEnabled(true);
        mPurgeSmallClusters->setEnabled(true);
    } else if(state == QLatin1String("noErrorMatrixViewState")) {
        mUpdateErrorMatrix->setEnabled(false);
    } else if(state == QLatin1String("errorMatrixViewState")) {
        mUpdateErrorMatrix->setEnabled(true);
        newGroupingAssistantDisplay->setEnabled(false);
        mDeleteNoisy->setEnabled(true);
        mRenumberClusters->setEnabled(true);

        mDeleteArtifact->setEnabled(true);
        mGroupeClusters->setEnabled(true);
        mAutoMerge->setEnabled(true);
        mChunkMode->setEnabled(true);
        mSortClustersBySpikeCount->setEnabled(true);
        mSortClustersByTime->setEnabled(true);
        mSortClustersByContamination->setEnabled(true);
        mSortClustersBySnr->setEnabled(true);
        mSortClustersByAmplitude->setEnabled(true);
        mSortClustersByAmplitudeByChannel->setEnabled(true);
        mSortClustersByErrorPval->setEnabled(true);
        mPurgeSmallClusters->setEnabled(true);

    } else if(state == QLatin1String("groupingAssistantDisplayExists")) {
        newGroupingAssistantDisplay->setEnabled(false);
    } else if(state == QLatin1String("groupingAssistantDisplayNotExists")) {
        newGroupingAssistantDisplay->setEnabled(true);
    } else if(state == QLatin1String("reclusterViewState")) {
        mUpdateErrorMatrix->setEnabled(false);
        mNewCluster->setEnabled(false);
        mSplitClusters->setEnabled(false);
        mDeleteNoisy->setEnabled(false);
        mDeleteNoisySpikes->setEnabled(false);
        mDeleteArtifact->setEnabled(false);
        mDeleteArtifactSpikes->setEnabled(false);
        mReCluster->setEnabled(false);
        mReclusterMedian->setEnabled(false);
        if(mReclusterFiberKit) mReclusterFiberKit->setEnabled(false);
        mReclusterChannelVar->setEnabled(false);
        mRealignSpikes->setEnabled(false);
        mPcaAlignAllClusters->setEnabled(false);
        nudgeMinusAction->setEnabled(false);
        nudgePlusAction->setEnabled(false);
        scaleByShouler->setEnabled(false);
        timeFrameMode->setEnabled(false);
        noScale->setEnabled(false);
        meanPresentation->setEnabled(false);
        overlayPresentation->setEnabled(false);
        mRenumberClusters->setEnabled(false);

        scaleByMax->setEnabled(false);
        mGroupeClusters->setEnabled(false);
        mAutoMerge->setEnabled(false);
        mChunkMode->setEnabled(false);
        mSortClustersBySpikeCount->setEnabled(false);
        mSortClustersByTime->setEnabled(false);
        mSortClustersByContamination->setEnabled(false);
        mSortClustersBySnr->setEnabled(false);
        mSortClustersByAmplitude->setEnabled(false);
        mSortClustersByAmplitudeByChannel->setEnabled(false);
        mSortClustersByErrorPval->setEnabled(false);
        mPurgeSmallClusters->setEnabled(false);
        shoulderLine->setEnabled(false);
        mIncreaseAmplitude->setEnabled(false);
        mDecreaseAmplitude->setEnabled(false);

        mNextSpike->setEnabled(false);
        mPreviousSpike->setEnabled(false);
        mUndo->setEnabled(false);
        mRedo->setEnabled(false);

    } else if(state == QLatin1String("reclusterState")) {
        if (featureSpaceCombo) featureSpaceCombo->setEnabled(false);
        mUndo->setEnabled(false);
        mRedo->setEnabled(false);
        mNewCluster->setEnabled(false);
        mSplitClusters->setEnabled(false);
        mGroupeClusters->setEnabled(false);
        mAutoMerge->setEnabled(false);
        mChunkMode->setEnabled(false);
        mSortClustersBySpikeCount->setEnabled(false);
        mSortClustersByTime->setEnabled(false);
        mSortClustersByContamination->setEnabled(false);
        mSortClustersBySnr->setEnabled(false);
        mSortClustersByAmplitude->setEnabled(false);
        mSortClustersByAmplitudeByChannel->setEnabled(false);
        mSortClustersByErrorPval->setEnabled(false);
        mPurgeSmallClusters->setEnabled(false);
        mDeleteArtifact->setEnabled(false);
        mDeleteArtifactSpikes->setEnabled(false);
        mReCluster->setEnabled(false);
        mReclusterMedian->setEnabled(false);
        if(mReclusterFiberKit) mReclusterFiberKit->setEnabled(false);
        mReclusterChannelVar->setEnabled(false);
        mRealignSpikes->setEnabled(false);
        mPcaAlignAllClusters->setEnabled(false);
        nudgeMinusAction->setEnabled(false);
        nudgePlusAction->setEnabled(false);
        mRenumberClusters->setEnabled(false);
        mDeleteNoisy->setEnabled(false);
        mIncreaseAmplitudeCorrelation->setEnabled(false);
        mDecreaseAmplitudeCorrelation->setEnabled(false);
    } else if(state == QLatin1String("noReclusterState")) {
        if (featureSpaceCombo) featureSpaceCombo->setEnabled(true);
        mReCluster->setEnabled(true);
        mReclusterMedian->setEnabled(true);
        if(mReclusterFiberKit) mReclusterFiberKit->setEnabled(true);
        mReclusterChannelVar->setEnabled(true);
        mRealignSpikes->setEnabled(true);
        mPcaAlignAllClusters->setEnabled(true);
        nudgeMinusAction->setEnabled(true);
        nudgePlusAction->setEnabled(true);

    // ── Realignment states — mirror reclusterState locks exactly ─────────────
    } else if(state == QLatin1String("realignState")) {
        if (featureSpaceCombo) featureSpaceCombo->setEnabled(false);
        // Lock all editing actions for the duration of the realignment job.
        mUndo->setEnabled(false);
        mRedo->setEnabled(false);
        mNewCluster->setEnabled(false);
        mSplitClusters->setEnabled(false);
        mGroupeClusters->setEnabled(false);
        mAutoMerge->setEnabled(false);
        mChunkMode->setEnabled(false);
        mSortClustersBySpikeCount->setEnabled(false);
        mSortClustersByTime->setEnabled(false);
        mSortClustersByContamination->setEnabled(false);
        mSortClustersBySnr->setEnabled(false);
        mSortClustersByAmplitude->setEnabled(false);
        mSortClustersByAmplitudeByChannel->setEnabled(false);
        mSortClustersByErrorPval->setEnabled(false);
        mPurgeSmallClusters->setEnabled(false);
        mDeleteArtifact->setEnabled(false);
        mDeleteArtifactSpikes->setEnabled(false);
        mReCluster->setEnabled(false);
        mReclusterMedian->setEnabled(false);
        if(mReclusterFiberKit) mReclusterFiberKit->setEnabled(false);
        mReclusterChannelVar->setEnabled(false);
        mRealignSpikes->setEnabled(false);
        mPcaAlignAllClusters->setEnabled(false);
        nudgeMinusAction->setEnabled(false);
        nudgePlusAction->setEnabled(false);
        mRenumberClusters->setEnabled(false);
        mDeleteNoisy->setEnabled(false);
        mDeleteNoisySpikes->setEnabled(false);
        mIncreaseAmplitudeCorrelation->setEnabled(false);
        mDecreaseAmplitudeCorrelation->setEnabled(false);
        mSaveAction->setEnabled(false);
        mSaveAsAction->setEnabled(false);
        mRenumberAndSave->setEnabled(false);
        // Hierarchy-menu mutators initiate parent/child membership changes too, so
        // they must be locked for the duration of any realign (manual or post-edit);
        // otherwise a GUI-thread edit could race the background realign worker.
        if (mMergeParents)    mMergeParents->setEnabled(false);
        if (mPromoteChild)   mPromoteChild->setEnabled(false);
        if (mGroupChildren)  mGroupChildren->setEnabled(false);
        if (mDissolveParent)  mDissolveParent->setEnabled(false);
        if (mDropChildNoise) mDropChildNoise->setEnabled(false);
        if (mRepairNesting)     mRepairNesting->setEnabled(false);
        if (mMergeOrphanChildren) mMergeOrphanChildren->setEnabled(false);
        if (mMergeOrphanParents)  mMergeOrphanParents->setEnabled(false);
        if (mBreakUpParents)      mBreakUpParents->setEnabled(false);
        if (mCompactIds)          mCompactIds->setEnabled(false);
        if (mPromoteToHierarchy)  mPromoteToHierarchy->setEnabled(false);
        if (mMergeChildren)  mMergeChildren->setEnabled(false);
        if (mUndoChildEdit)  mUndoChildEdit->setEnabled(false);
        if (mRedoChildEdit)  mRedoChildEdit->setEnabled(false);

    } else if(state == QLatin1String("noRealignState")) {
        if (featureSpaceCombo) featureSpaceCombo->setEnabled(true);
        populateFeatureSpaceCombo();     // a realign may have staled synced spaces
        // A realign started from another feature space goes back to it.
        QTimer::singleShot(0, this, &KlustersApp::returnFromRealignSpace);
        // Restore all actions that realignState locked.
        mRealignSpikes->setEnabled(true);
        mPcaAlignAllClusters->setEnabled(true);
        nudgeMinusAction->setEnabled(true);
        nudgePlusAction->setEnabled(true);
        mSaveAction->setEnabled(true);
        mSaveAsAction->setEnabled(true);
        mRenumberAndSave->setEnabled(true);
        // Restore editing actions (mirror what realignState disabled)
        mUndo->setEnabled(true);
        mRedo->setEnabled(true);
        mNewCluster->setEnabled(true);
        mSplitClusters->setEnabled(true);
        mGroupeClusters->setEnabled(true);
        mAutoMerge->setEnabled(true);
        mChunkMode->setEnabled(true);
        mSortClustersBySpikeCount->setEnabled(true);
        mSortClustersByTime->setEnabled(true);
        mSortClustersByContamination->setEnabled(true);
        mSortClustersBySnr->setEnabled(true);
        mSortClustersByAmplitude->setEnabled(true);
        mSortClustersByAmplitudeByChannel->setEnabled(true);
        mSortClustersByErrorPval->setEnabled(true);
        mPurgeSmallClusters->setEnabled(true);
        mDeleteArtifact->setEnabled(true);
        mDeleteArtifactSpikes->setEnabled(true);
        mReCluster->setEnabled(true);
        mReclusterMedian->setEnabled(true);
        if(mReclusterFiberKit) mReclusterFiberKit->setEnabled(true);
        mReclusterChannelVar->setEnabled(true);
        mRenumberClusters->setEnabled(true);
        mDeleteNoisy->setEnabled(true);
        mDeleteNoisySpikes->setEnabled(true);
        mIncreaseAmplitudeCorrelation->setEnabled(true);
        mDecreaseAmplitudeCorrelation->setEnabled(true);
        // Restore the hierarchy-menu entries locked by realignState -- to what the
        // session allows, not unconditionally.  The mutators act on the child
        // palette, so they need a hierarchical session with its child layer loaded
        // and the child palette shown (the gate updateHierarchyEditActions
        // applies); restoring them all to true enabled them in every flat session
        // after its first realign.  A flat session's one entry is Promote.
        updateHierarchyEditActions();
        if (mPromoteToHierarchy)
            mPromoteToHierarchy->setEnabled(doc && !doc->url().isEmpty() && !doc->isHierarchicalSession());
        // Re-sync with tab state so any tab-specific disabling is reapplied.
        slotTabChange(tabsParent->currentIndex());

    } else if(state == QLatin1String("traceViewState")) {
        mIncreaseChannelAmplitudes->setEnabled(true);
        mDecreaseChannelAmplitudes->setEnabled(true);
        showHideLabels->setEnabled(true);
    } else if(state == QLatin1String("noTraceViewState")) {
        mIncreaseChannelAmplitudes->setEnabled(false);
        mDecreaseChannelAmplitudes->setEnabled(false);
        showHideLabels->setEnabled(false);
        mNextSpike->setEnabled(false);
        mPreviousSpike->setEnabled(false);
    } else if(state == QLatin1String("traceViewClusterViewState")) {
        // (Select Time retired in the Overview redesign — the feature-view normal-cursor
        //  click now scrolls the trace to the picked spike time.  Nothing to toggle here.)
    } else if(state == QLatin1String("traceViewBrowsingState")) {
        mNextSpike->setEnabled(true);
        mPreviousSpike->setEnabled(true);
    } else if(state == QLatin1String("noTraceViewBrowsingState")) {
        // "No selection" no longer disables Prev/Next: with a trace view present they browse the
        // global spike res even with nothing selected (KlustersView::browseToAdjacentSpike).  They
        // are disabled only when there is no trace view at all (noTraceViewState, above).
        const bool hasTrace = activeView() && activeView()->containsTraceView();
        mNextSpike->setEnabled(hasTrace);
        mPreviousSpike->setEnabled(hasTrace);
    } else {
        qWarning() <<" State unknown :"<<state;
    }

    // Whatever the transition re-enabled, the writers of the .clu space's own
    // files stay off while another method's feature space is loaded.
    applyFeatureSpaceLocks();
    // ... and nothing edits while a job runs.
    refreshEditLock();
}

// ---------------------------------------------------------------------------
// The edit lock
//
// Each job state (reclusterState, realignState, SavingState) switched off a
// hand-kept list of actions.  The lists were incomplete -- during a recluster
// every Hierarchy command, Save and a dozen split / strip commands stayed on;
// during a realign the same split / strip commands, the feature-space switch
// and Close -- and anything that enables an action afterwards undid them: the
// undo counts re-enabled Undo, the selection re-enabled the Hierarchy menu.
// One predicate and one list now, held over every later enable.
// ---------------------------------------------------------------------------
bool KlustersApp::editingBlocked(QString* why) const
{
    auto because = [why](const QString& w) { if (why) *why = w; return true; };
    if (saveThread && saveThread->isRunning())
        return because(tr("the save"));
    if (processWidget && !(processFinished && processOutputsFinished))
        return because(tr("the running recluster job"));
    if (mPluginRunning)
        return because(tr("the running plugin"));
    if (realignRunning || realignBatchActive || (realignQueue && realignQueue->isBusy())
        || !realignReturnSpace.isEmpty())
        return because(tr("the realignment"));
    if (nudgeInProgress)
        return because(tr("the nudge"));
    return false;
}

bool KlustersApp::refuseWhileBlocked(const QString& what)
{
    QString why;
    if (!editingBlocked(&why)) return false;
    refreshEditLock();
    statusBar()->showMessage(tr("%1: wait for %2 to finish.").arg(what, why), 5000);
    return true;
}

bool KlustersApp::cancellableJobRuns(QString* what) const
{
    auto is = [what](const QString& w) { if (what) *what = w; return true; };
    if (saveThread && saveThread->isRunning()) return false;          // a save runs to its end
    if (processWidget && processWidget->isRunning() && !(processFinished && processOutputsFinished))
        return is(QStringLiteral("process"));
    if (mPluginRunning && mPluginProcess && mPluginProcess->isRunning())
        return is(QStringLiteral("plugin"));
    // Several clusters in one worker (the realign after an edit, Clusters > Realign): it can stop
    // between two of them.  One cluster's realign cannot be stopped halfway.
    if (realignRunning && realignWorker && realignBatchTotal > 1)
        return is(QStringLiteral("realign"));
    return false;
}

void KlustersApp::cancelRunningJob()
{
    QString what;
    if (!cancellableJobRuns(&what)) {
        QString why;
        statusBar()->showMessage(editingBlocked(&why)
            ? tr("Cancel: %1 cannot be interrupted; it ends by itself.").arg(why)
            : tr("Cancel: no job is running."), 5000);
        return;
    }
    if (what == QLatin1String("process")) {
        // As File > Close stops it: slotProcessExited then drops the result and the
        // temporary files without a failure box, and unlocks.
        processKilled = true;
        processWidget->killJob();
        statusBar()->showMessage(tr("Job cancelled: its result is discarded, the clustering is unchanged."), 6000);
    } else if (what == QLatin1String("plugin")) {
        mPluginCancelled = true;
        mPluginProcess->killJob();
    } else if (RealignWorker* w = qobject_cast<RealignWorker*>(realignWorker)) {
        w->cancel();
        statusBar()->showMessage(tr("Realignment: stopping after the cluster in progress.  The clusters already "
                                    "realigned stay realigned."), 8000);
    }
    refreshEditLock();
}

bool KlustersApp::realignLaneBusy(const QString& what)
{
    if (!(realignRunning || realignBatchActive || nudgeInProgress || (realignQueue && realignQueue->isBusy())))
        return false;
    statusBar()->showMessage(tr("%1: wait for the realignment to finish.").arg(what), 5000);
    return true;
}

void KlustersApp::collectEditLockActions()
{
    // Every command the table marks editing() (klusters_commands.cpp): what changes the
    // clustering, its files or the cluster ids, or starts a job that does.
    QSet<QAction*> set;
    for (auto it = commandSpecs.constBegin(); it != commandSpecs.constEnd(); ++it)
        if (it.value().edits)
            if (QAction* a = commandActions.value(it.key())) set.insert(a);
    for (QAction* a : set) {
        if (editLockDesired.contains(a)) continue;           // already tracked
        editLockActions.append(a);
        editLockDesired.insert(a, a->isEnabled());
        connect(a, &QAction::changed, this, [this, a]() {
            if (editLockApplying) return;
            if (!editLockEngaged) { editLockDesired[a] = a->isEnabled(); return; }
            if (a->isEnabled()) {                            // something re-enabled it: not yet
                editLockDesired[a] = true;
                editLockApplying = true;
                a->setEnabled(false);
                editLockApplying = false;
            }
        });
        connect(a, &QObject::destroyed, this, [this, a]() { editLockActions.removeAll(a); editLockDesired.remove(a); });
    }
}

void KlustersApp::refreshEditLock()
{
    if (!editLockTimer) {
        // A job's end is not a state change everywhere (the queue, a batch, a
        // plugin, the nudge's follow): the timer is what sees it.
        editLockTimer = new QTimer(this);
        editLockTimer->setInterval(150);
        connect(editLockTimer, &QTimer::timeout, this, &KlustersApp::refreshEditLock);
        editLockTimer->start();
    }
    const bool blocked = doc && editingBlocked();
    // Cancel is the one command that is ON while a job runs.
    if (mCancelJob) {
        const bool can = doc && cancellableJobRuns();
        if (mCancelJob->isEnabled() != can) mCancelJob->setEnabled(can);
        if (!cancelJobButton) {
            cancelJobButton = new QToolButton(this);
            cancelJobButton->setDefaultAction(mCancelJob);
            cancelJobButton->setText(tr("Cancel job"));
            cancelJobButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
            cancelJobButton->setAutoRaise(true);
            statusBar()->addPermanentWidget(cancelJobButton);
            cancelJobButton->hide();
        }
        if (cancelJobButton->isVisible() != can) cancelJobButton->setVisible(can);
    }
    if (blocked == editLockEngaged) return;
    collectEditLockActions();                                // actions registered since (plugins)
    editLockEngaged = blocked;
    editLockApplying = true;
    for (QAction* a : std::as_const(editLockActions))
        a->setEnabled(blocked ? false : editLockDesired.value(a, true));
    editLockApplying = false;
    if (!blocked) {
        // What was asked of an action while it was held off and asked "off" left
        // no trace (no change, no signal): ask again.
        updateUndoRedoDisplay();
        updateHierarchyEditActions();
        applyFeatureSpaceLocks();
    }
}
