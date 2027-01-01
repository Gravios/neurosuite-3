// klustersdoc_io.cpp — KlustersDoc document lifecycle and file I/O.
//
// Part of the klustersdoc.cpp decomposition: this translation unit implements the
// document open/save/import/close path of KlustersDoc — canCloseDocument,
// closeDocument, importDocument, openDocument, saveDocument, canCloseView, the
// crash-recovery hooks (updateAutoSavingInterval/stopAutoSaving/autoSaveTick),
// and the document-name/path accessors.  Declarations remain in klustersdoc.h;
// mechanical relocation, no logic change.  Carries the same preamble as
// klustersdoc.cpp — including klustersdoc_internal.h and `extern int nbUndo;` — so
// the custody resolveFeature() calls and nbUndo resolve identically.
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
#include <QFileInfo>
#include <QThread>
#include <algorithm>
#include <fstream>
#include <iterator>

// application specific includes
#include "processwidget.h"
#include "threadhandoff.h"
#include "clustercolor.h"
#include "klusters.h"
#include "klustersdoc.h"
#include "probesites.h"
#include "klustersjobpool.h"
#include "minmaxthread.h"   // complete type for the finished-signal connect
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
#include "hierarchyfiles.h"
#include "filecommit.h"
#include "unitsidecar.h"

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
using klustersdoc_internal::resolveFeatureAny;
using klustersdoc_internal::stripFeatureSuffix;


bool KlustersDoc::canCloseDocument(KlustersApp* mainWindow,const QString& callingMethod){
    //Before closing, make sure that there is no thread running.
    //Loop on all the views, moving to the next one when the current one has no more thread running.
    bool threadRunning = false;

    for(int i =0; i<viewList->count();++i)
    {
        KlustersView *view = viewList->at(i);
        threadRunning = view->isThreadsRunning();
        if(threadRunning)
            break;
    }

    if(threadRunning || !stopAutoSaving(true)){
        //Send an event to the klusters (main window) to let it know that the document can not
        //be close because some thread are still running.
        CloseDocumentEvent* event = getCloseDocumentEvent(callingMethod);
        threadhandoff::post(mainWindow,event);
        return false;
    }
    else
        return true;
}

void KlustersDoc::closeDocument(){
    // Curation log: the comparison still on screen ends with the document (its
    // evidence needs the data, which goes below).
    if (clusteringData) noteShownParents(QList<int>());
    consideredSel.clear(); recommendedSel.clear(); consideredActed = false;
    //If a document has been open reset the members
    viewList->clear();
    docUrl = QString();
    baseName.clear();
    originMethod.clear();
    activeMethod.clear();
    localPcaTable.reset(); localPcaReturn.clear(); localPcaFittedOn.clear(); localPcaChildLayer = false; localPcaNodeId = -1;
    activeFetPath.clear();
    activeSpkPath.clear();
    discardSyncedFeatureSpaces();
    releaseFeatureSpaces();
    dropMovedSpikes();
    resetCollisionRows();
    eapBeforeSaveAs.clear();
    parameterFile.clear();
    qDeleteAll(clusterColorListUndoList);
    clusterColorListUndoList.clear();
    qDeleteAll(clusterColorListRedoList);
    clusterColorListRedoList.clear();
    //One clear per side covers everything the descriptor carries — including
    //the deleted-cluster stacks, by-deletion flags and renumbering redo
    //indices the historical list-by-list cleanup missed (the deleted-cluster
    //heap lists leaked across every close/reopen).
    editUndoList.clear();
    undoHistory.clear();
    realignsToRecord.clear();        // rows of this document: never a step of the next one
    Data::setUndoLevelsNeeded(0);
    editRedoList.clear();


    // Pool jobs hold references to the Data objects: let every queued and
    // running job retire before Data is destroyed.  canCloseDocument()
    // already refused the close while any view had active jobs, so this
    // normally returns at once; it is the backstop for jobs orphaned by a
    // view that died just before the close.
    KlustersJobPool::drain();

    if(clusterColorList != nullptr){
        delete clusteringData;
        clusteringData = nullptr;
        delete clusterColorList;
        clusterColorList = nullptr;
        // hierarchical (.clc) child clustering, if it was loaded
        delete childData;       childData = nullptr;
        delete childColorList;  childColorList = nullptr;
        activeData = nullptr;   activeColorList = nullptr;
    }
    // The PCA tree's fits read the waveforms: they finish before the data goes.
    pcaTreeReset();
    // The merged files of a stage that keeps only its added rows: built for the session (nothing
    // reads them now that the data is gone), rebuilt at the next open.
    removeAddedRowsFiles();
    //Remove the temp files if any
    tmpCluFile.clear();
    tmpSpikeFile.clear();

    //Variables link to TraceView
    if(channelColorList != nullptr){
        delete channelColorList;
        channelColorList = nullptr;
        delete tracesProvider;
        tracesProvider = nullptr;
        delete clustersProvider;
        clustersProvider = nullptr;
    }

    displayChannelsGroups.clear();
    channelsSpikeGroups.clear();
    displayGroupsChannels.clear();
    spikeGroupsChannels.clear();
    displayGroupsClusterFile.clear();
    gain = 0;
    acquisitionGain = 0;

    // Flush and close the curation log for this session
    if (curationLogger)
        curationLogger->close();
}


bool KlustersDoc::importDocument(const QString &url, const char *format ){
    // STUB.  This does nothing and reports success.
    //
    // It used to carry a three-step plan naming loadConfigFromNewFormat() and
    // loadDataFromNewFormat(), neither of which exists -- so the comment described
    // an implementation that was never written while the body returned true.  A
    // reader had no way to tell the difference without checking both names.
    //
    // Importing goes through openDocument(); if this is ever needed, it should
    // start from there rather than from the plan that was here.
    Q_UNUSED(url); Q_UNUSED(format);
    return true;
}

int KlustersDoc::openDocument(const QString &url,QString& errorInformation, const char* /*format*/ ){
    // Three steps, all inlined below rather than in the separate
    // loadConfigFromNewFormat()/loadDataFromNewFormat() the old comment named --
    // neither has existed for some time:
    //   1 - derive the base name from the file
    //   2 - read the session parameters and initialise clusteringData
    //   3 - load the spikes, clusters, times and PCA

    //Initialize the members specific to a document
    clusteringData = new Data();
    // The dimension-extrema recompute (0-crossing membership edits, undo/redo)
    // runs on Data's worker thread and used to finish silently -- the views'
    // world bounds derive from the extrema, so admitted spikes drew clipped
    // at the stale edge until the next dimension pick.  QThread::finished is
    // emitted in the worker context; the receiver context makes the lambda
    // run queued on the GUI thread.  The connection dies with the thread
    // object when this Data is deleted at document close.
    connect(clusteringData->dimensionExtremaThread(), &QThread::finished,
            this, [this]{ emit dimensionExtremaChanged(); });
    clusterColorList = new ItemColors();
    activeData = clusteringData;          // views render the parent until a child is shown
    activeColorList = clusterColorList;
    modified = false;

    //Store the baseName for future use
    QFileInfo urlFileInfo(url);

    QString fileName = urlFileInfo.fileName();
    const QStringList fileParts = fileName.split(".", Qt::SkipEmptyParts);
    if(fileParts.count() < 3)
        return INCORRECT_FILE;

    // Parse the opened anchor through the shared custody policy -- the single
    // implementation of <base>.<type>[.<method>].<grp>[.<suffix>] (handles a
    // dotted base, an optional method tag, and a post-group suffix such as
    // .drift / .merged / .microfiber).  The anchor type may be a cluster-id file
    // (.clu parents / .clc microfiber children) or a sibling the user opened to
    // bootstrap clustering (.fet); its method pins resolution of every sibling
    // (.spk/.fet/.pca/.res).  An untagged legacy name yields method="" which is
    // read as "standard".
    const neurosuite::custody::Anchor anchor =
        neurosuite::custody::parseAnchor(fileName.toStdString());
    if (!anchor.ok)
        return INCORRECT_FILE;
    const QString anchorType    = QString::fromStdString(anchor.type);
    const QString sessionMethod = anchor.method.empty()
                                      ? QStringLiteral("standard")
                                      : QString::fromStdString(anchor.method);
    baseName         = QString::fromStdString(anchor.base);
    electrodeGroupID = QString::number(anchor.group);

    // Where the session's files are (databank.hpp): the group's own files are beside the
    // opened one in every layout; the session-wide ones (.yaml, .dat, .fil, .drift) are in the
    // session directory, which in a units session is three levels up.  A layout or version
    // this build does not know is refused: guessing would read and write the wrong files.
    sessionPlace = neurosuite::databank::locateSession(QFile::encodeName(urlFileInfo.absoluteFilePath()).toStdString());
    if (!sessionPlace.ok) {
        errorInformation = tr("%1 cannot be opened: %2.").arg(fileName, QString::fromStdString(sessionPlace.problem));
        return INCORRECT_CONTENT;
    }

    //Create the files url to open (baseName.spk.x,baseName.clu.x,baseName.fet.x,baseName.par.x,baseName.par and baseName.yaml)

    // All siblings are resolved at the anchor's method (chain-of-custody).
    QString spkFileUrl = resolveFeature(
        urlFileInfo.absolutePath() + QDir::separator() + baseName,
        "spk", electrodeGroupID, sessionMethod);

    // A stage that holds its OWN rows.  Most stages are another labelling of the group's rows
    // and share its .spk/.fet/.res; a stage that adds rows (decollide's <stage>_dc, Add Residual
    // Spikes' <stage>_rs) has rows of its own, under its tag: a full copy of each file, or only
    // the rows it added (formats/addedrows.md), which are merged with the shared ones into the
    // "<shared>.<stage>.merged" file the session then reads.  Those are the files the tagged
    // .clu belongs to: without this the tagged .clu was read against the untagged .spk and
    // refused ("holds N entries but the spike file implies M").
    const QString stageTag = neurosuite::custody::isClusterIdType(anchorType.toStdString())
                                 ? QString::fromStdString(anchor.suffix) : QString();
    removeAddedRowsFiles();                          // a previous stage's, if a close did not
    const auto ownOfStage = [this, &stageTag](const QString& shared) {
        return stageTag.isEmpty() ? shared : stageRowsFile(shared, stageTag);
    };
    spkFileUrl = ownOfStage(spkFileUrl);

    // cluFileUrl: if a cluster-id file itself was opened (.clu parents or .clc
    // microfiber children -- same writeClu format), use it verbatim (this
    // preserves a post-group suffix such as .merged / .microfiber).  Otherwise
    // the user opened a sibling (e.g. the .fet, to bootstrap clustering before
    // KlustaKwik), so resolve the .clu sibling -- a missing .clu then falls
    // through to the all-cluster-1 default, instead of the opened file being
    // mis-read as a cluster file (which scatters every spike into its own cluster).
    QString cluFileUrl =
        neurosuite::custody::isClusterIdType(anchorType.toStdString())
            ? urlFileInfo.absoluteFilePath()
            : resolveFeature(urlFileInfo.absolutePath() + QDir::separator() + baseName,
                             "clu", electrodeGroupID, sessionMethod);
    docUrl = cluFileUrl;
    if (!addedRows.indexPath.isEmpty()) addedRows.forDoc = docUrl;

    const QString cluFileName = QFileInfo(cluFileUrl).fileName();
    cluFileSaveUrl = urlFileInfo.absolutePath() + QDir::separator() + "." + cluFileName + ".autosave";

    // A save that died while installing its files left a commit journal: every
    // file it names was completely written before the journal was, so finish
    // the commit (roll it forward) before anything is read.
    {
        const QString journal = urlFileInfo.absolutePath() + QDir::separator()
                                + "." + cluFileName + ".commit";
        if (QFileInfo::exists(journal)) {
            std::string report;
            const bool done = filecommit::recoverCommit(QFile::encodeName(journal).toStdString(), &report);
            QApplication::restoreOverrideCursor();
            if (done)
                QMessageBox::information(nullptr, tr("Interrupted save completed"),
                    tr("The last save of %1 was interrupted while its files were being "
                       "replaced.  It has now been completed, so the files on disk are the ones "
                       "that save wrote:\n\n%2").arg(cluFileName, QString::fromStdString(report)));
            else
                QMessageBox::warning(nullptr, tr("Interrupted save"),
                    tr("The last save of %1 was interrupted while its files were being "
                       "replaced, and it could not be completed:\n\n%2\nThe journal %3 was left "
                       "in place; check the files before saving again.")
                        .arg(cluFileName, QString::fromStdString(report), journal));
            QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        }
    }


    QString fetFileUrl = resolveFeature(
        urlFileInfo.absolutePath() + QDir::separator() + baseName,
        "fet", electrodeGroupID, sessionMethod);
    fetFileUrl = ownOfStage(fetFileUrl);
    //Parameter files
    // Parameter file: YAML only
    const QString yamlParFileUrl = parameterBase() + QStringLiteral(".yaml");   // a cleaned round's: its root's
    parameterFile = yamlParFileUrl;



    QString parXFileUrl = urlFileInfo.absolutePath() + QDir::separator() + baseName +".par."+ electrodeGroupID;


    QString parFileUrl = parameterBase() + QStringLiteral(".par");


    //Download the spike and fet files in temp files if necessary
    if(!QFile(spkFileUrl).exists())
        return SPK_DOWNLOAD_ERROR;
    QString spikeFilePath = spkFileUrl;


    QFile fetFile(fetFileUrl);
    if(!fetFile.exists())
        return FET_DOWNLOAD_ERROR;
    //Open the the spike and fet files. Only the fet file will be loaded the spike file
    // will be used on the fly when waveforms will need to be drawn.
    //The biggest files are open in a C FILE to enable a quick access, the others (parameter files) are open in a QFile
    if(!fetFile.open(QIODevice::ReadOnly)){
        return OPEN_ERROR;
    }

    //The length of the spike file is used to determine the number of spikes.
    QFile spikeFile(spikeFilePath);

    if(!spikeFile.open(QIODevice::ReadOnly)){
        fetFile.close();
        return OPEN_ERROR;
    }
    long spkFileLength = spikeFile.size();
    spikeFile.close();

    bool isYamlParExist = false;
    QString tmpYamlParFile;
    QString tmpParXFile;
    QString tmpParFile;
    QFileInfo yamlParFileInfo(yamlParFileUrl);
    QFile yamlParFile;
    QFile parXFile;
    QFile parFile;
    if(yamlParFileInfo.exists()){
        tmpYamlParFile = yamlParFileUrl;
        isYamlParExist = true;
        //Check if the generic parameter file also exist, if so, warn the user that the YAML parameter file will be used.
        QFileInfo parFileInfo(parFileUrl);
        if(parFileInfo.exists()){
            QApplication::restoreOverrideCursor();
            QMessageBox::information(nullptr, tr("Warning!"), tr("Two parameter files were found, %1 and %2. The parameter file %3 will be used.").arg(yamlParFileUrl).arg(parFileUrl).arg(yamlParFileUrl));
            QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        }
        yamlParFile.setFileName(tmpYamlParFile);
        if(!yamlParFile.open(QIODevice::ReadOnly)){
            fetFile.close();
            return OPEN_ERROR;
        }
    }
    else{
        if(!QFile(parXFileUrl).exists()) {
            fetFile.close();
            return PARX_DOWNLOAD_ERROR;
        }
        tmpParXFile = parXFileUrl;
        parXFile.setFileName(tmpParXFile);
        if(!parXFile.open(QIODevice::ReadOnly)){
            fetFile.close();
            return OPEN_ERROR;
        }
        if(!QFile(parFileUrl).exists()) {
            fetFile.close();
            parXFile.close();
            return PAR_DOWNLOAD_ERROR;
        }
        tmpParFile = parFileUrl;
        parFile.setFileName(tmpParFile);
        if(!parFile.open(QIODevice::ReadOnly)){
            fetFile.close();
            parXFile.close();
            return OPEN_ERROR;
        }
    }

    // A rescue pair whose install was interrupted is completed first.
    filecommit::recoverCommit(QFile::encodeName(cluFileSaveUrl + QStringLiteral(".commit")).toStdString(),
                              nullptr);

    //If a crashRecoveryFile exits, check if it is newer than the clu file, if so
    //ask the user if he wants to use that one to replace the clu file.
    QFileInfo crashFileInfo(cluFileSaveUrl);
    if(crashFileInfo.exists()){
        QFileInfo cluFileInfo(cluFileUrl);
        if((cluFileInfo.exists() && crashFileInfo.lastModified() > cluFileInfo.lastModified()) ||
                !cluFileInfo.exists()){
            QApplication::restoreOverrideCursor();
            switch(QMessageBox::question(nullptr, tr("More recent cluster file found"), tr("A more recent copy of the cluster file (a rescue file) was found on the disk. This indicates that Klusters crashed while editing these data during a previous session.\n"
                                                   "Do you wish to use the newer copy (The old copy will be saved under another name)?"),QMessageBox::Yes|QMessageBox::No))
            {
            case QMessageBox::Yes: {
                QDir dir(crashFileInfo.dir());
                const QString cluName = cluFileInfo.fileName();
                bool renameStatus;
                if(cluFileInfo.exists()){
                    const QString newName = cluFileInfo.fileName()+ QLatin1String(".") + cluFileInfo.lastModified().toString("MM.dd.yyyy.hh.mm");
                    renameStatus = dir.rename(cluName,newName);
                }
                renameStatus = dir.rename(crashFileInfo.fileName(),cluName);
                if(!renameStatus)
                    QMessageBox::critical(nullptr, tr("I/O Error !"),tr(
                                              "It appears that the rescue file cannot be renamed (possibly because of insufficient file access permissions).\n"
                                              "The rescue file will thus not be used."));
                // A hierarchical session's rescue also holds the child ids, taken
                // with the unit ids from one snapshot.  Restore them together --
                // but only if they belong together (same spike count, every child
                // under one unit); otherwise keep the .clc and let the next save
                // re-derive the map.
                else if (cluName.contains(QStringLiteral(".clu."))) {
                    QString clcName = cluName;
                    clcName.replace(clcName.lastIndexOf(QStringLiteral(".clu.")), 5, QStringLiteral(".clc."));
                    const QString clcRescue = dir.filePath(QStringLiteral(".") + clcName + QStringLiteral(".autosave"));
                    if (QFileInfo::exists(clcRescue)) {
                        const hierarchyfiles::IdFile u = hierarchyfiles::readIdFile(QFile::encodeName(dir.filePath(cluName)).toStdString());
                        const hierarchyfiles::IdFile a = hierarchyfiles::readIdFile(QFile::encodeName(clcRescue).toStdString());
                        const bool fits = u.ok && a.ok && u.ids.size() == a.ids.size()
                            && hierarchyfiles::scanNesting(std::vector<int>(u.ids.begin(), u.ids.end()),
                                                           std::vector<int>(a.ids.begin(), a.ids.end())).straddlers.empty();
                        if (fits) {
                            const QFileInfo clcInfo(dir.filePath(clcName));
                            if (clcInfo.exists())
                                dir.rename(clcName, clcName + QLatin1String(".")
                                           + clcInfo.lastModified().toString("MM.dd.yyyy.hh.mm"));
                            if (!dir.rename(QFileInfo(clcRescue).fileName(), clcName))
                                QMessageBox::critical(nullptr, tr("I/O Error !"),
                                    tr("The rescue copy of the child layer could not be renamed to %1; "
                                       "the existing child layer is used.").arg(clcName));
                        } else {
                            QMessageBox::warning(nullptr, tr("Rescue file"),
                                tr("The rescue copy of the child layer (%1) does not fit the "
                                   "recovered clustering, so the existing child layer is kept.  "
                                   "Repair Nesting re-cuts any atom that now spans two units.")
                                    .arg(QFileInfo(clcRescue).fileName()));
                        }
                    }
                }
                break;
            }
            case QMessageBox::No:
                break;
            default:
                break;
            }
        }
    }

    //Treat the cluster file separately as it can be empty
    QFile cluFile(cluFileUrl);
    if(cluFile.exists()){
        tmpCluFile = cluFileUrl;
        if(!cluFile.open(QIODevice::ReadOnly)) {
            if(isYamlParExist){
                yamlParFile.close();
            }
            else{
                parXFile.close();
                parFile.close();
            }
            fetFile.close();
            return OPEN_ERROR;
        }

        //Initialize the data
        if(isYamlParExist){
            if(!clusteringData->initialize(fetFile,cluFile,spkFileLength,spikeFilePath,yamlParFile,electrodeGroupID.toInt(),errorInformation)){
                //close the files
                yamlParFile.close();
                fetFile.close();
                cluFile.close();
                return INCORRECT_CONTENT;
            }
            yamlParFile.close();
            fetFile.close();
            cluFile.close();
        }
        else{
            if(!clusteringData->initialize(fetFile,cluFile,spkFileLength,spikeFilePath,parXFile,parFile,errorInformation)){
                //close the files
                parXFile.close();
                parFile.close();
                fetFile.close();
                cluFile.close();
                return INCORRECT_CONTENT;
            }
            parXFile.close();
            parFile.close();
            fetFile.close();
            cluFile.close();
        }
    }//end //the cluster file exists
    //the cluster file does not exist
    else{
        tmpCluFile =  cluFileUrl;

        //Initialize the data
        if(isYamlParExist){
            if(!clusteringData->initialize(fetFile,spkFileLength,spikeFilePath,yamlParFile,electrodeGroupID.toInt(),errorInformation)){
                //close the files
                yamlParFile.close();
                fetFile.close();
                return INCORRECT_CONTENT;
            }
            yamlParFile.close();
            fetFile.close();
        }
        else{
            if(!clusteringData->initialize(fetFile,spkFileLength,spikeFilePath,parXFile,parFile,errorInformation)){
                //close the files
                parXFile.close();
                parFile.close();
                fetFile.close();

                return INCORRECT_CONTENT;
            }
            //close the files
            parXFile.close();
            parFile.close();
            fetFile.close();
        }
    }//end the cluster file does not exist

    //Constructs the clusterColorList
    QList<dataType> clusterList = clusteringData->clusterIds();
    QList<dataType>::iterator it;
    for(it = clusterList.begin(); it != clusterList.end(); ++it){
        clusterColorList->append(static_cast<int>(*it),defaultClusterColor(static_cast<int>(*it)));
    }


    loadUnitsFile();

    // Crash recovery: a timer on this thread writes the rescue copies.
    autoSaveFailed = false;
    unitsInfoModified = false;
    syncStamps.clear();
    if(autoSave)
        startAutoSaveTimer();

    // ── hierarchical view: detect an optional .clc child sibling ─────────────
    // The .clc holds the microfiber / pure-shape children of these units (same
    // .res alignment).  Loaded lazily when the user enables hierarchical view;
    // here we only resolve its path (via custody) and capture the sibling paths
    // needed to re-read it into a second Data.  A fresh open also clears any
    // child clustering left over from a previously opened document.
    if (childData){ delete childData; childData = nullptr; }
    if (childColorList){ delete childColorList; childColorList = nullptr; }
    activeData = clusteringData; activeColorList = clusterColorList;
    parentToChildren.clear(); childToParent.clear(); childScopeVisible.clear();
    hierarchyScanFoundViolation = false;   // no scan has run for the next document yet
    childScopeActive = false;
    siblingFetPath       = fetFileUrl;
    siblingSpkPath       = spikeFilePath;
    siblingYamlPath      = yamlParFileUrl;
    siblingSpkFileLength = spkFileLength;
    siblingYamlForm      = isYamlParExist;
    clcSiblingPath.clear();
    clpSiblingPath.clear();
    // The .clc / .clp siblings share the opened .clu's full anchor (method,
    // group AND suffix) -- only the type token differs.  resolveFeature would
    // drop the suffix (e.g. ".microfiber"), so derive the sibling names by
    // swapping the type token in the opened cluster filename instead.  Only
    // attempt this when a .clu parent was opened (not a .clc viewed directly).
    if (isYamlParExist && anchor.ok && anchor.type == std::string("clu")
        && cluFileName.contains(QStringLiteral(".clu."))) {
        const QString dir = urlFileInfo.absolutePath() + QDir::separator();
        QString clcName = cluFileName; clcName.replace(QStringLiteral(".clu."), QStringLiteral(".clc."));
        QString clpName = cluFileName; clpName.replace(QStringLiteral(".clu."), QStringLiteral(".clp."));
        if (QFile::exists(dir + clcName)) clcSiblingPath = dir + clcName;
        if (QFile::exists(dir + clpName)) clpSiblingPath = dir + clpName;
        qDebug() << "[hierarchy] opened" << cluFileName
                 << "-> clc:" << (clcSiblingPath.isEmpty() ? QStringLiteral("(none)") : clcName)
                 << "clp:"   << (clpSiblingPath.isEmpty() ? QStringLiteral("(none)") : clpName);
    }

    // Establish the four permanent pending files so the originals are never
    // touched during a session.  spkFileName and tmpCluFile are redirected
    // to the pending paths; they stay there for the whole document lifetime.
    origSpkPath = spkFileUrl;
    // .res is shared across methods -- resolve it across all of them, or opening a
    // session whose detection ran under a different token fails at the pending copy.
    origResPath = ownOfStage(resolveFeatureAny(
        urlFileInfo.absolutePath() + QDir::separator() + baseName,
        "res", electrodeGroupID, sessionMethod));
    origFetPath = fetFileUrl;
    // clu original == docUrl (set above); clu pending set in initPendingFiles.
    // Files that are themselves a working copy (openNextWithoutWorkingCopies) are not copied
    // again: the session reads and saves them directly until a realign needs the copies.  So
    // are the merged files of a stage that keeps only its added rows: built for this session.
    if (noSeedOnNextOpen || keepsAddedRowsOnly()) {
        noSeedOnNextOpen = false;
        pendingSpkPath.clear(); pendingResPath.clear();
        pendingFetPath.clear(); pendingCluPath.clear();
    } else if (!initPendingFiles()) {
        qWarning() << "[openDocument] could not create pending files";
    }
    // Feature space: the .clu's own method is loaded (see switchFeatureSpace),
    // read from the pending copies when they exist (initPendingFiles pointed the
    // reader there), so a rollback to it restores exactly what is loaded now.
    originMethod  = sessionMethod;
    activeMethod  = sessionMethod;
    activeFetPath = QFileInfo::exists(pendingFetPath) ? pendingFetPath : origFetPath;
    activeSpkPath = QFileInfo::exists(pendingSpkPath) ? pendingSpkPath : origSpkPath;

    // ── Curation logger ─────────────────────────────────────────────────
    {
        clusterActionCount.clear();
        lastLoggedActionIdx = -1;
        // Opening the logger is gated by the "Enable curation logging"
        // preference.  When off we leave curationLogger null: every call site
        // is guarded by `if (curationLogger && curationLogger->isOpen())` and
        // logBefore/logAfter early-return, so no per-action audit snapshot
        // (snapshotClusters -> computeAllCentroids) is taken.  This is the
        // low-overhead path for performance testing; undo/redo are unaffected
        // (rollback is driven by clusteringData->undo, not the logger).
        // The curation log is named for the .clu it records: the same base,
        // method, group and stage, with the type token "cur"
        // (rat.clu.stderiv.5 -> rat.cur.stderiv.5, rat.clu.stderiv.5.final ->
        // rat.cur.stderiv.5.final), so each method and stage keeps its own log
        // instead of overwriting one file.  Sessions sorted under "standard"
        // get no log (unchanged from the old naming, where that method was the
        // untagged default).
        const bool stagedClustering = (sessionMethod != QLatin1String("standard"));
        if (configuration().getCurationLogging() && stagedClustering) {
            const QString dir = urlFileInfo.absolutePath() + QDir::separator();
            const neurosuite::custody::Anchor cluAnchor =
                neurosuite::custody::parseAnchor(cluFileName.toStdString());
            const QString stage = cluAnchor.ok ? QString::fromStdString(cluAnchor.suffix)
                                               : QString();
            const QString logPath = dir + QString::fromStdString(neurosuite::custody::stagePath(
                baseName.toStdString(), "cur", sessionMethod.toStdString(),
                electrodeGroupID.toInt(), stage.toStdString()));
            // A log written under the old name, <base>.curation_log.<group>.<method>,
            // is renamed so this session appends to it instead of starting a
            // second file.  The old name had no stage, so only a log for an
            // unstaged .clu is adopted; left as it is when both names exist.
            const QString legacyPath = dir + baseName + ".curation_log." + electrodeGroupID
                                       + "." + sessionMethod;
            if (stage.isEmpty() && !QFile::exists(logPath) && QFile::exists(legacyPath)) {
                if (QFile::rename(legacyPath, logPath))
                    qInfo() << "[curation log] renamed" << legacyPath << "->" << logPath;
                else
                    qWarning() << "[curation log] could not rename" << legacyPath
                               << "to" << logPath << "- starting a new log";
            }
            curationLogger = std::make_unique<CurationLogger>();
            curationLogger->open(
                logPath,
                cluFileName,
                electrodeGroupID,
                clusteringData->getSamplingRate(),
                clusteringData->nbOfchannels(),
                clusteringData->totalNbOfPCAs(),
                QMap<QString, QVariant>{
                    { QStringLiteral("method"),      sessionMethod },
                    { QStringLiteral("stage"),       stage },
                    { QStringLiteral("clu_file"),    cluFileName },
                    { QStringLiteral("n_spikes"),    static_cast<qlonglong>(clusteringData->totalNbOfSpikes()) },
                    { QStringLiteral("n_clusters"),  static_cast<int>(clusteringData->clusterIds().size()) },
                    // The child layer is loaded AFTER this (the app commits the hierarchical
                    // session once the view exists), so childData is still null here: say
                    // whether a .clc sibling is there to load.  loadChildClustering writes a
                    // SESSION_CONTEXT line with the counts when it has.
                    { QStringLiteral("hierarchical"), !clcSiblingPath.isEmpty() && QFile::exists(clcSiblingPath) },
                    // What Klusters does by itself after an edit: a reader must not take
                    // these for the curator's actions (they also carry "trigger").
                    { QStringLiteral("auto_realign_after_merge"),  configuration().getAutoRealignAfterMerge() },
                    { QStringLiteral("auto_realign_max_cluster_size"), configuration().getAutoRealignMaxClusterSize() },
                    { QStringLiteral("auto_renumber_after_merge"), configuration().getAutoRenumberAfterMerge() },
                    { QStringLiteral("considered_min_dwell_s"),    consideredMinDwellS },
                    { QStringLiteral("klusters_version"), QApplication::applicationVersion() },
                }
            );
            // Pair the in-memory ring buffer with the user's max-undo
            // preference so every still-undoable action retains a tentative
            // log entry whose status flips on undo/redo.
            curationLogger->setMaxBufferEntries(nbUndo);
            // Where the matrices' columns sit, and what their values are: one SESSION_CONTEXT
            // with the group's channels placed on the probe (from the session's .probe files)
            // and the recording's sampling and gain.
            {
                const probesites::GroupSites sites =
                    probesites::load(parameterFileUrl(), clusteringData->getCurrentChannels());
                const int bits = clusteringData->getResolution();
                const double range = clusteringData->getVoltageRange();
                const double gain  = clusteringData->getAmplification();
                QVariantMap rec{
                    { QStringLiteral("n_samples"),     clusteringData->baseNbSamplesPerWaveform() },
                    { QStringLiteral("peak_index"),    clusteringData->basePeakSampleIndex() - 1 },
                    { QStringLiteral("sample_rate"),   clusteringData->getSamplingRate() },
                    { QStringLiteral("resolution_bits"), bits },
                    { QStringLiteral("voltage_range_v"), range },
                    { QStringLiteral("amplification"), gain },
                };
                if (bits > 0 && gain > 0 && range > 0)
                    rec.insert(QStringLiteral("uv_per_unit"), range / gain / std::ldexp(1.0, bits) * 1e6);
                curationLogger->noteContext({
                    { QStringLiteral("detail"),    QStringLiteral("probe") },
                    { QStringLiteral("parameter_file"), parameterFileUrl() },
                    { QStringLiteral("probe"),     probesites::toVariant(sites) },
                    { QStringLiteral("recording"), rec },
                });
                if (!sites.error.isEmpty())
                    qInfo().noquote() << "[curation log] probe geometry:" << sites.error;
            }
            consideredSel.clear(); recommendedSel.clear(); consideredActed = false;
            consideredSinceMs = QDateTime::currentMSecsSinceEpoch();
        } else {
            curationLogger.reset();
        }
    }

    // Collision rows (.eap rows naming a partner unit) shown as their own unit's spike.  What
    // was held is of the document open before: its rows, its times, its feature values.
    resetCollisionRows();
    refreshCollisionRows();
    // The tree of local PCA spaces of this clustering's curation (formats/pct.md).
    pcaTreeOpen();
    if (!pcaTree.active) qInfo().noquote() << "[pca tree]" << pcaTreeStatus();

    return OK;
}

namespace {
// Local 8-bit file names for the std:: file helpers, and back.
std::string localPath(const QString& p) { return QFile::encodeName(p).toStdString(); }
QString fromLocal(const std::string& p) { return QFile::decodeName(QByteArray::fromStdString(p)); }

// The cluster id of every spike in .res order (Data's feature rows are 1-based).
std::vector<int32_t> labelsInSpikeOrder(const Data& d)
{
    const QVector<dataType> byRow = d.labelByFeatureRow();
    std::vector<int32_t> out;
    out.reserve(byRow.size() > 0 ? static_cast<std::size_t>(byRow.size() - 1) : 0);
    for (qsizetype r = 1; r < byRow.size(); ++r) out.push_back(static_cast<int32_t>(byRow[r]));
    return out;
}
} // namespace

// ── Export at the recording's sampling ───────────────────────────────────────
// A _U session's clustering under its base-rate token: the saved .clu (with its
// .clc/.clp/.cli sidecars) copied to <base>.clu.<basetok>.N.  The base-rate
// .res is the shared one (a realign or nudge in the _U space moves it by whole
// samples, the phase living in the _U space's own column and tick res); the
// base-rate .spk/.fet are that space's files, re-cut at the moved times by the
// realign-from-any-space sync (synced spaces are committed with the save).  So
// after a Save there is nothing to convert: only the ids need a base-rate name.
bool KlustersDoc::exportAtBaseRate(QStringList* written, QString* error)
{
    auto fail = [&](const QString& why) { if (error) *error = why; return false; };
    if (!clusteringData) return fail(tr("No document is open."));
    const int factor = neurosuite::custody::supersampleOf(originMethod.toStdString());
    if (factor <= 1) return fail(tr("The open .clu (%1) is not in a super-sampled space.").arg(originMethod));
    if (isModified()) return fail(tr("Save the session first: the export copies the saved files."));
    const std::string baseTok = neurosuite::custody::baseRateToken(originMethod.toStdString());
    const QString dir = QFileInfo(docUrl).absolutePath();
    const std::string stem = (dir + QDir::separator() + baseName).toStdString();
    const int group = electrodeGroupID.toInt();
    const QString cluOut = QString::fromStdString(neurosuite::custody::methodPath(stem, "clu", baseTok, group));
    if (cluOut == docUrl) return fail(tr("The .clu is already under its base-rate token."));

    struct Pair2 { QString from, to; };
    QList<Pair2> pairs{ {docUrl, cluOut} };
    for (const char* side : {"clc", "clp"}) {
        const QString from = fromLocal(hierarchyfiles::siblingPath(localPath(docUrl), side));
        if (QFileInfo::exists(from))
            pairs.append({from, fromLocal(hierarchyfiles::siblingPath(localPath(cluOut), side))});
    }
    {
        const QString from = fromLocal(unitsidecar::pathFor(localPath(docUrl)));
        if (QFileInfo::exists(from)) pairs.append({from, fromLocal(unitsidecar::pathFor(localPath(cluOut)))});
    }
    std::vector<std::string> targets;
    for (const Pair2& p : pairs) {
        std::string e;
        if (!filecommit::stageCopy(localPath(p.from), localPath(p.to), &e)) {
            filecommit::discardStaged(targets);
            return fail(tr("Could not stage %1:\n%2").arg(p.to, QString::fromStdString(e)));
        }
        targets.push_back(localPath(p.to));
    }
    const QString journal = QFileInfo(cluOut).absolutePath() + QDir::separator() + QStringLiteral(".")
                            + QFileInfo(cluOut).fileName() + QStringLiteral(".commit");
    std::string e;
    if (!filecommit::commitStaged(targets, localPath(journal), &e))
        return fail(tr("The export failed; nothing was written:\n%1").arg(QString::fromStdString(e)));
    if (written) {
        for (const Pair2& p : pairs) *written << p.to;
        // the base-rate files the exported .clu reads, as they stand
        for (const char* type : {"res", "spk", "fet"}) {
            const neurosuite::custody::Resolved r = type == std::string("res")
                ? neurosuite::custody::resolveAny(stem, type, group, baseTok)
                : neurosuite::custody::resolve(stem, type, group, baseTok);
            *written << (QString::fromStdString(r.path) + (r.found ? QString() : tr("  (missing)")));
        }
    }
    return true;
}


void KlustersDoc::updateAutoSavingInterval(int interval){
    savingInterval = interval;
    autoSave = true;
    if (clusteringData) startAutoSaveTimer();
}

void KlustersDoc::startAutoSaveTimer(){
    if (!autoSaveTimer) return;
    autoSaveTimer->start(qMax(1, savingInterval) * 60000);
}

bool KlustersDoc::stopAutoSaving(bool currentDocument){
    if (autoSaveTimer) autoSaveTimer->stop();
    removeRescueFiles();
    if(!currentDocument) autoSave = false;
    return true;
}

QStringList KlustersDoc::rescueFiles() const {
    QStringList out;
    auto rescueOf = [](const QString& path){
        const QFileInfo fi(path);
        return fi.absolutePath() + QDir::separator() + QStringLiteral(".") + fi.fileName()
               + QStringLiteral(".autosave");
    };
    if (!docUrl.isEmpty()) out << rescueOf(docUrl);
    if (isHierarchicalSession()) out << rescueOf(clcSiblingPath);
    return out;
}

void KlustersDoc::removeRescueFiles(){
    for (const QString& f : rescueFiles()) QFile::remove(f);
}

void KlustersDoc::autoSaveTick(){
    // Nothing to protect, or a save is writing the real files right now.
    if (!clusteringData || autoSaveFailed || isSaving() || !isModified()) return;

    // One snapshot of both layers (as a save takes), written as a pair: both
    // staged, then both renamed, so the rescue copies always match each other.
    const QStringList files = rescueFiles();
    std::vector<std::string> targets;
    std::string e;
    const std::vector<int32_t> units = labelsInSpikeOrder(*clusteringData);
    bool ok = hierarchyfiles::stageIdFile(localPath(files.at(0)),
                  hierarchyfiles::distinctCount(units), units, &e);
    if (ok) targets.push_back(localPath(files.at(0)));
    if (ok && files.size() > 1 && childData) {
        const std::vector<int32_t> children = labelsInSpikeOrder(*childData);
        ok = hierarchyfiles::stageIdFile(localPath(files.at(1)),
                                         hierarchyfiles::distinctCount(children), children, &e);
        if (ok) targets.push_back(localPath(files.at(1)));
    }
    // Installed as one commit: a crash between the two renames is completed on
    // the next open (the journal sits beside the rescue copies), so a unit
    // rescue never meets the child rescue of an earlier tick.
    if (ok) ok = filecommit::commitStaged(targets, localPath(files.at(0) + QStringLiteral(".commit")), &e);
    if (ok) return;

    filecommit::discardStaged(targets);
    autoSaveFailed = true;
    if (autoSaveTimer) autoSaveTimer->stop();
    QMessageBox::critical(nullptr,tr("I/O Error !"),tr(
        "In order to protect your work in case of a crash, Klusters periodically saves a hidden copy of the cluster file"
        " in the directory where your files are located (this temporary rescue file is removed when you quit the application).\n"
        "However, it now appears that this rescue file cannot be created:\n%1\n"
        "This feature will thus be disabled for the current session.").arg(QString::fromStdString(e)));
}


bool KlustersDoc::prepareSave(const QString& saveUrl){
    // A finished Save As whose done-event has not been handled yet (a close
    // right after it) still has a sibling move to apply.
    if (savePlan.siblingsMoved) {
        clcSiblingPath = savePlan.clcPath;
        clpSiblingPath = savePlan.clpPath;
    }
    savePlan = SavePlan();
    lastSaveErrorMessage.clear();
    lastSaveWarningMessage.clear();
    if (!clusteringData) {
        lastSaveErrorMessage = tr("No clustering is open.");
        return false;
    }
    const bool isSaveAs = (docUrl != saveUrl);

    SavePlan plan;
    plan.url         = saveUrl;
    plan.dirtySerial = modified.serial();
    plan.parent       = labelsInSpikeOrder(*clusteringData);
    plan.parentCount  = hierarchyfiles::distinctCount(plan.parent);

    // The cluster information goes to the clustering's .cli file, never to the
    // session YAML: the units table there is the record of FINISHED curation,
    // filled on request by ndManager (Actions > Record Curated Units).  Taken
    // here with the ids, so the file always matches the .clu it ships with.
    {
        const neurosuite::custody::Anchor a =
            neurosuite::custody::parseAnchor(QFileInfo(saveUrl).fileName().toStdString());
        const int group = a.ok ? a.group : electrodeGroupID.toInt();
        QMap<int,ClusterUserInformation> info;
        clusteringData->getClusterUserInformation(group, info);
        std::vector<unitsidecar::Row> rows;
        for (auto it = info.cbegin(); it != info.cend(); ++it) {
            const ClusterUserInformation& c = it.value();
            const UnitAnnotation a2 = c.annotation();
            rows.push_back({c.getGroup(), c.getCluster(), a2.structure.toStdString(),
                            a2.type.toStdString(), a2.isolationDistance.toStdString(),
                            a2.quality.toStdString(), a2.notes.toStdString(),
                            a2.region.toStdString(), a2.division.toStdString(),
                            a2.atlas.toStdString(), a2.regionId.toStdString()});
        }
        plan.unitsPath = fromLocal(unitsidecar::pathFor(localPath(saveUrl)));
        plan.unitsText = unitsidecar::format(rows);
        const bool anything = std::any_of(rows.begin(), rows.end(),
                                          [](const unitsidecar::Row& r){ return !r.describesNothing(); });
        // Write when there is something to record, or to clear a file that has some.
        plan.writeUnits = !plan.unitsPath.isEmpty()
            && (anything || QFileInfo::exists(plan.unitsPath)
                || (!isSaveAs && QFileInfo::exists(fromLocal(unitsidecar::pathFor(localPath(docUrl))))));
    }

    // A flat session (no .clc, or a .clc without its .clp) writes the .clu only;
    // an orphan .clc is ignored, as it is on open.
    if (isHierarchicalSession()) {
        plan.clcPath = clcSiblingPath;
        plan.clpPath = clpSiblingPath;
        if (isSaveAs) {
            // The triple shares one anchor, so the new .clc/.clp are named after
            // the new .clu.  Save As used to write the .clu alone and keep the old
            // sibling paths: the new name opened flat, and the next plain Save
            // wrote the new clustering's map into the OLD .clp.
            plan.clcPath = fromLocal(hierarchyfiles::siblingPath(localPath(saveUrl), "clc"));
            plan.clpPath = fromLocal(hierarchyfiles::siblingPath(localPath(saveUrl), "clp"));
            if (plan.clcPath.isEmpty() || plan.clpPath.isEmpty()) {
                lastSaveErrorMessage = tr(
                    "This is a hierarchical session, so Save As also writes its .clc and .clp, "
                    "named after the new cluster file.\n\n\"%1\" has no \".clu.\" in it to name "
                    "them from; choose a name of the same form as \"%2\".")
                    .arg(QFileInfo(saveUrl).fileName(), QFileInfo(docUrl).fileName());
                return false;
            }
            plan.movesSiblings = true;
        }

        if (childData) {
            // The maps drive the child palette; keep them honest while on the GUI
            // thread (the save itself no longer reads them -- see below).
            if (!validateHierarchyMaps("prepareSave")) {
                rebuildHierarchyFromData();
                if (!validateHierarchyMaps("prepareSave/after-rebuild"))
                    qWarning() << "[hierarchy] the rebuild did not settle the maps";
            }
            plan.child      = labelsInSpikeOrder(*childData);
            plan.childCount = hierarchyfiles::distinctCount(plan.child);
            plan.writeClc  = true;
        } else {
            // A hierarchical session whose child layer did not load: the children on
            // disk are the session's children (nothing edited them), so a plain Save
            // leaves the .clc alone and Save As copies it.
            const neurofileio::CluFile clc = neurofileio::readCluBinary(
                localPath(clcSiblingPath), static_cast<int64_t>(plan.parent.size()));
            if (clc.ok) {
                plan.child.assign(clc.ids.begin(), clc.ids.end());
                plan.childCount = clc.nClusters;
                plan.writeClc  = isSaveAs;
            }
        }

        if (plan.child.size() != plan.parent.size() || plan.parent.empty()) {
            lastSaveWarningMessage = tr(
                "The child layer %1 could not be read for this clustering, so its parent map "
                "(.clp) was not rewritten%2.")
                .arg(QFileInfo(clcSiblingPath).fileName(),
                     isSaveAs ? tr(" and the new name has no .clc or .clp: it opens as a "
                                   "flat clustering") : QString());
            plan.writeClc = plan.writeClp = false;
            plan.movesSiblings = false;
        } else {
            // The .clp is the map the per-spike layers imply, taken from this one
            // snapshot -- not childToParent, which the GUI keeps editing while the
            // SaveThread writes.
            const hierarchyfiles::NestingScan scan = hierarchyfiles::scanNesting(plan.parent, plan.child);
            if (!scan.straddlers.empty() && !childData) {
                // Nothing has re-cut the straddling children (the re-cut needs the child
                // layer loaded), so a .clp written now would record an arbitrary
                // owner for each.  Keep the previous map, and carry it on Save As.
                lastSaveWarningMessage = tr(
                    "%n atom(s) of %1 now span more than one unit, and the atom layer is not "
                    "loaded to re-cut them, so the parent map (.clp) was left as it was.  Load "
                    "the hierarchical view, use Hierarchy > Repair Nesting, and save again.",
                    "", static_cast<int>(scan.straddlers.size()))
                    .arg(QFileInfo(clcSiblingPath).fileName());
                if (isSaveAs) {
                    const hierarchyfiles::IdFile old = hierarchyfiles::readIdFile(localPath(clpSiblingPath));
                    if (old.ok) { plan.clp = old.ids; plan.writeClp = true; }
                }
            } else {
                if (!scan.straddlers.empty())
                    lastSaveWarningMessage = tr(
                        "%n atom(s) span more than one unit; the parent map (.clp) records "
                        "each under the first unit it was seen in.  Hierarchy > Repair Nesting "
                        "re-cuts them.", "", static_cast<int>(scan.straddlers.size()));
                plan.clp      = hierarchyfiles::clpFromMap(scan.childToParent);
                plan.writeClp = true;
            }
        }
    }

    // The collision table (the offsets the last rebuild fitted, at the times being saved, and the
    // marks not yet saved) and the template marks: written in the save's own commit, so a save
    // that reports done has written them -- and a close right after it does not lose them.
    {
        QString why;
        const bool marksOnly = !configuration().getCorrectCollisionRows();
        if ((!marksOnly || hasPendingCollisionMarks())
            && !collisionTableToSave(saveUrl, marksOnly, plan.collision, &why)) {
            plan.collision = CollisionSave();
            const QString note = hasPendingCollisionMarks()
                ? tr("The collision marks not yet saved were not written (they are kept until the next save):\n%1").arg(why)
                : tr("The collision offsets were not written:\n%1").arg(why);
            lastSaveWarningMessage = lastSaveWarningMessage.isEmpty() ? note : lastSaveWarningMessage + QStringLiteral("\n\n") + note;
        }
    }
    if (templateMarksSource) {
        const TemplateMarks marks = templateMarksSource(saveUrl);
        if (marks.valid && !marks.path.isEmpty()) {
            plan.templatesPath = marks.path;
            plan.templatesText = marks.text.toStdString();
            std::string current;
            const bool exists = QFileInfo::exists(marks.path);
            if (exists) {
                std::ifstream in(localPath(marks.path), std::ios::binary);
                current.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }
            plan.writeTemplates = !plan.templatesText.empty() && (!exists || current != plan.templatesText);
            plan.removeTemplates = plan.templatesText.empty() && exists;
        }
    }

    // The tree of local PCA spaces: every fit back, then written in the same commit.
    plan.writePcaTree = pcaTreeForSave(saveUrl, plan.pcaTreeFile, plan.pcaTreePath);

    savePlan = std::move(plan);
    savePlan.valid = true;
    return true;
}

void KlustersDoc::finishSave(bool ok, bool afterSaveNow){
    // saveDocument discards what it staged on every failure; this catches a save
    // that stopped in between.
    filecommit::discardStaged(savePlan.staged);
    // A Save As that moved the session moves its siblings with it -- here, on the
    // GUI thread that reads them, rather than on the SaveThread.
    if (savePlan.siblingsMoved) {
        clcSiblingPath = savePlan.clcPath;
        clpSiblingPath = savePlan.clpPath;
    }
    // Read by the app AFTER this (the save-done event decides whether to reopen
    // the session in the adopted space): keep it past the plan's reset.
    lastSaveAdoptedSpace = ok && savePlan.adoptedSpace;
    const QStringList inSave = savePlan.timing;
    if (ok) {
        // Written in the commit: the marks are saved, the offsets hold for the saved times.  A Save
        // As that wrote the new name's .eap has nothing left to carry over.
        applySavedCollisionTable(savePlan.collision);
        if (savePlan.collision.write) eapBeforeSaveAs.clear();
        if (savePlan.removeTemplates) QFile::remove(savePlan.templatesPath);
        if (savePlan.writePcaTree && savePlan.pcaTreePath == pcaTree.path) pcaTree.changed = false;
    }
    savePlan = SavePlan();
    if (ok) {
        // The saved .spk is read through a fresh reader: the corrected collision rows are
        // rebuilt against it once the save has unwound, and written out for other tools.  A
        // save the close asked for runs it now: the document is closed next.
        if (afterSaveNow) runAfterSave(inSave);
        else QTimer::singleShot(0, this, [this, inSave]() { runAfterSave(inSave); });
        unitsInfoModified = false;
        removeRescueFiles();               // the real files now hold what they protected
        // The files on disk now hold these decisions; let the log hold them too,
        // so a crash before close loses only the actions since this save.
        if (curationLogger && curationLogger->isOpen())
            curationLogger->checkpoint();
    } else {
        modified = true;
    }
}

void KlustersDoc::runAfterSave(const QStringList& inSave){
    if (!clusteringData) { emit afterSaveDone(); return; }
    // How long each part took: the save itself (on the SaveThread) and the work here,
    // on the GUI thread, which keeps Klusters busy after "Save file done".
    QStringList after;
    QElapsedTimer phase; phase.start();
    auto timed = [&](const QString& what) { after << QStringLiteral("%1 %2 ms").arg(what).arg(phase.restart()); };
    carryEapToSavedName();                   // a Save As: the membership table follows
    // Fitted on demand: the Save has written the offsets as carried, and fits nothing now either.
    const bool deferred = collisionRowsDeferred();
    if (!collisionFitOnDemand() || collisionRowsOutdated()) {
        refreshCollisionRows();
        timed(QStringLiteral("collision rows rebuilt"));
    }
    // With the preference off the file is left alone: an .spkc written now would say
    // "no row is corrected" of a stage whose .eap names partners.
    const QString path = spkcPathFor(activeFeatureMethod());
    if (configuration().getCorrectCollisionRows() && !path.isEmpty()
        && (collisionRowsActive() > 0 || QFileInfo::exists(path))) {
        QString why;
        if (!writeSpkc(path, &why)) qWarning().noquote() << "[collision rows]" << why;
        timed(QStringLiteral(".spkc"));
    }
    // The partners' spikes of the same rows (formats/spkr.md), brought up to the saved
    // times first.  Like the .spkc: with the preference off the file is left alone.
    const QString residualPath = spkrPathFor(activeFeatureMethod());
    if (deferred) {
        // The partners' spikes are cut for every fitted row and are of the last fit's units: they
        // wait for the Save after the next fit.  A file the times have since left is not read.
        qInfo().noquote() << "[residuals] not written: the collision rows are fitted on demand and were last fitted before"
                             " the edits of this Save (Clusters > Fit Collision Rows Now, then Save)";
    } else if (configuration().getCorrectCollisionRows() && !residualPath.isEmpty()
        && (collisionRowsActive() > 0 || QFileInfo::exists(residualPath))) {
        QString why;
        rebuildResiduals();
        timed(QStringLiteral("residuals rebuilt"));
        if (!writeSpkr(residualPath, &why)) qWarning().noquote() << "[residuals]" << why;
        else {
            timed(QStringLiteral(".spkr"));
            writeFetrFiles();              // the same records in every feature space (formats/fetr.md)
            timed(QStringLiteral(".fetr in every feature space"));
            if (residualsOn) pushResiduals();
        }
    }
    QString summary = QStringLiteral("Save: %1").arg(inSave.join(QStringLiteral(", ")));
    if (!after.isEmpty()) summary += QStringLiteral("; then %1").arg(after.join(QStringLiteral(", ")));
    emit saveTimed(summary);                 // the application writes the [save] line (with its own work after)
    emit afterSaveDone();                    // ... and lets the curator edit again
}

bool KlustersDoc::stageIdTarget(const QString& path, int32_t header, const std::vector<int32_t>& ids,
                                bool force, std::vector<std::string>& targets, QString* error){
    const std::string p = localPath(path);
    // Already on disk: the ids are compared, not the count header (other writers
    // put other things there and every reader ignores it).
    if (!force) {
        const hierarchyfiles::IdFile onDisk = hierarchyfiles::readIdFile(p);
        if (onDisk.ok && onDisk.ids == ids) return true;
    }
    std::string e;
    if (!hierarchyfiles::stageIdFile(p, header, ids, &e)) {
        *error = QString::fromStdString(e);
        return false;
    }
    targets.push_back(p);
    return true;
}

int KlustersDoc::saveDocument(const QString& saveUrl, const char *format /*=0*/){
    Q_UNUSED(format);

    // patch63 — clear any stale error from a previous save attempt.  (The
    // warnings belong to the snapshot and were reset by prepareSave.)
    lastSaveErrorMessage.clear();

    // Determine whether this is a Save (same URL) or SaveAs (new URL).
    const bool isSaveAs = (docUrl != saveUrl);

    // Save As re-resolves and moves the .clu space's .spk/.res/.fet; with another
    // method's space loaded it would re-seed the readers under the wrong
    // features.  Plain Save is fine: it writes only the .clu space's files.
    if (isSaveAs && isBorrowedSpace()) {
        lastSaveErrorMessage = tr("Switch back to the %1 feature space before Save As.")
                               .arg(originMethod);
        return SAVE_ERROR;
    }
    // Save As re-resolves the .spk/.res/.fet at the new name: the group's shared files, which do
    // not hold the rows a stage added.
    if (isSaveAs && stageHasOwnRows()) {
        lastSaveErrorMessage = tr("This stage holds rows of its own (Add Residual Spikes or a decollide), which "
                                  "Save As cannot carry to another name.  Use Save.");
        return SAVE_ERROR;
    }

    // What is written was captured on the GUI thread by prepareSave().  A caller
    // on the GUI thread that skipped it gets one here; the SaveThread cannot take
    // one (the snapshot reads state only the GUI thread may touch).
    if (!savePlan.valid || savePlan.url != saveUrl) {
        if (QThread::currentThread() != thread() || !prepareSave(saveUrl)) {
            if (lastSaveErrorMessage.isEmpty())
                lastSaveErrorMessage = tr("Internal error: the save was started without its "
                                          "snapshot (KlustersDoc::prepareSave).");
            return SAVE_ERROR;
        }
    }

    // Optional (Refinement preferences): rebuild the current group's .spk from the
    // raw .fil at every spike's current timestamp before committing, so the .spk
    // stays consistent with the .res/.fet (e.g. after nudging / realigning).  Off
    // by default.  Writes the reader's .spk -- the pending copy when a pending set
    // is live, which the commit below then installs as the original.  (Without a
    // pending set it rewrites the real .spk directly, outside the commit.)  Plain
    // Save only and non-fatal: on failure the existing .spk is left in place and
    // the save proceeds.
    QElapsedTimer phase; phase.start();
    auto timed = [&](const QString& what) {
        savePlan.timing << QStringLiteral("%1 %2 ms").arg(what).arg(phase.restart());
    };
    if (!isSaveAs && clusteringData
        && configuration().getReextractSpikesOnSave()) {
        QString reLog;
        // Always the .clu space's own .spk (its pending copy when one is live),
        // never a borrowed space's file the reader may be pointing at.
        const QString reTarget = isBorrowedSpace()
            ? (QFileInfo::exists(pendingSpkPath) ? pendingSpkPath : origSpkPath)
            : clusteringData->getSpkFileName();
        const bool reOk = reextractAllSpikesFromFil(reTarget, reLog);
        // The re-extract installs the rebuilt .spk with rename(): a NEW inode.
        // Rebind each layer to it by installing a FRESH reader and
        // republishing (epoch-snapshot step 2) — invalidating the shared
        // reader would also redirect any older epoch a job still holds,
        // which must keep reading its own pinned file version instead.
        // Rebind whenever the reader reads the file just rebuilt — the .clu
        // space, or a borrowed space sharing its waveforms (a _D lag space).
        if (clusteringData->getSpkFileName() == reTarget) {
            clusteringData->reopenSpkReader();
            if (childData) childData->reopenSpkReader();
        }
        qWarning().noquote()
            << "[saveDocument]" << (reOk ? "re-extract:" : "re-extract FAILED:")
            << reLog;
        timed(QStringLiteral("re-extract of every spike (Preferences: re-extract on save)"));
    }

    // ── where the session goes (Save As), worked out before anything moves ──
    QString newBaseName = baseName, newGroup = electrodeGroupID, newParameterFile = parameterFile;
    QString saMethod = QStringLiteral("standard");   // method parsed from a SaveAs target
    QString spkTarget = origSpkPath, resTarget = origResPath, fetTarget = origFetPath;
    if(isSaveAs){
        QFileInfo docUrlFileInfo(saveUrl);
        QString fileName = docUrlFileInfo.fileName();
        const QStringList fileParts = fileName.split(".", Qt::SkipEmptyParts);

        // Parse the SaveAs target through the shared custody policy -- the same
        // <base>.<type>[.<method>].<grp>[.<suffix>] parser as openDocument, so a
        // tagged path (foo.clu.stderiv.8, foo.clu.standard.8.stack, or a .clc
        // child) updates the base name, group and method.
        const neurosuite::custody::Anchor anchor =
            neurosuite::custody::parseAnchor(fileName.toStdString());
        if (anchor.ok) {
            newBaseName = QString::fromStdString(anchor.base);
            if (!anchor.method.empty())
                saMethod = QString::fromStdString(anchor.method);
            newGroup = QString::number(anchor.group);
        } else {
            // Legacy fallback (unrecognised filename) — preserves old behaviour
            // so callers that don't pass a tagged form still work.
            newBaseName = fileParts.first();
            if(fileParts.count() > 2)  {
                for(qsizetype i = 1;i < fileParts.count()-2; ++i){
                    newBaseName += "." + fileParts.at(i);
                }
            }
            if(fileParts.count() < 3)
                newGroup.clear();
            else
                newGroup = fileParts.at(fileParts.count()-1);
        }

        // The session YAML of the new .clu: beside it in a flat session, in the session
        // directory when the target is in a units group directory (databank.hpp).
        const neurosuite::databank::Session target =
            neurosuite::databank::locateSession(QFile::encodeName(docUrlFileInfo.absoluteFilePath()).toStdString());
        newParameterFile = QString::fromStdString(target.dir) + QDir::separator() + newBaseName + ".yaml";
        // Re-resolve the waveform triple at the new location, pinned to the
        // method parsed from the SaveAs target (chain-of-custody).
        const QString newBase = docUrlFileInfo.absolutePath() + QDir::separator() + newBaseName;
        spkTarget = resolveFeature(newBase, "spk", newGroup, saMethod);
        resTarget = resolveFeatureAny(newBase, "res", newGroup, saMethod);
        fetTarget = resolveFeature(newBase, "fet", newGroup, saMethod);
    }
    const QString cluTarget = isSaveAs ? saveUrl : docUrl;

    // ── Save As that ADOPTS an existing space ───────────────────────────────
    // The target names another method whose .spk and .fet already exist as a
    // space of their own (a super-sampled space, say): the .clu moves into that
    // space and its files stay -- the origin's pending copies are NOT written
    // over them (they are another geometry).  Only when nothing is pending in
    // the origin space: a realign or nudge not yet saved belongs to the origin's
    // files, so Save first.
    bool adoptsSpace = false;
    if (isSaveAs && saMethod != originMethod && !pendingCluPath.isEmpty()
        && QFileInfo::exists(fetTarget) && QFileInfo::exists(spkTarget)
        && fetTarget != origFetPath && spkTarget != origSpkPath) {
        bool clean = true;
        for (const auto& pr : { std::make_pair(pendingSpkPath, origSpkPath), std::make_pair(pendingResPath, origResPath),
                                std::make_pair(pendingFetPath, origFetPath) }) {
            if (!QFile::exists(pr.first) || !QFile::exists(pr.second)) continue;
            filecommit::SyncStamp stamp = syncStamps.value(pr.first);
            if (!filecommit::atParity(QFile::encodeName(pr.first).toStdString(),
                                      QFile::encodeName(pr.second).toStdString(), stamp)) { clean = false; break; }
        }
        // ... nor in the TARGET space: a realign or nudge made in it (realign
        // runs in the shown space) sits in its synced working copy until saved.
        for (const QString& committed : { spkTarget, fetTarget }) {
            const QString work = syncedPending.value(committed);
            if (work.isEmpty() || !QFile::exists(work)) continue;
            filecommit::SyncStamp stamp = syncStamps.value(work);
            if (!filecommit::atParity(QFile::encodeName(work).toStdString(),
                                      QFile::encodeName(committed).toStdString(), stamp)) { clean = false; break; }
        }
        if (!clean) {
            lastSaveErrorMessage = tr("Save As into the %1 space: the %2 or the %1 space has an unsaved realignment "
                                      "or nudge.  Save first, then Save As.").arg(saMethod, originMethod);
            return SAVE_ERROR;
        }
        adoptsSpace = true;
    }

    // ── phase 1: stage every file that is not already at parity ─────────────
    // Each new file is written completely next to its target ("<target>.saving")
    // and flushed; no target is touched.  A file whose content is already what
    // the save would write is not staged at all: an unchanged .spk is not copied
    // (filecommit::atParity), an unchanged .clu/.clc/.clp is not rewritten.
    std::vector<std::string>& targets = savePlan.staged;
    targets.clear();
    auto abandon = [&](const QString& why, int code){
        filecommit::discardStaged(targets);
        targets.clear();
        lastSaveErrorMessage = why;
        return code;
    };
    QString err;

    // .clu.  Save As always writes the new name.
    if (!stageIdTarget(cluTarget, savePlan.parentCount, savePlan.parent, isSaveAs, targets, &err))
        return abandon(QString(
            "Cannot write the cluster file:\n%1\n\n%2\n\n"
            "Likely causes:\n"
            "  • File owned by a different user (common after running\n"
            "    process_drifttracker / KiloKlustaKwik as another uid,\n"
            "    e.g. via sudo or a build account)\n"
            "  • Parent directory not writable by the user running Klusters\n"
            "  • File or its directory marked immutable (chattr +i)\n"
            "  • Filesystem mounted read-only or out of space").arg(cluTarget, err), OPEN_ERROR);

    // .clc / .clp.
    if (savePlan.writeClc
        && !stageIdTarget(savePlan.clcPath, savePlan.childCount, savePlan.child, isSaveAs, targets, &err))
        return abandon(tr("Could not write the child layer (.clc); nothing was saved:\n%1").arg(err),
                       SAVE_ERROR);
    if (savePlan.writeClp
        && !stageIdTarget(savePlan.clpPath, static_cast<int32_t>(savePlan.clp.size()), savePlan.clp,
                          isSaveAs, targets, &err))
        return abandon(tr("Could not write the parent map (.clp); nothing was saved:\n%1").arg(err),
                       SAVE_ERROR);

    // .spk/.res/.fet of the .clu space and the synced feature spaces (not when
    // the .clu adopts an existing space: its files stay as they are).
    bool waveformsStaged = false;
    if (!adoptsSpace
        && !stagePendingFiles(spkTarget, resTarget, fetTarget, targets, waveformsStaged, &err))
        return abandon(err, SAVE_ERROR);

    // The super-sampled .res of every _U space (<base>.res.<tok>_U<f>.N, ticks =
    // time x factor + phase): rewritten from the space's times and phase column
    // in the same transaction, so it never disagrees with the shared base-rate
    // .res and the phase column it is derived from -- the .clu's own space from
    // the loaded (or held) table, every other _U space whose working copy this
    // session synced or followed from that copy.  Not on a Save As into another
    // token (that space's own res is its own business).
    if (!adoptsSpace && (!isSaveAs || saMethod == originMethod)) {
        QSet<int> factorsDone;
        for (const FeatureSpace& s : availableFeatureSpaces()) {
            const int factor = neurosuite::custody::supersampleOf(s.method.toStdString());
            if (!s.usable || factor <= 1 || factorsDone.contains(factor)) continue;
            if (s.method != originMethod && !s.synced) continue;    // its files were not touched
            factorsDone.insert(factor);                             // ONE tick .res per factor
            const QString tickRes = supersampledResPath(factor);
            const std::vector<int64_t> ticks = supersampledTicks(factor);
            if (tickRes.isEmpty() || ticks.empty()) continue;
            const std::string target = localPath(tickRes);
            const std::string st = filecommit::staged(target);
            std::string fe;
            if (!neurofileio::writeResBinary(st, ticks) || !filecommit::flushFile(st, &fe)) {
                QFile::remove(QString::fromStdString(st));
                return abandon(tr("Could not write the super-sampled spike times; nothing was saved:\n%1")
                                   .arg(tickRes), SAVE_ERROR);
            }
            targets.push_back(target);
        }
    }

    // Cluster information: the clustering's .cli file (never the session
    // YAML -- see prepareSave), staged like the rest, left alone when unchanged.
    if (savePlan.writeUnits) {
        const std::string target = localPath(savePlan.unitsPath);
        std::string current;
        {
            std::ifstream in(target, std::ios::binary);
            if (in) current.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        if (isSaveAs || current != savePlan.unitsText) {
            const std::string st = filecommit::staged(target);
            std::string fe;
            bool ok;
            {
                std::ofstream out(st, std::ios::binary | std::ios::trunc);
                out << savePlan.unitsText;
                out.close();
                ok = static_cast<bool>(out);
            }
            if (!ok || !filecommit::flushFile(st, &fe)) {
                QFile::remove(QString::fromStdString(st));
                return abandon(tr("Could not write the cluster information file; nothing was "
                                  "saved:\n%1").arg(savePlan.unitsPath), CREATION_ERROR);
            }
            targets.push_back(target);
        }
    }

    // The collision table (.eap, and the .tcl of the classes the marks made) and the template
    // marks: of the snapshot, installed with the ids and the times they hold for.
    if (savePlan.collision.write) {
        const CollisionSave& c = savePlan.collision;
        std::string fe;
        const std::string st = filecommit::staged(c.eapTarget);
        if (!neurofileio::writeEap(st, c.eap.nSpikes, c.eap.nClasses, c.eap.group, c.eap.flags, c.eap.cells)
            || !filecommit::flushFile(st, &fe)) {
            QFile::remove(QString::fromStdString(st));
            return abandon(tr("Could not write the collision table; nothing was saved:\n%1")
                               .arg(QString::fromStdString(c.eapTarget)), SAVE_ERROR);
        }
        targets.push_back(c.eapTarget);
        if (c.writeTcl) {
            const std::string tst = filecommit::staged(c.tclTarget);
            if (!neurofileio::writeTcl(tst, c.tcl) || !filecommit::flushFile(tst, &fe)) {
                QFile::remove(QString::fromStdString(tst));
                return abandon(tr("Could not write the class registry; nothing was saved:\n%1")
                                   .arg(QString::fromStdString(c.tclTarget)), SAVE_ERROR);
            }
            targets.push_back(c.tclTarget);
        }
    }
    if (savePlan.writeTemplates) {
        const std::string target = localPath(savePlan.templatesPath);
        const std::string st = filecommit::staged(target);
        std::string fe;
        bool ok;
        {
            std::ofstream out(st, std::ios::binary | std::ios::trunc);
            out << savePlan.templatesText;
            out.close();
            ok = static_cast<bool>(out);
        }
        if (!ok || !filecommit::flushFile(st, &fe)) {
            QFile::remove(QString::fromStdString(st));
            return abandon(tr("Could not write the template marks; nothing was saved:\n%1")
                               .arg(savePlan.templatesPath), SAVE_ERROR);
        }
        targets.push_back(target);
    }

    if (savePlan.writePcaTree) {
        const std::string target = localPath(savePlan.pcaTreePath);
        const std::string st = filecommit::staged(target);
        std::string fe;
        if (!neurosuite::pcatree::write(st, savePlan.pcaTreeFile, &fe) || !filecommit::flushFile(st, &fe)) {
            QFile::remove(QString::fromStdString(st));
            return abandon(tr("Could not write the tree of local PCA spaces; nothing was saved:\n%1\n%2")
                               .arg(savePlan.pcaTreePath, QString::fromStdString(fe)), SAVE_ERROR);
        }
        targets.push_back(target);
    }

    // A stage that keeps only the rows it added: what was staged for a merged file is split into
    // the stage's added rows and the shared rows (written when one changed: a realign), so the
    // three install together.
    {
        QString splitError;
        if (!stageAddedRowsSplit(targets, &splitError)) return abandon(splitError, SAVE_ERROR);
    }
    timed(QStringLiteral("write %1 file(s)").arg(targets.size()));

    // ── phase 2: install them all, or none ──────────────────────────────────
    // The journal sits next to the .clu it commits; openDocument() finishes a
    // commit a crash interrupted.
    auto journalOf = [](const QString& clu){
        const QFileInfo fi(clu);
        return fi.absolutePath() + QDir::separator() + QStringLiteral(".") + fi.fileName()
               + QStringLiteral(".commit");
    };
    // A Save As writes the journal beside the old .clu as well: its .spk/.res/
    // .fet/.yaml may be the same files, and reopening either name must finish
    // an interrupted commit.
    std::vector<std::string> journals = { localPath(journalOf(cluTarget)) };
    if (isSaveAs) journals.push_back(localPath(journalOf(docUrl)));
    {
        std::string e;
        // The .clc/.clp keep their previous version as .bak, as they always have.
        std::vector<std::string> keepBak;
        if (savePlan.writeClc) keepBak.push_back(localPath(savePlan.clcPath));
        if (savePlan.writeClp) keepBak.push_back(localPath(savePlan.clpPath));
        if (!filecommit::commitStaged(targets, journals, &e, keepBak)) {
            targets.clear();
            lastSaveErrorMessage = tr("The save could not replace its files, so none of them was "
                                      "replaced -- the files on disk are as they were before the "
                                      "save:\n%1").arg(QString::fromStdString(e));
            return SAVE_ERROR;
        }
        targets.clear();
    }
    timed(QStringLiteral("install"));

    // ── the session follows the files ───────────────────────────────────────
    if (isSaveAs) {
        eapBeforeSaveAs  = stageEapPath();           // read under the old name: it goes with the session
        docUrl           = saveUrl;
        baseName         = newBaseName;
        electrodeGroupID = newGroup;
        parameterFile    = newParameterFile;
        sessionPlace     = neurosuite::databank::locateSession(QFile::encodeName(saveUrl).toStdString());
        origSpkPath      = spkTarget;
        origResPath      = resTarget;
        origFetPath      = fetTarget;
        // Synced working copies belong to the old location's spaces; Save As
        // does not carry them.  startSave dropped them on the GUI thread; this
        // covers any other caller and is a no-op otherwise.
        if (!syncedPending.isEmpty()) discardSyncedFeatureSpaces();
        // Applied by finishSave() on the GUI thread.
        savePlan.siblingsMoved = savePlan.movesSiblings;
        savePlan.adoptedSpace  = adoptsSpace;
    }
    // The pending .clu is the session's scratch copy of the ids (read when the
    // child layer loads); keep it equal to what was just saved.
    if (!pendingCluPath.isEmpty() && !isSaveAs) {
        std::vector<std::string> scratch;
        QString ignored;
        if (stageIdTarget(pendingCluPath, savePlan.parentCount, savePlan.parent, false, scratch, &ignored)
            && !scratch.empty()) {
            std::string e;
            hierarchyfiles::installStaged(scratch.front(), false, &e);
        }
    }
    renewPendingAfterCommit(waveformsStaged || isSaveAs);
    timed(waveformsStaged || isSaveAs ? QStringLiteral("working copies renewed (waveforms)")
                                      : QStringLiteral("working copies renewed"));

    // Save As may name another method (saMethod): the .clu now belongs to it,
    // and its pending copies were re-seeded by renewPendingAfterCommit.  Only
    // reachable from the .clu's own space (Save As is refused while borrowed).
    if (isSaveAs) {
        originMethod  = saMethod;
        activeMethod  = saMethod;
        activeFetPath = QFileInfo::exists(pendingFetPath) ? pendingFetPath : origFetPath;
        activeSpkPath = QFileInfo::exists(pendingSpkPath) ? pendingSpkPath : origSpkPath;
    }

    // Clean only if nothing was edited after the snapshot (the GUI is locked
    // during a save, so this is the belt to that brace).
    modified.clearIfUnchanged(savePlan.dirtySerial);
    return OK;
}

bool KlustersDoc::differsFromDisk(){
    if (!clusteringData || docUrl.isEmpty()) return false;
    if (unitsInfoModified || !pendingRealign.empty() || hasPendingCollisionMarks()) return true;
    if (templateMarksSource) {
        const TemplateMarks marks = templateMarksSource(docUrl);
        if (marks.valid && !marks.path.isEmpty()) {
            std::string current;
            const bool exists = QFileInfo::exists(marks.path);
            if (exists) {
                std::ifstream in(localPath(marks.path), std::ios::binary);
                current.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }
            if (marks.text.isEmpty() ? exists : (!exists || current != marks.text.toStdString())) return true;
        }
    }

    auto idsDiffer = [](const QString& path, const std::vector<int32_t>& ids){
        const std::string p = localPath(path);
        const hierarchyfiles::IdFile f = hierarchyfiles::readIdFile(p);
        return !f.ok || f.ids != ids;
    };
    if (idsDiffer(docUrl, labelsInSpikeOrder(*clusteringData))) return true;
    if (isHierarchicalSession() && childData
        && idsDiffer(clcSiblingPath, labelsInSpikeOrder(*childData)))
        return true;

    // The working copies: only a realign, nudge or sync changes them.
    if (!pendingCluPath.isEmpty()) {
        const QList<QPair<QString, QString>> pairs = {
            {pendingSpkPath, origSpkPath}, {pendingResPath, origResPath}, {pendingFetPath, origFetPath}};
        for (const auto& pr : pairs)
            if (!pr.first.isEmpty()
                && !filecommit::atParity(localPath(pr.first), localPath(pr.second), syncStamps[pr.first]))
                return true;
        for (auto it = syncedPending.constBegin(); it != syncedPending.constEnd(); ++it)
            if (!filecommit::atParity(localPath(it.value()), localPath(it.key()), syncStamps[it.value()]))
                return true;
    }
    return false;
}

bool KlustersDoc::rowsMovedSinceSave() const {
    if (!clusteringData || docUrl.isEmpty()) return false;
    if (!pendingRealign.empty()) return true;
    if (pendingCluPath.isEmpty()) return false;
    const QList<QPair<QString, QString>> pairs = {
        {pendingSpkPath, origSpkPath}, {pendingResPath, origResPath}, {pendingFetPath, origFetPath}};
    for (const auto& pr : pairs) {
        if (pr.first.isEmpty()) continue;
        filecommit::SyncStamp stamp = syncStamps.value(pr.first);
        if (!filecommit::atParity(localPath(pr.first), localPath(pr.second), stamp)) return true;
    }
    return false;
}


bool KlustersDoc::canCloseView(){
    bool returnValue = false;
    // Ask only when there is something to lose: an edit that was undone, or a
    // realign rejected, leaves the document "modified" with nothing different
    // from the files.
    if(isModified() && !differsFromDisk())
        modified = false;
    // Add Residual Spikes' working stage: its rows are not in the stage until saved, edited or not.
    const bool stageToKeep = inWorkingStage() && !working.answered;
    if(isModified() || stageToKeep){
        QString saveURL;
        const QString question = stageToKeep && working.fold
            ? tr("The spikes %1 added are not saved: the session's files are unchanged until you save.\n"
                 "Save them into its .res, .spk, .fet and .clu?  (No drops them; a backup is in %2.)")
                  .arg(working.foldBy, working.backup)
            : stageToKeep
            ? tr("The residual spikes added are not saved: stage \"%1\" is unchanged until you save.\n"
                 "Save them into \"%1\"?  (No drops them.)").arg(working.target)
            : tr("The current file has been modified.\n"
                 "Do you want to save it?");
        const auto answer = QMessageBox::question(nullptr, url(), question, QMessageBox::Yes|QMessageBox::No|QMessageBox::Cancel,
                                                  QMessageBox::Yes);
        if (stageToKeep && answer != QMessageBox::Yes && answer != QMessageBox::No) return false;
        if (stageToKeep) { working.answered = true; working.saved = (answer == QMessageBox::Yes); }
        if (answer == QMessageBox::Yes && !isModified()) return true;    // the stage's files are saved already
        switch(answer)
        {
        case QMessageBox::Yes:
            saveURL=url();
            int saveStatus;
            QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
            saveStatus = prepareSave(saveURL) ? saveDocument(saveURL) : SAVE_ERROR;
            finishSave(saveStatus == OK, /*afterSaveNow*/ true);    // the document is closed next
            QApplication::restoreOverrideCursor();
            if(saveStatus != OK){
                switch(QMessageBox::question(nullptr, tr("I/O Error !"),
                                             tr("Could not save the current document:\n%1\n\n"
                                                "Close anyway ?").arg(lastSaveError()),
                                             QMessageBox::No|QMessageBox::Yes))
                {
                case QMessageBox::Yes:
                    returnValue = true;
                    modified = false;
                    break;
                case QMessageBox::No:
                    returnValue = false;
                    if (stageToKeep) working.answered = false;   // asked again at the next close
                    break;
                default:
                    break;
                }
            }
            else{
                returnValue = true;
                modified = false;
            }
            break;
        case QMessageBox::No:
            returnValue = true;
            modified = false;
            break;
        case QMessageBox::Cancel:
            returnValue = false;
            break;
        default:
            returnValue = false;
            break;
        }
    }
    else
        returnValue = true;

    return returnValue;
}

QString KlustersDoc::documentName() const{
    QFileInfo docUrlFileInfo(docUrl);
    return docUrlFileInfo.absolutePath() + QDir::separator() + baseName + "-" + electrodeGroupID;
}

QString KlustersDoc::documentBaseName() const{
    return baseName;
}

QString KlustersDoc::documentDirectory() const {
    QFileInfo docUrlFileInfo(docUrl);
    return docUrlFileInfo.absolutePath();
}

QString KlustersDoc::sessionDirectory() const {
    return sessionPlace.dir.empty() ? documentDirectory() : QString::fromStdString(sessionPlace.dir);
}

QString KlustersDoc::sessionBase() const {
    return sessionDirectory() + QLatin1Char('/') + baseName;
}

QString KlustersDoc::parameterBase() const {
    // rat01-es1.* are session rat01 cleaned (ndm_lineage): its parameters are rat01.yaml, which
    // rat01-es1.yaml at most links to (and need not exist).  databank::locateSession knows it.
    return sessionPlace.paramName.empty() ? sessionBase()
                                          : sessionDirectory() + QLatin1Char('/') + QString::fromStdString(sessionPlace.paramName);
}

void KlustersDoc::loadUnitsFile(){
    if (!clusteringData) return;
    const std::string path = unitsidecar::pathFor(localPath(docUrl));
    if (path.empty()) return;
    std::ifstream in(path, std::ios::binary);
    if (!in) return;                                   // none yet: the YAML's values stand
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<unitsidecar::Row> rows;
    std::string err;
    if (!unitsidecar::parse(text, rows, &err)) {
        QApplication::restoreOverrideCursor();
        QMessageBox::warning(nullptr, tr("Cluster information"),
            tr("%1 could not be read (%2), so the cluster information shown is the session's.")
                .arg(QFile::decodeName(QByteArray::fromStdString(path)), QString::fromStdString(err)));
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        return;
    }
    // The file is the clustering's own record: every cluster takes what it says,
    // and a cluster it does not list has none.
    QMap<int, unitsidecar::Row> byCluster;
    for (const auto& r : rows) byCluster.insert(r.cluster, r);
    for (dataType id : clusteringData->clusterIds()) {
        const int c = static_cast<int>(id);
        if (c == 0 || c == 1) continue;
        const unitsidecar::Row r = byCluster.value(c);
        UnitAnnotation a;
        a.structure = QString::fromStdString(r.structure);
        a.type = QString::fromStdString(r.type);
        a.isolationDistance = QString::fromStdString(r.isolationDistance);
        a.quality = QString::fromStdString(r.quality);
        a.notes = QString::fromStdString(r.notes);
        a.region = QString::fromStdString(r.region);
        a.division = QString::fromStdString(r.division);
        a.atlas = QString::fromStdString(r.atlas);
        a.regionId = QString::fromStdString(r.regionId);
        clusteringData->setUserClusterAnnotation(c, a);
    }
}
