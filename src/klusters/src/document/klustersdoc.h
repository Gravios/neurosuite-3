/***************************************************************************
                          klustersdoc.h  -  description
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

#ifndef KLUSTERSDOC_H
#define KLUSTERSDOC_H

#include "itemcolors.h"

//include files for the application
#include "data.h"
#include "undohistory.h"
#include "tracesprovider.h"
#include <klustersshared/channelcolors.h>
#include "clustersprovider.h"
#include "curationlogger.h"
#include <neurosuite/core/watershed2d.hpp>
#include "dirtyflag.h"
#include "filecommit.h"


// include files for QT
#include <QObject>
class QThreadPool;
class QTextStream;
#include <QVector>
#include <QString>
#include <QStringList>
#include <QPoint>
#include <QFileInfo>
#include <functional>
#include <neurosuite/core/custody.hpp>        // header-only method-token policy
#include <neurosuite/core/addedrows.hpp>      // header-only: a stage that keeps only the rows it added
#include <neurosuite/core/pcatree.hpp>        // header-only: the tree of local PCA spaces of a curation
#include <neurosuite/core/databank.hpp>       // header-only databank layout (which directory a file is in)
#include <neurosuite/core/neurofileio.h>  // EapFile / TclRegistry: held by a save's collision table (CollisionSave)
#include <neurosuite/core/pca_projection.hpp>  // header-only PcaBasis/loadPca/pcaProjectionEnergy
#include <neurosuite/core/stderiv_transform.hpp> // header-only spatialOrder/applyStderivTransform
#include <neurosuite/core/spike_extract.hpp>     // header-only SpikeWindowSpec (re-extract / follow)


#include <QList>
#include <QSet>
#include <QMap>
#include <QHash>
#include <QMutex>
#include <QDateTime>
#include <QFile>
#include <QEvent>
#include <QDebug>
#include <QTextStream>
#include <vector>
#include <cstdint>
#include <memory>
#include <atomic>




// forward declaration
class KlustersView;
class KlustersApp;
class QTimer;
class ClusterPalette;
/**
  * The KlustersDoc class provides a document object that can be used in conjunction with the classes
  * KlustersApp and KlustersView to create a document-view model for MDI (Multiple Document Interface)
  * based on KApplication and KDockMainWindow as main classes.
  * Thereby, the document object is created by the KlustersApp instance and contains
  * the document structure with the according methods for manipulating the document
  * data by KlustersView objects. Also, KlustersDoc contains the methods for serialization of the document data
  * from and to files.
  * @author Lynn Hazan
  */
class KlustersDoc : public QObject
{
    Q_OBJECT

    friend class KlustersView;

public:

    /**Information retun after a call to openFile/saveDocument/createFeatureFile*/
    enum OpenSaveCreateReturnMessage {OK=0,OPEN_ERROR=1,DOWNLOAD_ERROR=3,INCORRECT_FILE=4,SAVE_ERROR=5,
                                      UPLOAD_ERROR=6,INCORRECT_CONTENT=7,CREATION_ERROR=8,SPK_DOWNLOAD_ERROR=9,FET_DOWNLOAD_ERROR=10,
                                      PAR_DOWNLOAD_ERROR=11,PARX_DOWNLOAD_ERROR=12,NOT_WRITABLE=14,PARSE_ERROR=15};
    
    /** Constructs a document.
    * @param parent the parent QWidget.
    * @param clusterPalette a reference to the cluster Palette.
    * @param autoSave boolean indicating if a crash and recovery save should be performed.
    * @param savingInterval initial time interval between 2 crash and recovery saves.
     */
    KlustersDoc(QWidget* parent,ClusterPalette& clusterPalette,bool autoSave,int savingInterval);
    /** Destructor for the fileclass of the application */
    ~KlustersDoc();

    /** Adds a view to the document which represents the document contents. Usually this is your main view. */
    void addView(KlustersView* view);
    /** Removes a view from the list of currently connected views. */
    void removeView(KlustersView* view);
    
    /** Convenience: cast `parent` to KlustersApp.  Constructed always with
     *  a KlustersApp parent (see ctor in klusters.cpp), so the cast is
     *  unconditional.  Folds 16 occurrences of
     *  `static_cast<KlustersApp*>(parent)->...` across this file. */
    KlustersApp* app() const { return reinterpret_cast<KlustersApp*>(parent); }
    
    /** This method gets called when the user is about to close the last view. If the document is
    * modified, the user gets asked if he wants to save the document.
    */
    bool canCloseView();
    /** Sets the modified flag for the document after a modifying action on a view connected to the document.*/
    void setModified(bool m = true){ modified=m; }
    /** Returns if the document is modified or not. Use this to determine if your document needs saving by the user on closing.*/
    bool isModified(){ return static_cast<bool>(modified); }

    /** Add Residual Spikes' working stage (KlustersApp, klusters_workingstage.cpp): the open .clu
     *  is @c workClu, a stage (@c work) written with the rows added; Save turns it into the stage
     *  @c target, and closing without saving drops it.  canCloseView asks about it even when
     *  nothing was edited since; @c answered: asked already (or not to be asked), @c saved
     *  whether the rows are to be kept.  closeDocument leaves it: the app finishes it after. */
    struct WorkingStage {
        QString workClu, work, target;
        bool saved = false;
        bool answered = false;
        /** Template Pursuit's: Save puts the rows into the open stage's own files -- the group's
         *  .res, .spk and .fet get them (KlustersApp::finishWorkingStage) -- rather than into a
         *  stage beside it.  @c foldBy names what added them; @c backup is the folder the files
         *  were copied to before the first of them was added. */
        bool fold = false;
        QString foldBy, backup;
    };
    const WorkingStage& workingStage() const { return working; }
    bool inWorkingStage() const { return !working.work.isEmpty(); }
    void setWorkingStage(const QString& workClu, const QString& work, const QString& target)
    { working = WorkingStage{workClu, work, target, false, false, false, QString(), QString()}; }
    /** Save puts the working stage's rows into the open stage's own files (see WorkingStage::fold). */
    void foldWorkingStageOnSave(const QString& by, const QString& backup)
    { working.fold = true; working.foldBy = by; working.backup = backup; }
    bool workingStageFolds() const { return inWorkingStage() && working.fold; }
    /** Saved: the next close keeps the rows, without asking. */
    void markWorkingStageSaved() { working.saved = true; working.answered = true; }
    /** Replaced by another working stage (a second Add): the next close drops it, without asking. */
    void dropWorkingStageOnClose() { working.saved = false; working.answered = true; }
    void clearWorkingStage() { working = WorkingStage(); }
    /** The next openDocument makes no working copies (.pending) of the .spk, .res, .fet and .clu:
     *  the files opened are themselves disposable (Add Residual Spikes' working stage, written a
     *  moment before).  The session then reads and saves them directly, and a realign or nudge
     *  makes the copies when it first needs them (prepareShownSpaceForRealign). */
    void openNextWithoutWorkingCopies(bool on = true) { noSeedOnNextOpen = on; }
    /** The working copies of the .spk, .res, .fet and .clu, made now when the session has none
     *  (opened without them, or their seed failed).  Before anything writes into them. */
    bool ensureWorkingCopies(QString* error = nullptr);
    /** Opens the document by filename and format.
    * @return an OpenSaveCreateReturnMessage enum giving the open status.
    */
    int openDocument(const QString &url,QString& errorInformation, const char* format=nullptr);
    /**Opens a document using different format, than the one defined for the application, by filename and format.
    * Not Yet implemented.
    */
    bool importDocument(const QString &url, const char* format=nullptr);

    /** Closes the actual document.*/
    void closeDocument();

    /**Verifies if the document can be close.
    * @param mainWindow the main window calling this method.
    * @param callingMethod the mainWindow's method which call this method.
    * @return true if the document can be close, false if there still thread running and
    * the document could not be close.
    */
    bool canCloseDocument(KlustersApp* mainWindow, const QString &callingMethod);
    
    /** Takes, on the GUI thread, the snapshot a save of @p url writes.
    *
    * saveDocument() runs on the SaveThread while the curator keeps editing, so
    * everything an edit can change is captured here first: the parent id of
    * every spike and, for a hierarchical session, the child id of every spike
    * and the .clp map those two imply (after validating, and if need be
    * rebuilding, the in-memory hierarchy maps -- which only the GUI thread may
    * touch).  saveDocument() writes only this snapshot, so the three files
    * always come from the same moment and the worker never reads the maps.
    *
    * Returns false, with lastSaveError(), when the save cannot be done -- a
    * Save As of a hierarchical session to a name without ".clu.", whose .clc
    * and .clp could not be named.  Non-fatal notes for the user (a .clp kept
    * because the files disagree) are in lastSaveWarning() after the save.
    */
    bool prepareSave(const QString& url);

    /** GUI thread, once the save that prepareSave() set up has finished (or was
    * not started): drops the snapshot and any staged sibling it left behind.
    * A failed save leaves the document modified.  After a successful one the work that
    * follows a save (collision rows, .spkc, residual records, .fetr) runs from the event
    * loop; with @p afterSaveNow it runs before this returns -- a save the close asked for,
    * whose document is closed next. */
    void finishSave(bool ok, bool afterSaveNow = false);

    /** The template-unit marks of a clustering (Clusters > Mark as Template): the sidecar
     *  <session base>.templates[.<method>].<group>[.<stage>] and what it holds (one unit id
     *  per line; empty: none marked, and no file). */
    struct TemplateMarks {
        bool    valid = false;
        QString path;
        QString text;
    };
    /** Where the marks are kept (the application): read by prepareSave(), so the sidecar is
     *  written in the save's own commit, and by differsFromDisk(), so marks not saved are a
     *  change the close asks about.  @p source gets the .clu being saved. */
    void setTemplateMarksSource(std::function<TemplateMarks(const QString& cluUrl)> source)
    { templateMarksSource = std::move(source); }

    /** Saves the document under the file name containes in @p url, writing the
    * snapshot prepareSave() took (called from the GUI thread without one,
    * it takes one itself).
    * @return an OpenRetunMessage enum giving the open status
    */
    int saveDocument(const QString &url, const char* format=nullptr);

    /** Notes from the last save the user should see although it succeeded
     *  (for example the .clp left as it was); empty when there are none. */
    QString lastSaveWarning() const { return lastSaveWarningMessage; }
    /** After a Save As that ADOPTED an existing space (another method whose .spk/.fet
     *  exist -- a super-sampled space, say): the .clu now belongs to that space but the
     *  loaded tables are the old space's, so the caller reopens the document. */
    bool saveAdoptedSpace() const { return lastSaveAdoptedSpace; }
    /** True when a realignment or nudge not yet saved has moved rows of the .clu space's .res, .spk
     *  or .fet (their working copies differ from the files). */
    bool rowsMovedSinceSave() const;
    /**Returns the QString of the document. */
    const QString& url() const{return docUrl;}
    /** Absolute paths of the session's loaded sibling files, resolved at open
     *  (each carries its own method/tag token — e.g. the .res method differs from
     *  the .spk/.fet/.clu method).  Consumed by the decollide action so it reads
     *  and re-tags the exact files the document loaded rather than re-deriving. */
    const QString& origSpkFilePath() const { return origSpkPath; }
    const QString& origResFilePath() const { return origResPath; }
    const QString& origFetFilePath() const { return origFetPath; }
    /**Returns the absolute path of the session YAML parameter file, or an empty
     * string if the document was opened without one.  Note this is NOT url():
     * that one is the .clu file the document was opened from.*/
    const QString& parameterFileUrl() const{return parameterFile;}

    /**The channel subset the user selected in the waveform view, as group-local
     * indices 0..Data::nbOfchannels()-1 (the same indexing the .spk waveforms
     * and the matrix means use), sorted ascending.
     *
     * An EMPTY list is the normal state and means "no restriction": every
     * consumer uses all channels.  A non-empty list asks the correlation
     * matrices and the clustering/splitting feature selection to consider only
     * those channels.
     */
    const QList<int>& selectedChannels() const {return channelSelection;}

    /**Replace the channel selection.  Indices outside 0..nbOfchannels()-1 are
     * dropped and the result is sorted and de-duplicated, so callers may pass a
     * raw click order.  Emits selectedChannelsChanged() only when the resulting
     * list actually differs, so committing an unchanged selection is free.
     */
    void setSelectedChannels(const QList<int>& channels);
    /**Sends back the full name of the document with the electrode group Id append.*/
    QString documentName() const;

    /**Returns the base name of the document (common name for all the files). */
    QString documentBaseName() const;

    /**Sends back the directory where is store the document.*/
    QString documentDirectory() const;

    /**
     * The directory of the session's session-wide files (.yaml, .dat, .fil, .drift, ...):
     * the document's own directory in a flat session; in a units one (databank.hpp), the
     * session directory the group's units/probe_<PPPP>/spk_group_<GGGG>/ is in.  A group's
     * files are in documentDirectory() either way.
     */
    QString sessionDirectory() const;
    /** <sessionDirectory()>/<documentBaseName()>: the base of the session-wide files. */
    QString sessionBase() const;
    /** The base of the session's parameter file: a cleaned round's root (rat01-es1 -> <dir>/rat01,
     *  lineage.hpp), else sessionBase().  The round's own files (.fil, .clu ...) keep sessionBase(). */
    QString parameterBase() const;
    /** The databank layout's name of the open session ("flat", "units"). */
    QString databankLayout() const { return QString::fromStdString(sessionPlace.layout->name()); }
    /** Returns true if this session uses the stderiv pipeline.
     *
     *  Matches the chain-of-custody naming the loader actually builds —
     *  <base>.spk.<method>.<group>, e.g. foo.spk.stderiv.5 — and still accepts
     *  the retired flat .spkD.N form for old sessions.  Testing only for
     *  ".spkD." (as this did) never matched a custody-named session, so this
     *  silently reported every stderiv session as standard. */
    /** Returns a snapshot copy of the view list safe to iterate during teardown. */
    QList<KlustersView*> viewListCopy() const
    { return viewList ? *viewList : QList<KlustersView*>(); }
    bool isStderivSession() const
        { // The LOADED space decides (a borrowed standard space is not stderiv
          // even when the .clu is).
          // (methodOfLive reads a ".pending" working copy and a stage's own
          // .spk, whose stage tag follows the group, as the file they name.)
          const QString& path = isBorrowedSpace() ? activeSpkPath : origSpkPath;
          return neurosuite::custody::isStderivMethod(
                     neurosuite::custody::methodOfLive(path.toStdString()))
              || path.contains(QStringLiteral(".spkD.")); }

    /**Returns the reference on the list of ClusterColor objects.
    * @return ItemColors containing the information on the clusters and their associated color.
    */
    ItemColors& clusterColors() const {return *(activeColorList ? activeColorList : clusterColorList);}
    /** The PARENT cluster colours, independent of which clustering is active.
     *  The main cluster palette binds to this so it always lists the parent
     *  clustering and is never collapsed to noise by a left-over child-active
     *  scope (the active list is the child list while a child is selected). */
    ItemColors& parentClusterColors() const {return *clusterColorList;}
    /** The CHILD cluster colours, independent of which clustering is active.
     *  The child palette binds to this so its row->index lookups stay valid
     *  even when no child is selected -- at which point the ACTIVE list is the
     *  parent list, which is shorter than the child list, so indexing a child
     *  row position into it would walk off the end.  Falls back to the parent
     *  list when the hierarchy has not been loaded, so the reference is always
     *  valid; the child palette has no items in that state anyway. */
    ItemColors& childClusterColors() const {return *(childColorList ? childColorList : clusterColorList);}

    /**Returns a reference on data (object containing all the information).
    * @return data object.
    */
    /** The clustering the VIEWS currently render.  Normally the parent (.clu)
     *  clustering; while a child (.clc microfiber) is selected in hierarchical
     *  mode it is the child clustering, so every view re-scopes to that child's
     *  spikes -- a strict subset of its parent (the nesting invariant).  Edit
     *  and save paths must use parentData(), never data(). */
    Data& data() const {return *(activeData ? activeData : clusteringData);}
    /** The parent (.clu) clustering, regardless of the hierarchical active state. */
    Data& parentData() const {return *clusteringData;}
    /** The child (.clc) clustering, regardless of the active state.  The child
     *  palette consults this (not data(), which is the active clustering) when
     *  it maps a row to a cluster id: with no child selected, data() is the
     *  PARENT clustering, which does not contain the child ids, so a per-id
     *  lookup there returns nothing and the caller indexes an empty list.
     *  Falls back to the parent clustering when the hierarchy is not loaded so
     *  the reference is always valid; the child palette is empty in that state. */
    Data& childClusterData() const {return *(childData ? childData : clusteringData);}

    /**What a realign will reproject through: the per-channel PCA basis, the
  * feature-column split it implies, and whether the run may proceed at all.
  * @c usable false means the caller must refuse -- there is no basis, or the
  * one on disk cannot project this group's waveforms.*/
    struct RealignBasis {
        neurosuite::core::PcaBasis basis;
        int      nPcaFeats   = 0;
        int      nExtraFeats = 0;
        bool     usable      = false;
    };

    /**Resolves, validates, caches and reports the PCA basis for one realign.
  * Extracted from realignSpikes so the channel-width rule -- a basis projects
  * when it is no WIDER than the group, whatever the method family -- has one
  * home; it previously had two that disagreed, and valid sessions were
  * refused.  Writes its reasoning into @p log and flushes through
  * @p emitFlush, exactly as the inline code did.*/
    RealignBasis resolveRealignBasis(const QString& pcaPath,
                                     const QString& pcaDPath,
                                     bool isStderivRealign,
                                     const QString& grpId, int clusterId,
                                     int nChan, int nSamp, int nFeatCols,
                                     QTextStream& log,
                                     const std::function<void()>& emitFlush);

    /**Diagnostic: do @p ids name clusters that exist in @p layer?
     *
     * Parent ids and child (child) ids are different NAMESPACES, not different
     * values of one.  An operation handed ids from one and pointed at the
     * other edits unrelated spikes and reports success -- there is no error
     * to catch, which is why the child-scope region delete went unnoticed for
     * so long, and why matrixData()'s fallback silently compared every child in
     * the session.  Reading the code cannot distinguish the two cases; asking
     * the layer can.
     *
     * Diagnostic ONLY: it warns on qWarning and returns false, and no caller
     * changes behaviour on the result.  Refusing would be the stronger
     * guarantee, but the flows have not been exercised against real sessions
     * yet, and a guard that turns a suspicion into a refused edit is worse
     * than one that leaves a trail.  Promote to a refusal once the log stays
     * silent through a curation session.
     *
     * @param where  caller name, so the warning names the operation.*/
    bool idsBelongTo(const Data& layer, const QList<int>& ids,
                     const char* where) const;

    /**Removes the reserved chunk clusters (isReservedClusterId: the chunks a
     * fiber-kit chunk run left unsorted) from @p ids and, when there were any, says so in the
     * status bar, naming @p operation.  Every edit other than reclustering and the
     * selections in the feature space leaves reserved clusters out of the clusters
     * it works on (reservedclusters.h).  Returns how many were removed.*/
    int leaveOutReserved(QList<int>& ids, const QString& operation) const;

    /**The child-layer form of leaveOutReserved: removes from @p children the children
     * whose parent is a reserved chunk cluster, and names those parents in the
     * status bar.  Returns how many children were removed.*/
    int leaveOutChildrenOfReserved(QList<int>& children, const QString& operation) const;

    /**Manages the color change of a single cluster.
    * Called when the palette is in immediate-update mode (no need to press
    * the Update button to trigger the change).
    * @param clusterId cluster whose color has changed.
    * @param activeView the view in which the change has to be immediate.
    */
    void singleColorUpdate(int clusterId,KlustersView& activeView);

    /**Manages the update in the selection of clusters to be shown.
    * @param clustersToShow list of clusters to be drawn.
    * @param activeView the view in which the change has to be immediate.
    */
    void shownClustersUpdate(const QList<int>& clustersToShow,KlustersView& activeView);

    /**Updates the selection of clusters to be shown in the active view due to
    * a selection in the error matrix.
    * @param clustersToShow list of clusters to be drawn.
    */
    void shownClustersUpdate(const QList<int>& clustersToShow);

    /**Updates the selection of clusters to be shown in the active view due to
    * a selection in the error matrix.
    * @param clustersToShow list of clusters to be drawn.
    * @param previousSelectedClusterPairs list of clusters corresponding to the clusters previous selected in the error matrix.
    */
    void shownClustersUpdate(const QList<int>& clustersToShow,const QList<int>& previousSelectedClusterPairs);

    /**Updates the selection of clusters to be shown in the active view due to
    * a selection in the error matrix.
    * @param clustersToShow list of clusters to be drawn in addition to those already shown.
    */
    void addClustersToActiveView(const QList<int>& clustersToShow);

    /**Updates the selection of clusters to be shown by showing all the clusters
    * except those contained in @p clustersToHide (and the reserved chunk clusters
    * while they are hidden, see showsReservedClusters).
    * @param clustersToHide list of clusters to not show.
    */
    void showAllClustersExcept(const QList<int>& clustersToHide);

    /**Whether the cluster palette lists the reserved chunk clusters (View ▸ Show
     * Reserved Chunk Clusters; yes until it is unchecked).  Hidden, they leave the
     * palette and every display that shows one, and Select All skips them.  The
     * clustering is unchanged, and so is every operation over all clusters.  The
     * choice holds for every document until Klusters closes.*/
    bool showsReservedClusters() const {return reservedShown;}
    /**Shows or hides the reserved chunk clusters (see showsReservedClusters).
     * Returns how many the open clustering holds (0 with no document open).*/
    int setReservedClustersShown(bool shown);

    // ── cluster masking ──────────────────────────────────────────────────
    //  Masking focuses curation on a SUBSET of clusters.  Masked clusters are
    //  removed from the active cluster list (and dropped from the view
    //  foreground) but stay in the data model: their spikes and — crucially —
    //  their ids remain in clusterInfoMap, so global id allocation
    //  (nextFreeClusterId / highestClusterId) still skips them and merges /
    //  splits keep producing globally-unique ids that never collide with a
    //  masked cluster.  Time-chunk curation is just
    //  setMaskKeeping(clustersInTimeWindow(chunk)).
    /**Masks every cluster EXCEPT those in @p clustersToKeep (the focus set).*/
    void setMaskKeeping(const QList<int>& clustersToKeep);
    /**Clears the mask: all clusters become active again.*/
    void clearMask();
    /**True iff @p clusterId is currently masked.*/
    bool isMasked(int clusterId) const {return maskedClusters.contains(clusterId);}

    // ── hierarchical (.clc child) clustering ─────────────────────────────────
    // Optional second clustering: the microfiber / pure-shape children of the
    // parent .clu units, loaded from the .clc sibling and aligned to the same
    // .res.  Views render through data()/clusterColors(), which follow the
    // active pair; pointing them at the child clustering re-scopes every view
    // to a selected child's spikes.
    /** True if a .clc child sibling was detected next to the opened .clu. */
    bool hasChildSibling()    const { return !clcSiblingPath.isEmpty(); }
    /** The two systems are mutually exclusive and the choice is committed at open
     *  from the file set: a session is Hierarchical iff BOTH a .clc child layer and
     *  a .clp parent-map sibling were found next to the opened .clu (the complete
     *  triple that Save regenerates together); otherwise it is a Flat .clu session.
     *  There is no runtime toggle between the two — a .clc without its .clp is a
     *  flat session that ignores the orphan child file. */
    enum class ClusteringMode { Flat, Hierarchical };
    ClusteringMode clusteringMode() const {
        return (!clcSiblingPath.isEmpty() && !clpSiblingPath.isEmpty())
               ? ClusteringMode::Hierarchical : ClusteringMode::Flat;
    }
    /** True iff this is a committed hierarchical session (.clc + .clp present). */
    bool isHierarchicalSession() const { return clusteringMode() == ClusteringMode::Hierarchical; }
    /** Whether this flat session can be made hierarchical with
     *  promoteToHierarchy(); if not, @p why (when given) says why. */
    bool canPromoteToHierarchy(QString* why = nullptr) const;
    /** Makes the saved flat clustering hierarchical by writing its .clc and .clp
     *  siblings next to the .clu (Hierarchy > Promote to Hierarchical Session).
     *
     *  With no .clc yet, every unit becomes one child with the same id (the
     *  artifact bin 0 gets child 0): the child layer starts as a copy of the unit
     *  layer, the state Flatten Hierarchy leaves, and the child palette then
     *  splits real children.  An existing .clc that is nested in the .clu is kept
     *  and only its .clp is written; one that is not nested is refused.
     *
     *  Works on the .clu ON DISK -- save first.  The new files are read only
     *  when the session is opened, so the caller reopens it.  Returns false with
     *  @p message on failure; on success @p message says what was written. */
    bool promoteToHierarchy(QString* message);
    /** True once the child clustering has actually been loaded into memory. */
    bool hasChildClustering() const { return childData != nullptr; }
    /** Lazily build childData/childColorList + the parent<->child maps from the
     *  .clc sibling.  No-op returning true if already loaded; false (with
     *  errorInformation) if the sibling is missing or unreadable. */
    bool loadChildClustering(QString& errorInformation);

    /** Re-derive the stored child->parent map.  Public because KlustersApp calls it
     *  from applyPendingParentSelection(), the point at which the post-edit
     *  automation -- realign, renumber, matrix update -- has finished and the
     *  arrays have stopped changing. */
    void deriveStoredMap();   // public: called from KlustersApp at the settled point

    /** Child ids whose parent is one of @p parents (sorted, unique). */
    QList<int> childrenOf(const QList<int>& parents) const;

    /** The parent whose children the matrix views should compare, or -1 for none.
     *  Mirrored from the child palette's current parent by KlustersApp; the doc
     *  needs its own copy because the matrix views are constructed with a
     *  KlustersDoc& and have no route to the app.
     */
    /** Whether the matrices should compare a parent's children rather than the
     *  parents.  Toggled by the V key; off by default.
     *
     *  Deliberately an explicit mode rather than something inferred from focus.
     *  Focus is not intent: clicking a matrix to read a cell moves focus out of the
     *  child palette, and a focus-derived scope would drop there and recompute all
     *  four views over the whole session, then recompute again on the way back.  A
     *  toggle stays where it was last put, is reportable in the status bar, and does
     *  not depend on a focus signal -- which matters here, since the application is
     *  observed losing the foreground to the window manager on an ordinary click
     *  (WindowDeactivate with no popup, no modal and no grabber), and a focus-gated
     *  mode was being switched off by that before any matrix could launch.
     *
     *  It is NOT childScopeActive either: that flag is raised around an operation
     *  and lowered again, so it reads false at every matrix launch.
     */
    void setMatrixScopeEnabled(bool enabled);
    bool matrixScopeEnabled() const { return matrixScopeOn; }

    /** The parent currently being curated: whose children the child palette shows
     *  and, when the mode is on, whose children the matrices compare.
     *
     *  ONE owner for one fact.  This used to be derived on every palette rebuild
     *  from clusterPalette->selectedClusters(), which made it a function of the
     *  parent selection at that instant -- so any incidental change to that
     *  selection moved the user to another parent mid-curation.  Three
     *  representations of the same thing (the scope parent, the palette slot, and
     *  the parent selection) were kept in step by hand, and every bug in this
     *  feature has been two of them disagreeing.
     *
     *  It changes in exactly two situations:
     *    - the user selects a parent (ClusterPalette only emits updateShownClusters
     *      when !isInSelectItems, so a programmatic selection cannot do it);
     *    - the parent ceases to exist, in which case the caller sets its neighbour.
     *
     *  No operation changes it.  A merge, split or delete lands on its own output
     *  under the same parent, which is what makes the mode usable for curation.
     */
    void setCuratedParent(int parentId);
    int  curatedParent() const { return curatedParentId; }

    /** The parents a JOINT scope compares: the cluster palette's multi-selection,
     *  held here so the scope outlives incidental palette rebuilds exactly as the
     *  single curated parent does.  Fewer than two parents means "no joint scope"
     *  and resolution falls back to curatedParent(); an empty list is the
     *  single-parent mode, not "scope to nothing".  Set from the one selection
     *  site in KlustersApp, nowhere else.
     *
     *  This inverts the earlier decision that a multi-parent selection drops the
     *  child scope ("two selections make that meaningless"): the joint matrix is
     *  the meaning -- children of every selected parent compared in ONE matrix,
     *  parent-banded, so cross-parent fragment identity is visible before any
     *  merge is committed rather than only after. */
    void setCuratedParents(const QList<int>& parents);
    QList<int> curatedParentsList() const { return curatedParents; }

    /** The JOINT working set: the children the curation matrices have brought into
     *  the child palette while a joint selection is held.
     *
     *  Under a joint scope the child palette deliberately starts EMPTY -- the
     *  full rosters of several parents interleaved in one list is not a
     *  browsable thing -- and the matrices are the only way children enter it: a
     *  cell click REPLACES the set with that cell's children, a Ctrl-click ADDS,
     *  and a drained operation landing is adopted so the output is listable.
     *  The palette's own selection stays the one selection authority over
     *  whatever is listed; this set only decides what CAN be listed.
     *
     *  Held, not derived: cleared whenever the joint selection itself changes
     *  (setCuratedParents -- an identical re-selection early-returns there, so
     *  an incidental re-click cannot empty the palette mid-inspection), and
     *  empty in single-parent mode, where the palette lists the curated
     *  parent's children as always. */
    QList<int> jointChildrenList() const { return jointChildren; }
    /** Adopt @p ids into the joint working set (no-op unless a joint selection
     *  is held): the app calls this with a drained landing so an operation's
     *  output survives the deferred palette rebuilds that follow, which drain
     *  no landing of their own. */
    void adoptJointChildren(const QList<int>& ids);

    /** The held CHILD-SCOPE display order.  A sort of the children exchanges
     *  their ids (sortChildrenByExchange), so as a rule nothing is held and
     *  the order is that of the ids.  Held only when the ids cannot read in
     *  the sorted order: several parents in scope, one of them with a self
     *  child, whose id stays with its parent.  Held so
     *  the sort SURVIVES matrix recomputes -- after every accepted compute
     *  each curation matrix (error, template, residual, drift) re-derives
     *  its display permutation from this list (applyScopeSortOrder, via
     *  MatrixDisplayOrder) and the child palette relists in it -- and
     *  cleared (clearScopeSortOrder, signal scopeSortOrderChanged) at the
     *  two exits from the child view: the V toggle turning the scope off,
     *  and the curated parent(s) changing.  Atom ids, not row indices: rows
     *  move on every recompute, ids are what the sort meant.  The child
     *  layer's own renumber paths translate it, beside jointChildren --
     *  the parent maps are the wrong id space for it. */
    void setScopeSortOrder(const QList<int>& orderedIds);
    QList<int> scopeSortOrderList() const { return scopeSortOrder; }
    /** Drop the held order (the scope's exits call this); emits
     *  scopeSortOrderChanged only when something was held. */
    void clearScopeSortOrder();

    /** The layer the matrix views must compute over.
     *
     *  NOT data().  data() follows activeData, which follows childScopeActive --
     *  and that flag is transient by design: it is raised around an operation and
     *  lowered again, so at the moment a matrix thread is constructed it is false
     *  and data() is the FIBER layer.  Measured, not assumed: every [matrixscope]
     *  line in a full session reports childScopeActive=false with
     *  data()==clusteringData, while the scope subset holds child ids.  Feeding one
     *  to the other gave OVERLAP=0 -- and worse, for one parent, a partial overlap
     *  of 171 coincidental id collisions, which would have produced a matrix over
     *  an arbitrary set of parents that looked entirely plausible.
     *
     *  So the views ask for the layer the scope is expressed in, rather than
     *  inheriting whatever the rest of the app is currently showing.
     */
    Data& matrixData() const;

    /** Select @p ids as a result of clicking a matrix cell.
     *
     *  A matrix cell names a PAIR, and clicking it is how the user says "these two
     *  are the ones I mean" before merging them.  When the matrix is scoped, those
     *  ids are children and the selection belongs in the CHILD palette --
     *  shownClustersUpdate() cannot deliver it, because its palette refresh is
     *  guarded on !childScopeActive, so a scoped click landed in the parent palette
     *  and picked whichever parent happened to carry the child's number.
     *
     *  @p previous is the prior selection, passed through to shownClustersUpdate in
     *  the unscoped case only; the child palette has no equivalent notion.
     */
    void selectFromMatrix(const QList<int>& ids, const QList<int>& previous = QList<int>());

    /** Ctrl-accumulate from a matrix cell: ADD @p ids to the current selection.
     *
     *  The accumulator is the palette the matrix is driving.  Unscoped that is the
     *  cluster palette, via addClustersToActiveView() as always.  Scoped it is the
     *  child palette, reached through hierarchyChildSelectionExtendRequested --
     *  NOT selectFromMatrix(), whose landing REPLACES the child selection, so
     *  feeding it the newest pair from the Ctrl path silently discarded every
     *  pair Ctrl had already gathered.
     */
    void addFromMatrix(const QList<int>& ids);

    /** True while selectFromMatrix / addFromMatrix are landing a cell click in
     *  a palette.  The follow mode (View > Follow Selection in Matrices) reads
     *  it: a selection that CAME from a matrix cell must not re-centre the
     *  matrix under the cursor -- only a pick in a palette follows. */
    bool selectingFromMatrix() const { return matrixSelectionDepth > 0; }

    /** True when the matrices should restrict themselves to one parent's children:
     *  a loaded child layer, a selected parent, and at least one child.
     *
     *  There is deliberately no minimum-children threshold.  One was tried -- skip
     *  parents with five or fewer -- and it is the wrong shape for this: the matrix
     *  would silently fall back to comparing every child in the session for exactly
     *  the parents where the user is looking at the fewest, which is a surprising
     *  jump in both content and cost.  A two-cell matrix conveys little, but it
     *  conveys it consistently.
     */
    bool matrixScopeActive() const { return scopeResolvedActive; }

    /** The children to compare, or empty when matrixScopeActive() is false.  Callers
     *  must test matrixScopeActive() rather than inferring from emptiness: empty
     *  means "do not scope", which is a different instruction from "scope to nothing".
     */
    QList<int> matrixScopeClusters() const { return scopeResolvedClusters; }

    /** The parents contributing children to the resolved scope, in block order.
     *  Each contributes one contiguous run in matrixScopeClusters(), but the
     *  matrix VIEWS re-sort ids for display, so consumers map cluster->parent
     *  via parentOfChild() rather than assuming the runs survive.  Size >= 2 is
     *  what makes a scope JOINT (and is what gates the parent bands the views
     *  draw); exactly one is the classic single-parent scope.  Empty when
     *  matrixScopeActive() is false. */
    QList<int> matrixScopeParents() const { return scopeResolvedParents; }

    /** Recompute the held scope from current state.  Called when something the
     *  scope DEPENDS on changes -- the V toggle, the curated parent, or the
     *  hierarchy maps after a rebuild -- and never from a consumer.
     *
     *  The scope used to be derived on every call from childData and
     *  parentToChildren.  rebuildHierarchyFromData() CLEARS both maps before
     *  refilling them, so a consumer asking mid-rebuild got "no children" and
     *  computed unscoped.  With four views each launching more than once per
     *  operation the answer alternated inside a single edit: the log shows
     *  scopeActive false, true, false, true at a fixed parent.
     *
     *  That is the shape of every bug in this feature.  data(), childScopeActive,
     *  focusedChildPalette(), the palette's parent slot and this predicate were all
     *  derived on demand from mutable substrate, so the answer depended on WHEN it
     *  was asked; each fix corrected one caller's timing while the value went on
     *  moving for the rest.  Deciding it once and holding it is what makes the
     *  others unnecessary, rather than adding a sixth guard.
     */
    void resolveMatrixScope();

    /** A MATRIX HOLD: while one is open no curation matrix launches -- not the
     *  edit-driven updateSimilarityMatrices(), not the app's U-key refresh through
     *  the views, and resolveMatrixScope() keeps its matrixScopeChanged to itself.
     *  When the last hold closes, exactly one launch goes out with the scope as it
     *  finally stands: the held scope change (the app's deferred recompute) when
     *  there was one, else one updateSimilarityMatrices().
     *
     *  Why: a hierarchy gesture (drop a child, merge children, promote...) reaches
     *  the matrices three times -- the parent-layer move launches them with the
     *  scope as it was, the hierarchy rebuild re-resolves the scope and launches
     *  again, and the deferred post-edit consolidation (renumber) launches a third
     *  time -- and between them the views swap to the parent scope and back, which
     *  the user sees as a child -> parent -> child flash.  A hold spanning the
     *  gesture and its deferred consolidation (KlustersApp::holdMatricesForGesture)
     *  makes it one launch, after the scope has settled. */
    void beginMatrixHold();
    void endMatrixHold();
    bool matrixUpdatesHeld() const { return matrixHoldDepth > 0; }
    /** A view asked for a launch while held: remember it for the release. */
    void noteMatrixUpdateDeferred() { matrixUpdateDeferred = true; }

    /** Parent unit id owning @p childId, or -1 if @p childId is not a child. */
    int parentOfChild(int childId) const { return childToParent.value(childId,-1); }
    /** Point the VIEW-facing data()/clusterColors() at the child (true) or the
     *  parent (false) clustering.  Parent is the default and the only state in
     *  which the document may be edited or saved. */
    void setActiveClustering(bool child);
    bool isChildClusteringActive() const { return childScopeActive; }
    /** How many times the shown layer has changed since the session opened: what
     *  a self-test reads to tell a view that stayed on a layer from one that
     *  left it and came back. */
    int layerSwitchCount() const { return layerSwitches; }

    /// Record a parent whose spike membership an operation created or changed.
    /// Drained by takeModifiedParents() in the coalesced post-edit step to drive the
    /// per-parent auto-realign.  Ignores noise/artifact (id <= 1) and de-duplicates.
    /**Layer trace, enabled by setting NS3_TRACE_SCOPE in the environment.
     *
     * Exists to settle one question: does an id from the CHILD layer ever reach
     * a parent-layer code path?  The two numberings used to overlap -- child 7
     * and parent 7 were unrelated units sharing a number, and a parent's only
     * child carried the parent's id on purpose -- so a wrong-layer id was accepted
     * silently by any test that only asks "does this exist?".  Since 2026-11-21
     * the numberings are disjoint outside the bins (hierarchyfiles.h): PC can
     * now only be 0 or 1, or a reserved chunk id.  Every
     * line tags each id with where it actually lives: P = a parent only,
     * C = a child only, PC = BOTH (the case that hides the mistake), - = neither.
     *
     * Off unless the variable is set; the check is read once into a static.*/
    static bool scopeTraceEnabled();

    /**"7=PC 12=C" -- each id with the layer(s) that actually contain it.*/
    QString layerTagsFor(const QList<int>& ids) const;

    void noteModifiedParent(int clusterId);
    /// Return and clear the parents accumulated since the last drain.
    QList<int> takeModifiedParents();
    /// The children a child-layer edit created or changed (a split's pieces, a
    /// recluster's outputs), for the automatic realign after it.  Drained by
    /// takeModifiedChildren() in the same post-edit step as the parents.
    void noteModifiedChild(int childId);
    QList<int> takeModifiedChildren();
    /// Spikes of a child (0 when there is no child layer or no such child).
    qint64 childClusterSize(int childId) const;

    /// Record the parent parents an operation produced/kept that the post-edit step
    /// should land the selection on (parent scope).  Applied last, after the async
    /// realign + renumber, by KlustersApp::applyPendingParentSelection.  The first id
    /// is treated as the primary (the one the views/palette centre on).
    void setPendingParentSelection(const QList<int>& parents);

    /** Refresh whichever palette the edit happened in and land on @p toSelect.
     *  Replaces the ~20 inline `updateClusterList(); selectItems(...)` pairs, each
     *  of which named the FIBER palette unconditionally -- wrong in child scope.
     */
    void refreshActivePalette(const QList<int>& toSelect);

    /** Where a post-delete selection should land: the nearest surviving cluster
     *  above the lowest removed id, or the nearest below when the removal was at
     *  the end of the id-ordered palette.  Never returns a reserve id (0/1) --
     *  those are where deleted spikes go.  -1 when nothing real survives.
     *  Reads the ACTIVE layer, so it answers for children in child scope.
     */
    int neighbourAfterRemoval(const QList<int>& removed) const;
    /// Return and clear the pending parent selection.
    QList<int> takePendingParentSelection();

    /** Children to select once the child palette has finished rebuilding.
     *
     *  The same mechanism the parent palette already has, for the same reason.  An
     *  operation emits its landing immediately, but the automation scheduled off
     *  hierarchyChanged repopulates the palette again afterwards with no landing
     *  behind it -- so the last rebuild wins and the landing is gone.  Parking the
     *  request instead means repopulateChildPalette applies it after whichever
     *  rebuild turns out to be last, however many run.
     */
    void setPendingChildSelection(const QList<int>& children);
    QList<int> takePendingChildSelection();
    /** True once per operation that parked a child landing: consumed by
     *  KlustersApp::applyPendingParentSelection, whose parent selection must then
     *  not pull the views and the focus up to the parent -- the children the landing
     *  selected in the child palette stay the shown clustering. */
    bool takeChildLandingParked();
    /// Translate the pending parent selection through a renumber map (old->new), so a
    /// selection recorded before renumber still points at the produced parents after.
    void renumberPendingParentSelection(const QMap<int,int>& oldNew);
    /// Translate the HELD matrix-scope parents (curatedParentId + the joint
    /// curatedParents list) through a renumber map.  Translate only: both call
    /// sites run before rebuildHierarchyFromData(), whose resolve is the
    /// authoritative one -- resolving here would read pre-rebuild maps.
    /// Without this a renumber leaves the held ids naming whatever parents
    /// INHERITED their numbers, and the child-scoped matrices would compare an
    /// arbitrary family that looks entirely plausible.  Deliberately does NOT
    /// touch jointChildren: those are ATOM ids and this map speaks the parent
    /// layer -- the working set is translated at the two child-layer renumber
    /// sites (renameChildren, compactAllClusterIds), with their maps.
    void renumberHeldScopeParents(const QMap<int,int>& oldNew);
    /** Restrict the child palette to @p visibleChildren; the rest are hidden via
     *  isChildScopeHidden(), which ClusterPalette::updateClusterList honours. */
    void setChildScope(const QList<int>& visibleChildren);
    /** True for a child id outside the current child scope (palette filter);
     *  always false for parent ids and when no child clustering is loaded. */
    bool isChildScopeHidden(int clusterId) const;

    // ── hierarchy EDITS (operate on the parent .clu; re-derive maps after) ───
    /** Merge parents @p parents into one (reuses groupClusters); their children
     *  union under the kept id.  Returns the kept parent id, or -1. */
    int mergeParents(const QList<int>& parents, KlustersView& activeView);
    /** Detach child @p childCluster from its parent into a new parent of its own
     *  (the spikes become a new .clu cluster).  Returns the new parent id, the
     *  existing parent if it was the only child (no-op), or -1. */
    /** Move child @p childCluster's spikes onto the existing parent @p targetFiber. */
    /** Collect @p children (possibly from different parents) into one new parent.
     *  Returns the new parent id, or -1.  Reuses moveSpikeSubsetToCluster. */
    /** Take @p children out of their parent(s) and make ONE new parent from them.
     *  Replaces promoteChild (the single-child case) and groupChildrenIntoFiber,
     *  which were the same operation written twice.  moveChild is gone: moving a
     *  child to an existing parent has no use now that promotion is the way out. */
    int promoteChildren(const QList<int>& children, KlustersView& activeView);
    /** Explode @p parent into its constituent children, each becoming its own
     *  parent (one keeps @p parent's id).  Inverse of mergeParents. */
    bool dissolveParent(int parent, KlustersView& activeView);
    /** Eject child @p childCluster from its parent onto the noise cluster (1)
     *  without deleting its spikes.  Equivalent to dropChildrenToBin({child}, 1). */
    bool dropChildToNoise(int childCluster, KlustersView& activeView);
    /** Delete at the child level: the children @p children are RECLASSIFIED onto the
     *  reserve bin @p binId (1 = noise, 0 = artifact) -- their spikes leave their
     *  parent in the parent layer and keep their child id, as dropChildToNoise does
     *  -- in one gesture.  Then the selection lands where the curator works next:
     *  on the nearest surviving SIBLING (the one above the lowest dropped id, else
     *  the one below) in the child palette; when the last child went and the parent
     *  emptied with it, on the parent's neighbour in the parent palette, which the
     *  curated parent follows.  Atoms of a reserved chunk cluster, and children already
     *  in the bin, are left out.  Returns false when nothing moved. */
    bool dropChildrenToBin(const QList<int>& children, int binId, KlustersView& activeView);
    // ── child-layer edit (rewrites .clc; separate child-undo timeline) ────────
    /** Collapse @p children (which MUST share a parent) into one microfiber.
     *  Mutates childData, pushes a child-undo entry.  Returns the new child id,
     *  or -1 (e.g. on a cross-parent selection, which is refused). */
    int mergeChildren(const QList<int>& children, KlustersView& activeView);

    /**Gathers a parent's ORPHAN children -- those holding fewer than
  * @p minSpikes spikes, the single-spike debris that accumulates after
  * repeated splitting -- judged against the reference, the per-point median
  * of the mean waveforms of the parent's other children (those at or above
  * @p minSpikes, the ones not up for merging): the orphans whose own mean
  * waveform correlates with the reference at least @p minCorrelation are
  * merged into one child; the others are not merged and stay as they are.
  * Nothing is deleted and nothing is promoted; the merged child is an
  * ordinary child of the same parent, so a bad call is one undo away.
  * @param matchedOut  the orphans that match (merged when there are two or more)
  * @param strayOut    the orphans that do not, left as they are
  * @return the number of orphans merged (0 when fewer than two match), or -1
  *         when the parent has no orphan or no other child to take the
  *         reference from.*/
    int mergeOrphanChildren(int parent, int minSpikes, double minCorrelation,
                            KlustersView& activeView,
                            int* matchedOut = nullptr, int* strayOut = nullptr);

    /** One tiny parent in a Merge Orphan Parents plan: the parent whose
     *  template (mean waveform) its own matches best, and their correlation. */
    struct OrphanMatch {
        int    orphan = -1;
        int    best   = -1;      ///< -1: no other parent had a comparable template
        double r      = -2.0;
    };
    /** Tiny parents to be merged together, beside the parent @p templateParent
     *  their templates all match best. */
    struct OrphanParentGroup {
        int                templateParent = -1;
        QList<OrphanMatch> members;       ///< ascending orphan id
    };
    /**Plans Merge Orphan Parents.  The ORPHANS -- the parents being merged --
  * are the parents of @p candidates (all parents when it is empty) with fewer
  * than @p minSpikes spikes.  Every OTHER parent is a TEMPLATE, whatever its
  * size and whether it is selected: an orphan is compared with all the parents
  * that are not being merged, never with another orphan.  Each orphan is
  * matched to the template whose mean waveform its own correlates with best
  * (Pearson, as in mergeOrphanChildren: a smaller copy of a unit still matches
  * it), and the orphans whose best correlation reaches @p minCorrelation are
  * grouped by that template.  The others are not merged at all: they go to
  * @p unmatchedOut, if given, for the report.  The artifact and noise clusters
  * and the reserved chunk clusters take no part; an orphan without a waveform
  * is left out of both lists.
  * @return one group per matched template, ascending template id; no group is
  *         empty.  @p orphansOut and @p templatesOut receive how many of each
  *         there were.*/
    QList<OrphanParentGroup> planOrphanParents(const QList<int>& candidates,
                                               int minSpikes, double minCorrelation,
                                               int* orphansOut = nullptr,
                                               int* templatesOut = nullptr,
                                               QList<OrphanMatch>* unmatchedOut = nullptr);
    /**Applies a planOrphanParents() plan: each group of two or more orphans is
  * merged into one new parent (mergeParents: one undo step each), kept apart
  * from the parent whose template they matched, which is not changed.  A group
  * of one is left as it is.  The selection lands on the new parents.
  * @return the new parents, in plan order.*/
    QList<int> mergeOrphanParents(const QList<OrphanParentGroup>& plan,
                                  KlustersView& activeView);

    /** One child in a Break Up Parent plan: where it goes. */
    struct BreakUpMove {
        int    child  = -1;
        int    parent = -1;      ///< the parent being broken up
        int    spikes = 0;
        int    best   = -1;      ///< the best-matching parent; -1: no comparable template
        double r      = -2.0;
        int    target = -1;      ///< best, when r reaches the threshold; -1: the child does not move
        bool   keepsParentId = false;   ///< the largest child with no target keeps the parent's id
    };
    /**Plans Break Up Parent by Template.  Every child of each parent in
  * @p parents (noise, artifact and reserved chunk parents left out) is matched,
  * by its own mean waveform, to the TEMPLATE -- the mean waveform -- of every
  * other parent with more than @p minTargetSpikes spikes; a parent being
  * broken up is never a target.  A child whose best correlation (Pearson, as in
  * mergeOrphanChildren) reaches @p minCorrelation moves there whole; the others
  * become parents of their own, the largest of them keeping the parent's id.
  * A child without a waveform has no target.
  * @return one entry per child, by ascending parent and child id;
  *         @p targetsOut receives how many parents were large enough to be
  *         targets.*/
    QList<BreakUpMove> planBreakUpParents(const QList<int>& parents, int minTargetSpikes,
                                          double minCorrelation, int* targetsOut = nullptr);
    /**Applies a planBreakUpParents() plan.  Per parent: the children moving to
  * the same target go in one move (moveSpikeSubsetToCluster: one undo step,
  * each child keeps its id), and each child without a target, but the one
  * keeping the parent's id, is promoted to a new parent (one undo step each).
  * The selection lands on every parent that received or now holds a child.
  * @return those parents.*/
    QList<int> breakUpParents(const QList<BreakUpMove>& plan, KlustersView& activeView);
    /** Session-wide flatten: merge every parent's children into a single self child
     *  (hierarchyfiles::selfChildOf: parent + 10000; a bin's own id), applied to all parents including the reserve bins so
     *  the resulting .clc is exactly .clu and no child can span two parents.
     *  Destructive -- it discards deliberate sub-structure, unlike the repair-only
     *  collapseToSelfChildren().  Costs one Data undo level plus one ChildEdit, so
     *  Ctrl+Shift+Z reverts the whole thing in one step.
     *  @return the number of children removed, 0 if the layer was already flat, or
     *          -1 if there is no child layer / the two layers disagree in size. */
    /** Collapse the hierarchy so .clc IS .clu: every parent ends up covered by one
     *  child carrying the parent's own id, and no sub-structure survives.
     *
     *  This is the FILE-LEVEL conversion from a hierarchical pair to a flat
     *  clustering -- the counterpart to the .clc == .clu lift at load -- not a
     *  curation step.  It was called mergeAllChildrenToSelf, which reads like
     *  "merge this parent's children" and is how it nearly got repurposed into
     *  one; the per-parent operation is mergeChildren() on a selection, reached
     *  from the child palette.
     */
    int flattenHierarchyToClu(KlustersView& activeView);
    /** The forced child undo / redo (Ctrl+Shift+Z / Y): the newest entry of the
     *  undo history when it is a child edit; false when the newest is a parent
     *  edit (that one is undone first, with Undo). */
    bool undoChildEdit(KlustersView& activeView);
    bool redoChildEdit(KlustersView& activeView);
    /// Child edits at the TOP of the undo / redo history: what the forced child
    /// undo (Ctrl+Shift+Z) can reach without stepping over a newer parent edit.
    int childUndoCount() const;
    int childRedoCount() const;
    /// Steps Undo / Redo can take (a hierarchy command counts as one).
    int undoStepCount() const;
    int redoStepCount() const;
    /** The next undo-level pushed joins the step of the level before it: the
     *  renumbering Klusters runs by itself after a merge is undone WITH the merge.
     *  Reset by the push, or by passing false when nothing was pushed. */
    void joinNextUndoLevel(bool join = true) { undoHistory.joinNext(join); }
    /** Undo / Redo (Ctrl+Z / Ctrl+Y): one step of the ONE history both layers
     *  share (see UndoHistory) -- the newest edit whatever its layer and whichever
     *  layer is shown, and with it every level of the same hierarchy command. */
    /** True when the next Undo (@p redo: Redo) writes the rows of a realign; @p method is
     *  then the feature space that realign ran in, which has to be the one shown. */
    bool nextStepRealignSpace(bool redo, QString* method) const;
    void undoDispatch() { stepDispatch(UndoHistory::Undo); }
    void redoDispatch() { stepDispatch(UndoHistory::Redo); }
    int  parentUndoCount() const { return clusterColorListUndoList.count(); }
    int  parentRedoCount() const { return clusterColorListRedoList.count(); }
    bool undoChildEditDispatch();
    bool redoChildEditDispatch();
    /** Re-derive parentToChildren/childToParent from the live .clu + .clc (a
     *  child's parent is the .clu label of its spikes).  Cheap pure function of
     *  the data, so it keeps the maps correct across edits AND undo/redo with no
     *  separate map-undo stack. */
    void rebuildHierarchyFromData();

    /**Compacts the ids of BOTH clusterings into the low integers with no gaps:
  * parents become 2,3,4,... and children likewise, with the reserve bins 0 and 1
  * left where they are.  After a long session of splitting and merging, both
  * layers carry holes and ids far above the number of units that actually
  * exist; this is the occasional tidy-up.
  *
  * The compaction RULE is not reimplemented here -- both passes call
  * Data::renumber(), which already renumbers to 2.. in ascending order and
  * early-returns when a layer is already compact.  The parent pass reuses
  * renumberClusters() whole, so colours, undo, the curation-log placeholder,
  * the view relabelling and the palette rebuild are exactly the parent
  * renumber's; the child pass adds the child layer and then re-derives the
  * parent<->child maps from the data rather than trying to translate them.
  * @return true when either layer actually moved.*/
    bool compactAllClusterIds();

    /** Cross-check the derived child<->parent maps against the per-spike arrays.
     *
     *  childToParent IS the child->parent relation the .clp records; it is just
     *  treated as derived rather than as owned state, and nothing verifies that
     *  it still matches the layers it was derived from.  It stops matching the
     *  moment an edit path mutates a layer without calling
     *  rebuildHierarchyFromData() -- which four paths did until recently, and
     *  which nothing would have caught.
     *
     *  Reports drift and returns false; does not repair.  @p where names the
     *  caller so a report identifies when the staleness was noticed.  Cheap
     *  enough to call freely: one pass over two label arrays.
     */
    bool validateHierarchyMaps(const char* where) const;
    /** After a PARENT edit that moved spikes across parent boundaries (a manual
     *  polygon split), carve only the children that now straddle two or more
     *  parents so every parent regains whole children; children wholly inside one
     *  parent are left intact (a split must not collapse untouched children). */
    /** Explicit parent/child resync: re-cut any child whose spikes now span more
     *  than one parent so the nesting invariant holds again, then re-derive
     *  the child<->parent maps (regenerated as .clp on Save).  Parent edits no
     *  longer do this implicitly; the user reassigns/consolidates parents and then
     *  refiberizes.  Independent of the parent and child undo stacks. */
    void repairNesting();
    /** After parents were merged: the folded parents' self children renamed, the
     *  child colours and the child<->parent maps re-derived.  mergeParents ends with
     *  it; the palette's Group (groupClusters) did not, and with the automatic
     *  renumbering off the children stayed filed under parents that no longer
     *  existed until the next hierarchy operation. */
    void refreshChildrenAfterParentMerge();
    /** Hierarchy > Repair Nesting: repairNesting() as one step of the undo history.
     *  @return whether the child labelling changed. */
    bool repairNestingAsStep();
    /** Shared core of repairNesting: collapse "loose" spikes (in a real parent but covered only
     *  by a reserve or straddling child) into their parent's self child (hierarchyfiles::selfChildOf: parent + 10000),
     *  preserving intact sub-structure, then rebuild child->parent and emit hierarchyChanged.
     *  Does NOT touch the child undo stack, so edit paths that record their own ChildEdit
     *  (e.g. a child recluster) call this directly; repairNesting wraps it with the undo reset. */
    void collapseToSelfChildren();
    /** Brings the children' names to the numbering of hierarchyfiles.h: every real
     *  parent's self child carries parent + 10000, and no other child keeps an id
     *  below 20000.  Renames only -- no spike changes child -- and carries the
     *  ids held outside the child layer (joint palette, scope order, colours)
     *  along.  Not an edit: nothing lands on the child layer's undo stack.
     *  Returns whether anything was renamed (the map in @p renamed, old -> new);
     *  the caller re-derives the parent<-child maps. */
    bool normaliseChildIds(QMap<int, int>* renamed = nullptr);
    /** How many children the load renumbered from the old numbering (0: none). */
    int childIdsUpgradedOnLoad() const { return childIdsUpgraded; }
    /** Stages an id file (.clu/.clc/.clp) for the commit unless @p path already
     *  holds @p ids (SaveThread).  Appends @p path to @p targets when staged. */
    bool stageIdTarget(const QString& path, int32_t header, const std::vector<int32_t>& ids,
                       bool force, std::vector<std::string>& targets, QString* error);
    /** Ensure childColorList has a deterministic (id-derived) colour for every
     *  current child id, so child edits/undo/redo never leave a child uncoloured. */
    void syncChildColors();
    /**True iff any cluster is currently masked.*/
    bool hasMask() const {return !maskedClusters.isEmpty();}

    // ── time-chunk curation ──────────────────────────────────────────────
    //  Splits the session into uniform chunkMinutes windows (matching
    //  parent-session) and, for each chunk, masks every cluster except those
    //  present in the chunk and foregrounds the chunk's clusters — so curation
    //  decisions are made on one chunk's clusters at a time.
    /**Enter chunk mode with uniform @p chunkMinutes windows.  @p overlapMinutes
     * extends each window on both sides; a cluster counts as present in a chunk
     * if it has >= @p minSpikes spikes inside the window.*/
    void enterChunkMode(double chunkMinutes, double overlapMinutes = 0.0, int minSpikes = 1);
    /**Leave chunk mode and clear the mask (all clusters active again).*/
    void exitChunkMode();
    /**True iff chunk mode is active.*/
    bool inChunkMode() const {return chunkMode;}
    /**Current chunk index (0-based) and the total number of chunks.*/
    int currentChunk() const {return currentChunkIndex;}
    int chunkCount() const {return nbChunks;}
    /**Step to the next / previous chunk; returns false at the ends.*/
    bool nextChunk();
    bool prevChunk();
    /**[t0,t1] of chunk @p index in recording units (samples).*/
    void chunkTimeWindow(int index, long& t0, long& t1) const;
    
    /**Manages the grouping of clusters.
    * @param clustersToGroup list of clusters to be grouped.
    * @param activeView the view in which the change has to be immediate.
    */
    /** Groups the given clusters; returns the id of the resulting merged
     *  cluster (>1), or -1 if nothing was merged. */
    int groupClusters(QList<int> clustersToGroup,KlustersView& activeView);

    /** Moves spikes from @p fromCluster whose 0-based .spk indices are in
     * @p spkFileIndices into @p toCluster. Updates undo/redo and all views. */
    void moveSpikeSubsetToCluster(int fromCluster,
                                   const QVector<int>& spkFileIndices,
                                   int toCluster,
                                   KlustersView& activeView);

    /**Manages the deletion of clusters, if @p clusterId is 0, the clusters are moved to cluster 0 (cluster of artifact)
    * if @p clusterId is , the clusters are moved to cluster 1 (cluster of noise).
    * @param clustersToDelete list of clusters to be deleted.
    * @param activeView the view in which the change has to be immediate.
    * @param clusterId the id of the cluster to where the clusteres in clustersToDelete will be moved.
    */
    void deleteClusters(QList<int> clustersToDelete,KlustersView& activeView,int clusterId);

    /**
    * Removes spikes from some clusters and assign them to the cluster 1, the cluster for the noise.
    * @param region the polygon defining the area containing the spikes corresponding to the noise.
    * @param clustersOfOrigin a list of the cluster numbers (in ascending order) identifying the clusters which
    * may contain spikes in the region.
    * @param dimensionX the dimension used as abscissa to display the clusters.
    * @param dimensionY the dimension used as ordinate to display the clusters.
    */
    void deleteNoise(const SpikeSelection& selection,const QList <int>& clustersOfOrigin);

    /**Polygon form: the scatter views' gesture, unchanged.*/
    void deleteNoise(QRegion& region,const QList <int>& clustersOfOrigin, int dimensionX, int dimensionY){
        deleteNoise(SpikeSelection(region,dimensionX,dimensionY),clustersOfOrigin);
    }

    /**
    * Removes spikes from some clusters and assign them to the cluster 0, the cluster for the artifact.
    * @param region the polygon defining the area containing the spikes corresponding to the noise.
    * @param clustersOfOrigin a list of the cluster numbers (in ascending order) identifying the clusters which
    * may contain spikes in the region.
    * @param dimensionX the dimension used as abscissa to display the clusters.
    * @param dimensionY the dimension used as ordinate to display the clusters.
    */
    void deleteArtifact(const SpikeSelection& selection,const QList <int>& clustersOfOrigin);

    /**Polygon form: the scatter views' gesture, unchanged.*/
    void deleteArtifact(QRegion& region,const QList <int>& clustersOfOrigin, int dimensionX, int dimensionY){
        deleteArtifact(SpikeSelection(region,dimensionX,dimensionY),clustersOfOrigin);
    }

    /**
    * Creates a new cluster out of existing ones.
    * @param region the polygon defining the area containing the spikes for the new cluster.
    * @param clustersOfOrigin a list of the cluster numbers identifying the clusters which
    * may contain spikes in the region.
    * @param dimensionX the dimension used as abscissa to display the clusters.
    * @param dimensionY the dimension used as ordinate to display the clusters.
    * @return the number of the newly created cluster.
    */
    /**Partitions @p clusterId into consecutive blocks of @p blockSeconds of
  * recording time, the blocks starting at the ORIGIN of the session (t=0) so
  * the same boundaries fall on every cluster and on every session recorded at
  * this sampling rate.  The cluster keeps its earliest occupied block and each
  * later occupied block becomes a new cluster; empty blocks produce nothing.
  * Runs on the active layer, so it partitions a parent or a child.
  * @return the number of clusters created (0 when the cluster occupies one
  * block or fewer, which is not an error).*/
    int partitionClusterByTime(int clusterId, double blockSeconds);

    /**Row-named form.
    * @return the new cluster's id (a child id in child scope), or 0 when the
    * selection produced no new cluster.*/
    int createNewCluster(const SpikeSelection& selection, const QList <int>& clustersOfOrigin);

    /**Polygon form: the scatter views' gesture, unchanged.*/
    int createNewCluster(QRegion& region, const QList <int>& clustersOfOrigin, int dimensionX, int dimensionY){
        return createNewCluster(SpikeSelection(region,dimensionX,dimensionY),clustersOfOrigin);
    }

    /**
    * Creates a new clusters out of existing ones. If the polygon of selection contains x clusters
    * x new clusters will be created.
    * @param region the polygon defining the area containing the spikes for the new cluster.
    * @param clustersOfOrigin a list of the cluster numbers identifying the clusters which
    * may contain spikes in the region.
    * @param dimensionX the dimension used as abscissa to display the clusters.
    * @param dimensionY the dimension used as ordinate to display the clusters.
    * @return a list of the numbers of the newly created clusters.
    */
    QList<int> createNewClusters(const SpikeSelection& selection, const QList <int>& clustersOfOrigin);

    /**Polygon form: the scatter views' gesture, unchanged.*/
    QList<int> createNewClusters(QRegion& region, const QList <int>& clustersOfOrigin, int dimensionX, int dimensionY){
        return createNewClusters(SpikeSelection(region,dimensionX,dimensionY),clustersOfOrigin);
    }

    /** DipSplit result summary — returned by dipSplitApply().
     *
     *  Two-cluster commit: dipsplit produces TWO new clusters at the
     *  palette tail and consumes the source.  leftId holds the
     *  label-0 spikes (smaller of the new IDs); rightId = leftId+1
     *  holds the label-1 spikes.
     */
    struct DipSplitResult {
        bool    accepted        = false;  ///< true if the split was committed
        int     sourceId        = 0;      ///< the cluster that was split
        int     leftId          = 0;      ///< new ID for label-0 spikes
        int     rightId         = 0;      ///< new ID for label-1 spikes (= leftId+1)
        int     n0              = 0;      ///< # label-0 spikes (now in leftId)
        int     n1              = 0;      ///< # label-1 spikes (now in rightId)
        int     bestPC          = -1;     ///< which PC (0-2) showed deepest valley
        double  bestDepth       = 0.0;    ///< valley depth in [0..1]
        double  mahal2P90       = 0.0;    ///< 90th-percentile Mahalanobis² of cluster
        double  chi2_90         = 0.0;    ///< reference χ²(d, 0.9)
        double  deltaBIC        = 0.0;    ///< BIC(k=1) - BIC(k=2);  > 0 ⇒ split better
        QString reason;                   ///< "split", "too_small", "not_bloated",
                                          ///< "no_valley", "small_child", "bic_worse",
                                          ///< "cluster_not_found", "bad_features"
    };

    /** Pure-decision output of dipSplitDecide() — captures whether the
     *  cluster should be split and, if so, exactly which spikes go where.
     *  Carries no Qt object identities; safe to keep across event-loop
     *  iterations and inspect for a "preview before commit" UI.
     */
    struct DipSplitDecision {
        bool             accepted     = false;
        int              clusterId    = -1;   ///< source cluster examined
        int              n0           = 0;    ///< size of label-0 half
        int              n1           = 0;    ///< size of label-1 half
        int              bestPC       = -1;
        double           bestDepth    = 0.0;
        double           mahal2P90    = 0.0;
        double           chi2_90      = 0.0;
        double           deltaBIC     = 0.0;
        QString          reason;              ///< same vocabulary as DipSplitResult
        std::vector<int> labels;              ///< 0/1 per cluster member, in
                                              ///< the order returned by spikePositions
        QList<dataType>  rowsByMember;        ///< 1-based feature row for each
                                              ///< entry in labels
    };

    /** Pure algorithm core: tests a cluster for hidden bimodality and
     *  returns a structured decision.  No side effects on KlustersDoc state.
     *  Used by the live-preview path: results are rendered as coloured
     *  discs over the scatter, then committed via dipSplitApply().
     */
    DipSplitDecision dipSplitDecide(int   clusterId,
                                     int   minSize      = 50,
                                     float bloatFactor  = 0.0f,
                                     float valleyThresh = 0.20f);

    /** Apply a pre-computed DipSplitDecision.  Splits the cluster
     *  according to D.labels, allocates a new ID, renames the source
     *  to the palette tail, fires view updates, and writes a curation
     *  log entry.
     *
     *  Used by the live-preview path: dipSplitDecide() runs once at
     *  preview entry, the preview shows the result, and Enter commits
     *  via dipSplitApply without re-running the algorithm.
     *
     *  Parameters minSize / bloatFactor / valleyThresh are passed in
     *  only so they can be recorded in the curation log alongside the
     *  decision metrics.  The decision itself was already made.
     *
     *  @pre  D.accepted must be true; otherwise the call is a no-op
     *        returning a result with accepted=false.
     */
    DipSplitResult dipSplitApply(const DipSplitDecision& D,
                                  int   minSize,
                                  float bloatFactor,
                                  float valleyThresh);

    /** Result of splitClusterByKnnVsReferences (palette + log payload). */
    struct KnnSplitResult {
        int            sourceId       = 0;     ///< source cluster, copied for the caller
        bool           accepted       = false; ///< true iff prepareUndo was called
        QList<int>     newClusters;            ///< new cluster IDs in creation order
        QList<int>     matchedReferences;      ///< parallel: refId each new cluster matched, or -1 for residual
        QList<int>     emptiedClusters;        ///< contains sourceId iff fully consumed
        int            nRefClusters   = 0;     ///< size of the reference pool (info)
        int            nRefSpikes     = 0;     ///< total spikes in the reference pool
        int            nResidual      = 0;     ///< size of the residual new cluster, 0 if absent
        QString        reason;                 ///< user-facing summary or error
    };

    /** N-way split using K-nearest-neighbour majority vote against a
     *  reference pool of well-isolated clusters.  Thin wrapper around
     *  Data::splitClusterByKnnVsReferences: validates the source via
     *  clusterHasMembers, runs the algorithm, then handles UI
     *  plumbing (palette colours, view notifications, doc-side undo,
     *  curation log) exactly the way dipSplitApply does — but
     *  generalised to N new clusters instead of 2.
     *
     *  @param sourceCluster      cluster id to split.
     *  @param K                  neighbours per source spike (>= 2).
     *  @param majorityThreshold  fraction of K votes needed to commit
     *                             a label (0.0–1.0).
     *  @param minNewClusterSize  smallest size for a new cluster;
     *                             smaller per-label groups fold into
     *                             the residual.
     *  @param minRefClusterSize  smallest reference-cluster size
     *                             (≥100 recommended — "well-isolated"). */
    KnnSplitResult splitClusterByKnnVsReferences(int    sourceCluster,
                                                 int    K,
                                                 double majorityThreshold,
                                                 int    minNewClusterSize,
                                                 int    minRefClusterSize);

    /** The ATOM-layer KNN split: partition @p sourceChild's spikes by KNN
     *  vote against reference ATOMS, each vote group becoming a new sibling
     *  child.  The child layer is named outright -- childData end to end,
     *  never data() -- the same layer-costume family as the watershed and
     *  the sorts.  The reference pool is the CHILD SCOPE's children when the
     *  curation matrices are child-scoped (joint scopes vote across their
     *  parents' children: references only classify, no spike moves into them),
     *  else the source's siblings.  Every new child lands under the source's
     *  parent -- the spikes keep their .clu labels -- so nothing straddles
     *  and repairNesting has nothing to do.  One self-snapshotting childData
     *  edit + one ChildEdit; Ctrl+Shift+Z reverts it whole.  The parent-stage
     *  curation logger stays out of the child layer for its own stated reason
     *  (its ids collide with child numerals). */
    KnnSplitResult splitChildByKnnVsReferences(int    sourceChild,
                                               int    K,
                                               double majorityThreshold,
                                               int    minNewClusterSize,
                                               int    minRefClusterSize);

    /** Result of stripByTemplate (status-bar payload). */
    struct TemplateStripResult {
        bool       accepted    = false; ///< true iff a cut was committed
        int        templateId  = 0;     ///< the designated template cluster
        int        nMatched    = 0;     ///< spikes accepted by every gate
        int        nCandidates = 0;     ///< spikes examined across all sources
        int        nRejectedAmplitude = 0; ///< passed distance, failed the amplitude window
        int        nRejectedChannel   = 0; ///< passed distance + amplitude, failed per-channel uniformity
        QList<int> sources;             ///< sources that contributed >= 1 matched spike
        QString    reason;              ///< user-facing summary or error
    };

    /** Template strip: designate @p templateCluster (of the ACTIVE layer) as a
     *  waveform template and pull, from each cluster in @p sourceClusters of
     *  the same layer, every spike whose normalized kernel-weighted residual
     *  against the template's MEDIAN waveform is <= @p maxDistance.  The
     *  comparison is restricted to the document's channel selection
     *  (selectedChannels(); all channels when none is selected).
     *
     *  Metric, per spike x over the selected channels' points p:
     *    w[p] = |T[p]|                                     (template magnitude)
     *    D(x) = sqrt(sum w (x-T)^2 / sum w) / sqrt(sum w T^2 / sum w)
     *  Dimensionless: 0 = identical, 1 = residual as large as the template
     *  (a flat spike scores exactly 1, so thresholds below 1 exclude the
     *  near-zero ones by construction).  No per-spike gain and no lag search
     *  -- amplitude and alignment differences count as distance, matching how
     *  median-waveform overlap reads in the waveform view.
     *
     *  Two optional acceptance gates tighten the pooled distance:
     *    amplitude window  g in [minAmplitudeRatio, maxAmplitudeRatio], with
     *      g = sum w x T / sum w T^2, the kernel-weighted matched gain
     *      (1 = template-sized, 0 = no template-shaped signal); pass 0 / a
     *      large value to disable either side;
     *    channel uniformity  every channel carrying >= 5% of the template's
     *      kernel energy must individually satisfy D_c <= maxChannelDistance
     *      (same construction per channel); 0 disables.  This stops a strong
     *      dominant-channel match from hiding a flank mismatch, since the
     *      kernel concentrates the pooled D where |T| is largest.
     *
     *  The cut itself is the row-named createNewClusters path -- the lasso's
     *  machinery -- so quiesce, undo (parent snapshot / one ChildEdit), the
     *  parent-scope curation log (algorithm "template_strip"), hierarchy
     *  refresh and the parked landing all behave exactly like a hand cut:
     *  With @p onePerSource, ONE NEW CLUSTER PER SOURCE, each product under
     *  its source's parent, so a joint child scope stays invariant-safe
     *  (nothing straddles).  Without it, the matches COMBINE into one product
     *  per parent in scope (one product total in parent scope) -- the sane
     *  shape for whole-scope strips, where per-source products would mint
     *  hundreds of clusters in one gesture and grind every per-cluster
     *  subsystem (and the descriptor budget) after a few passes.
     *  @p onChild names the layer outright and is cross-checked against the
     *  active clustering; a mismatch refuses rather than cutting the wrong
     *  layer (the id-collision family). */
    TemplateStripResult stripByTemplate(int              templateCluster,
                                        const QList<int>& sourceClusters,
                                        double           maxDistance,
                                        double           minAmplitudeRatio,
                                        double           maxAmplitudeRatio,
                                        double           maxChannelDistance,
                                        bool             onePerSource,
                                        bool             onChild);

    /** One reference cell's followers (detectBurstFollowers). */
    struct BurstFollowerSet {
        int            reference = 0;       ///< the cluster leading the bursts: where the spikes should be
        int            source    = 0;       ///< the cluster the followers are in now
        QSet<dataType> rows;                ///< the followers' 1-based feature rows
        double         expected  = 0.0;     ///< followers expected by chance
        long           bursts    = 0;       ///< bursts holding the followers
        double         expectedBursts = 0.0;
        double         pValue    = 1.0;     ///< Poisson tail of @c bursts under @c expectedBursts
        long           reversedBursts = 0;  ///< the count with the train run backwards (synchrony has no order)
        double         pOrder    = 1.0;     ///< even-split tail of @c bursts against @c reversedBursts
        bool           significant = false;
    };
    /** Result of detectBurstFollowers (non-mutating scan). */
    struct BurstFollowerResult {
        bool    ok = false;
        QString reason;                     ///< why it did not run
        BurstFollowerSet ofA, ofB;          ///< reference = the first / the second cluster
        long    bursts = 0, mixed = 0, collided = 0;
        double  minIsiMs = 0.0, maxIsiMs = 0.0;
    };
    /** Burst analysis of two similarly shaped parent clusters (burstfollowers.h):
     *  their spikes are pooled in time, every burst (consecutive intervals of at
     *  most @p maxIsiMs) is given to the cluster of its first spike, and the later
     *  spikes of the burst labelled as the other cluster are that reference
     *  cell's followers.  Bursts in which the two clusters fall closer than
     *  @p minIsiMs are left alone.  Each direction is tested against the count
     *  with one train shifted by 40 to 70 ms either way (unrelated firing) and
     *  against the count with the train run backwards (cells firing together,
     *  which has no order), and must be twice either.  Timing only: it reads
     *  no waveform and works in any feature space.  Non-mutating.
     *  With @p children the two ids are children (the .clc layer) and the rows
     *  and times are read from that layer; the two may have different parents. */
    BurstFollowerResult detectBurstFollowers(int clusterA, int clusterB,
                                             double minIsiMs, double maxIsiMs,
                                             bool children = false) const;

    /** Result of detectCoreCut (non-mutating scan). */
    struct CoreCutResult {
        bool           ok = false;          ///< the analysis ran (removed may still be empty)
        QString        reason;              ///< why it did not run, or why nothing is cut
        int            cluster = 0;
        long           total = 0;           ///< spikes of the cluster that were read
        long           ordered = 0;         ///< spikes that were ordered (all, or an evenly spaced subset)
        long           cut = 0;             ///< ordered spikes kept
        int            primaryChannel = -1; ///< 0-based, the channel the spikes were centred on
        int            cutChannel = -1;     ///< 0-based, the channel whose kurtosis onset set the cut
        bool           onGpu = false;       ///< the ordering ran on a GPU backend
        QSet<dataType> removed;             ///< 1-based feature rows of the spikes past the cut
    };
    /** The core of one cluster and the spikes that are not it (corecut.h): the
     *  spikes, centred on the first half crossing of their falling flank and
     *  seen through a tapered window around it on every channel, are put in the
     *  order in which each next one changes the cumulative mean waveform least,
     *  and the order is cut at the earliest onset of a rise in a channel's
     *  cumulative kurtosis.  Reads the waveforms of the space that is shown.
     *  With @p onChildLayer the id is a child (.clc).  Non-mutating. */
    CoreCutResult detectCoreCut(int cluster, bool onChildLayer = false);

    /** Result of detectWaveformOutliers (non-mutating scan). */
    struct WaveformOutlierResult {
        bool                    ok    = false; ///< true iff the scan ran to completion
        long long               total = 0;     ///< flagged spikes across all clusters
        int                     scored = 0;    ///< clusters that carried a usable template
        QMap<int, QVector<int>> byCluster;     ///< cluster id -> flagged 0-based .spk indices
        QString                 reason;         ///< user-facing summary or error
    };

    /** Waveform self-outlier scan (the INVERSE of the template strip): for each
     *  parent cluster in @p clusters, build its OWN median waveform template and
     *  flag every spike whose normalized kernel-weighted residual against that
     *  template exceeds a robust self-threshold.  Non-mutating -- returns the
     *  flagged 0-based .spk indices per cluster for the caller to confirm and
     *  act on (slotStripWaveformOutliers pools them, lifts each to its 1-based
     *  feature row and splits them off into ONE new cluster via the undoable
     *  createNewCluster -- the shed spikes stay inspectable rather than being
     *  dropped into the artifact bin).  The waveform counterpart of Strip Feature
     *  Outliers, and the interactive twin of fiber-kit's consolidate mode=shed.
     *
     *  Metric, per spike x over the selected channels' points p (same as
     *  stripByTemplate, but scored against the cluster's OWN median):
     *    w[p] = |T[p]| ;  D(x) = sqrt(sum w (x-T)^2 / sum w) / sqrt(sum w T^2 / sum w)
     *  D is one-sided and right-skewed, so the cut is the ROBUST tail
     *  median(D) + @p kMad * 1.4826 * MAD(D) -- not a symmetric sigma, which
     *  would misread a skewed non-negative distribution.  Channel restriction is
     *  the document's selection (selectedChannels(); all channels when none).
     *  A cluster with fewer than @p minSpikes spikes, a flat template, or a
     *  degenerate (zero-MAD) residual distribution is left untouched. */
    WaveformOutlierResult detectWaveformOutliers(const QList<int>& clusters,
                                                 double            kMad,
                                                 long              minSpikes);

    /** One spike flagged by detectResidualOutliers, with the term that caught
     *  it.  The two terms are complementary, so which one fired is part of the
     *  finding, not bookkeeping: the caller can shed them together or keep
     *  them apart for review. */
    struct ResidualFlag {
        int  index  = 0;      ///< 0-based .spk record index
        bool on     = false;  ///< exceeded the on-channel term's robust tail
        bool off    = false;  ///< exceeded the off-channel term's robust tail
        bool noGain = false;  ///< carried no template-shaped signal (a < minGain)
    };

    /** Result of detectResidualOutliers (non-mutating scan). */
    struct ResidualOutlierResult {
        bool      ok       = false;  ///< true iff the scan ran to completion
        long long total    = 0;      ///< flagged spikes, union of the terms
        int       scored   = 0;      ///< clusters that carried a usable template
        long long nOn      = 0;      ///< flagged by the on-channel term alone
        long long nOff     = 0;      ///< flagged by the off-channel term alone
        long long nBoth    = 0;      ///< flagged by both terms
        long long nNoGain  = 0;      ///< flagged for carrying no template-shaped signal
        int       templateId = 0;    ///< the designated seed cluster, 0 when each scored its own
        int       chunks   = 1;      ///< time chunks the scan ran in (1 = the whole session)
        bool      anyOffMargin = false; ///< some template left the off term something to look at
        bool      offBlind = false;  ///< the channel selection left the off term nothing to see
        QMap<int, QVector<ResidualFlag>> byCluster;  ///< cluster id -> its flagged spikes
        QStringList perCluster;      ///< one diagnostic line per scored cluster
        QString     reason;          ///< user-facing summary, caveat or error
    };

    /** Residual self-outlier scan: detectWaveformOutliers with the per-spike
     *  GAIN divided out and the residual power SPLIT by how much of the
     *  template each channel carries.  Non-mutating; parent scope; same read
     *  path and median-template construction.
     *
     *  Per cluster, over the document's channel selection (all channels when
     *  none), with T the cluster's own per-point median waveform:
     *    h[t]  = SQUARED Hamming taper of @p windowSamples centred on the
     *            template's peak sample, zero outside it (1 everywhere when
     *            0).  Squared because the taper is an AMPLITUDE weight and
     *            every form it enters below is quadratic.  Unlike the |T|
     *            point kernel of detectWaveformOutliers it is CHANNEL-FREE,
     *            so it does not vanish off-template -- which is exactly
     *            where a displaced intruder shows itself.
     *    E_c   = sum_t h T^2                      per-channel template energy
     *    u_c   = E_c / max_c E_c in [0,1]         the on-channel weight
     *    Eon   = sum_c u_c E_c
     *    a     = sum_c u_c sum_t h x T / Eon      per-spike gain, fitted
     *            ON-channel only so an intruder's off-channel energy cannot
     *            inflate it and shrink its own off-residual
     *    q_c   = sum_t h (x - a T)^2              per-channel residual power
     *    onr   = sum_c u_c       q_c / (a^2 Eon)
     *    offr  = sum_c (1 - u_c) q_c / (a^2 Eon)
     *  Both dimensionless and gain-free; 1 = residual as large as the
     *  template, the same convention as D.  u_c weights rather than splits, so
     *  a flank channel at half the energy feeds both terms in proportion.
     *
     *  Each term gets its OWN robust tail, median + k * 1.4826 * MAD
     *  (@p kOn, @p kOff; 0 disables that term), and the flagged sets are
     *  UNIONED -- they are complementary, and their sum scores below the
     *  on-channel term alone on the unit this was measured on.  Spikes whose
     *  gain falls below @p minGain carry no template-shaped signal, cannot be
     *  normalized by a^2, and are flagged outright and counted apart.
     *  Clusters below @p minSpikes, with a flat template, or with a
     *  degenerate (zero-MAD) term are left untouched.
     *
     *  A channel selection holding only the template's own channels leaves
     *  every u_c near 1 and the off-channel term nothing to see; that is
     *  reported as ResidualOutlierResult::offBlind rather than as a silent
     *  zero.
     *
     *  @p templateCluster, when > 1, designates a SEED -- the clean core the
     *  curator has already carved -- and changes both halves of the gesture.
     *  The template comes from the seed's median instead of each scored
     *  cluster's own, and with @p thresholdFromTemplate the CUT comes from the
     *  seed's own score distribution too, fixed across every scored cluster.
     *  The seed is removed from the scored list; it is never stripped.
     *
     *  Why both halves.  Without a seed the cluster supplies the shape it is
     *  judged against AND the spread it is judged by, so a mixture poisons
     *  them together.  Measured on the validated unit (template built from a
     *  deliberately contaminated pool): the on/off AUCs degrade gracefully to
     *  ~30% contamination (0.896/0.803 -> 0.807/0.720) and collapse at 50%
     *  (0.624/0.622) -- the breakdown point of the per-point median, past
     *  which the median waveform is no longer the dominant cell's.  Iterating
     *  the self-template recovers about half the loss in the 10-30% band but
     *  nothing at all at 50%, and sheds 16% of a CLEAN pool for no gain, so it
     *  is not the fix.  The threshold is the half an AUC cannot see: with a
     *  clean seed template but the scored cluster's own MAD, the cut climbs
     *  with the contamination (thr 0.147 -> 0.344 as junk goes 5% -> 50%) and
     *  the action quietly under-strips (precision 0.96, recall 0.32 at 50%).
     *  Taking the tail from the seed instead holds it flat, for a stable
     *  recall of 0.69 and a stable ~8.4% loss of real keepers at k=3 -- k on
     *  the seed's own distribution is a direct false-positive rate, which is a
     *  better-behaved knob than k on a mixture.  The seed's threshold never
     *  looks at the scored cluster, so a CONTAMINATED seed inflates the cut and
     *  under-strips silently; the seed has to be the clean one.
     *
     *  The tails are cut on a distribution of real spikes either way, so what
     *  is flagged is contamination only if the contamination is a minority of
     *  whichever cluster sites the tail -- judge a run by inspecting the
     *  product.
     *
     *  TIME CHUNKS.  @p chunkBoundsSec are the interior boundaries, in seconds,
     *  of the time chunks to run in (empty = one chunk, the whole session).  A
     *  cell's waveform drifts, so a session-wide median is the template of no
     *  moment in particular and the spread around it is drift plus
     *  contamination.  Per chunk, the template and the tails come from the
     *  cluster's spikes IN THAT CHUNK, and a seed is read in that chunk too.  A
     *  chunk holding fewer than @p minSpikes of the cluster's spikes borrows
     *  its neighbours: its reference window grows one chunk each way until it
     *  holds enough; the template and tails come from the window and only the
     *  chunk's own spikes are flagged from it.  With a fixed seed cut a chunk
     *  needs no statistic of its own and is scored as it stands.  The cluster
     *  as a whole must still reach @p minSpikes.
     *
     *  CHILDREN.  With @p onChildLayer the ids (and the seed) name children --
     *  the .clc layer -- and the scan reads that layer; the children of the
     *  artifact and noise bins are skipped as the bins themselves are.  The
     *  returned indices are .spk rows either way.  The caller passes no chunk
     *  boundaries for children: a child is scored whole. */
    ResidualOutlierResult detectResidualOutliers(const QList<int>& clusters,
                                                 double            kOn,
                                                 double            kOff,
                                                 double            minGain,
                                                 int               windowSamples,
                                                 long              minSpikes,
                                                 int               templateCluster,
                                                 bool              thresholdFromTemplate,
                                                 const std::vector<double>& chunkBoundsSec = {},
                                                 bool              onChildLayer = false);

    /** Result of computeResidualPreview (non-mutating).  All waveform traces are
     *  channel-major, length nChan*nSamp (channel c, sample s at c*nSamp + s),
     *  in raw .spk amplitude units, over ALL channels so they map 1:1 onto the
     *  waveform view's channel layout. */
    struct ResidualPreview {
        bool               ok    = false;
        int                nChan = 0;
        int                nSamp = 0;
        long               nUsed = 0;      ///< lassoed spikes averaged (may be a sample)
        QList<int>         basis;          ///< basis cluster ids; empty => residual to own mean
        std::vector<float> meanWave;       ///< mean lassoed waveform  x̄
        std::vector<float> fit;            ///< basis reconstruction   B·ā (zero when no basis)
        std::vector<float> resid;          ///< mean residual          x̄ − B·ā
        std::vector<float> residRms;       ///< per-sample residual RMS (spread envelope)
        double             medResidNorm = 0.0;  ///< median per-spike ||x − B·a||
        double             peakWave     = 0.0;  ///< max |mean waveform|
        double             peakResid    = 0.0;  ///< max |mean residual|
        QString            verdict;             ///< one-line user-facing read-out
    };

    /** Non-mutating waveform-space residual of a prospective cut, for the
     *  post-lasso preview.  For the @p featureRows just lassoed in the embedding
     *  view, read their .spk waveforms (sampled to @p maxSpikes) and fit each to
     *  the basis spanned by the mean waveforms of @p basisClusters by least
     *  squares (a = (BᵀB)⁻¹Bᵀx, ridge-stabilised); the residual x − B·a is what
     *  the basis does not explain.  A lassoed cloud that is just a mixture or a
     *  single of the basis cells collapses to the noise floor (flat mean
     *  residual); a genuine distinct unit leaves its own template in the
     *  residual.  With @p basisClusters empty the basis is the lassoed spikes'
     *  OWN mean, so the preview reports the group's spread instead (residRms).
     *  Parent scope; reads the current spike snapshot, mutates nothing. */
    ResidualPreview computeResidualPreview(const QSet<dataType>& featureRows,
                                           const QList<int>&     basisClusters,
                                           long                  maxSpikes = 600);

    /**Returns the number of dimensions of the data.*/
    int nbDimensions(){return clusteringData->nbOfDimensions();}

    /** Reverts the last user action.*/
    void undo();

    /** Reverts the last undo action.*/
    void redo();

    /**Returns the temporary file corresponding to the cluster file.*/
    QString temporaryFile() const {return tmpCluFile;}

    /** patch63 — last save error message.  Empty unless the most recent
     *  saveDocument() call returned a non-OK status, in which case this
     *  contains a human-readable description of the failing step (path,
     *  errno).  Surfaced in the SaveDoneEvent for the GUI to show. */
    QString lastSaveError() const { return lastSaveErrorMessage; }

    /**Returns the temporary file corresponding to the spike file.*/
    QString getSpikeFileName() const {return tmpSpikeFile;}

    /**Returns the maximum value for the time dimension in second.*/
    long maxTime() const{return clusteringData->maxTime();}

    /**Returns the total number of spikes of the current document.
    * @return the total number of spikes.
    */
    long totalNbOfSpikes() const { return clusteringData->totalNbOfSpikes();}

    /** Nearest-spike-in-time lookup for the trace view's normal-cursor pick.  Scans the ACTIVE
    * clustering layer (data()) across ALL clusters for the spike whose time — the feature
    * table's last/time dimension, in recording-unit samples — is closest to @p recordingSample,
    * and returns that spike's cluster id (in the same id space selectFromMatrix / addFromMatrix
    * expect), or -1 if the layer holds no spikes.  The optional out-params report the nearest
    * spike's time, the |delta| to the click (samples) and how many spikes were scanned, so the
    * caller applies its own click tolerance and builds the status-bar diagnostic.  O(nbSpikes)
    * single pass over the in-memory feature table.
    * @param recordingSample the clicked time in recording units (samples from recording start).
    * @param outNearestTime  if non-null, set to the nearest spike's time (recording units).
    * @param outDelta        if non-null, set to |outNearestTime - recordingSample| (samples), or -1 if no spikes.
    * @param outScanned      if non-null, set to the number of spikes scanned.
    * @return the nearest spike's cluster id, or -1 if the active layer has no spikes.
    */
    int clusterOfSpikeNearestTime(long recordingSample,
                                  long* outNearestTime = nullptr,
                                  long* outDelta = nullptr,
                                  long* outScanned = nullptr) const;

    /** Next / previous spike time (recording units) relative to @p recordingSample, across ALL
    * clusters of the ACTIVE layer — the global spike res.  nextSpikeTimeAfter returns the
    * smallest spike time STRICTLY GREATER than @p recordingSample; previousSpikeTimeBefore the
    * largest STRICTLY LESS; both return -1 when there is no spike in that direction (or no
    * spikes at all).  O(nbSpikes) single pass over the in-memory feature table.  Used by the
    * trace Prev/Next buttons to walk the whole recording's spikes when NO cluster is selected
    * (no overlay, no selection — just scroll the trace there). */
    long nextSpikeTimeAfter(long recordingSample) const;
    long previousSpikeTimeBefore(long recordingSample) const;

    class CloseDocumentEvent;
    friend class CloseDocumentEvent;

    CloseDocumentEvent* getCloseDocumentEvent(const QString& origin){
        return new CloseDocumentEvent(origin);
    }

    /**
    * Internal class use to send information to the main window to inform it that
    * the document could not be closed has there still have thread running.
    */
    class CloseDocumentEvent : public QEvent{
        //Only the method getCloseDocumentEvent of KlustersDoc has access to the private part of CloseDocumentEvent,
        //the constructor of CloseDocumentEvent being private, only this method con create a new CloseDocumentEvent
        friend CloseDocumentEvent* KlustersDoc::getCloseDocumentEvent(const QString& origin);

    public:
        QString methodOfOrigin(){return origin;}
        ~CloseDocumentEvent(){}

        explicit CloseDocumentEvent(const QString &methodOrigin):QEvent(QEvent::Type(QEvent::User + 400)),origin(methodOrigin){}

        QString origin;
    };

    /**Sets the auto saving on for the future documents to be opened.
    * @param interval saving interval.
    */
    void setAutoSaving(int interval){
        savingInterval = interval;
        autoSave = true;
    }
    
    /**Updates the time interval use for the auto saving of the document. Starts the auto saving if it was off.
    * @param interval saving interval.
    */
    void updateAutoSavingInterval(int interval);
    
    /**Stops the auto saving of the document and removes its rescue files.
   * @param currentDocument true if the auto saving is stopped only for the currently open document, false if it is
   * a change in the settings which triggered this call and therefore the auto saving is disabled completely.
   * @return always true (the rescue copy is written on the GUI thread; there is no thread to wait for).
   */
    bool stopAutoSaving(bool currentDocument = false);

    /** True while a save set up by prepareSave() has not been finished. */
    bool isSaving() const { return savePlan.valid; }

    /** Whether the open clustering differs from what is on disk: the unit and
     *  child ids against the .clu/.clc, each working copy (.spk/.res/.fet and the
     *  synced feature spaces) against its file, uncommitted realign batches,
     *  edited cluster information, collision marks not yet saved and template
     *  marks that differ from their sidecar.  Cheap when nothing changed (see
     *  filecommit::atParity).  The close prompt asks only when this is true. */
    bool differsFromDisk();

    /** The tree of local PCA spaces recorded for this clustering (formats/pct.md): its nodes as
     *  they are now, and a line on whether it is recorded. */
    const neurosuite::pcatree::Tree& pcaTreeNodes() const { return pcaTree.tree; }
    QString pcaTreeStatus() const;
    /**Sets the acquisition system gain.
    * @param acquisitionGain acquisition system gain.
    */
    void setGain(int acquisitionGain);
    
    /**Updates the time interval between time lines drawn in the cluster views for the time dimension.
  * @param step the interval to use in second.
  */
    void setTimeStepInSecond(int step);

    /**Initialize the position of the channels in the waveform views.
  * @param positions positions of the channels to use in the view set by the user in the settings dialog.
  */
    void setChannelPositions(QList<int>& positions);

    /**Returns the number of channels used.*/
    int nbOfchannels() const{return clusteringData->nbOfchannels();}

    /**Returns the recording sampling rate (Hz), or 0 if unknown.  Used by the
       native template generator for the .wti drift-window seconds coordinates.*/
    double getSamplingRate() const{return clusteringData->getSamplingRate();}

    /**Returns the total number of PCAs used
  * (number of channels times number of PCA by channel).*/
    int totalNbOfPCAs() const{return clusteringData->totalNbOfPCAs();}
    /** Per-feature variance for spikes in @p clusterId (delegates to Data). */
    QVector<double> computeFeatureVariancesForCluster(int clusterId) const {
        return clusteringData->featureVariancesForCluster(clusterId);
    }
    /** Per-feature variance pooled across all spikes in @p clusterIds. */
    QVector<double> computeFeatureVariancesForClusters(const QList<int>& clusterIds) const {
        return clusteringData->featureVariancesForClusters(clusterIds);
    }
    
    /**Makes all the internal changes due to a modification of the number of undo.
  * @param newNbUndo the future new number of undo.
  */
    void nbUndoChangedCleaning(int newNbUndo);

    /**Updates the background color used in the views.
  * @param backgroundColor color of the new background.
 */
    void setBackgroundColor(const QColor& backgroundColor);

    /**Sets the scatter plot marker size on all ClusterViews.*/
    void setMarkerSize(int size);

    /**Sets the selection polygon line width on all ClusterViews.*/
    void setSelectionLineWidth(int w);

    /**Creates the feature file to automatically recluster the clusters contained in @p clustersToRecluster.
  * @param clustersToRecluster list of clusters to recluster.
  * @param reclusteringFetFileName name for the reclustering fet file.
  * @return the creation status as a OpenSaveCreateReturnMessage enum.
  */
    int createFeatureFile(QList<int>& clustersToRecluster, const QString &reclusteringFetFileName);

    /** Most spikes of one reference that enter a recluster against references, for a mixed
     *  cluster of @p mixedSpikes: three times its size, and at least 1000. */
    static qint64 reclusterReferenceCap(qint64 mixedSpikes) { return std::max<qint64>(1000, 3 * mixedSpikes); }
    /** The feature file of a recluster against references (Data::createFeatureFileAgainst), of the
     *  active clustering.  Same return values as createFeatureFile. */
    int createFeatureFileAgainst(int mixed, const QList<int>& references, const QString& reclusteringFetFileName);
    /** The NEXT integrateReclusteredClusters is of a recluster against references: only the mixed
     *  cluster changes (the list handed in is narrowed to it).  Consumed by that call. */
    void setReclusterAgainst(bool on) { reclusterAgainst = on; }
    /** A cap on the pooled spikes per reference for the next createFeatureFileAgainst, in place
     *  of reclusterReferenceCap() (0 = that rule).  For tests; consumed by that call. */
    void setReclusterReferenceCapOverride(int cap) { reclusterReferenceCapOverride = cap; }
    /** What the last recluster against references found. */
    const Data::ReclusterAgainstReport& reclusterAgainstReport() const { return lastReclusterAgainst; }
    /** The id the piece created as @p piece has NOW: the automatic renumber that follows an edit
     *  gives the new clusters other ids.  @p piece itself when its spikes cannot be found. */
    int reclusterAgainstCurrentId(int piece) const;

    /** The recluster SUB-SESSION (klustersdoc_subsession.cpp): the selected clusters' spikes of the
     *  ACTIVE layer written as a session of their own under @p tmpBase (dir + base name), so that a
     *  fiber-kit plan runs on them unmodified -- row subsets of every .res/.spk/.fet of the group in
     *  time order, a seed .clu (@p variant / @p tag name it), copies of the parameter files, symlinks to
     *  the recording and the per-group models -- plus the open clustering's features at @p fetPath
     *  (the built-in recluster's file, whose name the finish path turns into the final .clu's).  Fills
     *  the recluster table in the same (time) order, so integrateReclusteredClusters maps the engine's
     *  .clu back by position.  Returns OK / CREATION_ERROR (with @p error).
     *  @p refine (a `refine` plugin, KlustersPlugin::refines): @p clustersToRecluster are ATOMS (the
     *  caller converted the selected parents with childrenOf); the recluster target is the child layer
     *  whatever the scope, the seed .clu carries the children' PARENT ids and a seed .clc/.clp the children, so
     *  the engine sees the units whole and keeps the children it does not examine.  The finish path reads
     *  the engine's final .clc as the new children (installRefinedChildren). */
    int createReclusterSubsession(QList<int>& clustersToRecluster, const QString& tmpBase, const QString& fetPath,
                                  const QString& variant, const QString& tag, QStringList* written = nullptr,
                                  QString* error = nullptr, bool refine = false);
    /** Removes every file / link `<tmpBase>.*` -- the sub-session and whatever the engine wrote under it.
     *  Returns how many. */
    static int removeReclusterSubsession(const QString& tmpBase);
    /** A copy of the session YAML put beside a group's files (the recluster sub-session, KlustaKwik's
     *  temporary YAML) is a flat session of its own there: its databank key, when it names another
     *  layout, is set to flat (databank.hpp).  False when it could not be rewritten. */
    static bool markYamlCopyFlat(const QString& yamlPath);
    /** A hierarchical plan's children, after integrateReclusteredClusters took its .clu as the new parents:
     *  reads the final .clc at @p clcPath (one id per sub-session spike, the rows of the last
     *  createReclusterSubsession) and writes them, renumbered above the child layer's highest id, as the
     *  children of those spikes -- each nests in the parent the .clu gave the same spike, so the maps the
     *  following reclusteringUpdate derives are consistent.  Parent-scope reclusters of a hierarchical
     *  session only (a child-scope recluster takes the .clu as its children).  Returns the number of children
     *  installed, 0 when skipped, -1 on a bad file (with @p error). */
    int integrateReclusteredChildren(const QString& clcPath, QString* error = nullptr);
    /** Feature spaces an engine WROTE in the sub-session (`<tmpBase>.fet.<method>.<g>` whose method is
     *  none the export copied in, nor Klusters' own): each becomes, or updates, the session-level
     *  `<base>.fet.<method>.<g>` -- the sub-session's rows scattered to their spikes, zeros elsewhere
     *  (the time column filled on creation), so the Space selector lists it.  Call before the sub-session
     *  is removed; parent- and child-scope alike.  Returns the number carried back (-1: @p error). */
    int carryBackSubsessionFeatures(const QString& tmpBase, QStringList* created = nullptr, QString* error = nullptr);
    /** A `refine` run's result: the engine's final .clc (`<fetPath>` with .fet. -> .clc.) becomes the
     *  .clu the recluster integrates (copied over `<fetPath>` with .fet. -> .clu.), so the child-layer
     *  recluster path installs its children under the parents they belong to.  False (with @p error)
     *  when the engine delivered no .clc or one of the wrong length. */
    bool stageRefinedChildren(const QString& fetPath, QString* error = nullptr);

    /** patch76 — build a mean-subtracted sub-dimensional feature file
     *  for a single cluster.  Each spike's feature vector is centered
     *  on the cluster mean, projected onto the top K eigenvectors of
     *  the residual covariance, and written as int64 to the .fet file
     *  alongside the original timestamp.
     *  Returns one of the standard enum codes (OK / OPEN_ERROR /
     *  CREATION_ERROR).  The actual number of dimensions written (K+1
     *  on success) is returned via the *nDimWritten out-parameter; it
     *  is NOT the function's return value because that would collide
     *  with the enum codes (CREATION_ERROR=8 etc.).
     */
    int createMeanSubtractedSubdimFeatureFile(
        int clusterId, int K,
        const QString& reclusteringFetFileName,
        int* nDimWritten = nullptr,
        QVector<double>* eigvalsOut = nullptr);

    /** Raw-waveform, median-centred variant of the sub-dimensional path.
     *  Pools the spikes of all @p clusterIds before taking the median.
     *  Same return/out-parameter contract as
     *  createMeanSubtractedSubdimFeatureFile. */
    int createMedianWaveformResidualFeatureFile(
        const QList<int>& clusterIds, int K,
        const QString& reclusteringFetFileName,
        int* nDimWritten = nullptr,
        QVector<double>* eigvalsOut = nullptr);

    /** Shift all timestamps for @p clusterId by @p deltaSamples (±1 etc.).
     *  Updates .res and .fet (time feature column). Marks doc modified. */
    bool nudgeClusterTimestamps(int clusterId, int deltaSamples);
    /** Spikes the last nudge left where they were: moved by the nudge they would have passed the
     *  spike of the row before or after them, and the .res stays in time order (resorder.h). */
    int64_t lastNudgeHeldBack() const { return nudgeHeldBack; }

    /** True iff @p clusterId is registered in clusterInfoMap with at
     *  least one spike.  Used by slotRecluster as a pre-launch
     *  validation step — the cluster palette reads from
     *  spikesByCluster while createFeatureFile reads from
     *  clusterInfoMap, and these can desync (e.g. after a curation
     *  rollback, an undone merge/split, or an aborted reorder),
     *  producing an empty .fet that triggers a cryptic KK abort.
     *  Nudge does not itself desync the map; if recluster fails right
     *  after a nudge the desync predates it.  See
     *  KlustersApp::slotRecluster. */
    bool clusterHasMembers(int clusterId) const;
    /** Like clusterHasMembers, but queries the ACTIVE clustering (childData in
     *  hierarchical mode) rather than the parent.  The recluster guard uses this
     *  so a child id -- which never exists in the parent clustering -- is
     *  validated against the child clustering that actually owns it. */
    bool activeClusterHasMembers(int clusterId) const;
    /** Repairs a row-table/cluster-map desync on the active clustering in
     *  memory (the save+reopen equivalent) so a partial-commit desync need not
     *  force a disk round-trip before reclustering. */
    void resyncActiveClusterInfoMap();
    /** True while an in-flight recluster targets the child (child) layer; lets the
     *  exit handler land focus on the new children in the child palette instead of
     *  the parent list.  Valid until reclusteringUpdate consumes the pin. */
    bool reclusterTargetIsChild() const { return reclusterTarget && reclusterTarget == childData; }

    /**
     * Re-aligns the spikes of @p clusterId to their true peak position.
     *
     * For each spike: reads the waveform from .spk.N, finds the true peak,
     * computes the shift, re-extracts the waveform at the corrected offset
     * from the raw .dat file, updates .res.N / .spk.N in place, and calls
     * process_refeaturize to recompute features using the saved .pca.N file.
     * If a timestamp change would violate sorted order, the affected pair
     * of entries in .res/.spk/.clu/.fet is swapped.  The in-memory arrays
     * (features, spikesByCluster) are updated accordingly.
     *
     * @param clusterId   Cluster to realign.
     * @param logOut      Receives human-readable progress / warning messages.
     * @param nShifted    Set to the number of spikes that were shifted.
     * @param liveLog     Optional callback invoked for every progress line so
     *                    the caller can stream output to a UI in real time.
     *                    Second arg is true for warnings/errors, false for
     *                    informational messages.
     * @param args        Extra command-line args passed through to the
     *                    underlying process_refeaturize invocation.
     * @param meanBefore  If non-null, populated with the per-sample mean
     *                    waveform from before the realignment.
     * @param meanAfter   If non-null, populated with the per-sample mean
     *                    waveform from after the realignment.
     * @param backupBase  If non-null, set to the basename of the on-disk
     *                    backup created so the caller can offer a revert.
     * @return true on success.
     */
    bool realignSpikes(int clusterId, QString& logOut, int& nShifted,
                       std::function<void(const QString&,bool)> liveLog = nullptr,
                       const QString& args = QString(),
                       QVector<float>* meanBefore = nullptr,
                       QVector<float>* meanAfter  = nullptr,
                       QString*        backupBase  = nullptr);

    /** What a merge put under its largest cluster: noted by groupClusters() for the
     *  cluster the merge gave, so that the automatic realign can align those spikes to
     *  the largest cluster's instead of realigning the whole (the size limit of the
     *  automatic realign, Preferences > Realignment). */
    struct MergePart {
        std::vector<int64_t> rows;   ///< 0-based rows of every merged cluster but the largest
        qint64 mergedSize = 0;       ///< spikes of the cluster the merge gave
    };
    /** The merges noted since the last call, by the id of the cluster each gave; they
     *  are forgotten.  (An id renumbered or a cluster edited since is no longer the
     *  merge's: compare mergedSize with the cluster's size before using one.) */
    QHash<int, MergePart> takeMergeParts();
    /** For each cluster of @p parts, the next realignSpikes() of it moves only those
     *  rows (0-based; those of them that are in the cluster): each is aligned to the
     *  mean waveform of the cluster's OTHER spikes, which do not move.  One-shot per
     *  cluster; with no other spike in the cluster the realign is the usual one.
     *  REPLACES what was set before: whoever starts a realign job sets its parts
     *  (none, for a realign of whole clusters) and clears them when the job is over,
     *  so that none is left for a later realign of the same cluster. */
    void setRealignParts(QHash<int, std::vector<int64_t>> parts);
    /** Spikes of parent cluster @p clusterId (0 when there is none). */
    qint64 parentClusterSize(int clusterId) const;

    /**Invalidates the in-memory waveform cache for @p clusterId.
     * Call this after any in-place modification of the .spk file (e.g. after
     * spike realignment) so the waveform viewer re-reads from disk.
     */
    void invalidateWaveformCache(int clusterId);
    void invalidateCorrelogramCache(int clusterId);
    /**Raises clusterFeaturesReprojected(clusterId) on the GUI thread.  Realign's
     * feature commit runs on the worker thread, so its completion handlers (in
     * KlustersApp, main thread) call this after the commit to notify the error
     * matrix — synchronously, before the matrix update, avoiding the queued-event
     * race a worker-thread emit would introduce.*/
    void notifyClusterFeaturesReprojected(int clusterId);

    /** End-of-cycle refeaturization for a completed realign batch (or a
     *  single realign job -- a one-cluster cycle).  The per-cluster commits
     *  rewrite feature rows on the worker thread and deliberately leave the
     *  dimension extrema alone; this runs ONE extrema pass over every touched
     *  cluster on the parent layer, and mirrors it onto the child layer when
     *  one exists (the commit mirrored the rows there too).  Call on the GUI
     *  thread after the worker has finished committing, BEFORE the view
     *  refresh that reads the extrema. */
    void refeaturizeRealignedClusters(const QList<int>& parents);

    // ── Pending realignment ────────────────────────────────────────────────
    /** One row a realign rewrote: what it wrote and what was there before, so that the
     *  row can be put either way (realignApplyRows in klustersdoc_realign.cpp).  The
     *  waveform records are the .spk's bytes (int16, sample-major); the new one is the
     *  record the Data-side SpkOverlay shows, shared, and a row whose waveform did not
     *  change shares one record for both. */
    struct PendingSpkRecord {
        int64_t              destPos;   // 0-based row in the files
        int64_t              ts;        // new time for the .res
        std::vector<int64_t> fetRow;    // new row for the .fet (length timeDim, the time last)
        std::shared_ptr<const QByteArray> spk;       // new row for the .spk
        // --- what was there ---
        int64_t              origTs;
        QList<dataType>      origFet;   // feature values (length nFeatCols)
        std::shared_ptr<const QByteArray> origSpk;
    };

    /** The rows of one realign of one cluster, in the space it ran in. */
    struct PendingRealign {
        QString method;              ///< the space the realign ran in (its working copies hold the rows)
        int     clusterId     = 0;   ///< the cluster realigned, on the layer that was active
        bool    onChildLayer  = false;
        int     logIdx        = -1;  ///< its entry in the curation log (-1: none)
        int     nChan         = 0;
        int     nSamp         = 0;
        int64_t bytesPerSpike = 0;
        int     spkElems      = 0;
        int     timeDim       = 0;
        int     nFeatCols     = 0;
        std::vector<PendingSpkRecord> records;
    };

    /** Make the realigns done since the last call undo steps (GUI thread, once the job
     *  that ran them is over): one step for all of them, and with @p joinPrevious the
     *  step of the edit before them (the automatic realign after a merge).  Returns how
     *  many.  The oldest realign steps are dropped while they keep more than the
     *  preference allows (Configuration::getRealignUndoMemoryMB). */
    int recordRealignUndo(bool joinPrevious = false);
    /** Forget how to undo the realigns so far: their rows no longer describe the files
     *  (a nudge rewrote them).  Other steps stay. */
    void dropRealignUndo();

    /** True when realignment results are waiting to be written to disk. */
    bool hasPendingRealign() const { return !pendingRealign.empty(); }

    // ── Feature spaces ───────────────────────────────────────────────────
    // A group can carry several method "spaces" (standard, stderiv_C5, a _D lag
    // space, ...): each its own .fet (and .spk, .pca) over the SAME spikes in
    // the same row order.  The document can load another space's .fet/.spk while
    // keeping its cluster assignment, so one curation can be inspected through
    // several feature spaces.  The .clu (and Save) always stays with the method
    // it was opened under — cluMethod().

    /** One method space found on disk for the open group. */
    struct FeatureSpace {
        QString method;        ///< e.g. "standard", "stderiv_C5", "stderiv_C5_D34"
        QString fetPath;       ///< the .fet to load
        QString spkPath;       ///< the .spk its waveforms come from (custody-resolved)
        QString spkMethod;     ///< token the .spk was found under (may differ: _D, fallback)
        bool    usable = false;
        /** The .fet is a projection of the waveforms through a readable basis
         *  (.pca.<method>): it is re-projected by a sync and a follow.  False for
         *  a DETACHED space -- a per-spike feature table with no basis, such as
         *  parent-manifold's .fet.manifold.<g> (snr, lag, position, ...): it can be
         *  shown and cut, its features stay as they are when spikes move and only
         *  its time (and phase) column follows the spike times; realign and nudge
         *  do not run in it. */
        bool    projection = true;
        bool    synced = false;  ///< reads working copies synced this session
        bool    syncStale = false; ///< synced, but spike times changed since (sync again)
        QString reason;        ///< why it is not usable (tooltip text)
    };
    /** Every <base>.fet.<method>.<group> next to the document, the .clu's own
     *  method first, each checked against the open spike count and waveform
     *  geometry.  The .clu's own entry points at the pending copies, so it carries
     *  any unsaved realign / nudge. */
    QList<FeatureSpace> availableFeatureSpaces() const;
    /** The waveform files of the usable feature spaces other than the shown one, each once and
     *  only when it is on disk at the group's geometry: the pair records of the curation log
     *  compute their matrices in each (Data::pairEvidence).  Cached until the shown .spk or the
     *  spike times change. */
    QList<PairShapeSource> pairShapeSources() const;
    /** Method the .clu was opened (and is saved) under. */
    const QString& cluMethod() const { return originMethod; }
    /** Method whose .fet/.spk are currently loaded. */
    const QString& activeFeatureMethod() const { return activeMethod; }

    // ── collision rows shown as their own unit's spike (klustersdoc_spkc.cpp) ──
    /** What rebuildCollisionRows() found and did. */
    struct CollisionRowsReport {
        QString eapPath;                    ///< the .eap read (the stage's, else the base one)
        bool    eapFound = false;
        QString skipped;                    ///< why nothing was corrected although an .eap exists
        qint64  collisionRows = 0;          ///< rows with two or more classes
        qint64  corrected = 0;              ///< of them, rows with at least one partner subtracted
        int     partnersFitted = 0;         ///< partners that had a template
        int     partnersSubtracted = 0;     ///< of them, fits that were accepted
        int     partnersWithoutTemplate = 0;
        qint64  rowsWithoutOwnTemplate = 0; ///< collision rows left raw: their own unit has no template
        int     offsetsDiffer = 0;          ///< accepted fits whose whole-sample offset is not the .eap's
        QVector<int> offsetDeltas = QVector<int>(9, 0);   ///< accepted fits by (fitted - searched-from) offset, -4 .. +4
        qint64  featuresProjected = 0;      ///< corrected rows whose feature row was re-projected from the corrected record
        qint64  featuresRestored = 0;       ///< rows no longer corrected whose feature row was put back
        QString featuresSkipped;            ///< why no feature row was touched (no basis for the shown space, ...)
        qint64  rowsMoved = 0;              ///< collision rows whose time is not the one the .eap was written for
        int     classesMoved = 0;           ///< partner classes whose unit moved since then (its rows' median time change)
        QString decidedIn;                  ///< the standard .spk whose fits decided (empty: the shown space decided)
        qint64  notFittedInRaw = 0;         ///< collision rows left as they are: the raw records could not fit them
        int     refusedHere = 0;            ///< partners the raw records took that had no positive amplitude here
        qint64  milliseconds = 0;
    };
    /** Rebuilds the corrected record of every collision row of the open stage --
     *  a row whose .eap row names two or more template classes -- from the raw
     *  records, the .eap and the clustering as they are now, and has both Data
     *  layers serve them in place of the .spk's.  The .spk and the .eap are not
     *  written.  With no .eap, or one that does not fit the session, the
     *  corrected rows are dropped.  False when nothing was built. */
    bool rebuildCollisionRows(CollisionRowsReport* report = nullptr);
    /** rebuildCollisionRows() when the preference asks for corrected rows, else
     *  drops them; then has the views of every cluster that held or holds one
     *  fetch its waveforms again.  Called after open, a space switch, a save and
     *  a preference change -- whenever the records read or the rule changed. */
    void refreshCollisionRows();
    /** True when the clustering has changed since the corrected rows were built (a move, a
     *  merge, a split, an undo): which unit a row is, and which rows make a template, may no
     *  longer be what they were built on.  Always false without an .eap or with the preference
     *  off.  The application polls it when idle and calls refreshCollisionRows(). */
    bool collisionRowsOutdated() const;
    /** Preferences > Cluster view > "Fit collision rows only when a stage opens and on demand", for
     *  a session that has corrected rows.  An edit of the clustering then does not outdate them (a
     *  realign or nudge is followed, as with "keep each partner's fit"), and no Save fits them. */
    bool collisionFitOnDemand() const;
    /** True, on demand only, when something has changed since the rows were fitted -- a move was
     *  followed or the clustering was edited: the partners are subtracted as last fitted.  The
     *  Save then leaves the partners' own spikes (.spkr, .fetr) for the Save after the next fit. */
    bool collisionRowsDeferred() const;
    /** A collision row's partner as the trace view draws it: the second spike a row holds, which is
     *  no row of its own (the .eap names it by an offset from its row). */
    struct CollisionPartnerMark {
        qint64 time = 0;             ///< the partner's peak, recording samples: the row's time + the fitted offset
        qint64 rowTime = 0;          ///< the row it lies in
        int    rowCluster = 0;       ///< the row's cluster, at the fit
        int    partnerCluster = -1;  ///< the partner's cluster, at the fit (-1: not known)
        bool   fitted = false;       ///< the row was fitted: @c time is where the fit put the partner; else the table's offset
        /** With @c withFit and a space the trace can be compared with: what the fit takes out of
         *  the row -- the partner's template at its fitted size and shift, in the row's window
         *  (sample-major, @c nSamp x @c nChan, the row's time at sample @c peak).  Else empty. */
        std::vector<float> part;
        int nSamp = 0, nChan = 0, peak = 0;
    };
    /** The partners of the fitted collision rows whose own peak is between @p start and @p end
     *  (recording samples, inclusive), by time.  From the last fit, moved with the rows since. */
    std::vector<CollisionPartnerMark> collisionPartnersBetween(qint64 start, qint64 end, bool withFit) const;
    /** True when what a fit takes out of a row can be drawn on the trace: the space shown holds
     *  the recording's own samples (a `standard` space, not super-sampled, not lagged). */
    bool collisionFitDrawable() const;
    /** The time of the nearest fitted collision row after (@p forward) or before @p from in which
     *  one of @p clusters is the row's unit or the partner's; any cluster when the list is empty.
     *  -1 when there is none. */
    qint64 nextCollisionTime(qint64 from, bool forward, const QList<int>& clusters) const;
    /** True when a fitted row is no longer at the time it was fitted or last followed at: something
     *  moved it without collisionRowsMoved().  The offsets a Save without a fit would write for it
     *  are of the old time, so the Save fits first.  Never true after a rebuild or a follow. */
    bool collisionRowsBehindTimes() const;
    /** The records or the times the corrected rows were built from have changed (a realign, a nudge):
     *  they are outdated, and the application's idle poll rebuilds them once nothing else runs.
     *  One edit can end in a dozen realigns, one after the other; rebuilding after each -- every
     *  collided spike of the group, each time -- made the edit wait for all of them. */
    void markCollisionRowsOutdated() { collisionRowsBuiltOn.reset(); }
    /** Spikes were moved in time and cut again (a realign, a nudge).  With Preferences > Cluster view >
     *  "After a realign or nudge keep each partner's fit" the rows that moved are corrected again by
     *  followCollisionRows(); else, or when that cannot be done, the rows are marked outdated. */
    void collisionRowsMoved();
    /** Corrects again every collision row whose time is no longer the one it was fitted at: its record
     *  as it is now, less each accepted partner at its fitted size and template, where it now lies in
     *  the row's window (its fitted place less the row's move).  Nothing is fitted; the rows that did
     *  not move are not touched.  Exact as long as the templates are the ones of the last rebuild, so
     *  it is refused (-1) once the clustering has changed since; else the number of rows followed. */
    qint64 followCollisionRows();
    /** True when a move was followed since the last rebuild: the offsets and sizes are the last
     *  rebuild's, carried along.  A save rebuilds first. */
    bool collisionRowsFollowed() const { return collisionRowsFollowedFlag; }
    qint64 collisionRowsFollowedTotal() const { return collisionRowsFollowedCount; }
    /** What the last rebuild found, and how many rebuilds this session has had. */
    const CollisionRowsReport& collisionRowsLastReport() const { return lastCollisionReport; }
    /** Rows the last realign measured on their corrected record instead of the raw one. */
    int realignMeasuredCorrectedRows() const { return realignRowsMeasuredCorrected; }
    int collisionRowsBuildCount() const { return collisionRowBuilds; }
    /** Counts every change of the collision table itself (a mark made or taken out, a save,
     *  another session): what is drawn from the table -- the trace view's partners, the rows
     *  Show Only Collisions leaves -- is made again when it moves. */
    int collisionTableGeneration() const { return eapRowsGeneration; }
    /** Corrected rows served now (0 when hidden, stale or none). */
    qint64 collisionRowsActive() const;
    /** True when corrected rows are held for another .spk than the one read now. */
    bool collisionRowsStale() const;
    /** What a Save writes of the collision table: the stage's .eap with the offsets the last
     *  rebuild fitted brought to the times being saved, and the marks not yet saved (with the
     *  classes they made, for the .tcl).  Staged by saveDocument in the save's own commit. */
    struct CollisionSave {
        bool                     write = false;     ///< something differs from the file
        std::string              eapTarget;         ///< the stage's own .eap of the clustering saved
        neurofileio::EapFile     eap;
        bool                     writeTcl = false;  ///< the marks made classes
        std::string              tclTarget;
        neurofileio::TclRegistry tcl;
        bool                     marks = false;     ///< pending marks are in it
        bool                     marksOnly = false; ///< the preference is off: only the marks
        std::vector<qint64>      refTimes;          ///< the times the offsets hold for (not marksOnly)
        int                      changed = 0;       ///< offsets rewritten
        qint64                   markedRows = 0, markedCells = 0;
    };
    /** The collision table a Save of @p cluUrl writes (@p marksOnly: only the marks not yet
     *  saved -- what Save does while the preference is off).  On the GUI thread (it reads the
     *  times).  True with out.write false when there is nothing to write; false with @p error
     *  when the table cannot be written (the rest of the save goes ahead, the marks stay). */
    bool collisionTableToSave(const QString& cluUrl, bool marksOnly, CollisionSave& out, QString* error) const;
    /** After a save that wrote @p saved: the marks are no longer pending and the offsets hold
     *  for the times saved. */
    void applySavedCollisionTable(const CollisionSave& saved);
    /** The stage's .eap, else (a stage without one) the untagged base .eap; @p inherited says which. */
    QString stageEapPath(bool* inherited = nullptr) const;
    /** Writes the corrected rows shown now as a sparse .spkc at @p path (an empty one when there are none). */
    bool writeSpkc(const QString& path, QString* error = nullptr) const;
    /** Row @p row (0-based) as every reader gets it (@p served) and as the .spk holds it
     *  (@p raw); they differ only for a corrected collision row.  False on a read error. */
    bool spikeRecord(qint64 row, std::vector<int16_t>& served, std::vector<int16_t>& raw) const;
    /** The feature values row @p row (0-based) has in memory, without the time column. */
    QVector<double> spikeFeatures(qint64 row) const;
    /** <base>.spkc.<method>.<group>[.<stage>] of the open stage. */
    QString spkcPathFor(const QString& method) const;

    // ── one spike held by more than one row (klustersdoc_duplicates.cpp) ──
    /** What scanDuplicateSpikes() found.  Nothing is changed by the scan. */
    struct DuplicateScan {
        bool    ok = false;
        QString reason;
        qint64  scanned = 0;              ///< rows looked at
        qint64  toleranceSamples = 0;     ///< rows of a cluster this near in time are one spike
        qint64  runs = 0;                 ///< spikes held by more than one row
        qint64  atOneTime = 0;            ///< ... of which the rows have the very same time
        QSet<dataType> extras;            ///< the rows too many (1-based feature rows): every row of a run but the one kept
        QHash<int, qint64> extrasOf;      ///< per selected cluster (or child)
        QList<QList<qint64>> runRows;     ///< each run's rows (0-based), the one kept first
        qint64  acrossClusters = 0;       ///< pairs of rows this near in time in two different clusters (not changed)
        QHash<QString, qint64> acrossPairs;  ///< "a+b" -> pairs, for the selected clusters
    };
    /** Looks in each of @p clusters (children of the child layer when @p children) for rows
     *  within @p toleranceMs of each other: closer than a neuron fires twice, so one spike
     *  detected more than once (duplicatespikes.h).  Of each run the row most like the
     *  cluster's template around it is kept, the lowest row when they tie. */
    DuplicateScan scanDuplicateSpikes(const QList<int>& clusters, bool children, double toleranceMs = 0.2);

    // ── the partner's spike of a collision row (klustersdoc_residuals.cpp, formats/spkr.md) ──
    /** What rebuildResiduals() did. */
    struct ResidualReport {
        bool    ok = false;
        QString reason;                 ///< why nothing was built
        qint64  wanted = 0;             ///< rows with a fitted partner
        qint64  computed = 0;           ///< records made now
        qint64  kept = 0;               ///< records still valid (same time, cluster, partner and offset)
        qint64  dropped = 0;            ///< records of rows that no longer have a fitted partner
        qint64  withoutNeighbours = 0;  ///< rows left out: their cluster has too few clean spikes
        qint64  outOfRecording = 0;     ///< windows that fall outside the recording (zeros)
        qint64  recovered = 0;          ///< residual spikes no row holds
        qint64  detected = 0;           ///< ... that the partner's cluster already has as a row of its own
        qint64  repeated = 0;           ///< ... that an earlier collision row's residual already holds
        bool    fromRecording = false;  ///< cut from the .fil, centred on the partner; else from the .spk, offset 0
        QString source;                 ///< the file the windows were cut from
        double  edgeOfResiduals = 0.0;  ///< median |mean of a record's first and last 4 samples|, the records made now
        double  edgeOfRecords = 0.0;    ///< ... and the same rows' .spk records: a trend would show as a larger edge
        qint64  milliseconds = 0;
    };
    /** Brings the residual records up to date: one per row with a fitted partner, the window
     *  the recording holds centred on the partner less the median of the row's neighbours in
     *  its own cluster -- near in time and, of those, nearest in waveform -- cut at the same
     *  displacement.  Rows whose time, cluster, partner and offset are as when their record
     *  was made keep it.  Read from the stage's .spkr the first time. */
    ResidualReport rebuildResiduals();
    /** Shows the residual records in the waveform view in place of their rows' (rebuilding
     *  them first), or the rows as they are. */
    ResidualReport showResiduals(bool on);
    bool residualsShown() const { return residualsOn; }
    /** View > Show Only Collisions: the waveform and cluster views show, of every cluster, only
     *  its collision rows -- the rows with two or more classes in the stage's .eap, the marks not
     *  yet saved included (Data::setShownRows, on the parent and the child layer).  A region drawn
     *  in the cluster view then takes only those.  Nothing else changes: counts, templates,
     *  correlograms and every tool still see all the spikes.  Returns the number of collision
     *  rows; with none the views stay as they are (0, and the display is off). */
    qint64 setCollisionsOnly(bool on);
    bool collisionsOnly() const { return collisionsOnlyOn; }
    qint64 collisionsOnlyRows() const { return collisionsOnlyCount; }
    qint64 residualCount() const { return residuals.size(); }
    /** The residual record of @p row (0-based): false when it has none. */
    bool residualRecord(qint64 row, std::vector<int16_t>& record, int* offset = nullptr, int* classId = nullptr,
                        int* kind = nullptr, qint64* twin = nullptr) const;
    /** A feature space residual spikes are given a row in. */
    struct ResidualSpace {
        QString method;          ///< the space's token (its .fet's)
        QString spkMethod;       ///< the .spk method whose record is projected
        QString fetPath;         ///< the table in use (a working copy while one exists)
        QString fetCommitted;    ///< the .fet on disk
        int     nDims = 0;       ///< columns of a row, the time included
        bool    detached = false;///< no basis: a row is its source row's, with the spike's time
    };
    /** A residual spike made ready to be a row of its own. */
    struct ResidualSpike {
        qint64 sourceRow = 0;             ///< the collision row it was found in (0-based)
        qint64 time = 0;                  ///< its own time: the row's + the fitted lag + the alignment
        int    partner = 0;               ///< the cluster of the partner named
        int    shift = 0;                 ///< samples the alignment moved it from the fitted lag
        int    looksLike = -1;            ///< the cluster its features fit best (the .clu's own space), -1: not scored
        int    partnerRank = -1;          ///< clusters that fit it better than the partner named (0: the partner fits best)
        QHash<QString, std::vector<qint64>> features;   ///< per feature space: its .fet row, projected, the time last
        QHash<QString, std::vector<int16_t>> records;   ///< per .spk method: the record, centred on its peak
        /** per .spk method: the record over the window and ResidualSpikes::margin samples
         *  either side (the .spkx record; `records` is its middle) */
        QHash<QString, std::vector<int16_t>> extended;
    };
    /** What alignedResidualSpikes() found. */
    struct ResidualSpikes {
        bool    ok = false;
        QString reason;
        std::vector<ResidualSpike> spikes;   ///< ascending time
        QHash<int, qint64> perPartner;       ///< per partner cluster: spikes
        /** How the spikes named for a partner look in the .clu's own feature space, scored
         *  against every cluster's clean rows (a Gaussian per cluster, independent columns). */
        struct Match {
            qint64 scored = 0;               ///< spikes scored
            qint64 best = 0;                 ///< ... the partner named fits best
            qint64 near = 0;                 ///< ... the partner named is among the 3 best
            int    looksLike = -1;           ///< the cluster that fits most of them best
            qint64 looksLikeCount = 0;
        };
        QHash<int, Match> matchOf;           ///< per partner cluster
        QList<int> doubtful;                 ///< partners (>= 20 spikes) that fit best for fewer than 1 in 5 of theirs
        qint64  candidates = 0;              ///< residuals of the selection
        qint64  known = 0;                   ///< left: the spike is a row already, or repeats another residual (rebuildResiduals)
        qint64  unmatched = 0;               ///< left: the partner's class has no cluster
        qint64  alreadyRow = 0;              ///< left: aligned, it lies on a row
        qint64  repeated = 0;                ///< left: aligned, it lies on another spike of this set
        qint64  withoutNeighbours = 0;       ///< left: its own unit has too few clean spikes now
        qint64  moved = 0;                   ///< spikes the alignment moved
        QStringList methods;                 ///< the .spk methods a record was cut for
        int     margin = 0;                  ///< samples either side of the window the extended records hold
        QStringList methodsSkipped;          ///< .spk methods the recording cannot be cut in ("method: why")
        QList<ResidualSpace> spaces;         ///< the feature spaces every spike has a row in, the .clu's own first
        QStringList spacesSkipped;           ///< feature spaces left out ("method: why")
        QString source;                      ///< the recording
    };
    /** The recovered residual spikes of @p clusters (children when @p children), each ALIGNED
     *  AT ITS PEAK and cut again there: on the channel and with the sign of the partner's
     *  template peak, the residual's extremum is brought to where the template has its own
     *  (within 6 samples), and the window -- and the own unit's median -- is cut anew at that
     *  time, in every method of @p spkMethods.  A spike that then lies on a row (0.2 ms), or on
     *  another spike of the set, is left out: nothing is made that a row already holds.
     *  Changes nothing; KlustersApp::addResidualSpikes writes them as a new stage. */
    ResidualSpikes alignedResidualSpikes(const QList<int>& clusters, bool children, const QStringList& spkMethods);
    /** Template Pursuit (klustersdoc_residuals.cpp): what to look for, and where. */
    struct PursuitOptions {
        qint64 seed = 0;               ///< the recording sample clicked
        qint64 from = 0, to = -1;      ///< the span searched (samples; to < 0: the recording's end)
        double minCorrelation = 0.9;   ///< a match: the window's correlation with the template, on its channels
        double seedCorrelation = 0.75; ///< ... in the first round, whose template is the one spike (when rounds > 1)
        double channelFraction = 0.3;  ///< the template's channels: its peak-to-peak there at least this part of its largest
        double minScale = 0.6;         ///< ... and its scale (its projection on the template / the template's)
        double maxScale = 1.6;
        double detect = 0.5;           ///< a candidate: an extremum of the template's sign on its peak channel this deep, of the template's
        int    rounds = 3;             ///< match, the template the median of the matches, again; stops early when nothing changes
        qint64 collision = -1;         ///< a match with another spike (a row of any cluster, or another match) within this many
                                       ///< samples is a collision, left out; 0: kept; < 0: the window (pursuitCollisionReach())
        qint64 maxSpikes = 20000;      ///< spikes made at most (the best by correlation)
        /** Called now and then with (done, total) samples; false stops the search. */
        std::function<bool(qint64, qint64)> progress;
    };
    /** What pursueTemplate() found.  @c found is ready for KlustersApp::addResidualSpikesInWorkingStage:
     *  one partner (-1), each spike's record the recording's window at its time (nothing
     *  subtracted, so no extended record), its feature rows the projections of those records. */
    struct PursuitResult {
        bool    ok = false;
        QString reason;
        ResidualSpikes found;
        qint64  seed = 0;              ///< the seed's time once aligned on its peak
        int     channel = 0;           ///< the template's peak channel (0-based, in the group)
        QList<int> channels;           ///< the channels compared, last round (the recording's numbers)
        int     sign = -1;             ///< and the sign of its peak there
        double  seedPeak = 0.0;        ///< |peak| of the seed's window there
        qint64  from = 0, to = 0;      ///< the span searched
        int     rounds = 0;            ///< rounds run
        qint64  candidates = 0;        ///< extrema looked at, last round
        qint64  matches = 0;           ///< ... that match the template
        qint64  rows = 0;              ///< ... that are rows already (within 0.3 ms)
        QMap<int, qint64> rowsByCluster;   ///< those rows, per cluster
        qint64  collision = 0;         ///< the distance used (samples; 0: collisions kept)
        qint64  collided = 0;          ///< matches that are no row, left out: another spike within that distance
        qint64  added = 0;             ///< matches that are no row (nor a collision): the spikes made
        qint64  dropped = 0;           ///< ... beyond maxSpikes, left out
        double  medianCorrelation = 0.0;   ///< of the spikes made
        double  templateDrift = 1.0;   ///< the last template's correlation with the seed's window
        bool    cancelled = false;
        qint64  milliseconds = 0;
    };
    /** Template Pursuit: the window of the recording at @p o.seed is the template; every
     *  extremum of its sign on its peak channel in the span that is deep enough is cut and
     *  compared with it on the template's channels (looser in the first round), the template
     *  becomes the median of the matches, and that is repeated.  The matches that are no row
     *  (within 0.3 ms) and have no other spike in their window (@c collision) are made ready to be rows of one new cluster, in every method of @p spkMethods the recording
     *  can be cut in and every feature space with a basis.  Changes nothing. */
    PursuitResult pursueTemplate(const PursuitOptions& o, const QStringList& spkMethods);
    /** The distance (samples) within which another spike's peak is in a spike's window: the
     *  longer of its two sides of the peak. */
    int pursuitCollisionReach() const;
    /** What rebuildExtendedRecords() found (and wrote). */
    struct ExtendedRebuild {
        bool        ok = false;
        QString     reason;               ///< why nothing could be done
        qint64      residuals = 0;        ///< collision rows with a residual
        qint64      found = 0;            ///< rows at a residual's time that the recording does not hold
        qint64      inRecording = 0;      ///< rows at a residual's time that are the recording's window there
        qint64      withoutNeighbours = 0;///< ... not in the recording, but the source row's unit has too few clean spikes
        qint64      had = 0;              ///< rows that had an extended record already (kept)
        qint64      unlike = 0;           ///< rows whose rebuilt record differs from the row's by more than a fifth
        double      medianMismatch = 0.0; ///< the rebuilt record against the row's, relative (the middle is the row's)
        int         margin = 0;
        QStringList methods;              ///< .spk methods given records (written, with @c write)
        QStringList methodsSkipped;       ///< "method: why"
    };
    /** The extended records (.spkx) of a stage Add Residual Spikes wrote before it kept them: a
     *  row at a collision row's residual time (time + the fitted lag, within the alignment's
     *  6 samples) that is NOT the recording's window there is that residual's row.  Its record
     *  is rebuilt as Add Residual Spikes cut it -- the wider window at the row's time less the
     *  source row's own unit, displaced as the row is -- and its middle set to the row's own
     *  record, so a realign's check finds the row as it is.  A row that is the recording's
     *  window (the partner's own row, or a residual row a nudge cut from the recording) is not
     *  one.  Rows that have a record keep it.  In every method of @p spkMethods; writes the
     *  .spkx of each with @p write.  Save first. */
    ExtendedRebuild rebuildExtendedRecords(const QStringList& spkMethods, bool write);
    /** @p shared (a .spk / .fet / .res named without a stage) as the open stage holds it
     *  (formats/naming.md, "A stage's rows"):
     *  - a stage that keeps only the rows it added (an "<base>.addrows.<g>.<stage>" index
     *    beside its .clu, formats/addedrows.md) and holds added rows of @p shared: the
     *    "<shared>.<stage>.merged" file, the shared rows with the added ones -- built now
     *    unless @p build is false (then only named; ensureStageFile builds it);
     *  - a stage with its own full copy: "<shared>.<stage>";
     *  - else @p shared. */
    QString ownOfStage(const QString& shared, bool build = true) const;
    /** @p shared as stage @p stage holds it (ownOfStage, for a stage that is not open yet). */
    QString stageRowsFile(const QString& shared, const QString& stage, bool build = true) const;
    /** Builds @p path when it is a merged file ownOfStage named without building; else nothing.
     *  False when the build failed (the file is then missing). */
    bool ensureStageFile(const QString& path) const;
    /** The size @p path has, or will have once ensureStageFile builds it. */
    qint64 stageFileSize(const QString& path) const;
    /** The open stage's added-rows index (ok only when keepsAddedRowsOnly()). */
    const neurosuite::addedrows::Index& addedRowsIndex() const { return addedRows.index; }
    /** True when the open stage keeps only the rows it added (formats/addedrows.md). */
    bool keepsAddedRowsOnly() const { return addedRows.index.ok && addedRows.forDoc == docUrl && !docUrl.isEmpty(); }
    /** The stage keeps only the rows it added, or has its own full copy: its rows are not the
     *  group's (a Save As, a time sort, a tick .res would mix the two). */
    bool stageHasOwnRows() const;
    /** <base>.spkr.<method>.<group>[.<stage>] of the open stage. */
    QString spkrPathFor(const QString& method) const;
    /** Writes the residual records as they are to @p path (formats/spkr.md). */
    bool writeSpkr(const QString& path, QString* error = nullptr) const;
    /** <base>.fetr.<method>.<group>[.<stage>] of the open stage, @p method a feature space's token. */
    QString fetrPathFor(const QString& method) const;
    /** <base>.spkx.<method>.<group>[.<stage>] of the open stage, @p method a .spk method. */
    QString spkxPathFor(const QString& method) const;
    /** The open stage's extended records of the .spk of @p method (formats/spkx.md), read
     *  now: what a re-cut of a row the recording does not hold (a residual spike's) cuts
     *  it from.  Null when there is none, or it is not of these rows (its spike count or
     *  geometry differs from the open .spk's). */
    std::shared_ptr<const neurofileio::SpkxFile> extendedRecords(const QString& method) const;
    /** What writeFetrFiles() did. */
    struct FetrReport {
        qint64      rows = 0;       ///< residual records
        QStringList written;        ///< feature spaces whose .fetr was written now
        QStringList current;        ///< ... whose .fetr was written before and still holds these records
        QStringList recut;          ///< .spk methods the records were cut again in (not the shown one)
        QStringList spkrWritten;    ///< .spk methods besides the shown one whose .spkr was written now
        QStringList spkrRemoved;    ///< .spkr files of this stage removed: no record could be made in their method
        QStringList skipped;        ///< spaces without a .fetr ("method: why")
    };
    /** Writes the residual records in every OTHER .spk method than the shown one -- the same
     *  rows, offsets, classes, kinds and twins as the shown method's .spkr, the windows cut in
     *  that method -- so that each feature space's .fetr has the .spkr it was projected from
     *  beside it; a .spkr of this stage in a method no record can be made in is removed (it
     *  would hold another set of rows).  Then writes the features:
     *
     *  one .fetr per feature space that is a projection
     *  (formats/fetr.md): each record of the space's waveform method -- the records in memory
     *  for the shown method, cut again from the recording for another -- through the space's
     *  basis, the columns the basis does not give from the row's own .fet row, the residual
     *  spike's time last.  A space that gets none loses a .fetr left from before. */
    FetrReport writeFetrFiles();

    // ── collisions no sorter named (klustersdoc_collisionscan.cpp) ──
    /** One collision the scan found: row @p row (0-based) of cluster @p cluster holds a spike of
     *  cluster @p partner as well, @p tau samples after the row's own. */
    struct CollisionHit { qint64 row = 0; int cluster = 0; int partner = 0; int tau = 0; double amp = 0.0; double gain = 0.0; };
    /** What scanCollisions() found.  Nothing is changed by the scan. */
    struct CollisionScan {
        bool    ok = false;
        QString reason;                      ///< why nothing was scanned
        qint64  scanned = 0;                 ///< rows searched
        qint64  alreadyNamed = 0;            ///< rows left out: their .eap row names a partner already
        qint64  candidates = 0;              ///< rows over the threshold
        qint64  controlOver = 0;             ///< rows whose CONTROL (negated templates) is over it
        double  threshold = 0.0;             ///< residual energy a partner must remove
        int     partnerUnits = 0;            ///< clusters with a template that were tried
        QList<int> withoutTemplate;          ///< selected clusters with too few rows for a template
        QHash<int, QList<int>> lookAlikes;   ///< per selected cluster: clusters not tried, too like it
        std::vector<CollisionHit> hits;      ///< confirmed by the joint fit, ascending row
        QHash<int, qint64> rowsOf;           ///< per selected cluster (or child): rows searched
        QHash<int, qint64> hitsOf;           ///< ... and collisions found
        QHash<int, qint64> controlOf;        ///< ... and rows whose control is over the threshold
        qint64  notPresent = 0;              ///< (row, cluster) pairs not tried: the cluster has no spike near the row's time
        QHash<int, int> stretchesOf;         ///< per cluster with a template: how many it has along the session
        QHash<int, double> expectedOf;       ///< per partner tried: the collisions independent firing would give in the rows searched
        qint64  notInEverySpace = 0;         ///< hits left out: confirmed in the shown space, not in another
        QStringList otherSpaces;             ///< the other .spk methods the hits were fitted in
        QHash<QString, qint64> rejectedIn;   ///< per such space: hits not accepted there
        QHash<int, qint64> droppedOf;        ///< per partner cluster: hits left out for it
        qint64  milliseconds = 0;
    };
    /** How scanCollisions() searches. */
    struct CollisionScanOptions {
        double falseRate = 0.01;             ///< share of the rows the control may put over the threshold
        double presenceSeconds = 300.0;      ///< a cluster is tried only where it has a spike of its own this near in time (0 = anywhere)
        double stretchSeconds = 600.0;       ///< a template stands for at most this long of a cluster's life (0 = by rows only)
        bool   everySpace = true;            ///< a hit must be confirmed in every waveform space of the group, not the shown one alone
    };
    /** Searches the rows of @p clusters (children of the child layer when @p children) for another
     *  cluster's spike: collisionscan.h on every row, the threshold taken where the control
     *  reaches falseRate of the rows, each candidate confirmed by the joint fit the corrected
     *  rows are made with (decollide_fit::fitPartner).  A row's own unit is its PARENT cluster.
     *  Drift: templates are per stretch of a cluster's rows and of the session's time, a row is
     *  searched with the stretches at its own time, and a cluster is tried only where it has
     *  spikes of its own within presenceSeconds of the row. */
    CollisionScan scanCollisions(const QList<int>& clusters, bool children, const CollisionScanOptions& options);
    CollisionScan scanCollisions(const QList<int>& clusters, bool children) { return scanCollisions(clusters, children, CollisionScanOptions()); }
    /** What markCollisions() did. */
    struct CollisionMarks {
        bool    ok = false;
        QString error;
        int     marked = 0;                  ///< rows that now name their partner
        int     classesCreated = 0;          ///< template classes made for clusters that had none
        int     strayRows = 0;               ///< marked rows that named a class of another cluster: given their own
        int     withoutClass = 0;            ///< hits left: one of the two clusters could be given no class
    };
    /** Names the partner of every hit in the stage's membership (.eap), IN MEMORY: the rows are
     *  shown corrected from the next rebuild on, and the table (with the .tcl classes made for
     *  clusters that had none) is written at Save.  Closing without saving drops the marks. */
    CollisionMarks markCollisions(const std::vector<CollisionHit>& hits);
    /** Rows marked since the last Save. */
    qint64 pendingCollisionMarkCount() const { return static_cast<qint64>(pendingMarks.rows.size()); }
    /** Whether Save has membership changes to write: marks made, or marks removed. */
    bool hasPendingCollisionMarks() const { return !pendingMarks.empty(); }
    /** The rows (0-based, ascending) of @p clusters -- children of the child layer when
     *  @p children -- that name a partner now: two classes or more in the stage's membership,
     *  whoever wrote them, the marks not yet saved included. */
    std::vector<qint64> collisionRowsOf(const QList<int>& clusters, bool children) const;
    /** Takes the partners out of @p rows: each keeps the class that is its own cluster's (as the
     *  corrected rows read it) and names no other.  In memory, like a mark: shown at once,
     *  written at Save, dropped when the session is closed unsaved.  Returns the rows changed. */
    int removeCollisionMarks(const std::vector<qint64>& rows);

    // ── is a collision there in every waveform space? (klustersdoc_collisionspaces.cpp) ──
    /** One collision to check: row @p row of @p cluster (its own template @p ownOffset samples off
     *  the row's time) holds a spike of @p partner about @p tau samples later. */
    struct CollisionCheck { qint64 row = 0; int cluster = 0; int ownOffset = 0; int partner = 0; int tau = 0; };
    /** What confirmCollisionsInSpaces() found. */
    struct CollisionSpaceReport {
        QStringList spaces;                  ///< the .spk methods the collisions were fitted in
        std::vector<char> confirmed;         ///< per check: accepted in every space it could be fitted in
        QHash<QString, qint64> checkedIn;    ///< per space: checks fitted
        QHash<QString, qint64> rejectedIn;   ///< per space: ... and not accepted
        qint64 unchecked = 0;                ///< fits not made: a cluster without a template there
        qint64 milliseconds = 0;
    };
    /** Fits every collision of @p checks in each waveform space of the group (every .spk of
     *  these rows; the shown one too when @p withShown), with the fit and bounds the corrected
     *  rows are made with.  The stderiv transform is linear, so a partner's spike is there in
     *  every space; a fit accepted in one and not in another explained something that is no
     *  spike.  Changes nothing. */
    CollisionSpaceReport confirmCollisionsInSpaces(const std::vector<CollisionCheck>& checks, bool withShown) const;
    /** The rows of @p clusters (children when @p children) that name a partner which is NOT
     *  confirmed in every waveform space.  @p perPartner: per partner cluster, the collisions
     *  not confirmed; @p marked: the rows of the selection that name a partner. */
    std::vector<qint64> unconfirmedCollisionRows(const QList<int>& clusters, bool children,
                                                 CollisionSpaceReport* report = nullptr,
                                                 QHash<int, qint64>* perPartner = nullptr, qint64* marked = nullptr) const;

    /** The .spk the shown space reads (a pending copy when there is one). */
    const QString& activeSpkFilePath() const { return activeSpkPath; }
    /** The session's recording, for the public callers of the super-sample action. */
    QString recordingPath() const { return rawRecordingPath(); }

    // ── Super-sampled waveform spaces (custody token _U<factor>) ──────────────
    /** The factor of the space shown (1: the recording's own sampling). */
    int  supersampleFactor() const { return clusteringData ? clusteringData->supersampleFactor() : 1; }
    /** In a super-sampled space the .fet's last feature column (before time) is each
     *  spike's sub-sample PHASE in ticks (0 .. factor-1): tick k of its waveform stands
     *  at raw time res + (k - peak + phase) / factor.  A realign in such a space moves
     *  the .res by whole samples and leaves the rest here; a re-cut reads it back.
     *  -1 when the space is not super-sampled.  0-based feature column. */
    int  supersamplePhaseColumn() const;
    /** The shared tick .res at @p factor -- <base>.res.<resToken>_U<f>.N, ONE for
     *  every _U<f> space, named after the shared base-rate .res (spike times are
     *  one thing for all spaces): time x factor + phase, from a _U<f> space's
     *  columns (the shown one, else the .clu's own, else any).  Written by the
     *  first super-sample build at that factor and rewritten by every save for
     *  every factor among the _U spaces this session touched. */
    QString supersampledResPath(int factor) const;
    std::vector<int64_t> supersampledTicks(int factor);
    /** The tick .res of @p factor as saved on disk (empty when there is none). */
    std::vector<int64_t> sharedTicksOnDisk(int factor) const;
    /** Export at the recording's sampling: the open .clu (and its .clc/.clp/.cli)
     *  copied under the base-rate token (baseRateToken) beside the base-rate
     *  .res/.spk/.fet, which the shared .res and the synced base space already
     *  are.  Only from a saved, unmodified _U session.  @p written lists the
     *  files; false with @p error otherwise. */
    bool exportAtBaseRate(QStringList* written, QString* error);
    /** The interpolator for every super-sampled cut (Preferences) -- of a NEW space.
     *  An existing super-sampled .spk is re-cut with the interpolator it was built
     *  with, found by supersampleInterpFor (the preference may differ: a space
     *  built by ndm_extractspikes --interp, or before the preference changed). */
    neurosuite::core::Interp supersampleInterp = neurosuite::core::Interp::SmoothSpline;
    /** The interpolator an existing super-sampled .spk (@p spkPath, token
     *  @p spkMethod, @p factor ticks per sample) was built with: a sample of its
     *  rows is re-cut from the recording with each interpolator and the one that
     *  reproduces them wins (cached per file).  The preference when none does
     *  (the raw-source verification then says why) or when there is no recording. */
    neurosuite::core::Interp supersampleInterpFor(const QString& spkPath, const QString& spkMethod, int factor,
                                                   const neurosuite::core::PcaBasis* fallbackBasis = nullptr);
    QHash<QString, int> supersampleInterpCache;   // spkPath -> Interp
    void setSupersampleInterp(neurosuite::core::Interp i) { supersampleInterp = i; }
    /** Build the super-sampled space over the shown space's waveforms: writes
     *  <base>.spk.<waveform token>_U<factor>.<g> (every spike re-cut from the recording
     *  and interpolated; from the stored windows when there is no recording),
     *  <base>.pca.<token>.<g> (a basis fitted on them: the shown basis's window and
     *  component count, scaled) and <base>.fet.<token>.<g> (the projections, a zero
     *  phase column, time) -- an ordinary space the Space selector lists.  @p token
     *  receives the new feature-space token.  Returns false with @p error. */
    bool buildSupersampledSpace(int factor, QString* token, QString& log, QString* error);
    /** True while another method's space is loaded.  File writers that belong
     *  to the .clu's own space (realign, nudge, Save As, decollide, template
     *  generation) refuse in this state. */
    bool isBorrowedSpace() const { return activeMethod != originMethod; }

    // ── The working set of a space ───────────────────────────────────────────
    /** The files a realign or nudge reads and writes when it runs in one space:
     *  the committed .spk/.fet/.pca of @p method and the WORKING COPIES it
     *  rewrites in place (Save commits them).  For the .clu's own space these are
     *  the pending triple initPendingFiles seeded; for another space its synced
     *  working copies (syncedPending), seeded on demand by workingSetOf -- a
     *  plain copy when the space is current, a full sync (syncOneSpace) when it
     *  is behind.  A space over the .clu's own waveforms (a _D lag space, the
     *  standard fallback) shares the origin's live .spk copy.  The .res working
     *  copy is always the shared pendingResPath (base-rate samples). */
    struct SpaceFiles {
        QString method;
        QString spkCommitted, fetCommitted, pcaPath;
        QString spkWork, fetWork;        ///< what a realign rewrites (the committed file when no copy exists)
        int     factor = 1;              ///< supersampleOf(the .spk's token)
        bool    spkTransformed = false;  ///< the .spk stores stderiv waveforms
        bool    fetStderiv = false;      ///< the features are stderiv-space (basis + transform at projection)
        bool    ownsWaveforms = false;   ///< the .spk is the .clu space's own file
        bool    isOrigin = false;        ///< the .clu's own space
        bool    valid = false;
    };
    /** The working set of @p method (see SpaceFiles).  With @p seed, a space that
     *  has no working copies yet gets them (a copy, or a sync when it is behind
     *  the session's spike times); without it their paths are reported as they
     *  would be and @c valid says whether they exist.  False @c valid with
     *  @p error when the space is unknown or cannot be made ready. */
    SpaceFiles workingSetOf(const QString& method, QString* error, bool seed = true);
    /** Make the shown space ready for a realign or nudge IN it: seed its working
     *  copies if it has none and reload it from them.
     *  The .clu's own space is always ready. */
    bool prepareShownSpaceForRealign(QString* error);
    /** Reload the shown space from its files as they are now. */
    bool reloadShownSpace(QString& error);
    /** Load @p method's .fet and .spk into both data layers, keeping the cluster
     *  assignment and undo history.  Stops the view jobs first (the feature table
     *  is reallocated).  Refused while an unsaved realign is pending, because
     *  undoing it would write the .clu space's rows into the loaded features.
     *  On failure nothing changes and @p errorInformation says why. */
    bool switchFeatureSpace(const QString& method, QString& errorInformation);

    /** The local PCA space: a per-channel PCA fitted on the spikes of @p clusters alone (parents,
     *  or children when @p childLayer) and applied to every spike, shown in place of the features
     *  of the space on screen.  Its axes are the directions in which THOSE clusters vary, channel
     *  by channel, so what separates them is not diluted by the rest of the group.
     *
     *  The waveforms, the window of the basis and the number of components per channel are the
     *  shown space's; the columns after the PCA ones (and the time) are kept, so the dimension
     *  count does not change.  Nothing is written: the table lives in memory and the space is a
     *  borrowed one under the name localPcaMethod(), which no file carries.  Leaving it is a
     *  switch to any other space (localPcaReturnMethod() is the one it was entered from).
     *  Realign and nudge do not run in it. */
    bool showLocalPcaSpace(const QList<int>& clusters, bool childLayer, QString& logOut, QString* error);
    static QString localPcaMethod() { return QStringLiteral("local PCA"); }   // a space: never a custody token
    bool isLocalPcaSpace() const { return activeMethod == localPcaMethod(); }
    QString localPcaReturnMethod() const { return localPcaReturn; }
    /** The clusters the shown local PCA was fitted on, and whether they are children. */
    QList<int> localPcaClusters() const { return localPcaFittedOn; }
    bool localPcaOnChildren() const { return localPcaChildLayer; }
    /** The node of the tree of local PCA spaces shown (showPcaTreeNode), -1 for a fit on a selection. */
    int64_t localPcaNode() const { return localPcaNodeId; }
    /** The node whose members are cluster @p cluster's now (in the child layer with @p childLayer),
     *  -1 when none is: the cluster has changed since any node was made of it, or nothing is recorded. */
    int64_t pcaTreeNodeOf(int cluster, bool childLayer) const;
    const neurosuite::pcatree::Node* pcaTreeNode(int64_t id) const;
    /** Whether node @p id's step stands: a step of this session undone since is not (the curation
     *  log says so now); a node of an earlier session as it was saved. */
    bool pcaTreeNodeKept(int64_t id) const;
    /** The local PCA space of node @p id of the tree: its stored basis (an alias's ancestor's),
     *  applied to every spike of the .clu's own waveforms, as showLocalPcaSpace shows a fit. */
    bool showPcaTreeNode(int64_t id, QString& logOut, QString* error);

    /** Bring another method space up to date with this session's spike times.
     *  Realign / nudge only rewrite the .clu space's .spk/.fet, so another
     *  space's waveforms and features drift from the shared .res.  This
     *  re-extracts the space's own .spk from .fil at the current timestamps
     *  (unless it reads the .clu space's waveforms, already current) and
     *  re-projects its .fet through its own .pca basis (extra non-PCA columns
     *  copied, timestamp column from the session).  Writes go to that space's
     *  ".pending" working copies: the switcher loads them, Save commits them,
     *  closing without saving — or undoing a realignment — discards them.  If the
     *  space is the one shown, it is reloaded.  Every other space reading the
     *  same re-extracted .spk is re-projected in the same pass (Save commits the
     *  .spk for all of them), and nothing is written unless all of them can be.
     *  @p logOut gets a summary. */
    bool syncFeatureSpace(const QString& method, QString& logOut);
    /** syncFeatureSpace for every usable space except the .clu's own; a .spk
     *  shared by several spaces is re-extracted once.  Spaces that cannot be
     *  loaded anyway are listed as skipped, not counted as failures. */
    bool syncAllFeatureSpaces(QString& logOut);
    /** Delete every synced working copy and forget it. */
    void discardSyncedFeatureSpaces();
    /** Which spaces are BEHIND the session's spike times: every usable space
     *  whose table is in memory (and @p alsoMethod, read if it is not: a
     *  super-sampled space is not held until it is shown) has its time column
     *  compared with the session's, and the session's times with the live .res
     *  -- the .clu's own space is the one behind when they differ (a .res another
     *  tool, or a session in another space with the follow off, moved since its
     *  .fet was written).  A space is behind after a realign elsewhere that it did
     *  not follow; its features and waveforms are then those of the old times.
     *  Cheap when nothing changed: a verdict is kept per file version and
     *  spike-times generation.  The space shown keeps its verdict (its file is
     *  rewritten by every realign in it; a sync gives it a new one). */
    void checkSpikeTimes(const QString& alsoMethod = QString());
    /** Spikes of @p method whose feature time is not the session's, by the last
     *  checkSpikeTimes(); 0 when it is current or was not checked. */
    qint64 spikesBehind(const QString& method) const { return timesChecked.value(method).differing; }
    /** Spikes whose time in the .clu's own space is not the live .res's; 0 when
     *  they agree or could not be compared (a super-sampled .clu space). */
    qint64 cluSpaceBehindRes() const { return cluTimesChecked.differing; }
    /** Bring every other feature space up to the spike times realign / nudge
     *  moved since the last call: each moved spike is re-extracted from the
     *  .fil into each other waveform file (once per file, in its own domain and
     *  geometry -- a _U<factor> file at its spikes' own phases) and re-projected
     *  into each space's features; the rest of every file is untouched.
     *  @p writtenMethod is the space the realign / nudge ran in (its working
     *  copies already hold the moved spikes; the .clu's own space when empty);
     *  every other space follows, the .clu's own included when it is not the
     *  one written (its held table is patched, so switching back stays instant).  A space that was not current before the moves (its features'
     *  times differ from the session's at spikes that did not move) gets a
     *  full sync instead; the spaces reading one waveform file are followed
     *  together or not at all.  Results go to the spaces' .pending working copies (Save
     *  writes them) and to the tables held in memory.  @p logOut gets a summary;
     *  false when some space could not be brought up to date. */
    bool followMovedSpikes(QString& logOut, const QString& writtenMethod = QString());
    /** Forget the recorded moves (the option is off: spaces are left as they are). */
    void dropMovedSpikes();
    /** Record spike rows (0-based) whose times realign / nudge just changed.
     *  Thread-safe: realign calls it from its worker thread. */
    void recordMovedRows(const std::vector<int64_t>& rows);
    /** Hold every usable base-rate space's .fet and .spk in memory (the shown
     *  space is already loaded), and drop whatever no space uses any more, so
     *  switching and syncing never read them from disk.  A super-sampled (_U)
     *  space is not read here: its files are read when it is first shown, and
     *  held from then on; until then nothing of it is kept (the .clu's own
     *  space excepted).  Unchanged files are not read again.  Returns the
     *  bytes held. */
    qint64 preloadFeatureSpaces();
    /** True when @p space's feature table and waveforms are in memory: the
     *  shown space, a preloaded one, or a super-sampled one shown before. */
    bool featureSpaceHeld(const FeatureSpace& space) const;
    /** Drop every feature table and waveform file held for other spaces. */
    void releaseFeatureSpaces();

    // ── Full time sort (klustersdoc_timesort.cpp) ──────────────────────────
    /** One row-indexed file of the group and its layout: @c header bytes, then
     *  one @c record of bytes per spike row. */
    struct RowFile {
        QString path;
        qint64  header = 0;
        qint64  record = 0;
        /// A sparse .spkc: its index names rows, so each is renamed to the row it
        /// moved to and the records put in the new ascending order.
        bool    sparse = false;
        /// A .spkx (extended records, formats/spkx.md): its rows and their sources
        /// renamed the same way, each record kept with its own time.
        bool    extended = false;
    };
    /** What a full time sort would do.  @c order[k] is the 0-based row that
     *  moves to row k (a stable sort of the .res by time). */
    struct TimeSortPlan {
        std::vector<int64_t> order;
        qint64       nOutOfOrder = 0;   ///< rows whose time is below the previous row's
        std::vector<RowFile> files;     ///< every file permuted together
        QStringList  skipped;           ///< group files without this spike count (left as is)
        QStringList  notReordered;      ///< row-indexed files this cannot permute (.col)
        QStringList  otherGroupFiles;   ///< other files naming this group, left as is
        QStringList  removedAfter;      ///< derived files whose rows the sort renames: deleted, rebuilt at the next Save (.spkr)
    };
    /** Read the saved .res and list every row-indexed file of this group: each
     *  method's .res/.spk/.fet and every .clu/.clc (stage-tagged copies too), the
     *  template-class membership tables (.eap, whose offsets are relative to the
     *  row's own time and move with it) and the sparse corrected waveforms (.spkc).
     *  Reads the saved files, so the document must be saved first. */
    bool planTimeSort(TimeSortPlan& plan, QString& errorInformation) const;
    /** Apply @p plan: write each file with its rows in time order, then swap all
     *  of them in; on any failure every file is left as it was (or the log
     *  names any original a failed rollback left as .timesort.bak).  Uses only
     *  @p plan, so the caller closes the document first and reopens it after. */
    bool applyTimeSort(const TimeSortPlan& plan, QString& logOut);

    /**Integrates in the data the clusters obtained by automatic reclustering.
  * Suppress the reclustered ones and add the newly created ones.
  * @param clustersToRecluster list of clusters reclustered.
  * @param reclusteredClusterList output parameter, the list of the newly created clusters.
  * The list will be empty if the integration is not successful.
  * @param reclusteringFetFileName name of the reclustering fet file.
  * @return the integration status as a OpenSaveCreateReturnMessage enum.
  */
    int integrateReclusteredClusters(QList<int>& clustersToRecluster,QList<int>& reclusteredClusterList,QString reclusteringFetFileName);

    /** Returns the id of the electrode group correponding to the current document.
  * @return the id of the electrode group.
  */
    QString currentElectrodeGroupID() const {return electrodeGroupID;}

    /**Returns the list of spike group IDs that share the same probeId as
     * electrodeGroupID in the YAML parameter file.  Used by the drift-sibling
     * workflow to identify which groups to reprocess when probe drift is
     * estimated from a single curated shank.
     * When no probeId fields are present, all groups default to probe 0 so
     * every group is a sibling of every other group.
     */
    QList<int> getSiblingElectrodeGroups(int electrodeGroupID) const;

    /**Updates the views to take into account the clusters obtained by automatic reclustering.
  * Suppress the reclustered ones and add the newly created ones.
  * @param clustersToRecluster list of clusters reclustered.
  * @param reclusteredClusterList output parameter, the list of the newly created clusters.
  */
    void reclusteringUpdate(QList<int>& clustersToRecluster,QList<int>& reclusteredClusterList);

    /**
  * Informs if the variables need it by the traceView are available. Those variables are retrieve only from
  * the YAML parameter file.
  * @return true if the variables are available, false otherwise.*/
    bool isTraceViewVariablesAvailable()const {return clusteringData->isTraceViewVariablesAvailable();}

    /**
  * Informs if the data need it by the traceView are available.
  * @return true if the data are available, false otherwise.*/
    bool areTraceDataAvailable()const {
        const QString datUrl = sessionBase() + QStringLiteral(".dat");
        QFileInfo datFileInfo = QFileInfo(datUrl);
        if(!datFileInfo.exists()) return false;
        else return true;
    }

    /**
  * Informs if a TracesProvider exits.
  * @return true if the provider exists, false otherwise.*/
    bool isTracesProvider() const{
        if(tracesProvider == nullptr) return false;
        else return true;
    }

    /**Creates providers which will provide data to the TraceView. A TracesProvider which will provide the channel data and
  * a TracesProvider which will provide the cluster data.*/
    void createProviders();
    
    /**Gets the acquisition system gain.
  * @return current acquisition gain.
  */
    int getAcquisitionGain()const{return acquisitionGain;}

    /**Gets the current gain based on the screen gain and the acquisition system gain.
  * @return current gain.
  */
    int getGain()const{return gain;}

    /**Returns a pointer on the list of ChannelColors objects used to represent the channel colors used in TraceView.
  * @return ChannelColors containing the information on the channels and their associated color.
  */
    ChannelColors* channelColors() const {return channelColorList;}

    /**Returns a reference on the Map given the correspondance between the channel ids and the display group ids.*/
    QMap<int,int>* getDisplayChannelsGroups() {return &displayChannelsGroups;}

    /**Returns a reference on the map given th correspondance between the display group ids and the channel ids.
  */
    QMap<int, QList<int> >* getDisplayGroupsChannels() {return &displayGroupsChannels;}

    /**Returns a reference on the Map given the correspondance between the channel ids and the spike group ids.
  */
    QMap<int,int>* getChannelsSpikeGroups() {return &channelsSpikeGroups;}

    /**Returns a reference on the map given th correspondance between the spike group ids and the channel ids.
  */
    QMap<int, QList<int> >* getSpikeGroupsChannels() {return &spikeGroupsChannels;}

    /**Returns the list of channels of the current electrode.*/
    QList<int>& getCurrentChannels() {return clusteringData->getCurrentChannels();}

    /**Returns a map given the list of cluster file containing data for a given display group.
  * This is used in the TraceView.*/
    QMap<int, QList<int> >* getDisplayGroupsClusterFile() {return &displayGroupsClusterFile;}

    /**Returns a pointer to the TraceProvider.*/
     TracesProvider* getTraceProvider()const{return tracesProvider;}

    /**Returns a pointer to the ClustersProvider.*/
    ClustersProvider* getClustersProvider()const{return clustersProvider;}

    /**Returns the number of samples in a waveform before the peak.*/
    int getNbSamplesBeforePeak()const{return (clusteringData->getPeakPositionInWaveform() - 1);}

    /**Returns the number of samples in a waveform after the peak.*/
    int getNbSamplesAfterPeak()const{return (clusteringData->getNbSamplesInWaveform() - clusteringData->getPeakPositionInWaveform());}

    /** Shows in the cluster palette the user cluster information, that is show a modified cluster palette presenting the cluster ids and the user cluster information.*/
    void showUserClusterInformation();

    /**Sets the modified status of the current opend document to true .*/
    void clusterInformationModified(){modified = true; unitsInfoModified = true;}
    /** The information of cluster @p id on a layer (the palette's dialog), as one
     *  step of the undo history.  It needs to be one: the information travels with
     *  the labelling levels, so without a step an Undo of an OLDER edit dropped it.
     *  @return whether it changed. */
    bool setClusterAnnotation(bool childLayer, int id, const UnitAnnotation& annotation);

    // ── Curation logging ──────────────────────────────────────────────────

    /** Convenience: snapshot each cluster in @p clusterIds.
     *  Computes all cluster centroids once and reuses them across the set.
     *  During a Clusters > Realign batch the centroids come from the
     *  batch-scoped cache (computed once for the whole run) instead of a fresh
     *  full-dataset pass per call — see beginRealignBatchLog(). */
    QList<ClusterSnapshot> snapshotClusters(const QList<int>& clusterIds,
                                             double isiThreshMs = 3.0,
                                             bool childLayer = false) const {
        QList<ClusterSnapshot> snaps;
        if (clusterIds.isEmpty())
            return snaps;
        snaps.reserve(clusterIds.size());
        if (childLayer) {
            // Atom-layer snapshots: computed on childData, stamped layer=child so
            // the ids (which collide with parent numerals) are not misread.  No
            // centroid cache (it is the parent layer's); nearest-cluster fields
            // stay unset.
            if (!childData) return snaps;
            for (int id : clusterIds) {
                ClusterSnapshot s = childData->computeSnapshot(id, isiThreshMs, nullptr, /*liteIsolation=*/true);
                s.layer = QStringLiteral("child");
                snaps.append(s);
            }
            return snaps;
        }
        if (centroidCacheEnabled) {
            // Batch (Clusters > Realign): skip the O(nSpikes) L-ratio /
            // isolation-distance pass, the dominant per-cluster cost — see
            // computeSnapshot()'s liteIsolation parameter.
            const QMap<int,QVector<double>>& centroids = cachedCentroids();
            for (int id : clusterIds)
                snaps.append(clusteringData->computeSnapshot(id, isiThreshMs, &centroids,
                                                             /*liteIsolation=*/true));
            return snaps;
        }
        // Compute all centroids once — amortises the O(N×D) pass across
        // the entire call.  Each cluster then only does an O(K×D) linear
        // scan to find its nearest neighbour.
        const auto centroids = clusteringData->computeAllCentroids();
        for (int id : clusterIds)
            snaps.append(clusteringData->computeSnapshot(id, isiThreshMs, &centroids));
        return snaps;
    }

Q_SIGNALS:
    // ── Document-state signals ───────────────────────────────────────────
    // Emitted whenever a curation action changes the cluster set or
    // its membership.  Connected to slots on KlustersView / ClusterPalette
    // so they can refresh, repaint, and update their internal state lists.
    //
    // Naming convention:
    //   - past-tense verbs (clustersGrouped, newClusterAdded) announce a
    //     completed mutation — listeners refresh from the new state.
    //   - undo* / redo* announce that the corresponding action is being
    //     reverted or replayed — listeners walk the same code path
    //     in reverse.
    //   - removeSpikesFromClusters carries the pre-action source cluster
    //     list so listeners can identify which palette entries to update.
    //
    // The non-const reference parameters (QList<int>&, QMap<int,int>&)
    // are a legacy of the pre-Qt6 API; the data is observational, not
    // for in-place modification by listeners.
    void updateUndoNb(int undoNb);
    void updateRedoNb(int undoNb);
    void clustersGrouped(QList<int>& groupedClusters, int newClusterId);
    /** Emitted after a hierarchy edit (merge/promote/move) or an undo/redo that
     *  changed the parent<-child maps, so the app can repopulate the child palette. */
    void hierarchyChanged();
    /// An undo or redo changed a cluster's information: the palettes showing it re-read.
    void clusterAnnotationRestored(bool childLayer, int cluster);
    /// Undo or Redo met a step it cannot apply now; @p why is for the status bar.
    void undoRefused(const QString& why);
    /// Undo or Redo wrote the rows of a realign: the other spaces have spikes to follow.
    void realignStepApplied();

    /**Emitted when the waveform-view channel selection changes.  Empty list =
     * no restriction (all channels).*/
    void selectedChannelsChanged(const QList<int>& channels);
    /** Emitted after a child (child) split mints new sibling children, carrying their
     *  ids so the child palette can select and focus them. */
    void hierarchyChildrenCreated(const QList<int>& newChildren);

    /** Select these children in the child palette and focus the list.  Distinct from
     *  hierarchyChildrenCreated: that one means "these were just made", and reusing
     *  it to mean "land here after a delete" would tie two unrelated policies to one
     *  signal, which is how a shared policy drifts.  Same receiver, different cause.
     */
    void hierarchyChildSelectionRequested(const QList<int>& children);
    /** A cell of a matrix of PARENTS was clicked while the views show children (the
     *  child view, with the matrices not scoped to the children).  The application
     *  drops the child selection and returns the views to the parents before the
     *  cell's parents are shown: the click is a parent selection like one in the
     *  parent palette.  Without it the child stayed selected and the views stayed
     *  on the child layer whenever the cell held the curated parent -- showing the
     *  cell's PARENT ids as if they were children. */
    void parentViewRequestedFromMatrix();

    /** Extend the child palette's selection with @p children instead of replacing
     *  it -- the Ctrl-accumulate landing.  Distinct from
     *  hierarchyChildSelectionRequested for the same reason that one is distinct
     *  from hierarchyChildrenCreated: replace and extend are different policies,
     *  and one signal carrying both would need a flag every receiver must honour.
     */
    void hierarchyChildSelectionExtendRequested(const QList<int>& children);

    /** The scoped-matrix parent changed: the matrix views should recompute against
     *  matrixScopeClusters(), or clear if matrixScopeActive() has become false. */
    void matrixScopeChanged();

    /** The HELD child-scope display order changed (set by a scoped sort, cleared
     *  at the scope's exits): every curation matrix re-derives its display
     *  permutation from scopeSortOrderList(), and the child palette relists
     *  in that order.  Display only; no cluster is renumbered. */
    void scopeSortOrderChanged();

    /** A save finished, with the work after it (collision rows, residual records): @p summary
     *  says how long each part took.  The application adds its own work after the save (template
     *  generation, a working stage's install) and writes the line to the log ("[save] ...") and
     *  the status bar. */
    void saveTimed(const QString& summary);

    /** The work after a successful save (runAfterSave) has ended, whatever it did.  The application
     *  keeps its save lock until then: that work reads the clustering on the GUI thread, a moment
     *  after the save's done-event, and an edit in between would have it write the .spkc and the
     *  .spkr of an unsaved clustering under the saved stage's name. */
    void afterSaveDone();

    /** Repopulate the child palette for the current parent.  Separate from
     *  hierarchyChanged: that signal also drives the deferred post-edit automation
     *  and the merge-recommendation refresh, so emitting it from a generic palette
     *  helper would re-enter flows that have nothing to do with redrawing a list.
     */
    void childPaletteRefreshRequested();
    void clustersDeleted(QList<int>& deletedClusters,int destinationCluster);
    void removeSpikesFromClusters(QList<int>& fromClusters, int destinationClusterId,QList<int>& emptiedClusters);
    void newClusterAdded(QList<int>& fromClusters,int clusterId,QList<int>& emptiedClusters);
    void newClustersAdded(QMap<int,int>& fromToNewClusterIds,QList<int>& emptiedClusters);
    void renumber(QMap<int,int>& clusterIdsOldNew);

    /**Emitted after a nudge or realign reprojects a cluster's spikes onto the
     * PCA basis, changing its in-memory .fet features (but NOT its membership or
     * id).  The error matrix listens so its incremental cache treats this
     * cluster as changed — its per-spike probabilities moved even though nothing
     * merged, split, or renumbered.*/
    void clusterFeaturesReprojected(int clusterId);

    /**Emitted (queued from the worker thread) when the dimension-extrema
    * recompute finishes.  Membership edits that cross cluster 0 -- and the
    * undo/redo of them -- run the recompute on Data's MinMaxThread, and the
    * feature views' world bounds derive from the result.*/
    void dimensionExtremaChanged();

    void undoRenumbering(QMap<int,int>& clusterIdsNewOld);
    void undoAdditionModification(QList<int>& addedClusters,QList<int>& updatedClusters);
    void undoAddition(QList<int>& addedClusters);
    void undoModification(QList<int>& updatedClusters);
    void redoRenumbering(QMap<int,int>& clusterIdsOldNew);
    void redoAdditionModification(QList<int>& addedClusters,QList<int>& modifiedClusters,bool isModifiedByDeletion,QList<int>& deletedClusters);
    void redoAddition(QList<int>& addedClusters,QList<int>& deletedClusters);
    void redoModification(QList<int>& updatedClusters,bool isModifiedByDeletion,QList<int>& deletedClusters);
    void redoDeletion(QList<int>& deletedClusters);
    void newClustersAdded(QList<int>& clustersToRecluster);
    void spikesDeleted();
    
public Q_SLOTS:

    /** Forces all views to discard cached data for @p clusterId and re-fetch.
     *  Equivalent to emitting spikesAddedToCluster on each KlustersView. */
    void forceClusterRefresh(int clusterId);

    /** Triggers a recompute of any open error / template / residual
     *  similarity-matrix docks across all views.  A no-op when no matrix is
     *  open; called by the atomic cluster-edit operations so the matrices stay
     *  current with the cluster configuration instead of only being flagged
     *  stale until the user presses U. */
    void updateSimilarityMatrices();

    /**Renumbers the clusters, so the the clusterIds will be consecutive.*/
    void renumberClusters();

    /** Renumber selected clusters to IDs greater than the current global
     *  maximum, so they end up at the tail of the (sorted-by-ID) palette.
     *  Triggered by the palette T shortcut.  Single undo entry covers
     *  the whole batch.  IDs 0 / 1 (artifact / noise) and the
     *  global-max cluster are filtered by the caller. */
    void renumberClustersToEnd(QList<int> clustersToRenumber);

    /** Child-palette T: move the selected ATOMS to the end of the child palette by
     *  giving them ids above the current child maximum.  Separate from
     *  renumberClustersToEnd because a child rename shares little with a parent
     *  rename -- see the implementation comment.  One undo step; one
     *  RENUMBER_PARTIAL entry in the curation log, with "layer" child and the
     *  old -> new ids.  Returns the number of children renamed, 0 when they are
     *  the last ones already, -1 when there is none to rename.
     */
    int renumberChildrenToEnd(QList<int> childrenToRenumber);

    /** A sort of the children in the matrix scope: they exchange their ids, so that
     *  ascending ids read in the order of @p order (every child of it > 1, each once,
     *  all in the child layer).  No id is made and none is lost.  A self child's id
     *  (parent + 10000) stays with its parent: the first of that parent's children in
     *  the order takes it.  With several parents in scope the ids alone can then not
     *  read in the whole order, and the order is held for the display as well.
     *
     *  One undo step; one SORT_ALL entry in the curation log, with "layer" child and
     *  the old -> new id of every sorted child.  @p sortName and @p detail name the sort
     *  there.  Colors, the shown children and the open matrices follow.
     *
     *  Returns the number of children whose id changed (0: already in order, nothing
     *  happens), -1 when the order is refused. */
    int sortChildrenByExchange(const QList<int>& order, const QString& sortName, const QString& detail);

    /** Single primitive for "rename a set of clusters" doc-level updates.
     *  Drives Data::renumberPartial + colour-list rename + view rewrite +
     *  errormatrix/template-matrix signal in the right order.  Used by
     *  renumberClustersToEnd (T key) and is intended to subsume all
     *  future rename callers (full renumber, watershed residual cleanup,
     *  etc.) so the rename logic lives in one place.
     *
     *  @param partialOldToNew  ONLY the renamed clusters (oldId -> newId).
     *  @param fullOldToNewOpt  Optional pre-built covering map (every
     *         existing cluster ID -> post-rename ID, identity for
     *         unchanged).  Pass nullptr to have it built automatically.
     *
     *  Caller is responsible for the doc-level UNDO snapshot
     *  (`prepareUndo` / `prepareReclusteringUndo`) and any
     *  logBefore/logAfter pairs; this helper does only the apply. */
    void applyClusterRename(const QMap<int,int>& partialOldToNew,
                            const QMap<int,int>* fullOldToNewOpt = nullptr);

    /** Reorder clusters so that the cluster IDs supplied in `newOrder`
     *  appear in that sequence starting at ID 2 (preserving 0/1 at the
     *  front).  Internally builds the partial/full old→new maps,
     *  snapshots the undo stack (renumber-specific stack so undo can
     *  classify the action), records a SORT_ALL curation-log entry (the
     *  old → new id map, with `sortName` naming the sort), and delegates
     *  the actual rename to applyClusterRename.
     *
     *  Used by Shift+S and every renumbering sort in the Sort Clusters menu.
     *  Returns the number of clusters whose ID actually changed (0
     *  means already-in-order; nothing happens, no undo entry pushed).
     *
     *  Rejects `newOrder` entries that are 0/1 or don't currently exist
     *  in the cluster table (returns -1, status bar message left to the
     *  caller). */
    int reorderClustersByPermutation(const QList<int>& newOrder, const QString& sortName);

    /** Run a 2D density watershed on the *selected* clusters in the
     *  palette using the active scatter view's X/Y feature dimensions,
     *  splitting them into one new cluster per basin.  Triggered by
     *  the W key.  Returns the number of new clusters produced (0 on
     *  failure or if input has fewer than ~50 spikes / produces just
     *  one basin).  Caller-supplied config controls grid size, smoothing,
     *  peak height, and minimum basin size; passing 0 for minPeakHeight
     *  or minBasinSize requests data-driven auto-tuning. */
    int watershedSelectedClusters(const QList<int>& selectedClusters,
                                  const neurosuite::watershed2d::Config& cfg);

    /** The ATOM-layer watershed: split the selected children (children) of ONE
     *  parent into one new sibling child per density basin, in the active
     *  scatter's X/Y feature dimensions.  The child layer is named outright --
     *  childData end to end, never data() -- because this tool's children-view
     *  failure was exactly a parent-palette id looked up through data() in the
     *  child id space (right only while a parent kept a same-numeral core child;
     *  1 of 411 parents on the reference session's curated g6).
     *
     *  Same-parent guard, for mergeChildren's reason turned around: the basins
     *  relabel the pooled spikes with no knowledge of parent boundaries, so a
     *  cross-parent input would come back as basin children straddling both
     *  parents -- a nesting violation manufactured by the tool.  Returns -1 on
     *  that guard, else the number of new children (0: no split -- too few
     *  spikes, one basin, or an integration refusal).  One self-snapshotting
     *  childData edit + one ChildEdit, so Ctrl+Shift+Z reverts it whole.  The
     *  parent-stage curation log stays out of the child layer by design (its
     *  ids collide with child numerals -- see createNewCluster's child branch). */
    int watershedSelectedChildren(const QList<int>& selectedChildren,
                                  const neurosuite::watershed2d::Config& cfg);

    /** One crash-recovery tick (GUI thread): writes the rescue copy of the unit
     *  ids and, in a hierarchical session, of the child ids.  Skipped while a save
     *  runs or nothing is modified. */
    void autoSaveTick();
    /** The rescue files of the open document: ".<clu name>.autosave" and, in a
     *  hierarchical session, ".<clc name>.autosave", next to the files. */
    QStringList rescueFiles() const;
    void removeRescueFiles();
    /** (Re)starts the crash-recovery timer for the open document. */
    void startAutoSaveTimer();

private:

    /** Feature-space state (see switchFeatureSpace): the method the .clu was
     *  opened under, the method currently loaded, and the loaded space's .fet /
     *  .spk.  Set at open, reset at close. */
    QString originMethod;
    QString activeMethod;
    // The local PCA space while it is shown (showLocalPcaSpace): its table, the space it was
    // entered from and what it was fitted on.  Dropped by the switch that leaves it.
    std::shared_ptr<const neurofileio::FetBinaryFile> localPcaTable;
    int64_t    localPcaNodeId = -1;
    /** The local PCA table of @p pca over @p waveforms (records of @p rowElems, @p nChan channels)
     *  installed in place of @p shownTable's PCA columns -- showLocalPcaSpace and showPcaTreeNode. */
    bool installLocalPca(const neurosuite::core::PcaBasis& pca, const int16_t* waveforms, int nChan, size_t rowElems,
                         const std::shared_ptr<neurofileio::FetBinaryFile>& shownTable, const QList<int>& clusters,
                         bool childLayer, int64_t node, QTextStream& log, QString* error);
    QString    localPcaReturn;
    QList<int> localPcaFittedOn;
    bool       localPcaChildLayer = false;
    QString activeFetPath;
    QString activeSpkPath;
    /** Synced working copies of other spaces (syncFeatureSpace): committed
     *  path -> its ".pending" copy.  Committed by Save, removed at close. */
    QHash<QString, QString> syncedPending;
    /** Window cutting for a .spk of one method (see spikeCutSpecFor).  The spec
     *  points into the vectors below, so it is filled in place, never copied. */
    struct SpikeCutSpec {
        // `window` points into the members below (groupChannels, partner, setOff, setMem,
        // expr): a copy would keep pointing at the original's, so there is none.  Fill one
        // in place (spikeCutSpecFor) and keep it where it is; hold several by pointer.
        SpikeCutSpec() = default;
        SpikeCutSpec(const SpikeCutSpec&) = delete;
        SpikeCutSpec& operator=(const SpikeCutSpec&) = delete;
        neurosuite::core::SpikeWindowSpec window;
        QList<int>       groupChannels;
        std::vector<int> partner, setOff, setMem;
        neurosuite::core::ChannelExprSet expr;   // order 6; window.expr points here
    };
    /** The session's .fil (else .dat). */
    QString rawRecordingPath() const;
    /** Fill @p cut to cut a .spk of @p spkMethod: geometry, and for stderiv the
     *  spatial order (its own basis, else @p fallbackBasis) and the session
     *  pattern when the token allows it. */
    void spikeCutSpecFor(const QString& spkMethod,
                         const neurosuite::core::PcaBasis* fallbackBasis,
                         SpikeCutSpec& cut, QTextStream& log) const;
    /** Rows moved since the last follow (followMovedSpikes).  Guarded by
     *  movedRowsMutex: realign records them from its worker thread. */
    std::vector<int64_t> movedRows;
    QString movedInMethod;           ///< the space the moves were made in (followMovedSpikes' default)
    QMutex  movedRowsMutex;
    /** Spike-times generation each synced .fet was made at (committed .fet path
     *  -> spikeTimesGeneration then); a mismatch means the copy is stale. */
    QHash<QString, quint64> syncedGeneration;
    /** Bumped whenever spike times change (realign, nudge, undoing a realign). */
    std::atomic<quint64> spikeTimesGeneration{0};   // bumped on the realign worker thread
    /** Feature tables held in memory (preloadFeatureSpaces), by .fet path, each
     *  for one file version.  The .clu space's live table is kept here while
     *  another space is shown. */
    struct FetInMemory {
        qint64    size = -1;
        QDateTime modified;
        std::shared_ptr<const neurofileio::FetBinaryFile> fet;
    };
    QHash<QString, FetInMemory> fetMemory;
    /** Super-sampled spaces shown since the document opened: the ones
     *  preloadFeatureSpaces keeps in memory (the others are read on demand). */
    QSet<QString> shownOnDemand;
    /** checkSpikeTimes(): the verdict on one file version at one spike-times
     *  generation (a space's .fet; the live .res for the .clu's own space). */
    struct TimesChecked {
        QString   path;
        qint64    size = -1;
        QDateTime modified;
        quint64   generation = 0;
        qint64    differing = 0;
    };
    QHash<QString, TimesChecked> timesChecked;   // by method; the .clu's own is not in it
    TimesChecked cluTimesChecked;
    /** The table of @p path for the file as it is now: held, or read and held. */
    std::shared_ptr<const neurofileio::FetBinaryFile> featuresInMemory(const QString& path);
    /** Hold @p fet as the table of @p path for the file as it is now. */
    void holdFeatures(const QString& path, std::shared_ptr<const neurofileio::FetBinaryFile> fet);
    /** One space's sync, with every space sharing its .spk; @p methodsDone holds
     *  the methods already synced in this pass so a shared .spk is rebuilt once. */
    bool syncOneSpace(const QString& method, QSet<QString>& methodsDone, QString& logOut);

    /** Cluster ids currently masked (hidden from the active list and the view
     *  foreground).  Stored here, not in Data, so the data model and global id
     *  allocation stay untouched — masking is a pure curation/view concern. */
    QSet<int> maskedClusters;
    /** Re-apply the current mask: rebuild the palette list (which omits masked
     *  clusters) and drop any masked cluster from the active view's shown set. */
    void applyMask();
    /** See showsReservedClusters. */
    bool reservedShown = true;

    // time-chunk curation state (see enterChunkMode)
    bool chunkMode = false;
    long chunkLenSamples = 0;        // chunk length in recording units (samples)
    long chunkOverlapSamples = 0;    // per-side window extension
    long sessionMaxSamples = 0;      // largest spike timestamp
    int  currentChunkIndex = 0;
    int  nbChunks = 0;
    int  chunkMinSpikes = 1;         // min spikes for a cluster to count as present
    /** Apply the current chunk window: mask every cluster not present in it and
     *  foreground the chunk's clusters. */
    void applyChunkWindow();

    /** Common UI-update tail for any operation that produces ONE new cluster
     *  derived from existing ones (createNewCluster, dipSplitApply, …).
     *
     *  Call after the underlying Data mutator has run successfully.  Performs:
     *    - registers a colour for @p newId in the cluster colour list;
     *    - undo bookkeeping via prepareUndo();
     *    - removes any clusters in @p emptiedClusters from the colour list;
     *    - per-view addNewClusterToView() / updateTraceView();
     *    - emits newClusterAdded();
     *    - resets the colour-changed flag if needed;
     *    - refreshes the active view's child widgets and the cluster palette;
     *    - selects @p newId plus the original visible clusters in the palette.
     *
     *  @param newId            the freshly allocated cluster ID
     *  @param fromClusters     source clusters that contributed spikes (modified
     *                          in-place by Data mutators; passed straight through)
     *  @param emptiedClusters  clusters that ended up empty after the mutation
     *  @param activeView       the currently-active view (may be nullptr)
     */
    void commitClusterCreation(int newId,
                                QList<int>& fromClusters,
                                QList<int>& emptiedClusters,
                                KlustersView* activeView);

    /** Sibling of commitClusterCreation for paths that produce TWO new
     *  clusters from one (or more) source clusters in a single atomic
     *  Data mutation — currently only KlustersDoc::dipSplitApply.
     *
     *  Pushes a single doc-level undo entry covering both new IDs and
     *  the emptied source(s).  Routes view-side updates through
     *  KlustersView::addNewClustersToView (recluster variant) so the
     *  view-side undo also stays as a single entry.  One Ctrl+Z fully
     *  reverts; one Ctrl+Y fully replays.
     */
    void commitTwoClusterCreation(int leftId,
                                   int rightId,
                                   QList<int>& fromClusters,
                                   QList<int>& emptiedClusters,
                                   KlustersView* activeView);

    /** Stages, for the save's commit, every working copy (.spk/.res/.fet of the
     *  .clu space, and the synced feature spaces) that is not already at parity
     *  with its file.  @p spkTarget/@p resTarget/@p fetTarget are where the
     *  .clu space's copies go (the originals, or Save As's new location).
     *  Appends each staged target to @p targets; @p waveforms is set when a
     *  .spk/.res/.fet of the .clu space was staged.  Returns false with
     *  @p error on a missing or truncated working copy or a failed copy.
     *  A session without pending files has nothing to stage. */
    bool stagePendingFiles(const QString& spkTarget, const QString& resTarget,
                           const QString& fetTarget, std::vector<std::string>& targets,
                           bool& waveforms, QString* error);

    /** After a successful commit: drops the realign queue, rebinds the readers
     *  when waveforms were committed, re-seeds the pending set when Save As
     *  moved it, and records the working copies as in sync. */
    void renewPendingAfterCommit(bool waveformsCommitted);

    /** Working copy -> stamp taken when it was last known identical to its
     *  file (filecommit::atParity).  GUI thread and SaveThread never touch it
     *  at the same time: the GUI is locked for the length of a save. */
    QHash<QString, filecommit::SyncStamp> syncStamps;

    /** Re-extract every spike of the current group from the raw .fil (or .dat)
     *  at its current .res/.fet timestamp and rewrite @p targetSpkPath, so the
     *  .spk stays consistent with the timestamps (e.g. after nudging/realigning).
     *  Applies the same spatial transform the .spk was built with: raw for a
     *  "standard" .spk, the stderiv transform (spatial order from the PCAE basis,
     *  custom pattern from the session) for a "stderiv" .spk.  Any other method is
     *  left untouched.  Writes a temp file and renames it over the target
     *  (crash-safe, independent of the pending/commit path).  Returns false and
     *  leaves the .spk unchanged on any error. */
    /** @p fallbackBasis gives the spatial order when the .spk's own token has
     *  no readable basis (a space that exists only as _D: sync passes its own). */
    /** @p phases: for a super-sampled target, each spike's sub-sample phase in ticks
     *  (the space's own feature column, supersamplePhaseColumn); null = 0. */
    bool reextractAllSpikesFromFil(const QString& targetSpkPath, QString& logOut,
                                   const neurosuite::core::PcaBasis* fallbackBasis = nullptr,
                                   const std::vector<int8_t>* phases = nullptr);


    /** Seed all four .pending files from their originals.
     *  Redirects spkFileName and tmpCluFile to the pending paths.
     *  Called on open, after commit (save), and after reject. */
    bool initPendingFiles();

    /** Delete the four .pending scratch copies and forget their paths.  Called from the destructor:
     *  their contents are committed to the originals by Save, a session closed without saving has
     *  deliberately discarded them, and nothing reads them across sessions (initPendingFiles()
     *  re-seeds unconditionally).  Leaving them behind simply doubles the on-disk footprint of every
     *  group that was ever opened. */
    void removePendingFiles();

    /** Original file paths — set on open, updated on SaveAs. */
    QString origSpkPath;
    QString origResPath;
    QString origFetPath;
    // clu original == docUrl; clu pending == pendingCluPath

    /** Persistent .pending file paths — live for the entire document session. */
    QString pendingSpkPath;
    QString pendingResPath;
    QString pendingFetPath;
    QString pendingCluPath;

    /** patch63 — populated by saveDocument() when
     *  any step fails.  Read via lastSaveError() and surfaced in the
     *  SaveDoneEvent so the user sees the actual path / errno / step name
     *  rather than a generic "I/O Error". */
    QString lastSaveErrorMessage;
    /** Non-fatal save notes; see lastSaveWarning(). */
    QString lastSaveWarningMessage;

    /** What prepareSave() captured for the save in flight (see there).  Written
     *  on the GUI thread before the SaveThread starts and read by it only. */
    struct SavePlan {
        bool                 valid = false;
        QString              url;             ///< the save target the snapshot is for
        std::uint64_t        dirtySerial = 0; ///< modified.serial() when it was taken
        std::vector<int32_t> parent;           ///< parent id per spike, .res order
        int32_t              parentCount = 0;  ///< .clu count header
        bool                 writeClc = false;
        std::vector<int32_t> child;            ///< child id per spike (writeClc)
        int32_t              childCount = 0;
        bool                 writeClp = false;
        std::vector<int32_t> clp;             ///< parent of child c at c-1 (writeClp)
        QString              clcPath, clpPath;///< targets: the session's, or Save As's new names
        bool                 movesSiblings = false; ///< Save As: the session's siblings become clcPath/clpPath
        bool                 siblingsMoved = false; ///< set by saveDocument once docUrl moved; finishSave applies it
        bool                 adoptedSpace = false;  ///< Save As under another method whose space exists: the .clu moved into it, the files stayed; the document must be reopened
        std::vector<std::string> staged;            ///< targets staged by saveDocument (finishSave discards leftovers)
        QString              unitsPath;        ///< the clustering's cluster-information file (unitsidecar.h)
        std::string          unitsText;        ///< its content, from the snapshot
        bool                 writeUnits = false;///< there is something to record, or a file to update
        QStringList          timing;           ///< saveDocument's phases and their times ("commit 12 ms")
        CollisionSave        collision;        ///< the .eap (and .tcl) of the marks and offsets, from the snapshot
        QString              templatesPath;    ///< the template-marks sidecar of the clustering saved
        std::string          templatesText;    ///< its content (one unit id per line)
        bool                 writeTemplates = false;  ///< it differs from the file
        bool                 removeTemplates = false; ///< no unit is marked: the file goes after the commit
        bool                 writePcaTree = false;    ///< the tree of local PCA spaces (formats/pct.md)
        QString              pcaTreePath;              ///< of the clustering saved
        neurosuite::pcatree::Tree pcaTreeFile;
    };
    SavePlan savePlan;

    // ── the tree of local PCA spaces of the curation (klustersdoc_pcatree.cpp, formats/pct.md) ──
    struct PcaTreeSource { int cluster = -1; int64_t node = -1; std::vector<int64_t> rows; };
    struct PcaTreeFitted {
        quint64 generation = 0;
        int64_t id = -1;
        bool ok = false;
        std::string error;
        neurosuite::core::PcaBasis basis;
        std::vector<std::vector<float>> evalAligned, evalStored;
        int32_t nFit = 0, maxShift = 0;
        float meanAbsShift = 0.f;
    };
    struct PcaTreeState {
        neurosuite::pcatree::Tree tree;        ///< read from the .pct, and this session's nodes
        QString path, spkPath, session, disabledWhy, action;
        bool active = false;                   ///< recording (the curation log is on, the file readable)
        bool changed = false;                  ///< nodes not saved
        bool recording = false;                ///< between a step's before and after
        int nSamples = 0, nChannels = 0, layer = 0;
        int64_t step = -1, nextId = 0;
        neurosuite::pcatree::FitParams fit;
        QHash<quint64, int64_t> byMembers[2];  ///< members hash -> newest node, per layer
        QSet<int64_t> fitting;                 ///< nodes whose fit has not come back
        std::vector<PcaTreeSource> sources;    ///< the step's clusters, as they were before it
    };
    PcaTreeState pcaTree;
    std::unique_ptr<QThreadPool> pcaTreePool;  ///< one thread: the fits, in order
    QMutex pcaTreeMutex;                       ///< guards pcaTreeDone
    std::vector<PcaTreeFitted> pcaTreeDone;    ///< fits back from the thread, not yet in the tree
    quint64 pcaTreeGeneration = 0;             ///< the document a fit was started for
    /** After an open: the .pct of the .clu, or a new tree; off without the curation log, or
     *  when the file there is unreadable or of another space (it is then left as it is). */
    void pcaTreeOpen();
    /** Waits for the fits under way and forgets the tree (a close, an open). */
    void pcaTreeReset();
    int64_t pcaTreeRoot();
    int64_t pcaTreeAdd(const QString& action, int cluster, int layer, const std::vector<int64_t>& parents,
                       std::vector<int64_t> rows, bool wholeGroup = false);
    void pcaTreeDrain();
    /** A logged step begins (logBefore / logChildBefore): its clusters' nodes, made if none has
     *  their members yet; nothing for a step that moves no spike. */
    void pcaTreeBefore(CurationLogger::ActionType action, const QList<int>& clusters, int layer);
    /** It ended (logAfter / logChildAfter): a node for each cluster it left whose members no
     *  node has, its parents the step's clusters it took spikes from. */
    void pcaTreeAfter(const QList<int>& clusters);
    /** For prepareSave: the tree with every fit back and this session's steps kept or undone as
     *  the log says, and its file for @p saveUrl; false when there is nothing to write. */
    bool pcaTreeForSave(const QString& saveUrl, neurosuite::pcatree::Tree& out, QString& path);
    std::vector<int64_t> pcaTreeRows(int layer, int cluster) const;
    std::function<TemplateMarks(const QString&)> templateMarksSource;
    /** The work after a successful save (collision rows, .spkc, residuals, .spkr, .fetr), timed
     *  into the [save] line with @p inSave, the save's own parts. */
    void runAfterSave(const QStringList& inSave);

    /** The open stage's added rows (formats/addedrows.md): its index and the merged files built
     *  or named for it, each with the shared file and the delta it is made of.  Mutable: the
     *  files are built when first read, by const accessors (ownOfStage). */
    struct AddedRowsFile {
        QString shared, delta;
        qint64  header = 0;
        bool    built = false;
    };
    struct AddedRowsState {
        QString indexPath;                      ///< the index loaded (empty: none looked for)
        QString forDoc;                         ///< the .clu it was loaded for
        neurosuite::addedrows::Index index;
        QHash<QString, AddedRowsFile> files;    ///< merged path -> its parts
    };
    mutable AddedRowsState addedRows;
    /** Removes the merged files built for the open stage (they are rebuilt at every open). */
    void removeAddedRowsFiles();
    /** The split of the staged merged files of @p targets (saveDocument phase 1): each one's added
     *  rows into its delta, its shared rows into the shared file when one changed; the files it
     *  stages are appended to @p targets.  False with @p error when one could not be split. */
    bool stageAddedRowsSplit(std::vector<std::string>& targets, QString* error);

    /**
    * Removes spikes from some clusters and assign them to the cluster @pdestinationCluster
    * which is either the cluster 0, corresponding to the artifact, or the cluster 1, corresponding to the noise.
    * @param destination the cluster number to assign the spikes contained in the region.
    * @param region the polygon defining the area containing the spikes corresponding to the noise.
    * @param clustersOfOrigin a list of the cluster numbers (in ascending order) identifying the clusters which
    * may contain spikes in the region.
    * @param dimensionX the dimension used as abscissa to display the clusters.
    * @param dimensionY the dimension used as ordinate to display the clusters.
    */
    void deleteSpikesFromClusters(int destination, const SpikeSelection& selection,const QList <int>& clustersOfOrigin);

    /**Polygon form: the scatter views' gesture, unchanged.*/
    void deleteSpikesFromClusters(int destination, QRegion& region,const QList <int>& clustersOfOrigin, int dimensionX, int dimensionY){
        deleteSpikesFromClusters(destination,SpikeSelection(region,dimensionX,dimensionY),clustersOfOrigin);
    }

    /**
    * Fills the undo list (clusterColorListUndoList) and clear the redo list
    * (clusterColorListRedoList) to prepare for a future undo.
    * Sets the boolean modified to true as every action on the document implies
    * a call to this function.
    */
    void prepareClusterColorUndo();

    /**One clustering action's undo descriptor: the added/modified/deleted
    * cluster ids the action reported, the by-deletion flag and — for a
    * renumbering — the relabel maps.  These are per-action INTENT that the
    * undo()/redo() view notifications replay (which ids each view shows or
    * hides, the added↔modified creation pairing, the cluster-0/1 policy), so
    * they are RECORDED rather than derived: a diff of the epoch snapshots
    * (Data::changedClustersBetween) reproduces the content change but not
    * the provenance the dispatch encodes.  One value per action — the child
    * layer's ChildEdit, arrived at from the parent side.*/
    struct ClusterEditUndo {
        QList<int> added;
        QList<int> modified;
        QList<int> deleted;
        /**True when the modification came from deleting spikes (moved to
        * cluster 0 or 1): redo then treats a 0/1 in @ref added as a
        * by-product it must not re-show.*/
        bool byDeletion = false;
        /**True for a renumbering action; the two maps are its relabels.*/
        bool renumbering = false;
        QMap<int,int> renumberOldNew;
        QMap<int,int> renumberNewOld;
    };

    /**
    * Records one action's descriptor for the future undo: prepares the
    * cluster-color undo, prepends @p action onto editUndoList (capped at
    * nbUndo, in lockstep with the color stacks) and clears editRedoList.
    */
    void prepareUndo(ClusterEditUndo action);

    /**
    * Records an empty descriptor (an action reporting no cluster changes)
    * to prepare the future undo.
    */
    void prepareUndo();

    /**
    * Records the action's descriptor to prepare the future undo.
    * @param newCluster the newly created cluster.
    * @param deletedClusters the list of last deleted clusters.
    */
    void prepareUndo(int newCluster,QList<int>& deletedClusters);

    /**
    * Records the action's descriptor to prepare the future undo.
    * @param modifiedClusters the list of last modified clusters.
    * @param deletedClusters the list of last deleted clusters.
    * @param isModifiedByDeletion true if the clusters of @p modifiedClusters have been modified
    * by the deletion of spikes (moved to cluster 0 or 1, cluster of artifact and cluster of noise respectively).
   */
    void prepareUndo(QList<int>& modifiedClusters,QList<int>& deletedClusters,bool isModifiedByDeletion = false);

    /**
    * Records the action's descriptor to prepare the future undo.
    * @param newCluster the newly created cluster.
    * @param modifiedClusters the list of last modified clusters.
    * @param deletedClusters the list of last deleted clusters.
    * @param isModifiedByDeletion true if the clusters of @p modifiedClusters have been modified
    * by the deletion of spikes (moved to cluster 0 or 1, cluster of artifact and cluster of noise respectively).
    */
    void prepareUndo(int newCluster, QList<int>& modifiedClusters,QList<int>& deletedClusters,bool isModifiedByDeletion = false);

    /**
    * Records the action's descriptor to prepare the future undo.
    * @param newClusters the list of newly created clusters.
    * @param modifiedClusters the list of last modified clusters.
    * @param deletedClusters the list of last deleted clusters.
    */
    void prepareUndo(QList<int>& newClusters, QList<int>& modifiedClusters,QList<int>& deletedClusters);

    /**
    * Records a renumbering action's descriptor (the relabel maps the
    * undo/redo notifications replay) to prepare the future undo.
    * @param clusterIdsOldNew map giving the correspondence between the old numbering and the new numbering of the clusters.
    * @param clusterIdsNewOld map giving the correspondence between the new numbering and the old numbering of the clusters.
    */
    void prepareUndo(QMap<int,int> clusterIdsOldNew,QMap<int,int> clusterIdsNewOld);
    
    /**
    * Records an automatic reclustering's descriptor to prepare the future undo.
    * @param newClusters the list of clusters created by the automatic reclustering.
    * @param deletedClusters the list of automatically reclustered clusters which will be deleted.
    */
    void prepareReclusteringUndo(QList<int>& newClusters,QList<int>& deletedClusters);

    //Members

    /**Represents a the list of clusters with their associated color and status.*/
    ItemColors* clusterColorList;

    /**Represents a list of list of clusters with their associated color and status
    * use to enable undo action.
    */
    QList<ItemColors*> clusterColorListUndoList;

    /**Represents a list of list of clusters with their associated color and status
    * use to enable redo action.
    */
    QList<ItemColors*> clusterColorListRedoList;
    
    /**The modified flag of the current document.  Assigned like a bool; a save
     * clears it only if no edit set it after the save's snapshot (DirtyFlag). */
    DirtyFlag modified;
    WorkingStage working;               // Add Residual Spikes' stage not saved yet (workingStage())
    bool noSeedOnNextOpen = false;      // openNextWithoutWorkingCopies
    int64_t nudgeHeldBack = 0;          // lastNudgeHeldBack

    /** Cached PCA basis for realignSpikes.  A Clusters > Realign batch shares
     *  one group's basis, so it is read from .pca/.pcaD once and reused for every
     *  cluster instead of re-read per call.  Keyed by path + mtime so it
     *  self-invalidates if the basis file is regenerated. */
    // PcaBasis now lives in libneurosuite-core (header-only); the field layout
    // is identical, the cached member and the inline validating loader populate
    // it unchanged, and realign shares pcaProjectionEnergy with the CUDA kernel.
    using PcaBasis = neurosuite::core::PcaBasis;
    PcaBasis realignPcaCache;
    QString  realignPcaCachePath;
    qint64   realignPcaCacheMtime = -1;

    /** Steady-clock ms at the end of the previous realignSpikes call, used by
     *  NS3_REALIGN_TIMING to report the inter-cluster gap (the batch worker's
     *  per-iteration bookkeeping + clusterDone emit).  -1 = no previous call. */
    long long realignPrevEndMs = -1;
    
    /**The url of the document.*/
    QString docUrl;
    
    /**The url for the temporary saved file.*/
    QString cluFileSaveUrl;
    
    /**The base name of the document. */
    QString baseName;

    /**The path to the YAML parameter file. */
    QString parameterFile;

    /**Where the open session's files are: its directory, name and databank layout (set at open).*/
    neurosuite::databank::Session sessionPlace;

    /**Group-local channel indices selected in the waveform view; empty = all.*/
    QList<int> channelSelection;

    /**The electrode number*/
    QString electrodeGroupID;
    
    /**Temporary file corresponding to the cluster file.*/
    QString tmpCluFile;

    /**Temporary file corresponding to the spike file.*/
    QString tmpSpikeFile;
    
    /**The list of the views currently connected to the document. */
    QList<KlustersView*>* viewList;

    /** Class containing all the data for the clusters cuting.*/
    Data* clusteringData = nullptr;

    // ── hierarchical (.clc) child clustering (optional; null unless loaded) ──
    Data*       childData       = nullptr;   // second clustering read from the .clc sibling
    ItemColors* childColorList  = nullptr;   // colours for the child clusters
    Data*       activeData      = nullptr;   // VIEW-facing: == clusteringData, or childData
    ItemColors* activeColorList = nullptr;   // parallels activeData

    // Data pinned for the in-flight recluster.  Set when the temp .fet is built
    // (== data(), i.e. childData in hierarchical mode) and consumed at
    // integrate/UI time, so an async selection change between launch and the
    // KlustaKwik exit cannot retarget the integration.  null when no recluster
    // is in flight.  See createFeatureFile / integrateReclusteredClusters /
    // reclusteringUpdate.
    Data*       reclusterTarget = nullptr;
    bool        reclusterAgainst = false;             // the next integration is against references
    int         reclusterReferenceCapOverride = 0;
    Data::ReclusterAgainstReport lastReclusterAgainst;
    bool        lastReclusterAgainstOnChild = false;
    QString     clcSiblingPath;              // resolved .clc path ("" if none detected)
    QString     clpSiblingPath;              // resolved .clp child->parent map ("" if none)
    /// The child clusters a child edit changed (see UndoHistory::ChildEdit).
    using ChildEdit = UndoHistory::ChildEdit;
    /// The log entry of the child edit being made: set by logChildBefore, taken by
    /// recordChildEdit, so the UNDO / REDO record can name what it reverts.
    int childEditLogIdx = -1;
    /** ONE history for both layers (undohistory.h): Undo takes the newest entry
     *  whatever its layer and whichever layer is shown.  The history holds the
     *  entries and counts the steps; applying an entry is stepOneEntry
     *  (klustersdoc_undo.cpp).  A parent entry reverts one level of the parent Data
     *  history and restores the child labelling it carries; a child entry restores
     *  its labelling and nothing else -- childData's own undo history is not what
     *  child undo pops (the re-cut after a parent edit pushes levels on it that no
     *  entry stands for). */
    using UndoEntry = UndoHistory::Entry;
    UndoHistory undoHistory;
    void pushUndoEntry(const UndoEntry& e);
    /// Apply the newest entry of side @p d and put it on the other side.
    bool stepOneEntry(UndoHistory::Direction d, KlustersView& activeView);
    /// One step: the newest entry of side @p d and every entry of the same command.
    void stepDispatch(UndoHistory::Direction d);
    void swapAnnotation(UndoEntry& e);
    /** Write the rows of a realign as it left them (@p forward) or as they were, in the
     *  space it ran in, which must be the one shown.  False with @p error: nothing written. */
    bool applyRealignBatch(const PendingRealign& batch, bool forward, QString* error);
    void logRealignUndoRedo(const PendingRealign& batch, bool redo);
    /// The child layer was replaced wholesale: colours, maps, views.
    void afterChildLabelsRestored(KlustersView& activeView);
    /** Everything held by child id outside the labelling follows @p rename (old -> new,
     *  one-to-one, swaps included): the stored parent map, the joint palette's children,
     *  the held order, the visible scope, the colors.  Emits nothing. */
    void carryChildRename(const QMap<int, int>& rename);
    /** Renames children (old -> new, no spike moves) as one undo step and one entry of
     *  the curation log: @p details plus the layer, the parents and the old -> new id of
     *  every child in @p logged (which holds @p rename).  @p heldAfter is the display
     *  order held afterwards, in the new ids; empty for the order of the ids.  The
     *  caller refreshes the palette and the views.  False: the rename was refused. */
    bool renameChildren(const QMap<int, int>& rename, const QList<int>& heldAfter,
                        CurationLogger::ActionType action, const QMap<int, int>& logged,
                        QVariantMap details);
    /** After a rename of children: the displays that show some of them show the same
     *  children under their new ids, and the child palette selects them. */
    void showRenamedChildren(const QMap<int, int>& rename);
    // Record one child-layer edit: push it on the undo history as a child entry
    // (with the child labels from before it), invalidate the redo, and refresh the
    // Undo/Redo enable.  The single funnel for child edits.
    void recordChildEdit(const ChildEdit& e);
    /// A change to the children that is no edit of one (Repair Nesting run by hand, an
    /// id compaction that moved only children): one step of the history when the labelling
    /// differs from @p before.  Without it an undo of an OLDER edit took it along.
    bool recordChildChange(const QVector<dataType>& before);
    // Emit updateUndoNb/updateRedoNb with the steps of the undo history (the same
    // whichever layer is shown).  Call after any edit/undo/redo.
    void refreshUndoRedoEnable();
    // sibling paths captured at open so the child clustering can be re-read lazily
    QString     siblingFetPath, siblingSpkPath, siblingYamlPath;
    long        siblingSpkFileLength = 0;
    bool        siblingYamlForm = false;
    QMap<int,QList<int>> parentToChildren;   // parent unit id -> its child ids
    QMap<int,int>        childToParent;      // child id -> parent unit id

    /** SHADOW of the child-primary model, maintained alongside the derived maps.
     *
     *  The current design stores two independent per-spike labelings and derives
     *  childToParent from them, so the nesting invariant is a RELATIONSHIP between
     *  two vectors that nothing enforces -- any edit can break it and
     *  collapseToSelfChildren has to repair it afterwards.  Measured on
     *  sirotaA-jg-000005-20120312 g5 (422,752 spikes, 3712 children, 1984 parents),
     *  that repair costs 34 ms per edit, 29 ms of which is collapseToSelfChildren
     *  running all five of its phases to relabel ZERO rows because the session was
     *  already clean.
     *
     *  The alternative is to store {child -> parent} and derive .clu, which is what
     *  fiber-kit's FiberHierarchy already does and what its .clu/.clc/.clp output
     *  already satisfies -- verified on the same file: .clu reproduces from
     *  .clc + .clp for all 422,752 spikes with zero mismatches.
     *
     *  This member is NOT yet that model.  It is a shadow copy updated from the same
     *  rebuild, compared against the derived map, and reported on when they differ.
     *  It changes no behaviour; its purpose is to establish over real curation --
     *  rather than by argument -- whether the child-primary map tracks the derived
     *  one exactly.  If it does, the derived map can be retired; if it does not, the
     *  divergence names the edit path that would have broken it.
     *
     *  Enabled by NS3_SHADOW_HIERARCHY.
     */
    QMap<int,int>        shadowChildToParent;
    bool                 childPrimaryOn = false;   // set at construction from NS3_CHILD_PRIMARY
    /** Re-derive the stored map from the two per-spike labelings.
     *
     *  The map is a FUNCTION of those arrays: parents partition the spikes,
     *  children partition them more finely, every child inside one parent.  Sets
     *  and subsets.  It is not something to be maintained -- it is something to be
     *  derived.
     *
     *  Maintaining it per operation was the wrong shape and the logs showed it:
     *  nine tagged call sites and still an unwired path reassigning 87% of the map
     *  in one step, because Data has eleven methods that rewrite spikesByCluster
     *  and clusterInfoMap with no single function they all pass through.  Every
     *  miss was a divergence and every fix another site -- the same
     *  distribute-a-fact-and-keep-it-in-step mistake made three times already in
     *  this work.
     *
     *  One derivation, after every edit, from inputs that are always current: no
     *  path can forget it.  It costs one pass over the spikes, which is what the
     *  current design already pays on every edit; making it incremental needs the
     *  changed-spike set the mutators already hold, and is a later optimisation.
     */

    /** Child-primary backend: is the stored map the AUTHORITY, or the derived one?
     *
     *  Off (default): childToParent is derived from the two per-spike arrays on
     *  every rebuild, and the stored map is only a shadow to compare against.
     *  On (NS3_CHILD_PRIMARY): the stored map is authoritative -- edits update it
     *  directly and the per-spike .clu is a projection of it.
     *
     *  The flag exists so the switch is reversible per session rather than per
     *  build.  It is deliberately NOT a compile-time choice: the two models
     *  disagree about which layer is authoritative, so the only honest way to
     *  gain confidence is to run both against the same edits and compare, which
     *  is what shadow mode already does.
     *
     *  Enabling it alone changes nothing yet -- no edit path writes the stored map.
     *  Wiring those is the next step, one operation at a time, each verifiable by
     *  the shadow continuing to AGREE.
     */
    bool childPrimaryBackend() const { return childPrimaryOn; }

    /** The stored child->parent map: authority under the child-primary backend,
     *  shadow otherwise.  Named for what it holds, not for its current role. */
    const QMap<int,int>& storedChildToParent() const { return shadowChildToParent; }
    void updateHierarchyShadow(const QVector<dataType>& cluByRow,
                               const QVector<dataType>& childByRow, int n);
    QSet<int>            childScopeVisible;  // children currently shown in the child palette
    bool                 clcWasOldNumbering = false;   ///< the .clc on disk predates the disjoint numbering
    int                  childIdsUpgraded = 0;          ///< children renumbered when it was loaded
    bool                 childScopeActive = false;  // true while a child is the shown clustering
    int  layerSwitches = 0;      // see layerSwitchCount()
    int                  curatedParentId = -1;      // the parent being curated
    QList<int>           curatedParents;            // >=2 parents => joint matrix scope; else empty
    QList<int>           jointChildren;             // children the matrices brought into the joint palette
    QList<int>           scopeSortOrder;            // held child-scope sort order (child ids)
    bool                 matrixScopeOn = false;     // V toggles child-scoped matrices
    int                  matrixHoldDepth = 0;       // beginMatrixHold / endMatrixHold
    int                  matrixSelectionDepth = 0;  // selectFromMatrix / addFromMatrix in progress (selectingFromMatrix)
    bool                 lastSaveAdoptedSpace = false;   // the last save was a Save As that adopted an existing space (finishSave)
    bool                 matrixUpdateDeferred = false;   // a launch was asked for while held
    bool                 scopeEmitDeferred = false;      // resolveMatrixScope moved while held
    bool                 scopeResolvedActive = false;   // held answer, never derived on demand
    QList<int>           scopeResolvedClusters;         // held children of the scoped parent(s)
    QList<int>           scopeResolvedParents;          // held contributing parents, block order
    QList<int>           modifiedParents;            // parent parents created/modified since the last post-edit drain
    QList<int>           modifiedChildren;           // children created/modified since the last post-edit drain
    QHash<int, MergePart> mergeParts;                // groupClusters(): by merged id, until takeMergeParts()
    QHash<int, std::vector<int64_t>> realignParts;   // setRealignParts(): taken by realignSpikes (realignPartsMutex)
    QMutex               realignPartsMutex;          // set on the GUI thread, taken on the realign worker's
    QList<int>           collisionRowClusters;       // clusters holding a corrected collision row (klustersdoc_spkc.cpp)
    // A corrected row's FEATURES are re-projected from its corrected record, in memory only (the
    // .fet on disk stays the projection of the .spk).  Per waveform space, per row: the feature
    // values the row had before (to put back when it is no longer corrected) and the ones written.
    struct CollisionFeatureRow { QVector<dataType> original, written; };
    QHash<QString, QHash<qint64, CollisionFeatureRow>> collisionFeatureRows;
    /** Brings the feature rows in step with the corrected rows @p overlay holds (null = none):
     *  projects each corrected record onto the shown space's PCA basis, restores the rows that
     *  are no longer corrected, refreshes the extrema and tells the views. */
    void applyCollisionFeatures(const std::shared_ptr<const SpkOverlay>& overlay, CollisionRowsReport& rep);
    /** Save As: the .eap the session read under its old name, copied to the new name's own
     *  (<base>.eap.<group>[.<stage>]) unless the new name reads that same file.  Without it a
     *  new stage name would read the base .eap, or none. */
    void carryEapToSavedName();
    QString eapBeforeSaveAs;                         // set by a Save As, used once by carryEapToSavedName()
    int realignRowsMeasuredCorrected = 0;            // of the last realignSpikes(): rows measured on their corrected record
    /** Forgets everything held about the collision rows of the document that was open (the
     *  times the offsets hold for, the feature values put aside, the last fits and report):
     *  all of it is indexed by that document's rows. */
    void resetCollisionRows();
    CollisionRowsReport  lastCollisionReport;        // of the last rebuildCollisionRows()
    int                  collisionRowBuilds = 0;
    std::shared_ptr<const void> collisionRowsBuiltOn; // the membership table the corrected rows were built on
    qint64 collisionRowsBuiltSpikes = -1;            // ... and the session's spike count then (rows added since: outdated)
    // The .eap's offsets are relative to the spike times it was written for.  Realign and nudge
    // move times in memory long before a Save, so the times the .eap holds for are kept (taken
    // when the .eap is first read after open, and again when the offsets are written back), and
    // a rebuild starts each partner's search from
    //     stored offset - (the row's time change) + (the partner unit's time change).
    std::vector<qint64>  collisionRefTimes;          // per row: the time the .eap's offsets hold for
    QString              collisionRefEap;            // the .eap those times belong to
    /** An accepted fit of the last rebuild.  The last five are what followCollisionRows needs to
     *  correct the row again after it moved, without a fit: when it was fitted (the row's time),
     *  where the partner then lay in its window and how large, with which template, and the row's
     *  cluster. */
    struct CollisionFit {
        qint64 row; int classId; int tau;
        qint64 time = 0; double shift = 0.0; double amp = 0.0; int cluster = 0;
        std::shared_ptr<const std::vector<float>> partner;
        int partnerCluster = -1;                     // the cluster the partner's class was, at the fit
    };
    bool   collisionRowsFollowedFlag = false;        // a move was followed since the last rebuild: Save fits again
    qint64 collisionRowsFollowedCount = 0;           // rows corrected again without a fit, this session
    QHash<int, qint64>   collisionClassShift;        // per partner class: its unit's time change, at the last rebuild
    std::vector<CollisionFit> collisionFits;         // accepted fits of the last rebuild (row, partner class, fitted offset)
    // Marks made by markCollisions() and not yet saved: membership cells, the classes made for
    // them and the rows marked.  Every read of the .eap applies them (currentEap), so until
    // Save the file on disk is as the last Save left it.
    struct PendingClass { int col = -1; int cluster = -1; };
    struct PendingCell  { qint64 row = 0; int col = 0; int value = 0; };   // value -128: the class is taken out
    struct PendingMarks {
        std::vector<PendingCell>  cells;
        std::vector<PendingClass> classes;
        std::vector<qint64>       rows;
        bool empty() const { return cells.empty() && classes.empty(); }
        void clear() { cells.clear(); classes.clear(); rows.clear(); }
    };
    PendingMarks pendingMarks;
    // The residual records (rebuildResiduals): per row, the record and what it was made for.
    struct Residual {
        qint64 time = 0; int cluster = 0; int madeFor = 0; int classId = -1;  // what the record was made for (madeFor: the fitted offset)
        int offset = 0;                                                       // where it is centred: madeFor, or 0 when cut from the .spk
        int kind = 0; qint64 twin = -1;                                       // neurofileio::SpkrKind, the row already holding the spike
        std::shared_ptr<const QByteArray> bytes;
    };
    QHash<qint64, Residual> residuals;
    bool residualsOn = false;        // shown in the waveform view
    /** The stage's .eap (marks not yet saved included) reduced to what a display needs, so
     *  that nothing drawn from it depends on the rows having been fitted: per row its class when
     *  it has exactly one, and for the rows with two or more -- the collision rows -- their
     *  classes and offsets.  Built on first use; forgetEapRows() after the table changed. */
    struct EapRows {
        std::vector<qint32> single;      ///< per row: its only class, or -1
        std::vector<qint32> rows;        ///< the rows with two or more classes, ascending
        std::vector<qint32> first;       ///< rows.size() + 1 indices into cls / off
        std::vector<qint32> cls;
        std::vector<qint8>  off;
    };
    std::shared_ptr<const EapRows> eapRows() const;
    void forgetEapRows();
    /** Per class its home cluster and per row its cluster, for the clustering as it is now
     *  (the cluster holding most of a class's single-class rows; kept until the next edit). */
    void eapHomes(const EapRows& t, const std::vector<int>*& home, const std::vector<int>*& clu) const;
    /** The row's own class and its partners (df::splitRow's rule), from the reduced table. */
    int eapOwnOf(const EapRows& t, std::size_t k, int cluster, const std::vector<int>& home) const;
    mutable std::shared_ptr<const EapRows> eapRowsCache;
    mutable std::vector<int> eapHomeCache, eapCluCache;
    mutable std::shared_ptr<const void> eapHomeFor;        // the membership table the two were made for
    mutable QHash<qint64, int> eapFitIndex;                 // (row, class) -> index into collisionFits
    mutable int eapFitIndexBuild = -1;
    int eapRowsGeneration = 0;
    bool   collisionsOnlyOn = false;     // setCollisionsOnly(): the views show the collision rows alone
    qint64 collisionsOnlyCount = 0;      // ... how many those are
    quint64 residualsEpoch = 1;      // raised whenever a record is made or dropped
    QHash<QString, quint64> fetrEpochs;   // .fetr path -> the epoch it was written for
    bool residualsRead = false;      // the stage's .spkr was looked for
    /** The neighbours a row's own unit is taken from: of the clean rows of its cluster
     *  (@p clean, ascending) nearest in time, the nearest in waveform to its corrected record.
     *  Empty when there are too few. */
    std::vector<int> residualNeighbours(qint64 row, const QVector<int>& clean) const;
    /** Hands the residual records (or nothing) to both Data layers and refreshes the views. */
    void pushResiduals();
    /** The stage's membership as it is now: the .eap read from @p path with the pending marks
     *  applied; a table of @p nSpikes rows naming nobody when there is no file but there are marks. */
    neurofileio::EapFile currentEap(const QString& path, qint64 nSpikes) const;
    /** Per class of @p eap: the cluster it is now (decollide_fit::homeClusters, the .tcl's
     *  provenance preferred while that cluster still holds the class), or -1. */
    std::vector<int> collisionClassHomes(const neurofileio::EapFile& eap, const std::vector<int>& clu) const;
    /** <base>.tcl.<group>, the session's class registry. */
    QString groupTclPath() const;
    /** The session's .tcl (@p path, of the clustering @p cluUrl) with the classes the pending
     *  marks made, widened to the @p eapColumns of the table it goes with; false (with @p error)
     *  when a column they took is no longer free.  Writes nothing. */
    bool pendingClassesTcl(int eapColumns, const QString& cluUrl, neurofileio::TclRegistry& reg,
                           std::string& path, QString* error) const;
    QList<int>           pendingParentSelection;     // parent parents to select after the post-edit realign+renumber (first = primary)
    QList<int>           pendingChildSelection;     // children to select after the child palette rebuild
    QVector<dataType>    reclusterSubsessionRows;   // the last sub-session's feature rows, in its spike order
    QStringList          reclusterSubsessionFets;   // the .fet variants the export COPIED in (not an engine's)
    bool                 childLandingParked = false; // a child landing was parked since the last post-edit settle
    void buildHierarchyMaps();               // fill parentToChildren/childToParent from .clu/.clc

    /** Set by buildHierarchyMaps() when the per-spike .clu/.clc scan finds a child
     *  id under more than one parent.  Only the file-level scan can see this: it
     *  happens when a session is curated WITHOUT ever opening the hierarchical
     *  view, so childData is null, every `if (childData) repairNesting()` is skipped,
     *  and the .clu drifts away from the untouched on-disk .clc.  Consulted by
     *  the save snapshot (prepareSave) so a .clp contradicting its own triple is not
     *  written.  Not the same fault as validateHierarchyMaps(), which compares an
     *  in-memory map against loaded layers and cannot run at all when there is no
     *  child layer to compare with.
     */
    bool hierarchyScanFoundViolation = false;

    /**Pointer on the parent widget (main window).*/
    QWidget* parent;
    
    /**Reference on the clusterPalette.*/
    ClusterPalette& clusterPalette;

    /**Undo descriptors, front = the action undo() reverts next.  One entry
    * per action, in lockstep with clusterColorListUndoList (whose count
    * drives the menus and the cap).  Value-typed: this pair replaces the
    * historical six heap-pointer stacks, three current-list pointers, two
    * by-deletion index lists, two depth-keyed renumbering maps and the
    * renumbering redo index list — every one of them a field of ONE
    * per-action record, keyed by stack depth.*/
    QList<ClusterEditUndo> editUndoList;

    /**Redo descriptors, front = the action redo() re-applies next; in
    * lockstep with clusterColorListRedoList.*/
    QList<ClusterEditUndo> editRedoList;

    /**Crash-recovery timer: every savingInterval minutes, autoSaveTick().*/
    QTimer* autoSaveTimer = nullptr;

    /**Boolean indicating if an auto save have to be made on the document.*/
    bool autoSave;

    /**Time interval between two auto saving.*/
    int savingInterval;

    /**Set when a rescue copy could not be written; autosave is off for the document.*/
    bool autoSaveFailed = false;

    /** Reads the cluster information of the open clustering from its .cli file
     *  (unitsidecar.h) when there is one.  Without one, what the session YAML's
     *  units table says for the group is kept, as before.  Called by openDocument. */
    void loadUnitsFile();

    /**Cluster information (structure, type, quality, notes) edited since the last save.*/
    bool unitsInfoModified = false;

    /**Provider of the channels data.*/
    TracesProvider* tracesProvider;

    /**Provider of the cluster data for the TraceView.*/
    ClustersProvider* clustersProvider;

    /**Represents a the list of channels with their associated color and status.*/
    ChannelColors* channelColorList;

    /**Gain which takes the screen gain into account.*/
    int gain = 0;

    /**Acquisition system gain.*/
    int acquisitionGain = 0;

    /**Map given the correspondance between the channel ids and the display group ids.*/
    QMap<int,int> displayChannelsGroups;

    /**Map given the correspondance between the display group ids and the channel ids.*/
    QMap<int, QList<int> > displayGroupsChannels;

    /**Map given the correspondance between the channel ids and the spike group ids.*/
    QMap<int,int> channelsSpikeGroups;

    /**Map given the correspondance between the spike group ids and the channel ids.*/
    QMap<int, QList<int> > spikeGroupsChannels;

    /**
 * This assumes that the cluster file names contain the identifier of
 * the spike group used to create them (myFile.clu.1 correspond to the
 * spike group 1).
 */
    QMap<int, QList<int> > displayGroupsClusterFile;

    /** Realignment writes pending until saveDocument() is called. */
    std::vector<std::shared_ptr<const PendingRealign>> pendingRealign;   // applied since the last save
    std::vector<std::shared_ptr<const PendingRealign>> realignsToRecord; // done by a job, not yet undo steps

    // ── Curation logger ───────────────────────────────────────────────────
    std::unique_ptr<CurationLogger> curationLogger;

    /** Snapshot @p clusterIds and open a "before" log block for @p action.
     *  No-op if the logger is not open.  Returns quietly on empty id list. */
    void logBefore(CurationLogger::ActionType action, const QList<int>& clusterIds);

    /** logBefore / logAfterNotUndoable for an ATOM-layer edit: snapshots are
     *  taken on childData and carry layer=child.  Child edits live on the child
     *  undo stack, which the logger's status walk does not see, so the entry is
     *  not undo-paired (status stays "good"; a child undo is logged as its own
     *  CHILD_UNDO detail by logChildUndo). */
    void logChildBefore(CurationLogger::ActionType action, const QList<int>& childIds);
    void logChildAfter(const QList<int>& childIds);
    /** One not-undoable entry recording a child-layer undo / redo (which the
     *  parent walk cannot pair): the ChildEdit's added / modified / deleted. */
    void logChildUndoRedo(bool redo, const QList<int>& added, const QList<int>& modified, const QList<int>& deleted,
                          int revertsActionIdx = -1);

    /** Bracket a hierarchy command: every primitive logged until endGesture
     *  carries this gesture's index.  No-ops without an open logger. */
    void beginGesture(const QString& kind, const QMap<QString, QVariant>& plan);
    void endGesture(const QMap<QString, QVariant>& outcome = {});

    /** Snapshot @p clusterIds and write "after" records for the current block.
     *  Must follow a matching logBefore() call for the same action; if that
     *  call never opened a block (logger off, empty id list, or a gated
     *  scope), this is a no-op instead of attaching the snapshots to some
     *  PREVIOUS action's entry. */
    void logAfter(const QList<int>& clusterIds);

    /** logAfter() for an action with NO twin on the Data undo stack: a
     *  rejected/aborted tool run (nothing mutated) or an in-place realign /
     *  nudge (mutated, not undoable).  Commits the after-snapshots, then
     *  exempts the entry from the undo/redo status walk so a Ctrl-Z of the
     *  PREVIOUS action cannot flip this one to "bad". */
    void logAfterNotUndoable(const QList<int>& clusterIds);

    /// True between a successful logBefore() and its logAfter() -- the guard
    /// that keeps a lone logAfter() from committing onto a stale entry.
    bool logActionOpen = false;
    /// pairShapeSources()' cache and what it was made for (shown .spk, spike-times generation).
    mutable QList<PairShapeSource> pairShapeCache;
    mutable QString pairShapeCacheKey;

public:
    /** What starts the logged actions from now on ("manual", "after_merge",
     *  "after_edit", "align_all"); written as "trigger" on their lines.  The app
     *  sets it around the realigns it starts by itself and resets it when they
     *  are done.  No-op without an open logger. */
    void setLogTrigger(const QString& trigger);
    /** Close a REALIGN entry whose realign returned without changing anything:
     *  a detail with outcome "not_applied", no after-snapshot, not undo-paired. */
    void closeUnappliedRealignLog();
    /** One SESSION_CONTEXT line: facts only known after the log was opened. */
    void noteLogContext(const QMap<QString, QVariant>& context);
    /** The clusters the Recommended-merges panel just selected: a GROUP or a
     *  CONSIDERED record of exactly this set carries "recommended": true. */
    void noteRecommendedSelection(const QList<int>& clusters) { recommendedSel = clusters; }
    /** Seconds a comparison must have been on screen to be logged as CONSIDERED
     *  (2 by default: shorter is the selection passing over clusters on its way). */
    double consideredMinDwell() const { return consideredMinDwellS; }
    void   setConsideredMinDwell(double s) { consideredMinDwellS = (s < 0.0) ? 0.0 : s; }
    /** Close the comparison on screen, logging it as CONSIDERED when it was
     *  2-4 clusters of one layer shown for consideredMinDwell() and not merged,
     *  then start timing @p shown.  @p childLayer: @p shown are children (the
     *  child palette's selection) rather than parents.  Called on every
     *  selection change (and with an empty list when the document closes). */
    void noteShownParents(const QList<int>& shown, bool childLayer = false);
private:
    /// The layer of consideredSel.
    bool consideredChildLayer = false;
    /** Curation log, child layer: one pair record per child of @p leaving against
     *  the largest sibling that STAYS in its parent -- what the child was taken out
     *  from.  Recorded on the newest entry (the gesture just begun), before any
     *  spike moves.  A parent whose children all leave gives none. */
    void logChildSeparation(const QList<int>& leaving);
    /** Curation log: one `pair` record (Data::pairEvidence -- the aligned medians and
     *  residual matrices of compute/mergeshape.h) for the pair (@p a, @p b) of @p d, on
     *  the open entry, tagged with @p role, @p edit (what made the pair: an algorithm
     *  label, "recluster", "watershed", ...) and the layer.  Nothing when no entry is
     *  open, either id is noise/artefact (<= 1) or empty, or a == b. */
    void logPairShape(Data& d, int a, int b, const QString& role, const QString& edit,
                      bool onChild, const QMap<QString, QVariant>& extra = {});
    /** logPairShape for the pieces an edit left: every pair among the @p kMax largest
     *  of @p pieces (role "split_parts"). */
    void logPieceShapes(Data& d, QList<int> pieces, const QString& edit, bool onChild,
                        int kMax = 6);
    /// The parents shown together since consideredSinceMs (see noteShownParents).
    QList<int> consideredSel;
    qint64     consideredSinceMs = 0;
    /// Set when a GROUP took the comparison on screen: it is a positive, not a CONSIDERED.
    bool       consideredActed = false;
    QList<int> recommendedSel;
    double     consideredMinDwellS = 2.0;

    /// Per-cluster action-touch count for the current session.
    /// Incremented in logBefore() so every cluster snapshot carries a depth.
    QMap<int, int> clusterActionCount;

    /// action_idx of the most recently begun log action — used by undo/redo
    /// to record which preceding action index is being reverted or replayed.
    int lastLoggedActionIdx = -1;

    /// Batch-scoped cache of all cluster centroids.  While enabled (during a
    /// Clusters > Realign), snapshotClusters() computes the full-dataset
    /// computeAllCentroids() pass once and reuses it, instead of twice per
    /// cluster.  Per-cluster realign logging stays on, so the log still streams
    /// cluster-by-cluster and undo stays per-cluster.  The cached centroids
    /// reflect batch-start geometry; during the batch the snapshots' nearest-
    /// cluster audit metric is therefore relative to that fixed reference (the
    /// realign only shifts spikes within a cluster, so this is a close
    /// approximation and the field is informational only).
    bool                              centroidCacheEnabled = false;
    mutable bool                      centroidCacheValid   = false;
    mutable QMap<int,QVector<double>> centroidCache;

    /// Return all-cluster centroids, populating the batch cache on first use.
    const QMap<int,QVector<double>>& cachedCentroids() const {
        if (!centroidCacheValid) {
            centroidCache      = clusteringData->computeAllCentroids();
            centroidCacheValid = true;
        }
        return centroidCache;
    }

public:
    /** Enable the batch-scoped centroid cache for a Clusters > Realign run so
     *  every cluster's per-cluster logBefore/logAfter reuses a single
     *  computeAllCentroids() pass.  Per-cluster logging is left ON (the log
     *  streams per cluster and undo stays per-cluster).  Pairs with
     *  endRealignBatchLog().  @p clusterIds is unused (kept for call-site
     *  compatibility). */
    void beginRealignBatchLog(const QList<int>& clusterIds);

    /** Disable and clear the batch-scoped centroid cache opened by
     *  beginRealignBatchLog(). */
    void endRealignBatchLog();

public:
    // (logAnnotation was removed when the J/K/X manual annotation
    //  shortcuts were retired.  Curation status is now inferred
    //  automatically from undo/redo — see CurationLogger::notifyUndo /
    //  notifyRedo, called from KlustersDoc::undo() / redo().)

};

#endif // KCLUSTERSDOC_H
