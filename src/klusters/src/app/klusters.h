/***************************************************************************
                          klusters.h  -  description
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

#ifndef KLUSTERS_H
#define KLUSTERS_H

// Set NS3_VERBOSE=1 at compile time (e.g. -DNS3_VERBOSE=1) to enable
// verbose qDebug diagnostic output.  Defaults to off.
#ifndef NS3_VERBOSE
#  define NS3_VERBOSE 0
#endif
#define NS3_DIAG if(NS3_VERBOSE) qDebug

//include files application specific
#include "spinbox.h"
#include "commandspec.h"
#include "klustersview.h"
#include "klustersdoc.h"   // needed by inline slot methods on KlustersDoc
#include "pluginregistry.h"  // Plugins menu (discovery + descriptors)
class QMenu;
class RadialMenu;
#include "actionid.h"      // ActionCatalogEntry (actionCatalog)
#include <neurosuite/core/watershed2d.hpp>   // for Result struct used in live-preview state
#include <neurosuite/core/supersample.hpp>    // Interp (the super-sampling interpolator preference)


// include files for Qt
#include <QList>
#include <QSet>
#include <QHash>
#include <QVector>
#include <QSpinBox>
#include <QValidator>
#include <QLineEdit>
#include <QLabel>
#include <QCheckBox>
#include <QApplication>


#include <QEvent>
#include <QShowEvent>

#include <QDockWidget>
#include <QMainWindow>
#include <QAction>
#include <QTableWidget>
#include <QProcess>
#include <QTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QElapsedTimer>   // Qt 6.9/6.10 no longer pull this in transitively; declared member lastNudgeTimer needs it
#include <QThread>
#include <QPointer>
#include <vector>          // decollideCommit takes std::vector<decollide::Decomp>



// forward declaration of the Klusters classes
class KlustersDoc;
class ClusterPalette;
class TemplatePalette;
class MergeRecommendView;
class ClusterView;     // for watershed live-preview overlay
class SaveThread;
class SaveInputBlocker;
class QProgressDialog;
class QToolButton;
class QComboBox;
class PrefDialog;
class QShortcut;       // for dipsplit post-commit Esc/Enter shortcuts
class QKeyEvent;       // for tryViewKeyCommand (input-remapping plan P0d)
class ProcessWidget;
class QProgressBar;
class QRecentFileAction;
class QExtendTabWidget;
class SerialJobQueue;   // experimental realign-via-queue lane (opt-in)

// Shared collision-fit result (defined in neurosuite/core/decollide.hpp, pulled
// in only by klusters.cpp).  A reference parameter needs the name, not the body.
namespace neurosuite { namespace decollide { struct Decomp; } }

/**
  * The Klusters main window and central class. It sets up the main
  * window and reads the config file as well as providing a menubar, toolbar
  * and statusbar. There is only one document open by application.
  * In initClusterPanel(), the palette for the clusters is created.
  * View windows are created by KlustersDoc::addView(); the child is an instance
  * of KlustersView and the document an instance of KlustersDoc.
  * KlustersApp derives from QMainWindow.  It previously derived from KDE's
  * DockMainWindow, which this comment still named.
  * @author Lynn Hazan
  */
class KlustersApp : public QMainWindow
{
    Q_OBJECT

public:
    /** Construtor of KlustersApp, calls all init functions to create the application.
     * @see initMenuBar initToolBar
     */
    explicit KlustersApp();
    ~KlustersApp();

    /**Opens a file, only one document at the time is allowed.
    * Asking for a new one will open a new instance of the application with it.
    */
    void openDocumentFile(const QString& url=QString());

    /** Imports a file using the old format, only one document at the time is allowed.
    * Asking for a new one will open a new instance of the application with it.
    */
    void importDocumentFile(const QString& url=QString());

    /**Returns the view contains in the active display.
    * @return active view.
    */
    KlustersView* activeView();

    /**Returns true if the active display contains the output of a process, false otherwise.*/
    bool doesActiveDisplayContainProcessWidget();

    /**Adds a new view (ClusterView, WaveformView or CorrelationView) to the active display.
    * @param displayType type of view to add (ClusterView, WaveformView, or CorrelationView).
    */
    void widgetAddToDisplay(KlustersView::DisplayType displayType);

    /**Returns the cluster-sorting actions -- the contents of the "Sort Clusters"
     * submenu -- so other widgets (e.g. a view's right-click menu) can offer the
     * same options.  Each action keeps its own text, enabled state, and
     * triggered() connection, so adding it elsewhere needs no extra dispatch.*/
    QList<QAction*> clusterSortActions() const;

    /**Updates the menu due to the removal of a view (ClusterView, WaveformView or CorrelationView) in the active display.
    * @param displayType type of view to add (ClusterView,WaveformView or CorrelationView).
    */
    void widgetRemovedFromDisplay(KlustersView::DisplayType displayType);

    /** Pin @p ids as the oblique basis from the template-library view's selection
     *  (same storage as slotSetObliqueBasis, no dialog).  Called by KlustersView
     *  on behalf of TemplateView. */
    void pinObliqueBasisFromTemplates(const QList<int>& ids);

    /** (Re)generate the template waveform series with parent-template for the
     *  marked units — also the refresh after a template-class membership edit.
     *  Public so KlustersView::requestTemplateRegen() can forward TemplateView's
     *  request (mirrors pinObliqueBasisFromTemplates). */
    void runTemplateGeneration();

    /** Build the linked-median template library (.wti/.wtf) for exactly @p ids —
     *  shared by the on-save marked-units run and the on-demand per-cluster
     *  action.  Native-primary (neurosuite::templategen, in-process); the external
     *  parent-template plugin is a fallback only.  The caller sets mPluginReportModal. */
    void runTemplateGenerationForUnits(const QList<int>& ids);

    /** Reload every open Template Library display from disk, so a freshly written
     *  .wti/.wtf is shown without the user reopening the display. */
    void refreshTemplateLibraryDisplays();

    /** Highlight template class @p col's .eap members in the active feature view
     *  (-1 clears).  Called by KlustersView on behalf of TemplateView; resolves
     *  the active cluster view (mirrors pinObliqueBasisFromTemplates). */
    void highlightTemplateClassMembers(int col);

    /**Informs of the existence of an Error Matrix View in the application.
    * @return true if an Error Matrix View exists in the application, false otherwise.
    */
    bool isExistAnErrorMatrix()   const {return errorMatrixExists;}
    bool isExistATemplateMatrix() const {return templateMatrixExists;}

    /**Updates the dimension spin boxes.
    * @param dimensionX abscissa dimension.
    * @param dimensionY ordinate dimension.
    */
    void updateDimensionSpinBoxes(int dimensionX, int dimensionY);

    /**Updates the correlogeramView parameters.
    * @param binSize size of the bins to use to compute the correlograms.
    * @param timeWindow time frame to use to compute the correlograms.
    * @param isShoulderLine boolean indicating if a doted line is drawn at the shoulder level of the correlograms.
    * @param correlationScale  type of scale used to present the correlation data.
    */
    void updateCorrelogramViewVariables(int binSize,int timeWindow,bool isShoulderLine, Data::ScaleMode correlationScale);
    

protected:
    void customEvent (QEvent *event) override;
    void showEvent(QShowEvent* /*event*/)override {slotUpdateParameterBar();}

    /** Event filter to catch right click for contextual menu.
    * @param object target object for the event.
    * @param event event sent.
    */
    bool eventFilter(QObject* object,QEvent* event) override;

    void closeEvent(QCloseEvent *event) override;
    /** A palette change (Preferences ▸ Appearance, or the system theme under
     *  "Match system") re-applies the action icons: drawn ones follow the palette. */
    void changeEvent(QEvent* event) override;
public Q_SLOTS:
    /** queryClose is called by KDocMainWindow call just before being closed.
     */
    bool queryClose();

    /**Shows or hide the parameters boxes base on the user settings.*/
    void slotUpdateParameterBar();

    /**Toggles time-chunk curation mode (prompts for chunk length on enable).*/
    void slotChunkModeToggled(bool on);
    /**Step to the next time chunk.*/
    void slotNextChunk();
    /**Step to the previous time chunk.*/
    void slotPrevChunk();

    /** Executes the preferences dialog.*/
    void executePreferencesDlg();

    /** Updates the widgets so that new user settings take effect.*/
    void applyPreferences();
    /**Push the auto-feature-selection settings onto the parameter toolbar: show or
     * hide the N-features label, spin box and "time" checkbox, and sync their
     * values from the configuration.
     *
     * Extracted from applyPreferences() because applyPreferences() runs ONLY when
     * the preferences dialog reports a change, so at startup nothing ever pushed
     * the settings onto the toolbar and the widgets kept the setVisible(false)
     * they were created with.  The constructor calls this once the widgets
     * exist.*/
    void syncAutoFeatureToolbar();

    /**Initializes some of the variables defined in the settings (preferences).*/
    void initializePreferences();

    void slotStateChanged(const QString& state);

private Q_SLOTS:
    /** Open a file and load it into the document.*/
    void slotFileOpen();
    /** Opens a file in the old format and load it into the document.*/
    void slotFileImport();
    /** Opens a file from the recent files menu */
    void slotFileOpenRecent(const QString& url);
    /** Save the document */
    void slotFileSave();
    /** Renumbers the cluster and save the document.*/
    void slotFileRenumberAndSave();
    /** Save the document with a new filename.*/
    void slotFileSaveAs();
    /** File > Save As Stage: asks for the stage name (startSaveAsStage). */
    void slotFileSaveAsStage();
    /** Asks for saving if the file is modified, then closes the actual file and window*/
    void slotFileClose();
    /** Prints the views in the current display, for multiple-view displays, each view is printed on a separate page. */
    void slotFilePrint();
    /** Closes the document and quits the application.*/
    void slotFileQuit();
    /** Reverts the last user action.*/
    void slotUndo();
    /** Reverts the last undo action.*/
    void slotRedo();
    
    /** Toggles the main tool bar.*/
    void slotViewMainToolBar();
    /** Toggles the status bar.*/
    void slotViewStatusBar();
    /** Toggles the bar for the actions.*/
    void slotViewActionBar();
    /** Toggles the bar for the tools.*/
    void slotViewToolBar();
    /** Toggles the bar for the parameters.*/
    void slotViewParameterBar();
    /** Toggles the user cluster information in the cluster palette.*/
    void slotViewClusterInfo();
    /** View ▸ Show Reserved Chunk Clusters: lists them in the cluster palette, or
     *  hides them from it and from the displays (KlustersDoc::setReservedClustersShown).*/
    void slotShowReservedClusters(bool shown);
    /** View ▸ Show Child Cluster Palette (hierarchical session): shows the child
     *  palette, or hides it and returns the displays and matrices to the parents.*/
    void slotShowChildPalette(bool shown);
    /** View > Follow Selection in Matrices (persisted in the configuration). */
    void slotFollowSelectionInMatrices(bool on);
    /** Follow mode: every open curation matrix centres on the diagonal cell of
     *  the cluster the user just selected -- the palette's current item when it
     *  is part of @p selected, else the first of @p selected.  A no-op when the
     *  mode is off or nothing is selected. */
    void followMatrixSelection(const QList<int>& selected, const ClusterPalette* palette);
    /** View ▸ Show Template Palette: shows or hides the template palette while
     *  Templates mode is on (updateTemplatePanelVisibility).*/
    void slotShowTemplatePalette(bool shown);
    
    /** Creates a new cluster display for the document and adds the new display to the
     * list of displays the document maintains.
     */
    void slotWindowNewClusterDisplay();
    /** Creates a new waveform display for the document and adds the new display to the
     * list of displays the document maintains.
     */
    void slotWindowNewWaveformDisplay();
    /** Creates a new crosscorrelation display for the document and adds the new display to the
     * list of displays the document maintains.
     */
    void slotWindowNewCrosscorrelationDisplay();
    /** Creates a new overview display for the document and adds the new display to the
     * list of displays the document maintains.
     */
    void slotWindowNewOverViewDisplay();
    
    /** Creates a new grouping assistant display for the document and adds the new display to the
     * list of displays the document maintains.
     */
    void slotWindowNewGroupingAssistantDisplay();

    /** Creates a new trace display for the document and adds the new display to the
     * list of displays the document maintains.
     */
    void slotNewTraceDisplay();

    /** Opens the template-library display (DisplayType TEMPLATE_LIBRARY): the
     *  marked units' .wtf drift/adapt waveform series for the open group+stage. */
    void slotWindowNewTemplateLibraryDisplay();

    /** Changes the statusbar contents for the standard label permanently, used to indicate current actions.
     * @param text the text that is displayed in the statusbar
     */
    void slotStatusMsg(const QString &text);
    /*Slots for the tools menu.*/
    /**Changes to a mode enabling the creation of a single cluster by selecting an area.*/
    void slotSingleNew();
    /**Changes to a mode enabling the creation of a multiple clusters by selecting an area.*/
    void slotMultipleNew();
    /**Enters / leaves the multi-lasso tool: closed lassos are kept, then split together.*/
    void slotMultiLasso();
    /**Splits the active cluster view's kept multi-lassos by their overlaps.*/
    void slotApplyMultiLasso();
    /**Changes to a mode enabling the deletion of spikes from a cluster and move them to the cluster (number 1) containing the poorly isolated cells.*/
    void slotDeleteNoise();
    /**Changes to a mode enabling the deletion of spikes from a cluster and move them to the cluster (number 0) containing the artifacts.*/
    void slotDeleteArtifact();
    /**Changes to a mode enabling the user to zoom.*/
    void slotZoom();
    /**Increases scatter plot point size (+ key).*/
    void slotIncreasePointSize();
    /**Decreases scatter plot point size (- key).*/
    void slotDecreasePointSize();

    /** Run the 2D density-watershed splitter on the currently-shown
     *  clusters in the active scatter view.  Bound to W. */
    void slotWatershedSplit();
    
    
    /*Slots for the actions menu.*/

    /**Redraws a cluster because his color has been changed.
    * @param clusterId id of the cluster to redraw.
    */
    void slotSingleColorUpdate(int clusterId);
    /**Draws the clusters contain in @p selectedClusters list.
    * @param selectedClusters list of clusters which have been selected to be shown.
    */
    void slotUpdateShownClusters(const QList<int> &selectedClusters);
    /** View-menu toggle: load (lazily) + show or hide the child (.clc) palette. */
    void slotHierarchicalViewToggled(bool on);
    /** Child palette selection changed: re-scope the views to the selected
     *  child's spikes, or back to the parent unit when nothing is selected. */
    void slotChildSelectionChanged(const QList<int>& childClusters);
    /** Rebuild the child palette with the children of @p parents (no-op unless
     *  hierarchical view is visible). */
    void repopulateChildPalette(const QList<int>& parents);
    /** Adopt the curated parent(s) from a parent selection -- the user's click or
     *  an operation's landing (see the definition). */
    void adoptCuratedParents(const QList<int>& selectedClusters);
    /** Enables the Hierarchy menu's edits in a hierarchical session with its child
     *  layer loaded while the child palette is shown, disables them otherwise. */
    void updateHierarchyEditActions();
    /** Hierarchy edits driven from the palettes' current selection. */
    void slotMergeParents();
    void slotGroupChildrenIntoParent();   ///< pool the selection into ONE new parent
    void slotPromoteChildren();           ///< one new parent per selected child
    void slotDissolveParent();
    void slotRepairNesting();
    /** Hierarchy > Promote to Hierarchical Session: write the .clc/.clp for the
     *  open flat clustering (saving it first if it has edits) and reopen it. */
    void slotPromoteToHierarchy();
    void slotDropChildToNoise();
    void slotMergeChildren();
    /** Hierarchy > Flatten Hierarchy: collapse .clc to .clu -- every parent becomes a single
     *  self child (child id == parent id + 10000).  Confirms first -- it discards the whole
     *  sub-mode layer. */
    void slotFlattenHierarchyToClu();
    void slotUndoChildEdit();
    void slotRedoChildEdit();
    /**Groups the clusters contain in @p selectedClusters list and trigger the update of the displays.
    * @param selectedClusters list of clusters which have been selected to be grouped.
    */
    void slotGroupClusters(QList<int> selectedClusters);
    /** Auto-merge action: template-cross-correlation between clusters; pairs
     *  scoring above threshold are grouped via the same path as Group
     *  Clusters.  Settings come from PrefMerging / configuration().
     *  Patch 0069. */
    void slotAutoMerge();
    /**Calls the document to move the clusters contain in @p selectedClusters list
    * to the cluster of noise (cluster 1) and trigger the update of the displays.
    * @param selectedClusters list of clusters which have been selected to be moved
    */
    void slotMoveClustersToNoise(QList<int> selectedClusters);
    /** Delete / Shift+Delete, routed by which palette holds the keyboard: with the
     *  child palette focused the selected ATOMS are dropped onto the bin
     *  (KlustersDoc::dropChildrenToBin -- their spikes leave the parent, the
     *  selection lands on the next sibling, or on the next parent when the last
     *  child went); otherwise the parent palette's selection is deleted as before.
     *  @p reservedId is 1 (noise) or 0 (artifact). */
    void slotDeleteSelected(int reservedId);
    /** Move every cluster with fewer than N spikes into the noise cluster (1),
     *  after asking for N and a Yes/No confirmation (default Yes). */
    void slotPurgeSmallClusters();
    /** Strip feature-space artifacts: for every real cluster (id >= 2), move any
     *  spike lying more than 5 sigma from that cluster's per-dimension feature
     *  mean (in ANY single feature dimension) into the artifact cluster (0).
     *  Detection is a non-mutating two-pass scan so the exact spike count can be
     *  confirmed before anything moves; the moves are undoable. */
    void slotStripFeatureOutliers();
    /** Actions: strip each selected cluster's own WAVEFORM outliers (residual to
     *  its median waveform, robust MAD tail) into the artifact cluster.  The
     *  waveform counterpart of slotStripFeatureOutliers; shortcut Shift+X. */
    void slotStripWaveformOutliers();
    /** Actions: strip each selected cluster's residual outliers -- Shift+X's
     *  metric with the per-spike gain divided out and the residual power split
     *  into an on-channel and an off-channel term, each cut at its own robust
     *  tail.  Dialog-driven; does not replace Shift+X, which stays calibrated
     *  to fiber-kit's shed knee.  See KlustersDoc::detectResidualOutliers. */
    void slotStripResidualOutliers();
    /** Actions: Split Burst Followers.  With three clusters selected it asks which
     *  one holds spikes of the other two and runs sortMixedByBursts.  With two similarly shaped clusters
     *  selected, runs the burst analysis (KlustersDoc::detectBurstFollowers) and
     *  splits each cluster's spikes that fall in bursts led by the other off into
     *  a new cluster -- up to two, one per reference cell, each only when its
     *  count stands above chance.  No confirmation; each new cluster is one undo
     *  step.  Parent scope. */
    void slotSplitBurstFollowers();
    /** The body of the action for clusters @p a and @p b: the ids of the new
     *  clusters (none when no direction is significant) and, in @p summary, what
     *  was found in each direction. */
    QList<int> splitBurstFollowers(int a, int b, QString& summary, bool children = false);
    /** The three-cluster form: @p refA and @p refB are reference cells, @p mixed
     *  holds spikes of both.  The spikes of @p mixed behind each reference's burst
     *  leaders are split off into a new cluster per reference (when above chance);
     *  a spike both references claim stays.  Returns the new ids. */
    QList<int> sortMixedByBursts(int refA, int refB, int mixed, QString& summary, bool children = false);
    /** One new cluster of @p rows on the layer the burst action works on: the parent
     *  clustering, or with @p children the child layer -- a new child beside the
     *  child the rows come from, under that child's parent (the parent clustering
     *  is not changed).  Returns its id, 0 when nothing was made. */
    int splitOffBurstFollowers(const QSet<dataType>& rows, bool children,
                               const QString& label = QStringLiteral("burst_followers"));
    /** Actions: Split Off Spurious Spikes.  For every selected cluster (or child,
     *  in child scope) runs KlustersDoc::detectCoreCut and splits the spikes past
     *  the cut off into one new cluster (a new child beside the one they come
     *  from).  The core stays where it is.  No confirmation; each new cluster is
     *  one undo step. */
    void slotSplitOffSpurious();
    /** The spike-under-the-cursor preference onto the open views: the tracking on or
     *  off in every feature view, and a repaint for the ring and the overlaid trace. */
    void applyHoverSpikePreference();
    /** The body of the action for one cluster: the id of the new cluster, 0 when
     *  nothing was split off; what was found in @p summary. */
    int splitOffSpurious(int cluster, QString& summary, bool children = false);
    /** Actions: pin a basis for the oblique (template-axis) projection.  Prompts
     *  for the cluster ids whose templates become the fixed axes, so a different
     *  cluster can be examined against them with Shift+O; empty input clears the
     *  pin.  See ClusterView::setObliqueBasis. */
    void slotSetObliqueBasis();
    /** Renumber clusters so IDs run by descending spike count (largest = 2).
     *  Clusters 0/1 untouched; undoable. */
    void slotSortClustersBySpikeCount();
    /** Renumber clusters by a nearest-neighbour chain over their MEDIAN
     *  waveforms: compute each cluster's per-sample median waveform, then walk a
     *  greedy nearest-neighbour path (Euclidean distance) so waveform-adjacent
     *  clusters get adjacent IDs.  The mean waveform instead, when the
     *  waveformSortMean preference is on.  Needs no matrix (reads the .spk file).
     *  Clusters 0/1 preserved at the front; undoable. */
    void slotSortByWaveformNN();
    /** Like slotSortByWaveformNN but orders clusters by the Fiedler vector of the
     *  median-waveform similarity Laplacian (spectral seriation) rather than a
     *  greedy chain, so the layout also respects GLOBAL waveform structure, not
     *  just each cluster's nearest neighbour.  Clusters 0/1 preserved; undoable. */
    void slotSortByWaveformSpectral();
    /** Renumber clusters so IDs run by ascending starting-edge time (the
     *  cluster whose earliest spike comes first becomes 2).  Needs no matrix,
     *  just spike timestamps; clusters 0/1 untouched; undoable. */
    void slotSortClustersByTime();
    /** Renumber clusters so IDs run by descending refractory contamination (the
     *  most-contaminated cluster becomes 2, surfacing it for review).  Needs no
     *  matrix, just spike timestamps; clusters 0/1 untouched; undoable. */
    void slotSortClustersByContamination();
    /** Renumber clusters so IDs run by descending mean-waveform SNR (best-SNR
     *  cluster becomes 2).  Requires computed mean waveforms; clusters without a
     *  ready cache sort last.  Clusters 0/1 untouched; undoable. */
    void slotSortClustersBySnr();
    void slotSortClustersByAmplitude();
    void slotSortClustersByAmplitudeByChannel();
    /**Recompute the merge recommendations from the active display's matrices.*/
    void slotRefreshMergeRecommendations();
    /**A recommendation was double-clicked: select that pair in the main palette.*/
    void slotRecommendationActivated(const QList<int>& clusters);
    /** Renumber clusters so IDs run by descending error-matrix merge affinity
     *  (each cluster's strongest off-diagonal probability); the best merge
     *  candidate becomes 2.  Requires a computed, up-to-date error matrix in the
     *  active display.  Clusters 0/1 untouched; undoable. */
    void slotSortClustersByErrorPval();
    /** Reorder non-special clusters by residual-matrix similarity, gated by
     *  spike count (high-count block upper-left, low-count lower-right). */
    void slotSortByResidualGated();
    /**Calls the document to move the clusters contain in @p selectedClusters list
    * to the cluster of artifact (cluster 0) and trigger the update of the displays.
    * @param selectedClusters list of clusters which have been selected to be moved
    */
    void slotMoveClustersToArtifact(QList<int> selectedClusters);
    /**Sets the selection mode to immediate, disenabling the update action.*/
    void slotImmediateSelection();
    /**Set the selection mode to delay, enabling the update action.*/
    void slotDelaySelection();
    /**Updates the palette and the spine boxes when the active display changes.*/
    void slotTabChange(int index);
    /**Triggers an update of the dimensions due to a change of the abscissa dimension.*/
    void slotUpdateDimensionX(int dimensionX);
    void slotUpdateAutoNFeatures(int n);
    /** Toolbar "time" checkbox: include/exclude the spike timestamp as a clustering
     *  feature when auto-selecting features for reclustering. */
    void slotUpdateIncludeTimeFeature(bool on);
    void slotUpdateRealignTopChan(int n);
    void slotDipSplit();
    /** The Parameters-toolbar feature-space combo was used: load that method
     *  space's .fet/.spk under the open .clu (KlustersDoc::switchFeatureSpace). */
    void slotFeatureSpaceActivated(int index);
    /** Spikes > Sync Feature Spaces: re-extract and re-project every other
     *  method space at this session's spike times (KlustersDoc::syncAllFeatureSpaces). */
    void slotSyncFeatureSpaces();
    /** Build the super-sampled space over the shown one (factor 2 or 4) and show it;
     *  offers to Save As into it so realign / nudge run there (KlustersDoc::buildSupersampledSpace). */
    void slotSupersample(int factor);
    /** Spikes > Export at the Recording's Sampling: KlustersDoc::exportAtBaseRate. */
    void slotExportBaseRate();

public:
    // ── Headless self-test (klusters_selftest.cpp) ───────────────────────────
    /** Drive the open document through a list of steps from a JSON spec and write
     *  a JSON report, then quit -- the harness test/selftest/<test>.py runs the built
     *  binary with QT_QPA_PLATFORM=offscreen and NS3_KLUSTERS_SELFTEST=<spec>.
     *  Steps (one object each): {"show": method}, {"realign": cluster},
     *  {"nudge": [cluster, delta]}, {"supersample": factor}, {"follow": true},
     *  {"save": true}, {"dump": true} (the spaces, their files and working
     *  copies, the loaded times of a cluster: {"dump": true, "cluster": id}).
     *  Every step waits for the app to be idle (no realign, nudge, save or
     *  pending return to a space) before it runs and before the next one. */
    void startSelfTest(const QString& specPath);
private:
    /** Close the document, apply @p plan (KlustersDoc::applyTimeSort) and reopen
     *  it.  1: sorted; 0: failed, every file as it was (@p log says why); -1: the
     *  document could not be closed, nothing was done. */
    int sortSpikesByTime(const KlustersDoc::TimeSortPlan& plan, QString& log);
    void selfTestTick();
    bool selfTestRunStep(const QJsonObject& step, QJsonObject& result);
    QJsonObject selfTestDump(int clusterId) const;
    /** The working stage of Add Residual Spikes, for the reports ({} when there is none). */
    QJsonObject selfTestWorkingStage() const;
    void selfTestFinish(int code);
    void selfTestNoteRealign(bool ok, int nShifted);
    QString     selfTestRealignLog_;
    QJsonArray  selfTestSteps_;
    QJsonArray  selfTestResults_;
    QJsonArray  selfTestAnswerNo_;      ///< "answerNo" of the spec: boxes holding one of these texts get No
    QJsonArray  selfTestAnswerYes_;     ///< "answerYes" of the spec: boxes holding one of these texts get Yes
    QString     selfTestReport_;
    int         selfTestCloseWindow_ = 0;   // spec "closeWindow": 1 leave by closing the window, 2 saving first, 3 saving first and deferred
    QTimer*     selfTestTimer_ = nullptr;
    int         selfTestIndex_ = 0;
    int         selfTestIdleTicks_ = 0;
    /** Rebuilds the corrected collision rows when the clustering changed under them, once the
     *  application is idle (KlustersDoc::collisionRowsOutdated). */
    QTimer*     collisionRowsTimer = nullptr;
    int         selfTestWaitTicks_ = 0;
    bool        selfTestStepPending_ = false;
public:
    /** Preferences > Super-sample mode (x2 / x4): after a session opens (and when the
     *  mode changes), build the super-sampled space over the .clu's own space when it
     *  does not exist and -- with the adopt preference -- Save As under its token and
     *  reopen, so realign and nudge run there.  The space is not shown: the base-rate
     *  space stays loaded and the super-sampled files are read when the user switches
     *  to them.  No-op when off, when the .clu's or the shown space is already
     *  super-sampled, or while a job runs. */
    void applySupersampleMode();
    /** Build the super-sampled space (factor) over the .clu's own space and, with
     *  @p show, show it (the action; the mode leaves the shown space alone);
     *  the shared body of the action and the mode.  @p quiet: not the action's dialogs (the
     *  mode).  @p declined, when given with @p quiet: a session without the super-sampled
     *  .spk is asked whether to build it, and a No is reported there (nothing built).
     *  Returns the new token, empty on failure or when declined. */
    QString buildAndShowSupersampledSpace(int factor, bool quiet, bool show = true, bool* declined = nullptr);
    /** The two Super-sample actions follow the Preferences gate and the document state. */
    void updateSupersampleActions();
    /** The super-sampling interpolator the preference index names (0 cubic spline,
     *  1 Lanczos-3, 2 smoothing spline), and its label for messages. */
    static neurosuite::core::Interp interpFromPref(int i)
    {
        return i == 1 ? neurosuite::core::Interp::Lanczos3
             : i == 0 ? neurosuite::core::Interp::CubicSpline : neurosuite::core::Interp::SmoothSpline;
    }
    static QString interpLabel(int i)
    {
        return i == 1 ? tr("Lanczos-3") : i == 0 ? tr("cubic spline") : tr("smoothing spline");
    }
    /** Open a matrix hold for a hierarchy gesture (KlustersDoc::beginMatrixHold) with
     *  the busy cursor, and close it on a zero-timer queued AFTER the gesture's own
     *  deferred consolidation (scheduleAutoPostClusterEdit queues its timer during
     *  the gesture, so FIFO order puts the release after the renumber and its
     *  matrix refresh): the gesture, the hierarchy rebuild and the consolidation
     *  then produce ONE matrix launch, after the child scope has settled -- no
     *  child -> parent -> child flash.  Call before the doc operation; the release
     *  is automatic.  Nested calls share one hold. */
    void holdMatricesForGesture();
    /** Show the next (@p step +1) or previous (-1) usable space of the Space
     *  box, wrapping around; same path as picking it in the box. */
    void slotCycleFeatureSpace(int step);
    /** View > Local PCA of the Selection (Shift+Y): show, or leave, the per-channel PCA space
     *  fitted on the selected clusters (KlustersDoc::showLocalPcaSpace). */
    void slotToggleLocalPca();
    /** The tree of local PCA spaces (formats/pct.md): its first parent, its newest child, the next
     *  node of the same parent, from the node shown (or the selected cluster's). */
    void slotLocalPcaUp();
    void slotLocalPcaDown();
    void slotLocalPcaSibling();
    /** Shows node @p id's space, leaving a local PCA shown first. */
    bool showPcaTreeNodeSpace(int64_t id);
    /** The node to move from: the one shown, else the single selected cluster's (-1: none). */
    int64_t currentPcaTreeNode();
    /** Clusters > Mark Collisions: search the selected clusters (or the children selected in the
     *  child view) for rows holding a second cluster's spike and, on confirmation, name the
     *  partners in the stage's membership (KlustersDoc::scanCollisions / markCollisions). */
    void slotMarkCollisions();
    /** Clusters > Add Residual Spikes as Clusters: the recovered residual spikes of the selected
     *  clusters -- the partners' spikes no row holds -- aligned at their peak, become rows of
     *  NEW clusters, one per partner named, in a working stage that is then opened; Save puts
     *  them in the open stage (KlustersDoc::alignedResidualSpikes, addResidualSpikesInWorkingStage). */
    void slotAddResidualSpikes();
    /** Writes @p found as the working stage of the open one (`<target>_rw`, or `_rw2` beside a
     *  working stage already open; the target is the open stage, `rs` for an untagged session),
     *  carries the stage's .cli, .cur and template marks into it, and opens it with the displays
     *  kept, in @p space when given.  The document is then KlustersDoc::inWorkingStage: Save
     *  makes the rows the target's (finishWorkingStage), a close without saving drops them.
     *  False when nothing was opened (@p summary says why). */
    bool addResidualSpikesInWorkingStage(const KlustersDoc::ResidualSpikes& found, const QString& space,
                                         QString& summary, QMap<int, int>* newClusters = nullptr,
                                         const QString& foldBy = QString(), const QString& backup = QString());
    /** Copies the group's files that a folded Save rewrites or sets aside (every row-indexed file
     *  of the group, of every stage, with the stages' .clp, .cli, .cur and template marks) into a
     *  new folder `klusters-backup/<base>.<group>.<date-time>/` beside them.  Refused when the disk
     *  has not room for them.  The folder, or "" (@p error says why). */
    QString backupGroupFiles(QString& error);
    /** Template Pursuit (klusters_pursuit.cpp), from Shift+right-click in a trace view: the
     *  spike at @p recordingSample is the template, its options asked, the recording searched
     *  (KlustersDoc::pursueTemplate) and, on confirmation, the matches that are no row added as
     *  ONE new cluster in a working stage.  The first add backs the group's files up
     *  (backupGroupFiles); Save puts the rows in the session's own files (a fold, see
     *  finishWorkingStage); a close without saving drops them. */
    void templatePursuitAt(long recordingSample);
    /** The search and the add, without dialogs when @p ask is false (the self-test).  @p result
     *  gets what was found; @p newCluster the new cluster's id (0: none).  False when nothing
     *  was added (@p summary says why). */
    bool runTemplatePursuit(const KlustersDoc::PursuitOptions& options, bool ask, QString& summary,
                            KlustersDoc::PursuitResult* result = nullptr, int* newCluster = nullptr);
    /** After the document of a working stage is closed: its files become the target's (saved),
     *  all of them in one commit, the target's row-indexed files they do not replace set aside
     *  as `.stalebkp`; or they are removed (not saved).  A commit that fails leaves both stages
     *  as they were and says so.  @p log gets what was done. */
    void finishWorkingStage(QString* log = nullptr);
    /** finishWorkingStage of a folded working stage (Template Pursuit's): its rows go into the
     *  session's own files (klusters_workingstage.cpp says how).  False when the commit failed:
     *  the files are as they were and the working stage is kept (said, and in @p log). */
    bool foldWorkingStage(const KlustersDoc::WorkingStage& w, QStringList& done, QString* log);
    /** File > Save As Stage (klusters_workingstage.cpp says how): the open stage, with the edits not
     *  yet saved, under stage name @p stage; the open stage stays as it is on disk.  @p replace: a
     *  stage of that name is removed first.  False, with @p why, when it did not start. */
    bool startSaveAsStage(const QString& stage, bool replace, QString* why = nullptr);
    /** After the save Save As Stage started: the document is closed, the saved files and the copy
     *  of the stage as it was exchange names, and the new stage is opened. */
    void finishSaveAsStage(bool saved);
    /** The exchange of names, once the document is closed; the .clu to open. */
    QString exchangeSaveAsStage();
    /** The files Save As Stage would write for @p stage (those of the open stage, renamed). */
    QStringList saveAsStageFiles(const QString& stage) const;
    /** What Save As Stage cannot keep from the open stage ("" when nothing): an unsaved move of
     *  rows of the group's shared files. */
    QString saveAsStageNote() const;
    struct SaveAsStage {
        bool active = false;
        QString from, to;          ///< the open stage, the new one
        QString oldClu, newClu;
        QStringList copies;        ///< the open stage's files as they were, under the new name
        bool swapAtClose = false;  ///< the save is done: the close exchanges the names
    };
    SaveAsStage mSaveAsStage;
    /** The working stage's .clu when its install failed at the close: the rows are there, and a
     *  reopen that was to open the target opens it instead (reopenKeepingState). */
    QString workingStageKeptAt;
    /** The [save] line of the last save (KlustersDoc::saveTimed), held until the application's
     *  own work after it -- @p saveTail steps queued -- is done and appended. */
    QString saveTiming;
    int saveTail = 0;
    void reportSaveTiming();
    /** One of the application's steps after a save is done: @p part ("templates 812 ms") is added
     *  to the line, which is written once the last one is. */
    void saveTailDone(const QString& part);
    /** Refuses @p what in a working stage (false when not in one): it would write or reopen
     *  files of a stage that is not saved yet. */
    bool refuseInWorkingStage(const QString& what);
    /** The window title, with a working stage named as the stage it will be saved into. */
    void updateDocumentTitle();
    /** Clusters > Rebuild Residual Spikes' Extended Records: the .spkx of a stage Add Residual
     *  Spikes wrote before it kept one, after a confirmation (KlustersDoc::rebuildExtendedRecords). */
    void slotRebuildExtendedRecords();
    /** Writes @p found as a new stage beside the open one: every existing row as it is and the
     *  residual spikes as rows of new clusters (res, clu, clc/clp when hierarchical, every .spk
     *  method, the shown .fet, the .eap).  Nothing of the open stage is changed.  Returns the
     *  new stage's .clu in @p outCluPath, what was done in @p summary; false when nothing was
     *  written.  @p newClusters gets partner -> new cluster.  @p outStage: the new stage's tag
     *  (default `<stage>_rs`, `rs` for an untagged session). */
    bool writeResidualStage(const KlustersDoc::ResidualSpikes& found, QString& outCluPath, QString& summary,
                            QMap<int, int>* newClusters = nullptr, const QString& outStage = QString());
    /** Clusters > Remove Duplicate Spikes: rows of a selected cluster (or child) closer in time
     *  than a neuron fires twice are one spike held more than once; after a confirmation all
     *  but one of each are moved to the artefact cluster (KlustersDoc::scanDuplicateSpikes). */
    void slotRemoveDuplicateSpikes();
    /** Waveforms > Residual of Collision Rows (checkable): the rows that name a partner are shown
     *  as the PARTNER's spike -- re-cut around the partner, the row's own unit subtracted
     *  (KlustersDoc::showResiduals, formats/spkr.md) -- every other row as it is. */
    void slotResidualWaveforms();
    /** View > Show Only Collisions (checkable): the waveform and cluster views show of every
     *  cluster only its collision rows (KlustersDoc::setCollisionsOnly). */
    void slotShowOnlyCollisions();
    /** Clusters > Collision Rows to a Child: the rows of the selection that name a partner become
     *  one child of their parent, to be looked at beside the cluster's other spikes. */
    void slotCollisionRowsToChild();
    /** Clusters > Fit Collision Rows Now: every collision row is fitted again, as when a stage
     *  opens.  The fit on demand of Preferences > Cluster view > "Fit collision rows only when a
     *  stage opens and on demand"; it does the same without that preference. */
    void slotFitCollisionRows();
    /** Clusters > Remove Collision Marks: the rows of the selection that name a partner keep
     *  their own class only (KlustersDoc::removeCollisionMarks). */
    void slotRemoveCollisionMarks();
    /** Clusters > Remove Collision Marks Not in Every Space: the marked rows of the selection
     *  whose partner is not accepted in every waveform space (KlustersDoc::unconfirmedCollisionRows)
     *  lose their partners, after a confirmation. */
    void slotRemoveUnconfirmedCollisionMarks();
    /** The work of slotCollisionRowsToChild: returns the children made, @p summary what was done. */
    QList<int> collisionRowsToChildren(const QList<int>& ids, bool children, QString& summary);
    /** Spikes > Sort Spikes by Time: put the group's spike rows back in time
     *  order in every row-indexed file, then reopen (KlustersDoc::planTimeSort). */
    void slotSortSpikesByTime();
    /** Shift timestamps of the selected cluster by ±1 sample. */
    void slotNudgeTimestampMinus();
    void slotNudgeTimestampPlus();
    /** Move currently-selected palette cluster(s) to the end of the
     *  cluster-palette display order.  Bound to T when the palette has
     *  focus; undo-able. */
    void slotMoveSelectedClustersToEnd();

    // (slotAnnotateGood/Uncertain/Bad were removed; curation status is
    //  now inferred automatically from undo/redo behaviour — see
    //  CurationLogger::notifyUndo / notifyRedo.)

    /**Triggers an update of the dimensions due to a change of the ordinate dimension.*/
    void slotUpdateDimensionY(int dimensionYs);
    /** Closes the display and if it is the last one asks for saving, then closes the actual file and window.*/
    void slotDisplayClose();
    /**Updates the number of undo*/
    void slotUpdateUndoNb(int undoNb);
    /**Updates the number of redo*/
    void slotUpdateRedoNb(int redoNb);

    /**Informs the active display to present the waveforms for an updated time frame.*/
    void slotUpdateStartTime(int start);

    /**Informs the active display to present the waveforms for an updated time frame.*/
    void slotUpdateDuration();

    /**Sets the presentation mode of the waveform view of the active display. It can be either the sample mode
   * or the time frame mode. In the sample mode, for each shown cluster, only one out of the number of spikes
   * to be displayed will be shown, the time frame mode, for each shown cluster, only the spikes
   * within the current time frame will be shown.
   */
    void slotTimeFrameMode();

    /**Sets the waveforms of each cluster in the active display to overlay or be side by side.
   */
    void setOverLayPresentation(){
        if(overlayPresentation->isChecked())activeView()->setOverLayPresentation();
        else activeView()->setSideBySidePresentation();
    }

    /**Sets the way of presenting the information concerning the waveforms selected in the active display.
   * It can be either the mean presentation or the normal presentation. In the mean presentation,
   * there is only the waveforms of the mean and the standard deviation. In the normal presentation all the
   * waveforms for the selected (depending on the sample/time frame mode) spikes are shown.
   */
    void slotMeanPresentation(){
        if(meanPresentation->isChecked())activeView()->setMeanPresentation();
        else activeView()->setAllWaveformsPresentation();
    }

    /**Triggers the increase of the amplitude of the waveforms in the waveform view.
   */
    void slotIncreaseAmplitude(){activeView()->increaseWaveformsAmplitude();}

    /**Triggers the decrease of the amplitude of the waveforms in the waveform view.
   */
    void slotDecreaseAmplitude(){activeView()->decreaseWaveformsAmplitude();}


    /**Informs the active display to present an updated number of waveforms when the
   * waveformView is in sample mode.
   */
    void slotSpikesTodisplay(int nbSpikes){
        if(!isInit){
            activeView()->setDisplayNbSpikes(static_cast<long>(nbSpikes));
        }
    }

    /**Informs the active display to present the correlations with a new time frame.*/
    void slotUpdateCorrelogramsHalfDuration();

    /**Informs the active display to present the correlations with a new size for the bins.*/
    void slotUpdateBinSize();

    /**Triggers the increase of the amplitude of the correlograms in the correlation view.
   */
    void slotIncreaseCorrelogramsAmplitude(){activeView()->increaseCorrelogramsAmplitude();}

    /**Triggers the decrease of the amplitude of the correlograms in the correlation view.
   */
    void slotDecreaseCorrelogramsAmplitude(){activeView()->decreaseCorrelogramsAmplitude();}

    /**Present the correlograms with the raw data without appling any scale.
   */
    void slotNoScale(){activeView()->setNoScale();}

    /**Presents the correlograms scaling the data by the maximum value.
   */
    void slotScaleByMax(){activeView()->setScaleByMax();}

    /**Present the correlograms scaling the data by the shoulder value.
   */
    void slotScaleByShouler(){activeView()->setScaleByShouler();}

    /**Informs the active display to update the drawing of a doted line
   * at the shoulder level on the correlograms.*/
    void slotShoulderLine(){
        activeView()->updateShoulderLine(shoulderLine->isChecked());
    }

    /**Triggers the update of the errorMatrix view in the grouping assistant view.
   */
    void slotUpdateErrorMatrix();
    void slotShowShortcutHelp();

    /** Reorders and renumbers clusters by similarity, using whichever of
     *  the error matrix or template matrix is currently relevant (see
     *  lastMatrixUsed below).  Triggered by Shift+S. */
    void slotReorderClustersBySimilarity();
    /** Reorder-by-similarity method 2: order non-special clusters by the first
     *  principal component of their fet-space centroids (no matrix needed). */
    void reorderClustersByFeatureSpace();
    /** Shared by the two waveform sorts: fills @p clustersOut with the
     *  non-special clusters (id >= 2) and @p distOut with their N x N Euclidean
     *  distance matrix over per-sample MEDIAN waveforms, or MEAN waveforms when
     *  the waveformSortMean preference is on (read from the .spk file).
     *  Returns false (after a status message) if there is nothing to sort or the
     *  .spk data is unavailable.  Callers set the wait cursor. */
    bool computeWaveformDistances(QList<int>& clustersOut,
                                  std::vector<float>& distOut);

    /** Track which matrix view the user most recently interacted with.
     *  Connected from ErrorMatrixView::viewInteracted /
     *  TemplateMatrixView::viewInteracted (each matrix view's
     *  mouseReleaseEvent emits its signal). */
    void slotErrorMatrixInteracted();
    void slotTemplateMatrixInteracted();
    void slotResidualMatrixInteracted();
    /** Add a ResidualMatrixView dock to the active display (Displays menu). */
    void slotNewResidualMatrix();
    /** Add a DriftMatrixView dock to the active display (Displays menu). */
    void slotNewDriftMatrix();

    /**Select all the clusters.*/
    void slotSelectAll();

    /**Selects all the clusters except the clusters of artifact and noise
   * (clusters 0 and 1 respectively).*/
    void slotSelectAllWO01();

    /**Launchs a separate process to recluster the selected clusters.*/
    void slotRecluster();
    /** The time-chunking flag a KlustaKwik recluster adds to @p args (empty: none).
     *  @p chunking is a Configuration::ReclusterChunking. */
    static QStringList reclusterChunkArguments(const QString& executable, const QStringList& args,
                                               int chunking, double minutes);
    /** "-fSaveModel 0" for a KlustaKwik recluster whose @p args do not name the flag (empty: none). */
    static QStringList reclusterModelArguments(const QString& executable, const QStringList& args);

    /** Recluster the selected cluster(s) forcing the raw-waveform
     *  median-residual feature path (pooled median) for this run only (Shift+M). */
    void slotReclusterMedianResidual();
    /** Recluster > Recluster Against References…: of the selected clusters one is a
     *  mixture of the others.  Asks which, sorts the pool, and replaces ONLY the mixed cluster,
     *  by the pieces of it the sorter's clusters hold; the references are not changed. */
    void slotReclusterAgainstReferences();
    /** Recluster the selection forcing channel-level high-variance feature
     *  selection for this run only (Shift+C). */
    void slotReclusterChannelVariance();
    /** Recluster with fiber-kit: the selected clusters (or children) are written as a SUB-SESSION
     *  (KlustersDoc::createReclusterSubsession) and the fiber-kit command of the preferences (default
     *  `fk run ... --session ... --final-clu ...`: the plan of the session folder's fiber-kit.yaml) runs
     *  on it; the final .clu replaces the selection as a recluster does, one undo step. */
    void slotReclusterFiberKit();
    /** Run a `recluster` plugin (one whose input is the sub-session) on the selection: the
     *  sub-session is written, the plugin's command runs on it, and its final .clu replaces the
     *  selection as a recluster does.  The Plugins menu and Shift+Q come here. */
    void startSubsessionRecluster(const KlustersPlugin& plugin, const QMap<QString, QString>& params);
    /** The active recluster engine (Configuration::getReclusterEngine): klustakwik | fiber-kit |
     *  plugin:<name>.  setActiveReclusterEngine stores it, checks its Engine action and says so. */
    QString activeReclusterEngine() const;
    void setActiveReclusterEngine(const QString& engine);
    /** (Re)build the Engine submenu's per-plugin entries from the registry. */
    void populateReclusterEngineMenu();

    /** Splits the currently selected single cluster into N new clusters
     *  using a K-nearest-neighbour majority vote against a reference
     *  pool of existing well-isolated clusters (those with at least
     *  minRefClusterSize spikes, excluding artifact / MUA / source).
     *  See KlustersDoc::splitClusterByKnnVsReferences for the algorithm. */
    void slotSplitClusterByKnn();

    /** Designate one selected cluster (parent scope) or child (child scope) as
     *  a waveform template, then strip spikes from the other selected
     *  clusters of the same scope whose normalized kernel-weighted residual
     *  against the template's median waveform — on the current channel
     *  selection — is at or below a threshold.  One new cluster per source.
     *  See KlustersDoc::stripByTemplate for the metric. */
    void slotStripByTemplate();
  
    /**Opens the spike realignment pre-flight dialog and, if confirmed,
     * launches realignment on a background thread with output in a tab.*/
    void slotRealignSpikes();

    /**Asks for a block length and partitions the selected cluster into
  * session-origin-anchored blocks of that length.*/
    void slotPartitionClusterByTime();

    /**Asks for a size threshold and a shape cutoff, then merges the selected
  * parent's orphan children that match the median waveform of its other
  * children into one child; the orphans that do not match stay as they are.*/
    void slotMergeOrphanChildren();

    /**Asks for a size threshold and a shape cutoff, shows the plan, then merges
  * the tiny parents matching the same parent's template -- among the parents
  * that are not being merged -- into one new parent beside it; those matching
  * none stay as they are.  Works on the selected parents, or on all of them
  * when fewer than two are selected.*/
    void slotMergeOrphanParents();

    /**Asks for a target size and a shape cutoff, shows the plan, then breaks the
  * selected parent(s) up: each child moves, whole and keeping its id, to the
  * parent with more than that many spikes whose template it matches best; the
  * children matching none become parents of their own, the largest keeping
  * the parent's id.*/
    void slotBreakUpParents();

    /**Compacts both layers' cluster ids into the low integers without gaps.*/
    void slotCompactClusterIds();

    /**Run PCA-centered spike realignment over every cluster (skipping
     * noise=0 and artifact=1) using the top 2 channels per cluster.
     * Reuses the same RealignWorker as slotRealignSpikes() but iterates
     * through the cluster list sequentially, suppresses the per-cluster
     * review dialog, and auto-accepts each result as a pending change.*/
    void slotPcaAlignAllClusters();

    /**Apply a completed single-cluster realignment result (auto-accept, cache
     * invalidation, view refresh, and the deferred post-merge step).  Handed to
     * RealignJob as its finished callback; the job owns the worker/thread
     * teardown.*/
    void applyRealignResult(bool ok, int nShifted,
                            QVector<float> meanBefore, QVector<float> meanAfter,
                            QString backupBase, int nChan, int nSamp);

    /**Per-cluster progress callback for a single batch worker running
     * Clusters > Realign (see startRealignBatchWorker / RealignWorker batch
     * mode).  Updates the progress bar and batch counters and records the
     * cluster for the deferred view refresh.*/
    void slotRealignClusterDone(int pos, int total, int clusterId,
                                bool ok, int nShifted);

    /**Called when the single batch worker finishes the whole cluster list.
     * Does the one-time batch finalise (centroid-cache teardown, deferred
     * refresh flush, summary, UI unlock).*/
    void slotRealignBatchFinished(bool ok, int nShifted,
                                  QVector<float> meanBefore, QVector<float> meanAfter,
                                  QString backupBase, int nChan, int nSamp);

    /**Run ndm_estimatedrift on the current electrode group to produce
     * SESSION.drift.  Only the current group is used as the source;
     * the result can then be propagated to siblings via slotApplyDriftSiblings.*/
    void slotGenerateProbeDrift();

    /**Open the Drift Siblings dialog, let the user choose which sibling
     * spike groups to reprocess, then invoke ndm_applydrift (which computes
     * adaptive chunk boundaries and optionally re-runs KlustaKwik).*/
    void slotApplyDriftSiblings();

    /**Stops the separate process which is reclustering some clusters.*/

    /**Triggers the update of data incorporating the new data from the reclustering.
     *  Wired to QProcess::finished, so the parameters match Qt's signal: an
     *  exit code (unused) and an exit-status enum indicating whether the
     *  process terminated normally or crashed.
     */
    void slotProcessExited(int, QProcess::ExitStatus);

    /**Updates internal state indicating that the outputs of the separate process, which
   * has been killed, is finished.*/
    void slotOutputTreatmentOver();

    /** A drift job (Generate Probe Drift, Apply Drift + Recluster Siblings) has
     *  ended: marks it finished and restores the actions a running job locks.
     *  Its output stays in its tab. */
    void slotDriftJobExited();

    /**Launches a dialog to enable the user to change the tab label of the active display.*/
    void renameActiveDisplay();

    /**Triggers the increase of the amplitude of all the channels.
   */
    void slotIncreaseAllChannelsAmplitude(){activeView()->increaseAllChannelsAmplitude();}

    /**Triggers the decrease of the amplitude of all the channels.
   */
    void slotDecreaseAllChannelsAmplitude(){activeView()->decreaseAllChannelsAmplitude();}

    /**Enables or disables the display of labels next to the traces.*/
    void slotShowLabels();

    /**Retrieves the next cluster.*/
    void slotShowNextCluster();

    /**Retrieves the previous cluster.*/
    void slotShowPreviousCluster();
    /** View > Traces > Next / Previous Collision: the trace is centred on the nearest collision
     *  row after / before the one in the middle of the window, in which a shown cluster is the
     *  row's unit or the partner's. */
    void slotShowNextCollision();
    void slotShowPreviousCollision();
    /** View > Traces > Show Collision Fits (TraceView::setShowCollisionFits, every trace view). */
    void slotShowCollisionFits();

    /**Updates, if needed, the browsing possibility of the traceView.*/
    void slotSpikesDeleted();

    /**Updates the status modified of the current opend document.*/
    void slotClusterInformationModified();
    /** Raised when the cluster palette widget gains focus: switches to the
     *  first Overview Display tab and returns focus to the palette list. */
    void slotShowOverviewForPalette();

    void slotAbout();

    void slotHanbook();

    void slotSaveRecentFiles();

private:
    void readSettings();
    void initView();
    void createMenus();

    /** Mirror the menu/toolbar QActions into the one input::registry() as app-scope
     *  Commands (input-remapping plan P0c): default chord = the action's current
     *  shortcut, invoke = trigger the action.  Qt still dispatches these by shortcut;
     *  the registry entry makes them visible in Preferences + the cheat-sheet and
     *  rebindable (an override is pushed back onto the QAction via setShortcut).
     *  Called once after the actions are built; loads any persisted overrides from
     *  Configuration.  Defaults equal today's shortcuts, so no behavior change. */
    void registerInputBindings();
    /** Register one QAction as an app-scope Command with id + category (helper for
     *  registerInputBindings); records id -> QAction* for the override push-back. */
    void registerActionCommand(const QString& id, const QString& category, QAction* action);
    /** Push every app-scope override currently in the registry onto its QAction's
     *  shortcut, so Qt dispatches the rebound key.  Non-overridden actions keep their
     *  shipped shortcut.  Called at startup and (later) after a Preferences rebind. */
    void applyInputOverridesToActions();
    /** Split what KlustersDoc::detectResidualOutliers flagged into new clusters on
     *  the ACTIVE layer: one per term when @p separate, and in child scope one
     *  per parent as well (a child belongs to one parent).  Returns a line per
     *  cluster made; @p placedOut the spikes placed, @p createdOut the new ids. */
    QStringList applyResidualStrip(const KlustersDoc::ResidualOutlierResult& R,
                                   bool separate, bool childScope,
                                   long long* placedOut, QList<int>* createdOut = nullptr);
    /** Resolve a key against the registry's resolver-dispatched commands (skips the
     *  external QAction mirrors).  On ShortcutOverride a match only claims the key
     *  (accept), on KeyPress it is invoked.  Returns true if a command claimed the key.
     *  Called from eventFilter for the ported cluster-view keys (Shift+O/E, F, A). */
    bool tryViewKeyCommand(QKeyEvent* ke, bool shortcutOverride);

    // Radial context menu (proof of concept, radialmenu.h): Right-click in a view
    // (rebindable: app.radialMenu) opens a hierarchical ring menu over a curated tree of
    // the existing actions.  Both built lazily on the first popup.
    RadialMenu* mRadialMenu = nullptr;
    QMenu* mRadialMenuTree = nullptr;   ///< container only; holds the shared QActions
    void buildRadialMenuTree();
    void showRadialMenu(const QPoint& globalPos);
    // The X / Y value wedges: the wheel over one steps the Parameters toolbar's
    // dimension spinbox (dimensionX / dimensionY), so the scatter follows live.
    QAction* mRadialDimX = nullptr;
    QAction* mRadialDimY = nullptr;
    QAction* mRadialNFeat = nullptr;     ///< the N feat (auto-select feature count) wedge
    QString  mRadialDimXPrefix;          ///< "X" or the layout's label for the X wedge
    QString  mRadialDimYPrefix;
    QString  mRadialNFeatPrefix;
    void refreshRadialDimensions();
    void showRadialStatus(QAction* a);
public:
    /** Drop the wheel so the next right-click rebuilds it from the stored layout. */
    void rebuildRadialMenu();
    /** Every menu-bar action with its stable id (actionid.h: registry id, else menu
     *  path) — the radial menu editor's catalogue (klusters_actionids.cpp). */
    QList<ActionCatalogEntry> actionCatalog() const;
    /** Id -> action, both id forms of every catalogued action. */
    QHash<QString, QAction*> actionsById() const;
    /** Set every action icon from the one table (actionicons.h).  Run once the
     *  actions exist, and again after a theme change (drawn icons follow the
     *  palette).  With NS3_VERBOSE, logs table rows naming no action and toolbar
     *  actions left without an icon. */
    void applyActionIcons();
private:

    // Plugins (descriptor discovery; read-only listing in v1).
    PluginRegistry mPluginRegistry;
    QMenu* mPluginsMenu = nullptr;
    QMenu* mClusterSortMenu = nullptr;   ///< the "Sort Clusters" submenu (source of clusterSortActions())
    void populatePluginsMenu();
    void slotReloadPlugins();
    /** Resolve base/group/variant/tag from the open document for a plugin's
     *  consumes contract. */
    QMap<QString, QString> pluginContext() const;

    // ── Plugin runner (phase 2: execute + integrate; see docs/PLUGIN_API.md) ──
    // The PluginRunner role from the spec, hosted on KlustersApp so it reuses the
    // existing ProcessWidget tab plumbing and the document open path.  It is kept
    // deliberately INDEPENDENT of the recluster process slots (slotProcessExited
    // and its clustersToRecluster / retry-timer state) so a plugin run can never
    // perturb a recluster in flight.  The recluster-integrate kind stays on the
    // built-in Recluster action until phase 3 unifies the two code paths.
    /** Resolve the invocation, run it in the plugin output tab, then dispatch by
     *  integration on success.  No-op (with a dialog) if a job is already
     *  running or no document is open. */
    void runPlugin(const KlustersPlugin& plugin, const QMap<QString, QString>& params);
    /** QProcess::finished handler for mPluginProcess: unlock, report failure, or
     *  defer integratePluginResult() to a clean stack. */
    void slotPluginFinished(int exitCode, QProcess::ExitStatus status);
    /** Act on the finished run per mRunningPlugin.integration (hierarchy-reload /
     *  recluster-integrate / none). */
    void integratePluginResult();
    /** Reload the (externally rewritten) session from disk via the proven
     *  slotFileClose() + openDocumentFile() path (hierarchy-reload).  @p reason
     *  names what rewrote it in the status message (default: the plugin run). */
    void reopenCurrentDocument(const QString& reason = QString());
    /** What a reload of the document keeps (klusters_reload.cpp): the displays -- each
     *  one's type, the views added to it, its clusters and feature dimensions, their order
     *  and the current one --, the feature space shown, the parent and child selections,
     *  the child palette and the matrices' child scope.  Not kept: the undo history, dock
     *  sizes, waveform and correlogram settings. */
    struct GuiState {
        struct Display {
            QString label;
            KlustersView::DisplayType createdAs = KlustersView::OVERVIEW;
            QList<KlustersView::DisplayType> added;
            QList<int> clusters;
            int dimX = 1, dimY = 2;
        };
        bool valid = false;
        QList<Display> displays;
        int current = 0;
        QString featureSpace;
        QList<int> parentSelection;     // the parent palette's (in the child view: whose children are listed)
        bool childPaletteShown = false;
        bool childView = false;
        QList<int> childSelection;
        bool matrixScope = false;
    };
    GuiState captureGuiState() const;
    /** Puts @p s back on the document just opened: ids it no longer has are left out. */
    void restoreGuiState(const GuiState& s);
    /** restoreGuiState on the next event-loop turn: after what an open queues itself (the
     *  matrices, the template library).  Call right after openDocumentFile. */
    void restoreGuiStateLater(const GuiState& s);
    /** Closes the document and opens @p url with the displays, selections and space shown
     *  as they were; @p space, when given, is shown in place of the space captured.  False
     *  when the close did not complete (nothing is opened then). */
    bool reopenKeepingState(const QString& url, const QString& space = QString());
    /** Starts a save of the open document to @p url on the SaveThread: takes the
     *  document's save snapshot (KlustersDoc::prepareSave) here, on the GUI
     *  thread, then hands the writing to the thread.  Returns false, having told
     *  the user why, when a save is already running or the snapshot is refused. */
    bool startSave(const QString& url, bool saveAs);
    /** Locks editing for the length of a save (input swallowed, wait cursor,
     *  a "Saving…" dialog if it takes more than a moment), and unlocks it. */
    void beginSaveLock();
    void endSaveLock();
    /** Closing while a save runs: shows "Waiting for the save to finish…" until
     *  the SaveThread is done and its done-event handled, so the close decides on
     *  the files as that save left them.  Returns at once when no save runs. */
    void waitForSaveToFinish();
    /** Second half of slotPromoteToHierarchy, once the clustering is saved:
     *  writes the siblings and reopens the session hierarchical. */
    void promoteSavedClustering();
    /** Session-dir files written/updated since the run started (prefix-matched to
     *  the session base); used to report what an analysis/export plugin produced. */
    QStringList pluginProducedFiles() const;

    ProcessWidget* mPluginProcess = nullptr;   ///< plugin output tab; separate from the recluster processWidget
    KlustersPlugin mRunningPlugin;             ///< descriptor of the in-flight / just-finished plugin
    bool           mPluginRunning = false;     ///< guards against concurrent/overlapping runs
    bool           mPluginReportModal = true;  ///< true: report completion with a dialog; false: status bar (auto runs)
    qint64         mPluginStartMs = 0;         ///< run start (epoch ms, with a small skew margin)
    QString        mPluginRunBase;             ///< resolved session base of the in-flight run
    /** Concurrency guard + argv build + output tab + start, shared by the
     *  interactive runPlugin and the automatic template run.  Returns false (with
     *  feedback) if a job is already running, no document is open, or start fails. */
    bool launchPlugin(const KlustersPlugin& plugin, const QMap<QString, QString>& params);

    // ── Template library: "Mark as Template" + write .wtf on save ──────────────
    // The marked units are the template library for the open clustering: on save
    // Klusters runs the parent-template plugin (via launchPlugin) to (re)write their
    // linked .wtf series in every available variant.  The set is persisted next to
    // the session as <base>.templates[.<variant>].<group>[.<tag>] (one unit id per
    // line) and reloaded on open.
    QSet<int> mTemplateUnits;                  ///< unit ids marked as templates for the open clustering
    /** Toggle the selected cluster(s) (ids > 1) in/out of the template set and mark
     *  the document modified so a save persists them and refreshes the .wtf. */
    void slotToggleTemplate();
    /** On-demand: run parent-template now for the selected cluster(s) only — the
     *  per-cluster refinement step (one unit at a time, not only the marked set
     *  on save). */
    void slotGenerateTemplateForSelection();
    /** <base>.templates[.<variant>].<group>[.<tag>] for the open document ("" if none). */
    QString templatesSidecarPath() const;
    QString templatesSidecarPathFor(const QString& clu) const;   ///< the sidecar of the clustering @p clu

    // ── template palette (§11.5) ──────────────────────────────────────────────
    void slotTemplateClassSelected(int col);   ///< palette selection -> overlay active class
    void slotTemplatePaletteOblique(const QList<int>& cols); ///< `s` -> pin oblique basis (provClu)
    void slotTemplatePaletteNewClass();         ///< "New" -> create a class from the shown clusters
    void slotTemplateClassesChanged();          ///< palette CRUD -> reload the Template Library tab
    void reloadTemplatePalette();               ///< (re)load the palette for the open group+stage
    void updateTemplatePanelVisibility();       ///< show with the child panel while Templates mode is on
    void loadTemplateMarks();                  ///< replace mTemplateUnits from the sidecar (no-op if none)
    // runTemplateGeneration() — "After a successful save, run parent-template for
    // the marked units (all available spk variants) so their .wtf is rewritten
    // from the saved files" — is now declared in the PUBLIC section (above), so
    // KlustersView::requestTemplateRegen() can forward TemplateView's class-edit
    // regen request to it.
    /** spk variant tokens present for the open group (<base>.spk.<variant>.<group>). */
    QStringList availableSpkVariants() const;

    // ── Targeted decollide: lasso-against-basis -> grown stage ─────────────────
    /** Decollide the lassoed feature rows (1-based .spk ids) against the pinned
     *  2-cluster oblique basis: fit each to the pair (neurosuite::decollide),
     *  grow res/clu/spk (all methods) + .fet (in memory) via the shared engine,
     *  write the grown four files under a new stage tag (base.<type>.<method>.<grp>.<tag>_dc)
     *  with neurofileio, then reopen that stage.  Requires a saved document. */
    void decollideLassoAgainstBasis(const QList<int>& rows, const QList<int>& basis);

    /** Shared tail for both decollide modes: given per-spike pair decompositions,
     *  grow res/clu/spk (all methods) + .fet (in memory) via the shared engine,
     *  write the grown four files under a new stage tag, then reopen that stage.
     *  Manages its own wait cursor.  Requires a saved document. */
    /** @p fromLasso: the decompositions come from a lasso (a feature-space selection),
     *  which may take spikes out of a reserved chunk cluster; the batch apply may not. */
    void decollideCommit(const std::vector<neurosuite::decollide::Decomp>& decomps, bool fromLasso);

    /** Batch decollide: read the accepted records of a process_decomposecollisions
     *  sidecar (<base>.col.<method>.<group>) and apply them through decollideCommit.
     *  Invoked from the plugin integration dispatch after the runner finishes. */
    void decollideApplyCol(const QString& colPath);

    void createToolBar();

    /**Initializes the different parameter widgets.*/
    void initSelectionBoxes();
    
    /** Sets up the statusbar for the main window by initialzing a statuslabel.*/
    void initStatusBar();

    /** Creates the palette of clusters (left tool view).*/
    void initClusterPanel();

    /** Initialize the first display (create the mainDockWidget).*/
    void initDisplay();

    /**Rebuilds the ordered list of Tab-cycle focus zones from currently visible widgets.*/
    void buildFocusZones();
    /** Give keyboard focus to the most appropriate widget inside a tab page. */
    void focusTabPage(QWidget* page);

    /** Returns true when the cluster palette (or any of its descendants —
     *  the inner QListWidget, the dock-widget shell, etc.) currently holds
     *  keyboard focus.  Used by the palette-context shortcut handlers
     *  (S, T, PageUp, PageDown) to decide whether to claim the key. */
    bool paletteHasFocus() const;

    /** Returns true when the currently-focused widget is a text-entry or
     *  key-capture control (QAbstractSpinBox, QLineEdit — including their
     *  internal embedded line-edits — or a QKeySequenceEdit, the Preferences
     *  binding editor).  Used to gate single-letter shortcuts so the user can
     *  still type letters into spinboxes / line-edits in the parameter toolbar,
     *  and type a new binding into the Input preferences, without triggering
     *  palette actions. */
    bool focusIsInTextInput() const;

    /** True when the app-wide registry key dispatch should run: focus is inside this
     *  main window and no modal dialog is up.  Keeps it off while the Preferences ▸ Input
     *  editors or any dialog are capturing keys — otherwise typing a binding already
     *  mapped to a command would execute it instead of being captured.  Whether a matched
     *  command also yields to a focused (non-modal) text field is per-command
     *  (input::Focus, checked in tryViewKeyCommand): Default yields; Always — the
     *  navigation keys (Tab, PageUp/Down, focus-ring) — fires from the toolbar fields. */
    bool windowKeyShortcutsActive() const;

    /** Epoch-ms of the last "plain" Escape that armed the double-Escape
     *  clear-selection gesture (-1 = not armed).  A second Escape within the
     *  double-click interval clears the cluster palette selection; a single
     *  Escape never does, so a stray press cannot wipe the selection. */
    qint64 lastEscapeClearMs_ = -1;
    // The double-Escape gesture counts key PRESSES, but one press reaches eventFilter
    // several times (the filter is on the application and on each view, and an ignored
    // key propagates to the parents).  The press last counted, to skip its repeats.
    const QKeyEvent* lastEscapeEvent_ = nullptr;
    quint64          lastEscapeTimestamp_ = 0;

    /**Warns about bindings that cannot fire: a menu action whose shortcut a
  * resolver-dispatched (non-external) registry key command swallows first, and
  * two actions sharing one sequence.  Derived from input::registry(), so it never
  * drifts from the live bindings.  Diagnostic only -- which of two claimants
  * should win is a design decision.*/
    void auditKeyBindings() const;

    /**Returns the cluster (feature) view the single-letter feature-view keys
  * should act on: the focused one if any, else the first in the active
  * display.  Null when the active display has no cluster view.*/
    ClusterView* activeClusterView() const;

    /**Reflects the active view's current tool as the checked toolbar/menu button.
  * The four curation tools (New Cluster / Split / Delete Artifact / Delete Noise)
  * are mutually-exclusive checkable toggles; when @p mode is none of them — the
  * normal cursor (BaseFrame::NONE) or another non-tool mode — all four read unchecked.
  * setChecked() emits toggled(), not triggered(), so this never re-enters the
  * tool slots.  (Overview redesign step 4.)*/
    void updateToolModeActions(BaseFrame::Mode mode);

    /** Shared implementation of slotNudgeTimestampMinus / Plus.  Both
     *  slots only differ in the sign of @p deltaSamples; everything else
     *  (selection guard, busy flag, status messages, palette refocus) is
     *  identical so it lives here. */
    void nudgeSelectedSingleCluster(int deltaSamples);

    // ── Feature-space switcher (Parameters toolbar, far right) ───────────────
    /** Refill the combo from KlustersDoc::availableFeatureSpaces(), select the
     *  loaded space, disable unusable entries (tooltip says why). */
    void populateFeatureSpaceCombo();
    /** Hold every usable space's .fet/.spk in memory (KlustersDoc::
     *  preloadFeatureSpaces), with a wait cursor and a status-bar note. */
    void preloadFeatureSpaces();
    /** Delete every display (and reset the cluster palette): what a close of the document
     *  does FIRST, so that no display is left to receive its jobs' results once the data is
     *  gone.  File > Close and the quit use it. */
    void closeDisplays();
    /** Say in the status bar (and the log) which feature spaces are behind the
     *  spike times, by the document's last check: after a document is opened. */
    void announceSpacesBehind();
    /** True while a job that reads or writes the group's files is running: a
     *  save, a realign or nudge, or a plugin.  Switching, syncing and the time
     *  sort wait for it (the Space box's enabled state is not enough: a
     *  recluster finishing mid-save re-enables it). */
    bool fileJobRunning() const;
    /** Load @p method's feature space into every display (optionally syncing
     *  it to the current spike times first), refresh the views, the Space box
     *  and the action locks.  False (after a warning) when it cannot. */
    bool showFeatureSpace(const QString& method, bool syncFirst);
    /** Before a realign / Clusters > Realign / nudge (@p what, for messages): if another
     *  space is shown, swap to the .clu's own space and remember the shown one
     *  (returnFromRealignSpace brings it back).  With the "realign from any
     *  space" preference off this refuses instead, like refuseInBorrowedSpace
     *  (quietly when @p silent).  False: do not run the operation. */
    bool enterClusterSpaceForRealign(const QString& what, bool silent = false);
    /** True (with a message unless @p silent) when another space is shown and
     *  the "from any space" preference is off: the operation is refused. */
    bool realignBlockedHere(const QString& what, bool silent = false);
    /** Debounces the follow-and-return after nudges (auto-repeat). */
    QTimer* nudgeFollowTimer = nullptr;
    /** Once the realign lane and any nudge are idle: let every other space
     *  follow the moved spikes (preference on; otherwise forget them), then
     *  show again the space a realign / nudge was started from.  No-op while
     *  a job is still running. */
    void returnFromRealignSpace();
    /** Space to return to after a realign started from it; empty when none. */
    QString realignReturnSpace;
    /** After a switch: re-range the dimension spin boxes, keep every display's
     *  axes valid (a time axis stays on time), and refresh views and matrices. */
    void refreshAfterFeatureSpaceSwitch(int oldNbDimensions);
    /** While another method's space is loaded, keep the actions that write the
     *  .clu space's own files disabled (realign, align-all, nudge, Save As);
     *  otherwise give each the state the state machine last asked for.  Called
     *  at the end of every slotStateChanged and after each switch. */
    void applyFeatureSpaceLocks();
    /** Entry guard for writers without a single action (decollide, template
     *  generation, post-edit realign): true (and a status message unless
     *  @p silent) when another space is loaded. */
    bool refuseInBorrowedSpace(const QString& what, bool silent = false);
    /** For an action that works in the .clu's own feature space whatever is shown (Add Residual
     *  Spikes, Rebuild Extended Records): shows that space first when another one is shown -- a
     *  projection, a super-sampled or a lag space, the local PCA -- and says so.  @p shownBefore
     *  gets the space to return to ("" when nothing was switched).  False when the switch failed. */
    bool enterCluSpace(const QString& what, QString* shownBefore = nullptr, bool silent = false);
    /** Entry guard for the drift actions, which take over processWidget: true,
     *  with a message titled @p title, while a recluster, a drift job or a
     *  plugin runs. */
    bool refuseWhileJobRuns(const QString& title);

    /** Shared implementation of slotMoveClustersToNoise / ToArtifact.
     *  Both slots delete the selected clusters into a reserved ID
     *  (1 = noise, 0 = artifact); the status string and the reserved
     *  ID are the only differences. */
    void moveSelectedClustersToReservedId(const QList<int>& selectedClusters,
                                           int reservedId,
                                           const QString& busyMessage);

    /** Shared implementation of slotUndo / slotRedo.  Both invoke the
     *  corresponding KlustersDoc operation, refresh the traceView state,
     *  and restore focus.  @p op is a pointer-to-member of KlustersDoc;
     *  @p busyMessage is the status-bar text shown during the call. */
    void runUndoOrRedo(void (KlustersDoc::*op)(), const QString& busyMessage);

    // ── Watershed live-preview mode (Shift+W) ───────────────────────────
    // The live preview replaces the pre-2026-04 modal dialog.  Pressing
    // Shift+W enters preview mode: the selected clusters' (X, Y) feature
    // points are extracted once, the kernel runs against the active
    // scatter view's current X/Y dimensions, and a coloured-basin overlay
    // is painted on top of the scatter via ClusterView::setWatershedOverlay.
    // While in preview:
    //   ←/→     adjust smoothing sigma  (1..32 cells, ±1; ±5 with Shift)
    //   ↑/↓     adjust peak threshold   (0..50% of grid max, ±1; ±5 with Shift)
    //   Enter   commit the partition (calls watershedSelectedClusters)
    //   Esc     cancel and restore the view
    // All other keys are blocked while preview is active so the user
    // doesn't accidentally trigger another action mid-tune.
    bool                wsPreviewActive   = false;
    QList<int>          wsSel;
    /// Per-point 0-based .spk index, filled only when the preview runs on the
    /// embedding or on the noise cluster; it is what lets the commit apply the
    /// basins the preview drew.
    QVector<int>        wsRows;
    bool                wsOnEmbedding = false;
    /// True when the preview runs on the ATOM layer (children view: wsSel
    /// holds child ids from the child palette and the commit goes through
    /// watershedSelectedChildren).  Held at entry, like wsOnEmbedding, so the
    /// commit cannot re-derive the layer from state that moved meanwhile.
    bool                wsOnChild = false;
    QVector<double>     wsXs;
    QVector<double>     wsYs;
    int                 wsDimX     = 0;
    int                 wsDimY     = 0;
    int                 wsSigmaCells = 4;     // current sigma slider analogue
    int                 wsThreshPct  = 5;     // current threshold (% of grid max)
    double              wsGridMax    = 1.0;   // last-discovered absolute gridMax
    int                 wsCachedSigma = -1;   // sigma at which gridMax was discovered
    neurosuite::watershed2d::Result wsResult;
    ClusterView*        wsScatter  = nullptr; // borrowed pointer into the active view
    KlustersView*       wsView     = nullptr; // active KlustersView at preview-entry time

    bool wsEnter();              // returns false if preconditions not met
    void wsExit(bool commit);
    void wsRecompute();          // re-runs kernel with current params, refreshes overlay
    void wsRefreshOverlay();     // builds the basin-coloured QImage and pushes to ClusterView

    // ── DipSplit (Shift+D) post-commit confirm ──────────────────────────
    // No live preview: dipSplit runs the decision and (if accepted)
    // commits immediately.  After commit, both new clusters are selected
    // in the palette and a HUD is drawn over the active scatter view
    // showing the metrics and the available next actions.  Two
    // QShortcuts on the active view widget handle the keys:
    //   Esc:    dipPostCommitUndo  → doc->undo() (single combined entry)
    //   Enter:  dipPostCommitDismiss → clears HUD, keeps the split
    // Switching views or invoking other curation actions also dismisses
    // the HUD — the shortcuts are scoped to the host view widget.
    bool                       dipPostCommitActive       = false;
    ClusterView*               dipPostCommitScatter      = nullptr;
    QShortcut*                 dipPostCommitEscShortcut    = nullptr;
    QShortcut*                 dipPostCommitEnterShortcut  = nullptr;
    QShortcut*                 dipPostCommitEnterShortcut2 = nullptr;  // numpad Enter

    void dipInstallPostCommitShortcuts(KlustersView* hostView);
    void dipClearPostCommitShortcuts();
    void dipDismissPostCommitHud();

private Q_SLOTS:
    void dipPostCommitUndo();
    void dipPostCommitDismiss();

private:
    
    /** Creates a new display.
     * @param type enum representing the type of view to be created.
     */
    void createDisplay(KlustersView::DisplayType type);

    /**Updates the active display due to a change of one of the dimensions.
    * @param dimensionX abscissa dimension.
    * @param dimensionX ordinate dimension.
    */
    void updateDimensions(int dimensionX, int dimensionY);

    /**Resets the state of the application to a none document open state.*/
    void resetState();

    /**Updates the acess to the undo/redo mechanism*/
    void updateUndoRedoDisplay();

    //Members
    
    /** A counter that gets increased each time the user creates a new display of the document with "Displays"->"New ...".*/
    int displayCount;

    /** mainDock is the main DockWidget to which all other dockWidget will be dock. Inititalized in
     * initDisplay()
     */
    DockArea* mainDock;

    /** clustersPanel is the DockWidget containing the ClusterPalette. Inititalized in initClusterPanel()
     */
    QDockWidget* clusterPanel;

    /** ClusterPalette is the Widget containing the cluster list. Inititalized in initClusterPanel()
    */
    ClusterPalette* clusterPalette;
    /** Hierarchical view: dock + palette listing the children (.clc microfibers)
     *  of the unit(s) selected in the main palette.  Hidden until the View-menu
     *  toggle (mHierarchicalView) enables it. */
    QDockWidget* childPanel = nullptr;
    /** Third section of the palette stack, under the child palette: recommended
     *  PARENT merges, ranked by agreement between the error and residual
     *  matrices.  Shown/hidden with the hierarchical view, like childPanel. */
    QDockWidget*        recommendPanel = nullptr;
    MergeRecommendView* recommendView  = nullptr;

    /** Template-class palette (§11.5), in the recommend panel's freed slot: a
     *  compact class list that drives the lineage overlay's active class + the
     *  oblique basis.  Shown with the hierarchical view while Templates mode is on. */
    QDockWidget*     templatePanel   = nullptr;
    TemplatePalette* templatePalette = nullptr;
    /**Build any missing per-cluster waveform templates, which is what the
     * recommendation panel scores overlaps from and what the amplitude/SNR sorts
     * rank by.  Synchronous: see Data::buildMissingClusterTemplates() for why it
     * is not threaded.*/
    void ensureClusterTemplates();
    /** Guards ensureClusterTemplates against re-entry.  The cold build pumps the
     *  event loop to paint its progress bar, and although that pump excludes USER
     *  input it still delivers POSTED events -- including the matrix threads',
     *  whose views emit matrixUpdated(), which is wired to
     *  slotRefreshMergeRecommendations() and so back into here.  The builder
     *  mutates the template cache while iterating the cluster tables, so a
     *  re-entrant call would be operating on containers already being written. */
    bool buildingClusterTemplates = false;
    /** The child palette of the hierarchical view, shown in childPanel: it lists
     *  the children of the selected parent and carries its own (child) scope.
     *  childPalette is a NON-owning alias to it, kept so the existing hierarchy
     *  ops that act on "the focused child palette" keep working. */
    ClusterPalette* childPaletteA = nullptr;
    ClusterPalette* childPalette  = nullptr;   // alias -> the child palette (== childPaletteA)
    int parentSlotA = -1;   // parent id shown in the child palette (-1 = unassigned)
    /** Build palette @p pal scoped to the children of @p parentId (or clear it
     *  when parentId < 0).  Used to (re)assign a parent to the child palette. */
    void assignChildSlot(ClusterPalette* pal, int parentId);
    /** Scope-list form: build @p pal over exactly @p kids.  The int form above
     *  delegates here; the JOINT branch of repopulateChildPalette() calls it
     *  directly with the matrix-built working set, where an EMPTY list is a
     *  deliberate empty palette (setPaletteScope({}) scopes to nothing). */
    void assignChildSlot(ClusterPalette* pal, const QList<int>& kids);
    /** The child palette if it currently owns keyboard focus, else nullptr. */
    ClusterPalette* focusedChildPalette() const;

    /** The palette the user is curating, or nullptr when that is the parent palette.
     *
     *  NOT the same question as focusedChildPalette().  Picking a pair by clicking
     *  a matrix cell puts Qt focus on the MATRIX, so a focus test answers "parent"
     *  at exactly the moment the child palette is what is being worked in -- which
     *  is how G and T came to do nothing after a matrix click.  A child palette
     *  holding focus still counts; so does the scoped mode being on, since V is
     *  the user saying which layer they are curating.
     */
    ClusterPalette* curationPalette() const;

    /** True while assignChildSlot() is rebuilding a child palette.  The rebuild
     *  empties the list on its way to refilling it, and slotChildSelectionChanged()
     *  must not read that transient emptiness as the user deselecting everything --
     *  doing so drops the clustering scope in the middle of a child edit.
     */
    static bool childPaletteRebuilding;
    /** Set by adoptCuratedParents when the user clicks a parent while children are
     *  selected: the child selection is DROPPED by the rebuild that follows instead
     *  of restored, so the parent holds the selection (the child view exits). */
    bool dropChildSelectionOnRebuild = false;

    /** Sets childPaletteRebuilding for its lifetime.  Scoped so an early return in
     *  assignChildSlot cannot leave the flag stuck on. */
    struct ChildRebuildGuard {
        ChildRebuildGuard()  { KlustersApp::childPaletteRebuilding = true;  }
        ~ChildRebuildGuard() { KlustersApp::childPaletteRebuilding = false; }
    };
    /** The children currently selected in the child palette. */
    QList<int> selectedChildrenAB() const;
    /** Route a Ctrl-modified arrow / M key to the matching hierarchy operation
     *  based on the current parent/child selection, while the child view is
     *  visible.  Returns true if the key was consumed. */
    bool dispatchHierarchyKey(int key, Qt::KeyboardModifiers mods);
    /** Re-enable/disable the child (child-layer) undo/redo menu items. */
    void refreshChildUndoActions();
    /** Cycle keyboard focus across the palettes / toolbar fields: parent ->
     *  child (when shown) -> toolbar -> parent. */
    void cycleHierarchyFocus(bool forward);
    /**Lock cluster edits if the post-edit matrix consolidation is still running,
     * releasing them (via consolidationPollTimer) once it finishes.*/
    void maybeLockEditsForConsolidation();
    void pollConsolidationUnlock();

    /**
    * Represents the document on which the application works
    */
    KlustersDoc* doc;

    /** tabsParent groups all the tabs, it is updated eache time a display is added.
    * It is null when there is only one display open. It enables to get the active tab.
    */
    QExtendTabWidget* tabsParent;

    QToolBar* paramBar;

    /**Ordered list of top-level focus zones cycled by Tab/Shift+Tab.
     * Rebuilt whenever the UI changes (panels shown/hidden, toolbar fields change).
     * Each entry is the widget that should receive setFocus() when entering that zone.*/
    QVector<QWidget*> focusZones;
    QToolBar* mActionBar;
    QToolBar* mToolBar;
    QToolBar* mClusterBar;
    QToolBar* mMainToolBar;

    QRecentFileAction* mFileOpenRecent;
    
    //Action and toolbar pointers
    QAction* viewMainToolBar;
    //QActionMenu* viewMenu;
    QAction* newClusterDisplay;
    QAction* newWaveformDisplay;
    QAction* newCrosscorrelationDisplay;
    QAction* newOverViewDisplay;
    QAction* newGroupingAssistantDisplay;
    //time-chunk curation actions (see slotChunkModeToggled)
    QAction* mHierarchicalView = nullptr;   // View: toggle the child (.clc) palette
    QAction* mShowReservedClusters = nullptr;  // View: list the reserved chunk clusters
    QAction* mShowChildPalette = nullptr;      // View: show the child cluster palette
    QAction* mFollowSelectionInMatrices = nullptr;   // View: the matrices centre on the selected parent / child
    QAction* mExportBaseRate = nullptr;              // Actions: a _U session's .clu under its base-rate token
    QString  mReopenUrlAfterClose;                   // reopenCurrentDocument: a reopen waiting for a deferred close
    QString  mReopenReasonAfterClose;
    GuiState mReopenStateAfterClose;                  // ... and the displays and selections it puts back
    QAction* mShowTemplatePalette = nullptr;   // View: show the template palette
    QAction* mMergeParents = nullptr;        // Hierarchy: merge selected parents
    QAction* mPromoteChild = nullptr;       // Hierarchy: promote selected child(ren)
    QAction* mGroupChildren = nullptr;      // Hierarchy: group selected children into a new parent
    QAction* mDissolveParent = nullptr;      // Hierarchy: explode a parent into its children
    QAction* mDropChildNoise = nullptr;     // Hierarchy: drop child(ren) to noise
    QAction* mRepairNesting = nullptr;         // Hierarchy: re-cut children onto the current parents
    QAction* mPromoteToHierarchy = nullptr;    // Hierarchy: flat .clu -> .clu/.clc/.clp triple
    bool     mPromoteAfterSave = false;        // a promotion is waiting for the save it started
    QAction* mMergeOrphanChildren = nullptr;   // Hierarchy: gather a parent's tiny children
    QAction* mMergeOrphanParents = nullptr;    // Hierarchy: gather the tiny parents by template
    QAction* mBreakUpParents = nullptr;        // Hierarchy: send a parent's children to the large parents they match
    QAction* mCompactIds = nullptr;            // Hierarchy: compact both layers' ids
    QAction* mMergeChildren = nullptr;      // Hierarchy: merge children (child layer)
    QAction* mMergeAllChildren = nullptr;   // Hierarchy: flatten every parent to one self child
    QAction* mUndoChildEdit = nullptr;      // Hierarchy: undo last child-layer edit
    QAction* mRedoChildEdit = nullptr;      // Hierarchy: redo last child-layer edit
    QAction* mChunkMode;
    QAction* mNextChunk;
    QAction* mPrevChunk;
    void updateChunkStatus();
    QAction* viewActionBar;
    QAction* viewToolBar;
    QAction* viewParameterBar;
    QAction* viewClusterInfo;
    QAction* timeFrameMode;
    QAction* overlayPresentation;
    QAction* meanPresentation;
    QAction* noScale;
    QAction* scaleByMax;
    QAction* scaleByShouler;
    QAction* shoulderLine;
    QAction* showHideLabels;

    QAction *mRenameActiveDisplay;
    QAction *mCloseActiveDisplay;
    QAction *mNewTraceDisplay;
    QAction *mDeleteArtifact;
    QAction *mDeleteNoisy;
    QAction *mGroupeClusters;
    QAction *mAutoMerge;            // patch 0069 — Auto-Merge action
    QAction *mPurgeSmallClusters;   // move all clusters below N spikes to noise
    QAction *mStripOutliers;        // move >5-sigma feature-space outliers to artifact(0)
    QAction *mStripWaveformOutliers; // split waveform-residual outliers of selected clusters into a new cluster
    QAction *mStripResidualOutliers = nullptr; // gain-free on/off-channel residual strip (dialog)
    QAction *mSplitOffSpurious = nullptr;      // one cluster: its core kept, the spikes that are not it split off
    QAction *mSplitBurstFollowers = nullptr;   // two similar cells: the other's burst followers, split off
    QAction *mSetObliqueBasis;       // pin the oblique projection's template axes (Set Oblique Basis…)
    QAction *mMarkAsTemplate = nullptr;  // toggle the selected cluster(s) as template units (.wtf on save)
    QAction *mGenerateTemplate = nullptr;  // run parent-template now for the selected cluster(s) only
    QAction *mSortClustersBySpikeCount; // renumber clusters by descending spike count
    QAction *mSortClustersByTime;       // renumber clusters by ascending starting-edge time
    QAction *mSortClustersByContamination; // renumber clusters by descending refractory contamination
    QAction *mSortByWaveformNN;         // renumber by nearest-neighbour median-waveform chain
    QAction *mSortByWaveformSpectral;   // renumber by spectral (Fiedler) median-waveform seriation
    QAction *mSortClustersBySnr;         // renumber clusters by descending mean-waveform SNR
    QAction *mSortClustersByAmplitude;   // renumber clusters by descending peak-to-trough amplitude
    QAction *mSortClustersByAmplitudeByChannel; // as above, blocked by peak channel
    QAction *mSortClustersByErrorPval;   // renumber clusters by descending error-matrix affinity
    QAction *mSortByResidualGated;      // residual-matrix sort, gated by spike count
    /** Last spike-count threshold used by slotPurgeSmallClusters (remembered
     *  for the session; the purge dialog is pre-filled with it). */
    int purgeSmallClusterThreshold{10};
    /** The purge behind slotPurgeSmallClusters, for @p n spikes; @p ask: the
     *  confirmation box.  @return the ids purged (parents in the parent view,
     *  the curated parents' children in the child view). */
    QList<int> purgeSmallClusters(int n, bool ask);
    QAction *mUpdateDisplay;
    QAction *mRenumberClusters;
    QAction *mReCluster;
    QAction *mReclusterMedian;
    QAction *mReclusterFiberKit = nullptr;   // Recluster with fiber-kit (a plan on the selection's sub-session)
    /** Recluster > Engine: checkable, exclusive -- the ACTIVE engine Recluster (Shift+R)
     *  runs.  KlustaKwik and fiber-kit are built in; one more per installed `recluster` descriptor
     *  (rebuilt by populatePluginsMenu).  The radial menu's Recluster > Plugin ring shows them, the
     *  checked one with its dot. */
    QMenu*        mReclusterEngineMenu = nullptr;
    QActionGroup* mReclusterEngineGroup = nullptr;
    QAction*      mEngineKlustaKwik = nullptr;
    QAction*      mEngineFiberKit = nullptr;
    QAction*      mEngineManifold = nullptr;   // the refine engine: fiber-kit-manifold (plugin:fiber-kit-manifold)
    QList<QAction*> mEnginePluginActions;
    QAction *mReclusterChannelVar;

    /** One-shot recluster mode requested via a keyboard shortcut (Shift+M /
     *  Shift+C); consumed by the next slotRecluster() that proceeds past the
     *  busy-retry guard, so a retry preserves the request. */
    enum class ReclusterOnce { None, MedianResidual, ChannelVariance, Subsession, AgainstReferences };
    ReclusterOnce reclusterOnce = ReclusterOnce::None;
    /** Recluster Against References: the mixed cluster of the run asked for (the other selected
     *  clusters are its references), and whether the run in flight is one. */
    int  reclusterAgainstMixed = -1;
    bool reclusterAgainstRun = false;
    /** Starts it on the current selection with @p mixed as the mixed cluster (the dialog of
     *  slotReclusterAgainstReferences picks it; the self-test names it).  False, with the reason in
     *  the status bar, when the selection does not allow it. */
    bool startReclusterAgainstReferences(int mixed);
    /** The lines the run's report adds to the Recluster output tab and the status bar. */
    QStringList reclusterAgainstSummary() const;
    /** Writes the summary to the Recluster output tab and the status bar -- at the end of the run,
     *  and once more at the settled point of the post-edit automation if the automatic renumber
     *  gave the new clusters other ids in between. */
    void showReclusterAgainstSummary(bool settled);
    QStringList reclusterAgainstShown;
    bool reclusterAgainstSettlePending = false;
    QAction *mReclusterAgainst = nullptr;    // Recluster > Recluster Against References…
    /** The plugin a Subsession recluster runs (a `recluster` descriptor), with its parameters; unset
     *  (reclusterPluginSet false) = the preferences' fiber-kit command. */
    KlustersPlugin reclusterPlugin;
    QMap<QString, QString> reclusterPluginParams;
    bool reclusterPluginSet = false;
    /** The recluster sub-session's base (dir + name) while a Recluster with fiber-kit runs; empty
     *  otherwise.  Everything `<base>.*` is removed when the run ends (removeReclusterTempFiles /
     *  slotProcessExited). */
    QString reclusterSubsessionBase;
    /** True while a `refine` plugin runs (KlustersPlugin::refines): the recluster is on the child layer,
     *  the selected parents were converted to their children, and the finish path stages the engine's
     *  final .clc as the .clu to integrate (KlustersDoc::stageRefinedChildren). */
    bool reclusterRefine = false;

    QAction *mSplitByKnn;
    QAction *mStripByTemplate = nullptr;   // Recluster: template strip (both scopes)
    QAction *mRealignSpikes;
    QAction *mPartitionByTime = nullptr;   // Actions: cut a cluster into time blocks
    /** PCA-centered batch realignment across every cluster (skipping
     *  noise=0 and artifact=1), using the top 2 channels per cluster.
     *  Runs sequentially in the background and auto-accepts each result
     *  as a pending change (no per-cluster review dialog).  The user can
     *  stop mid-batch with Edit > Cancel Running Job (cancelRunningJob) and
     *  commit (Save) or discard (close without saving) the batch as a
     *  whole.*/
    QAction *mPcaAlignAllClusters;
    QAction *mSyncFeatureSpaces = nullptr;   ///< Spikes > Sync Feature Spaces
    QAction *mSupersampleX2 = nullptr;       ///< Spikes > Super-sample x2 (a super-sampled waveform space; Preferences gate)
    QAction *mSupersampleX4 = nullptr;       ///< Spikes > Super-sample x4
    /** A super-sampled .clu opened while its .spk was missing: the session was opened
     *  through the base space instead and, once the space is rebuilt, saved back under
     *  this url and reopened (applySupersampleMode).  Empty otherwise. */
    QString  mSupersampleReopenUrl;
    QAction *mSortSpikesByTime  = nullptr;   ///< Spikes > Sort Spikes by Time
    QAction *mNextFeatureSpace     = nullptr;   ///< View > Next Feature Space (Ctrl+Tab)
    QAction *mPreviousFeatureSpace = nullptr;   ///< View > Previous Feature Space (Ctrl+Shift+Tab)
    QAction *mLocalPcaSpace        = nullptr;   ///< View > Local PCA of the Selection (Shift+Y)
    QAction *mLocalPcaUp           = nullptr;   ///< View > Local PCA: Up the Tree
    QAction *mLocalPcaDown         = nullptr;   ///< View > Local PCA: Down the Tree
    QAction *mLocalPcaSibling      = nullptr;   ///< View > Local PCA: Next Sibling
    QAction *mMarkCollisions       = nullptr;   ///< Clusters > Mark Collisions
    QAction *mAddResidualSpikes    = nullptr;   ///< Clusters > Add Residual Spikes as Clusters
    QAction *mRebuildExtendedRecords = nullptr; ///< Clusters > Rebuild Residual Spikes' Extended Records
    QAction *mRemoveDuplicateSpikes = nullptr;  ///< Clusters > Remove Duplicate Spikes
    QAction *mResidualWaveforms    = nullptr;   ///< Waveforms > Residual of Collision Rows (checkable)
    QAction *mOnlyCollisions       = nullptr;   ///< View > Show Only Collisions (checkable)
    QLabel  *onlyCollisionsNote    = nullptr;   ///< status bar, while it is on: how many rows are shown
    int      collisionTableSeen    = 0;         ///< KlustersDoc::collisionTableGeneration() the trace views were drawn for
    /** Shows, hides and words the status bar's note for View > Show Only Collisions. */
    void syncOnlyCollisionsNote();
    QAction *mCollisionRowsToChild = nullptr;   ///< Clusters > Collision Rows to a Child
    QAction *mRemoveCollisionMarks = nullptr;   ///< Clusters > Remove Collision Marks
    QAction *mRemoveUnconfirmedMarks = nullptr; ///< Clusters > Remove Collision Marks Not in Every Space
    QAction *mFitCollisionRows = nullptr;       ///< Clusters > Fit Collision Rows Now
    QAction *mDipSplit;
    QAction *mGenerateProbeDrift;
    QAction *mApplyDriftSiblings;
    QAction *mIncreasePointSize;
    QAction *mDecreasePointSize;
    QAction *mNewCluster;
    QAction *mSplitClusters;
    QAction *mMultiLasso;        ///< the multi-lasso tool (checkable, Ctrl+5)
    QAction *mApplyMultiLasso;   ///< Split by Lassos: commit the kept multi-lassos
    QAction *mDeleteArtifactSpikes;
    QAction *mDeleteNoisySpikes;
    QAction *mWatershed;
    QAction *mSelectAllAction;
    QAction *mSelectAllExceptAction;
    QAction *mSaveAction;
    QAction *mSaveAsAction;
    QAction *mSaveAsStageAction = nullptr;
    QAction *mCloseAction;
    QAction *mImportFile;
    QAction *mIncreaseAmplitude;
    QAction *mDecreaseAmplitude;
    QAction *mDecreaseAmplitudeCorrelation;
    QAction *mIncreaseChannelAmplitudes;
    QAction *mDecreaseChannelAmplitudes;
    QAction *mNextSpike;
    QAction *mPreviousSpike;
    QAction *mNextCollision = nullptr;       ///< View > Traces > Next Collision
    QAction *mPreviousCollision = nullptr;   ///< View > Traces > Previous Collision
    QAction *mShowCollisionFits = nullptr;   ///< View > Traces > Show Collision Fits
    void showCollision(bool forward);
    int traceCollisionBuildsSeen = -1;       ///< the collision-row rebuild the trace views were last drawn for
    QAction *mPrintAction;
    QAction *mImmediateSelection;
    QAction *mDelaySelection;
    QAction *mUndo;
    QAction *mIncreaseAmplitudeCorrelation;
    QAction *mQuitAction;
    QAction *mOpenAction;
    QAction *mRedo;
    QAction *mRenumberAndSave;
    /** command id -> the mirrored menu/toolbar QAction, for pushing a rebind back
     *  onto the action's shortcut (input-remapping plan P0c). */
    QHash<QString, QAction*> appActionCommands_;
    QSet<QString> appActionsRebound_;   ///< ids whose QAction carries an override's shortcut (applyInputOverridesToActions)
    QAction *mUpdateErrorMatrix;
    QAction *mNewResidualMatrix;
    QAction *mNewDriftMatrix;
    QAction *mNewTemplateLibrary;
    QAction *mReorderClustersBySimilarity;
    QAction *mPreferenceAction;
    /** Help ▸ Keyboard Shortcuts (bare "H").  A member so registerInputBindings() can
     *  mirror it as the `help.shortcuts` command; Qt still dispatches its Key_H shortcut. */
    QAction *mShortcutsHelp;

    QAction *mViewStatusBar;
    /**Spine box enabling to choose the abscissa dimension*/
    SpinBox* dimensionX;

    /**Spine box enabling to choose the ordinate dimension*/
    SpinBox* dimensionY;

    /**Boolean used to prevent the trigger of the spin box update during initialization.*/
    bool isInit;
    /** True while a nudge is executing OR within the post-nudge suppression
     *  window.  Prevents queued autorepeat KeyPress events from firing
     *  additional nudges after a long (multi-second) nudge loop. */
    bool nudgeInProgress{false};
    /** Timestamp of when the last nudge COMPLETED, used to suppress
     *  autorepeat events that were queued during the nudge loop. */
    QElapsedTimer lastNudgeTimer;

    /**The current number of undo used to enable/disable the the undo action.*/
    int currentNbUndo;

    /**The current number of redo used to enable/disable the the redo action.*/
    int currentNbRedo;

    /**Thread used to save a document as it can take 5 seconds. The thread is used only
    * when using the save menu, on quit if a save is need it the thread is not call.
    */
    SaveThread* saveThread;

    /** While a save runs: swallows user input (SaveInputBlocker), shows a wait
     *  cursor and, after a moment, a "Saving…" dialog. */
    SaveInputBlocker* mSaveBlocker = nullptr;
    QPointer<QProgressDialog> mSaveProgress;
    bool mSaveLocked = false;
    /** Ticks of collisionRowsTimer in a row with nothing running (the idle rebuild waits for three). */
    int collisionRowsQuietTicks = 0;
    /** Fitted on demand: the status bar has said that the rows are no longer fitted (once per fit). */
    bool collisionRowsDeferredSaid = false;
    /** Whether the lock was still on when the document's work after the last save ended. */
    bool mLockedThroughSave = false;

    /**Amount of time used when looking for the spikes when the presentation mode is time frame.
    * This amount is in second and the default is 30.
    */
    long timeWindow;

    /**Starting time when looking for the spikes when the presentation mode is time frame.
    * This amount is in second and the default is 0.
    */
    long startTime;

    /**Spine box enabling to choose the start time used to display the waveforms while
    * in time frame mode.
    */
    SpinBox* start;

    /**Small box where the user can enter the width of the time frame to use
    * to display the waveforms while in time frame mode.*/
    QLineEdit* duration;

    class Validator;
    friend class Validator;

    /**
    * Represents a validator for the duration lineEdit which fix any bad entry
    * by setting the last correct value.
    */
    class Validator: public QIntValidator{

    public:
        explicit Validator(QObject* parent):QIntValidator(parent){
            klusters = dynamic_cast<KlustersApp*>(parent);
        }
        Validator(int minimum,int maximum,QObject* parent):
            QIntValidator(minimum,maximum,parent){
            klusters = dynamic_cast<KlustersApp*>(parent);
        }
        ~Validator(){}
        void fixup (QString& input) const{
            input = QString::fromLatin1("%1").arg(klusters->timeWindow);
        }
    private:
        KlustersApp* klusters;
    };
    
    /**A validator for the time frame to use to display the waveforms while
    * in time frame mode (@see duration). The limits are zero and the maximun of time for the current document.
    */
    Validator validator;

    QLabel* featureXLabel;
    QLabel* durationLabel;
    QLabel* startLabel;

    /**Spine box enabling to choose the number of spikes to display in
    * the waveform view, if any, while that view is in sample mode.
    */
    SpinBox* spikesTodisplay;

    /**The step used to increase or decrease the number of spikes to display
    * in the waveform view, if any, while that view is in sample mode. The default
    * is 20;
    */
    long spikesTodisplayStep;
    
    QLabel* spikesTodisplayLabel;
    
    static const QString INITIAL_WAVEFORM_TIME_WINDOW;
    static const long DEFAULT_NB_SPIKES_DISPLAYED;
    /**The size of half the time frame for the correlations has to be k*bineSize,
    * as the total number of bins = 2*halfbins + 1 (halfBins.5 for each half time frame).
    */
    static const QString INITIAL_CORRELOGRAMS_HALF_TIME_FRAME;
    static const QString DEFAULT_BIN_SIZE;

    /**Length of the recording in milliseconds.*/
    long maximumTime;
    
    /**Spin box with half the time frame used to compute the correlograms (ms).
    * It steps by the bin size, so every step stays on a time frame of
    * (2k + 1) bins; a typed value is snapped to the nearest one.*/
    SpinBox* correlogramsHalfDuration;

    /**Small box where the user can enter the size of the bins to use
    * to compute the correlograms.*/
    QLineEdit* binSizeBox;

    /**Time frame to use to compute the correlograms.*/
    int correlogramTimeFrame;
    
    /**Size of the bins to use to compute the correlograms.*/
    int binSize;

    QLabel* correlogramsHalfDurationLabel;
    QLabel* binSizeLabel;

    class BinSizeValidator;
    friend class BinSizeValidator;

    /**
    * Represents a validator for the binSize lineEdit which fix any bad entry
    * by setting the last correct value and update the correlogramsHalfDuration
    * to ensure the relation correlogramsTimeFrame = (2k + 1) * binSize.
    */
    class BinSizeValidator: public QIntValidator{

    public:
        explicit BinSizeValidator(QObject* parent):QIntValidator(parent){
            klusters = dynamic_cast<KlustersApp*>(parent);
        }
        BinSizeValidator(int minimum,int maximum,QObject* parent):
            QIntValidator(minimum,maximum,parent){
            klusters = dynamic_cast<KlustersApp*>(parent);
        }
        ~BinSizeValidator(){}
        void fixup (QString& input) const{
            //If the state determine in validate was invalid, fix by setting back the last correct value.
            input = QString::fromLatin1("%1").arg(klusters->binSize);
        }
        // Deliberately a plain range check with no side effects.  This used to
        // divide by the number being typed and rewrite the Duration box from
        // inside validate(), which Qt calls on EVERY keystroke -- so a partial
        // entry ("1" on the way to "15") snapped the Duration to fit a bin size
        // the user had not finished typing, and the boxes fought back as you
        // typed.  The (2k+1)*binSize relation is now applied once, on
        // returnPressed, in KlustersApp::slotUpdateBinSize(), which mirrors what
        // slotUpdateCorrelogramsHalfDuration() already did for the other box.
        QValidator::State validate(QString &input,int& pos) const{
            return QIntValidator::validate(input,pos);
        }
    private:
        KlustersApp* klusters;
    };

    /**A validator for the bin size of the correlations.
    * The range is between 0-1 and the maximun of time for the current document in milliseconds.
    */
    BinSizeValidator binSizeValidator;

    /**Shows @p halfMs in the correlogram Duration box without running
    * slotUpdateCorrelogramsHalfDuration(), and keeps its step at the bin size.*/
    void showCorrelogramsHalfDuration(int halfMs);

    /**Settings dialog.*/
    PrefDialog* prefDialog;

    /**Time interval between 2 lines drawn in the cluster views when the time dimension is selected.*/
    int displayTimeInterval;
    
    /**Initial gain used to display the waveforms in the waveform views.*/
    int waveformsGain;

    /**Position of the channels in the waveform views.*/
    QList<int> channelPositions;

    /**Background color for the views.*/
    QColor backgroundColor;

    /**Widget launching external process and displaying its output.*/
    ProcessWidget* processWidget;

    /** A recluster's output while its tab is held back (Preferences ▸
     *  Reclustering ▸ Suppress the Recluster output tab); null once the tab
     *  opens.  A QPointer, so deleting processWidget anywhere clears it. */
    QPointer<ProcessWidget> heldReclusterOutput;

    /** A recluster failed: opens its held-back output tab, so the program's log
     *  can be read.  Does nothing when the tab was not held back. */
    void showHeldReclusterOutput();

    /** Removes the current recluster's temporary files (feature file, the
     *  program's cluster file, staged YAML) when it ends before its result is
     *  read: the feature file cannot be written, the program cannot start, or
     *  it fails. */
    void removeReclusterTempFiles();

    /**True if the external process has exited, false otherwise.*/
    bool processFinished;

    /**True if all the outputs of the external process have been printed, false otherwise.*/
    bool processOutputsFinished;

    /**Timer used to poll for process completion when slotRecluster is invoked while
     * a recluster is already in progress.  Using a stoppable QTimer (rather than
     * repeated QTimer::singleShot) lets us cancel all pending retries the moment
     * the process finishes, preventing stale timer firings from re-launching KlustaKwik.*/
    QTimer* reclusterRetryTimer;

    /**List of the clusters to recluster.*/
    QList<int> clustersToRecluster;

    /**List of the clusters created by the reclustering.*/
    QList<int> clustersFromReclustering;

    /**Path to the reclustering executable.*/
    QString reclusteringExecutable;

    /**Arguments for the reclustering executable.*/
    QString reclusteringArgs;

    /**Path to the realignment executable (currently unused — realignment is internal).*/
    QString realignExecutable;

    /**Arguments for the realignment executable (currently unused).*/
    QString realignArgs;

    /**Assemble the realign args string from the structured preferences
       (threshold / iterations / maxshift) plus the saved post-alignment mode.
       The mode token is gated by the Realign top-ch spinbox: when top-ch > 0
       the top-channel restriction is emitted and the saved PCA/RMS mode is
       suppressed (default plain xcorr), since neither post-pass honours the
       top-channel mask.*/
    QString buildRealignArgs();
    /**The realign args of the noise (0) and artifact (1) clusters, with the preference
       "Also align the noise and artifact clusters" on: each spike on its own peak on its
       own largest channels (--align-peak --topchannels N), within the saved maximum shift.*/
    QString buildRealignNoiseArgs() const;

    /**Scatter plot marker size in pixels — kept in sync with configuration.*/
    int markerSize;

    /**Selection polygon line width in pixels — kept in sync with configuration.*/
    int selectionLineWidth;

    /**Name of the reclustering fet file.*/
    QString reclusteringFetFileName;

    /**True if the process has been killed through Klusters.*/
    bool processKilled;

    // ── Realign worker state ─────────────────────────────────────────────────
    /**Worker object that runs realignSpikes() off the GUI thread.*/
    QObject*  realignWorker;   // RealignWorker* — stored as QObject* to avoid
                               // including realignworker.h in this header.
    /**The thread on which realignWorker runs.*/
    QThread*  realignThread;

    // ── Realign via SerialJobQueue ───────────────────────────────────────────
    /**Serialised lane for the single-cluster realign path (the only path now;
     * the legacy direct worker spin-up has been removed).  Created lazily on
     * first use.  Holding the lane for the whole realign serialises any
     * follow-on renumber/matrix work after it, which is what the merge race
     * needed.*/
    SerialJobQueue* realignQueue;
    /**Run the single-cluster realignment as a RealignJob on realignQueue, with
     * applyRealignResult as the finished callback; the job owns the worker/
     * thread lifecycle (incl. teardown).*/
    void enqueueRealignJob(int clusterId, const QString& args);
    /**True while a realignment job is running.*/
    bool realignRunning;
    bool realignFollowsEdit = false;   ///< the realign job queued is the automatic one after a merge: one undo step with it
    /**The cluster ID currently being realigned (valid while realignRunning).*/
    int realignClusterId;
    /** The single-cluster realign was started on an ATOM (the child view was showing
     *  it): its completion lands back in the child palette, on that child, under its
     *  parent (realignTargetParent) -- not in the parent palette on whichever parent
     *  carries the child's number. */
    bool realignTargetIsChild = false;
    int  realignTargetParent  = -1;

    // ── PCA-center batch state ───────────────────────────────────────────────
    /**True while slotPcaAlignAllClusters is iterating the cluster list.
     * The batch worker auto-accepts each result; per-cluster progress is
     * reported via slotRealignClusterDone and finalised in
     * slotRealignBatchFinished.*/
    bool realignBatchActive;
    /**When a batch was launched by the post-edit auto-realign (startPostOpRealign),
     * the batch-finish handler runs the renumber + matrix recompute that the inline
     * path would otherwise do.  realignPostOpSetChanged carries the clusterSetChanged
     * flag through to that step.*/
    bool realignPostOpRenumberMatrix = false;

    /**True while a post-edit matrix consolidation is running and cluster edits
     * are locked (see maybeLockEditsForConsolidation).*/
    bool editConsolidationLock = false;
    /**Polls the error-matrix compute so the edit lock is released as soon as the
     * consolidation finishes.  A poll is robust to superseded / no-view computes
     * that never emit matrixUpdated(), which a signal-driven lock would miss.*/
    QTimer* consolidationPollTimer = nullptr;
    bool realignPostOpSetChanged = false;
    /**Total number of clusters scheduled at batch start — used to render
     * the "(i/N)" progress prefix in the output tab.*/
    int realignBatchTotal;
    /**Number of clusters whose realignment has completed successfully
     * and been auto-accepted so far in this batch.*/
    int realignBatchAccepted;
    /**Number of clusters whose worker returned ok=false this batch.*/
    int realignBatchFailed;
    /**Sum of nShifted across all clusters processed in this batch.*/
    int realignBatchShiftedTotal;
    /**Cluster IDs accepted during the current batch whose view refresh
     * (cache invalidation + forceClusterRefresh) has been deferred to batch
     * end.  Per-cluster refresh emits spikesAddedToCluster, which puts every
     * shown sub-view into REDRAW mode and launches waveform/correlogram
     * threads against the (131 GB) .spk.pending — doing that once per cluster
     * dominated the inter-cluster gap, so it is batched and flushed once when
     * the run finishes (or aborts) via flushRealignBatchRefresh().*/
    QList<int> realignBatchTouched;
    /**Fixed args string used for every worker invocation in the current
     * batch (built from realignArgs with --topchannels and --pca-refine
     * normalised).*/
    QString realignBatchArgs;
    /**Status-bar progress bar shown for the duration of a batch.  Lazily
     * created on first batch start (added as a permanent widget so it
     * stays visible regardless of which tab is active) and hidden on
     * batch completion or abort.  Kept across batches to avoid widget
     * churn — only the visibility and range/value are toggled.*/
    QProgressBar* realignProgressBar;

    /** Status-bar progress bar for the waveform cluster sorts (the median-read
     *  and distance phases inside computeWaveformDistances).  Created on
     *  first use as a permanent widget so it survives tab changes, and hidden
     *  when the sort finishes; mirrors realignProgressBar's lifecycle. */
    QProgressBar* sortProgressBar;

    /**Show the shared status-bar progress bar with @p format (a QProgressBar
     * format string, so it should contain %p%) and pump events once so it paints.
     *
     * The three of these exist because more than one long operation needs the
     * bar, and a second copy of the lazy-construct/show/hide dance would be a
     * second chance to leave it stranded on screen.
     *
     * Events are pumped with user input EXCLUDED: the bar repaints, but the user
     * cannot re-enter the operation that is already running.*/
    /**Common prologue for the metric sorts: verify @p action is live and a
     * document and display exist, then collect the non-noise clusters (id >= 2).
     * Reports and returns an EMPTY list when the sort should not proceed, so the
     * caller's whole guard is `if (clusters.isEmpty()) return;`.
     *
     * @p sortName is the human name used in every message ("spike count", "SNR"),
     * so the wording of one sort cannot drift from another's.
     *
     * This exists because the skeleton was copied per sort and the copies had
     * already drifted -- see the two single-linkage implementations that diverged
     * by an entire order of complexity, and the three amplitude/SNR accessors that
     * shared one bug.*/
    QList<int> clustersToSort(const QAction* action, const QString& sortName);

    /**Common epilogue: hand @p order to the doc layer, which owns the undo, log,
     * palette and view bookkeeping, and report the outcome.  @p detail is the
     * parenthetical ("largest first").  Under a CHILD scope the order names
     * children, and they exchange their ids instead (applyChildSort).*/
    void applySortedOrder(const QList<int>& order, const QString& sortName,
                          const QString& detail);

    /**The layer a sort's metric must read: the scoped ATOM layer while the
     * curation matrices are child-scoped, else the parent layer outright.
     * NOT data() -- data() follows the child SELECTION, which is neither of
     * those facts: with a child selected but the scope off it is the child
     * layer under a parent sort, and with the scope on but nothing selected
     * it is the parent layer under a child sort.  Both misroutes put one
     * layer's numerals into the other's tables, the id-collision family. */
    Data& sortMetricData() const;

    /**Child-scope application of a sort: the children @p orderedIds exchange
     * their ids so that the ids read in that order (one undo step, one log
     * entry: KlustersDoc::sortChildrenByExchange), and the outcome is said.*/
    void applyChildSort(const QList<int>& orderedIds, const QString& sortName, const QString& detail);

    void beginSortProgress(const QString& format);
    /** Nesting depth for the shared progress bar.  Both long operations that use
     *  it pump the event loop, and that pump can deliver a posted event which
     *  starts the other one (a matrix landing mid-sort reaches
     *  slotRefreshMergeRecommendations and so ensureClusterTemplates).  Without a
     *  depth count the inner operation's endSortProgress() would hide the bar
     *  while the outer one was still running, and the outer would then drive a
     *  bar nobody can see.  The outermost caller owns it. */
    int sortProgressDepth = 0;
    /**Set the bar to @p percent (clamped to 0..100) and pump events.  A no-op if
     * beginSortProgress() was not called.*/
    void updateSortProgress(int percent);
    /**Hide the bar.  Safe to call when it was never shown.*/
    void endSortProgress();

    /**Set up the realign output tab, lock the UI, and launch the realignment
     * worker for a single @p clusterId using the current saved settings
     * (buildRealignArgs()).  No dialog is shown.  Used by slotRealignSpikes
     * and by the auto-align-after-merge path.  Caller must ensure doc is
     * open and no realignment is already running.*/
    void startRealignForCluster(int clusterId, std::vector<int64_t> partRows = {});
    /** What the automatic realign does with @p clusters under the size limit
     *  (Preferences > Realignment: a cluster of that many spikes or more is left alone;
     *  one a merge just gave has the smaller clusters' spikes aligned to the largest). */
    struct AutoRealignPlan {
        QList<int> clusters;                              ///< to realign
        QHash<int, std::vector<int64_t>> parts;           ///< of them: only these rows, aligned to the cluster's others
        QList<int> left;                                  ///< left alone for their size
    };
    /** The plan for @p clusters.  Takes the merges the document noted since the last
     *  call (KlustersDoc::takeMergeParts), so call it once per edit, whether or not a
     *  realign follows.  @p announce: say in the status bar and the log which clusters
     *  are left alone. */
    AutoRealignPlan planAutoRealign(const QList<int>& clusters, bool announce);
    /// Run the configured post-merge automation (renumber clusters and/or
    /// recompute matrices) once a merge operation has completed.  No-op unless
    /// the corresponding Preferences > Refinement options are enabled.
    /// Thin wrapper over autoPostClusterEdit(true) — a merge always changes the
    /// cluster set.
    void autoPostMerge();

    /// Generalised post-edit automation, shared by merge and the other
    /// cluster-editing operations.  Renumber runs only when @p clusterSetChanged
    /// (a cluster was added or removed) AND auto-renumber is enabled; the matrix
    /// recompute runs whenever auto-update-matrices is enabled.  Order is
    /// renumber → matrix so the matrices recompute against the final ids.
    void autoPostClusterEdit(bool clusterSetChanged);

    /// The automatic realign of CHILDREN after a child-layer split or recluster: the
    /// children the edit produced (KlustersDoc::takeModifiedChildren), one
    /// single-cluster realign after the other on the realign lane -- the batch worker
    /// is parent-keyed.  Returns false when nothing was started.  When the last one is
    /// done the children are selected again and autoPostClusterEdit runs its
    /// no-realign tail (matrices).
    bool startChildPostOpRealign(const QList<int>& children, bool setChanged);
    void childRealignNext();
    QList<int> childRealignQueue_;          ///< children still to realign
    QList<int> childRealignLanding_;        ///< all of them, selected again at the end
    bool childRealignActive_ = false;       ///< the chain is running: autoPostClusterEdit waits for its end
    bool childRealignSetChanged_ = false;   ///< the edit's clusterSetChanged, for that tail

    /// Coalesced, deferred entry point for autoPostClusterEdit, connected to the
    /// document's forward cluster-mutation signals.  Defers to the next
    /// event-loop turn (so the triggering mutation completes first — never
    /// re-entrant) and collapses multiple signals from one operation into a
    /// single run.  @p clusterSetChanged is OR-accumulated across the coalesced
    /// signals.
    void scheduleAutoPostClusterEdit(bool clusterSetChanged);
    bool autoPostEditPending    = false;
    bool autoPostEditSetChanged = false;

    /// Coalesced, deferred entry point for slotRefreshMergeRecommendations().
    ///
    /// The refresh is reachable several times over for ONE user action: an edit
    /// emits hierarchyChanged, and then the error and residual matrices each land
    /// their recomputed result and emit matrixUpdated -- three refreshes for one
    /// merge.  Selection is worse: slotUpdateShownClusters() refreshes on every
    /// change, so holding an arrow key down in the palette fires one per
    /// keystroke.  Each refresh costs an O(clusters^2) error-gate sweep on this
    /// thread (~0.5 s at 8736 clusters), so the duplicates are the difference
    /// between a hitch and a stall.
    ///
    /// Collapsing them to one run per event-loop turn is safe because the refresh
    /// is a pure READER -- it recomputes the panel from whatever the current state
    /// is -- so a coalesced run produces exactly what the last of the collapsed
    /// runs would have.  Mirrors scheduleAutoPostClusterEdit above.
    void scheduleRefreshMergeRecommendations();
    bool refreshRecommendPending = false;

    /**Start ONE worker that processes the whole @p clusterIds list back-to-back
     * in a single thread (RealignWorker batch mode), wired to
     * slotRealignClusterDone (progress) and slotRealignBatchFinished (finalise).
     * Replaces the per-cluster startRealignWorker loop for Clusters > Realign
     * so the ~450ms/cluster orchestration round-trip is paid once.*/
    void startRealignBatchWorker(const QList<int>& clusterIds,
                                 const QString& launchArgs,
                                 const QString& noiseArgs = QString());

    /**Launch a batch realign of the parent parents an edit just created/modified
     * (drained from KlustersDoc::takeModifiedParents), locking the change-initiating
     * actions and showing the progress bar.  Sets realignPostOpRenumberMatrix so the
     * batch-finish handler runs renumber + matrix.  Mirrors the Align-All launch but
     * scoped to the given parents and with no confirm dialog.*/
    void startPostOpRealign(const QList<int>& parents, bool setChanged,
                            QHash<int, std::vector<int64_t>> parts = {});

    /**Apply the doc's pending post-edit parent selection (KlustersDoc::
     * takePendingParentSelection): switch to parent scope and select/focus the
     * produced parents.  Called as the LAST step of the post-edit flow -- after the
     * async realign + renumber -- so it is authoritative regardless of what the
     * realign/refresh/tab-switch left selected.  No-op when nothing is pending
     * (e.g. child-only ops, which select via hierarchyChildrenCreated instead).*/
    void applyPendingParentSelection();

    /**Flush the deferred view refresh accumulated in realignBatchTouched:
     * invalidate the waveform/correlogram caches for every touched cluster,
     * then force one refresh pass.  Called once when a Clusters > Realign
     * batch finishes or is aborted, instead of per cluster.*/
    void flushRealignBatchRefresh();

    /**True if a Error Martix exists, false otherwise.*/
    bool errorMatrixExists;
    bool templateMatrixExists;

    /** Tracks which similarity matrix the user most recently interacted
     *  with (either created or clicked).  Used to disambiguate the
     *  Shift+S reorder when both error and template matrices coexist.
     *  Updated by ERROR_MATRIX/TEMPLATE_MATRIX cases in setConnections,
     *  plus slotErrorMatrixInteracted / slotTemplateMatrixInteracted
     *  (which receive viewInteracted signals on every matrix click). */
    enum class MatrixKind { NONE, ERROR_MATRIX_KIND, TEMPLATE_MATRIX_KIND, RESIDUAL_MATRIX_KIND };
    MatrixKind lastMatrixUsed = MatrixKind::NONE;

    /**The path of the currently open document.*/
    QString filePath;

    bool useWhiteColorDuringPrinting;
    bool autoSelectFeatures;  ///< mirrors Configuration setting
    int  autoSelectNFeatures; ///< number of top-variance features to use


    QAction *featureXLabelAction;
    QAction *dimensionXAction;
    QAction *dimensionYAction;
    QLabel  *autoNFeaturesLabel;
    SpinBox *autoNFeaturesSpinBox;
    QAction *autoNFeaturesLabelAction;
    QAction *autoNFeaturesSpinBoxAction;
    QCheckBox *autoNFeaturesTimeCheckBox;        ///< include timestamp as a recluster feature
    QAction   *autoNFeaturesTimeCheckBoxAction;

    QLabel  *realignTopChanLabel;
    SpinBox *realignTopChanSpinBox;
    QAction *realignTopChanLabelAction;
    QAction *realignTopChanSpinBoxAction;

    QAction *nudgeMinusAction;  ///< shift timestamps −1 sample
    QAction *nudgePlusAction;   ///< shift timestamps +1 sample

    QComboBox *featureSpaceCombo = nullptr;          ///< loaded method space (far right)
    QLabel    *featureSpaceLabel = nullptr;
    QAction   *featureSpaceSpacerAction = nullptr;   ///< expanding spacer pushing it right
    QAction   *featureSpaceLabelAction = nullptr;
    QAction   *featureSpaceComboAction = nullptr;
    /** What the state machine last asked of each action applyFeatureSpaceLocks
     *  controls, so leaving a borrowed space restores it exactly (tracked via
     *  QAction::changed, ignoring the lock's own setEnabled calls). */
    QHash<QAction*, bool> featureSpaceDesiredEnabled;
    bool featureSpaceTracking = false;   ///< changed() connections made
    bool featureSpaceLocking  = false;   ///< inside applyFeatureSpaceLocks

    // ── The edit lock: nothing edits the clustering while a job runs ──────────
    /** A job is running that owns the clustering until it ends: a recluster or
     *  drift program, a plugin, a realign in any of its lanes (worker thread,
     *  batch, queue), a nudge, a save.  @p why: what to tell the curator. */
    bool editingBlocked(QString* why = nullptr) const;
    /** For the top of an editing slot: true, with @p what and the job named in
     *  the status bar, when editingBlocked().  The lock disables the actions; this
     *  is for what is reached otherwise, and for the instant before the lock. */
    bool refuseWhileBlocked(const QString& what);
    /** Close, Open and Quit: true, with a message, while a realign runs in any
     *  lane.  Its worker thread holds the document; they waited for a save and
     *  asked about a recluster, and closed under a realign. */
    bool realignLaneBusy(const QString& what);
    /** Engage or release the lock to match editingBlocked().  Engaged, every
     *  editing action is disabled and stays so whatever re-enables it (the state
     *  machine, the undo counts, the selection); released, each returns to what
     *  was last asked of it.  Called after every state change, where a job flag
     *  is raised, and by a timer, which is what sees a job END. */
    void refreshEditLock();
    void collectEditLockActions();

    // ── The command table (klusters_commands.cpp, commandspec.h) ──────────────
    /** Every menu command, described once: id, registry category, text, key, tips,
     *  initial state, slot, and whether it edits. */
    QList<CommandSpec> commandTable();
    /** Adds the command @p id of the table to @p menu: the action with its text, key,
     *  tips and state, connected to its slot.  createMenus() is a list of these. */
    QAction* addCommand(QMenu* menu, const char* id);
    QHash<QString, CommandSpec> commandSpecs;      ///< the table, by id
    QStringList                 commandOrder;      ///< the ids in table order
    QHash<QString, QAction*>    commandActions;    ///< the actions addCommand made, by id
    /** Edit > Cancel Running Job, and its button in the status bar (shown only
     *  while there is something to cancel).  A recluster, drift or plugin
     *  program is stopped and its result discarded; a realign of several
     *  clusters stops after the cluster in progress (one cluster's realign
     *  writes its rows in place and is not interrupted); a save and a nudge are
     *  not cancellable. */
    bool cancellableJobRuns(QString* what = nullptr) const;
    void cancelRunningJob();
    QAction*     mCancelJob = nullptr;
    QToolButton* cancelJobButton = nullptr;
    bool         mPluginCancelled = false;      ///< the plugin was stopped by Cancel: no failure box
    QList<QAction*>       editLockActions;
    QHash<QAction*, bool> editLockDesired;      ///< what was last asked of each, lock aside
    bool    editLockEngaged  = false;
    bool    editLockApplying = false;           ///< inside the lock's own setEnabled calls
    QTimer* editLockTimer    = nullptr;
    QAction *startLabelAction;
    QAction *startAction;
    QAction *durationLabelAction;
    QAction *durationAction;
    QAction *spikesTodisplayLabelAction;
    QAction *spikesTodisplayAction;
    QAction *binSizeLabelAction;
    QAction *binSizeBoxAction;
    QAction *correlogramsHalfDurationLabelAction;
    QAction *correlogramsHalfDurationAction;


};

#endif // KCLUSTERS_H
