/***************************************************************************
                          custerview.h  -  description
                             -------------------
    begin                : Thu Aug 21 2003
    copyright            : (C) 2003 by
    email                :
 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef CLUSTERVIEW_H
#define CLUSTERVIEW_H

// include files for QT
#include <QPainter>
#include <QStyle>
#include <QPixmap>
#include <QPolygon>
#include <QTimer>
#include <QRegion>
#include <QList>
#include <atomic>
#include <memory>
#include <vector>
#include <map>
#include <set>

#include "matrixtemplatecols.h"   // MatrixTemplateCol — marked-node template columns
#include <QImage>


#include <QResizeEvent>
#include <QMouseEvent>
#include <QEvent>

//include files for the application
#include "zoomwindow.h"
#include "viewwidget.h"
#include "types.h"

#include "neurosuite/core/projectionscope.hpp"   // temporally-restricted projection scope
#include "templatelineagestore.h"                 // manual-lineage overlay model (plan §11)


class KlustersDoc;
class KlustersView;
class QCursor;
namespace input { class BindingRegistry; }   // registerInput (input-remapping plan P0d-4)

/**
  * View displaying spikes in the PCA feature space.
  * Through this view the user can act upon the clusters by selecting spikes.
  * All modification request is sent to the KlustersDoc object and the view
  * is automatically updated via KlustersView when the clusters have been changed.
  *@author Lynn Hazan
  */

class ClusterView : public ViewWidget  {
    Q_OBJECT

public:
    ClusterView(KlustersDoc& klustersDoc, KlustersView& klustersView, const QColor &backgroundColor, int timeInterval, QStatusBar* statusBarWidget, QWidget* parent=nullptr, const char* name=nullptr,
                int minSize = 50, int maxSize = 4000,
                int windowTopLeft = -500, int windowBottomRight = 1001, int border = 0);
    ~ClusterView();

    /** Toggles the t-SNE alternate presentation of the selected clusters
     *  (cancels instead while a computation is in flight).  Public because
     *  the application-wide key filter owns the F key: view-local handlers
     *  are unreachable from palette focus, which is where focus lives after
     *  almost every operation. */
    void toggleTsnePresentation();

    /** Toggles the OBLIQUE (non-orthogonal dual-basis) alternate presentation of
     *  the selected clusters -- a direct linear projection onto the per-cluster
     *  template axes, for characterising near-collinear pairs (e.g. coupled
     *  interneurons) with explicit per-cell coordinates.  Shares the embedding
     *  display + lasso with the t-SNE presentation but is computed synchronously
     *  (no worker, no perplexity).  Public for the same reason as the others:
     *  the Shift+O key is dispatched by the application filter. */
    void toggleObliquePresentation();

    /** Pins @p ids as the oblique basis (the template axes): a later
     *  toggleObliquePresentation() then projects the current SELECTION onto these
     *  fixed axes instead of onto the selection itself, so a third cluster can be
     *  examined against a chosen pair.  @p ids must be >= 2 existing parent
     *  clusters that own spikes (artifact/noise 0,1 rejected); an EMPTY list
     *  clears the pin and restores the default (basis == selection).  The pin
     *  persists across view toggles until re-set, cleared, or invalidated by a
     *  later edit.  Returns false with *message set on a bad id, true with a
     *  confirming *message otherwise.  Public for the same reason as the toggle:
     *  it is driven from the Split menu (Set Oblique Basis…). */
    bool setObliqueBasis(const QList<int>& ids, QString* message);
    /** The currently pinned oblique basis (empty when none), so the dialog can
     *  pre-fill it. */
    QList<int> obliqueBasisClusters() const { return obliqueBasis; }

    /** Recompute the temporally-restricted projection scope from the pinned
     *  oblique basis (each basis cluster -> its template class via .tcl
     *  provenance -> the union of that class's .wti drift windows), converted to
     *  recording-unit time.  Called when the basis changes; also safe to call to
     *  refresh after a preferences change.  No-op bookkeeping when nothing pins. */
    void refreshProjectionScope();

    /** The rows the views show have changed (Data::setShownRows): the whole scatter is drawn
     *  again -- a spike that is no longer shown has to go, which a per-cluster update leaves. */
    void shownRowsChanged() { invalidate(REDRAW); update(); }
    /** Highlight template class @p col's .eap members in the feature views (reads
     *  the stage .eap for that column); @p col < 0 clears the highlight.  Pushed in
     *  by KlustersApp on behalf of the template-library view's class selection. */
    void setHighlightClass(int col);

    /** A closed create-mode embedding lasso defers its cut and shows the residual
     *  preview in the waveform view; these commit (Enter) or discard (Esc) it.
     *  Public because the confirm keys are dispatched by the application filter. */
    bool hasPendingLasso() const { return pendingLasso_; }
    /** The feature rows captured by the pending lasso (1-based .spk record ids),
     *  as a plain int list — consumed by the decollide-against-basis commit. */
    QList<int> pendingRows() const {
        QList<int> r; r.reserve(pendingRows_.size());
        for (dataType x : pendingRows_) r.append(static_cast<int>(x));
        return r;
    }
    void confirmPendingLasso();
    void cancelPendingLasso();

    // ── Multi-lasso (the MULTI_LASSO tool) ───────────────────────────────────────
    // Closing a lasso in this tool does not cut anything: the lasso is kept, as the
    // set of spikes it enclosed (resolved when it closed, so a later zoom, pan,
    // projection change or switch between the scatter and the embedding does not
    // change what it caught), and drawn while the view shows the space it was drawn
    // in.  applyMultiLasso() then splits by overlap: every distinct combination of
    // lassos a spike falls in becomes one new cluster -- two overlapping lassos A and
    // B give A only, B only and A and B.  Spikes in no lasso stay where they are.
    // Public because the keys and the toolbar button are dispatched by the application.
    bool hasMultiLassos() const { return !multiLassos_.isEmpty(); }
    int  multiLassoCount() const { return multiLassos_.size(); }
    /** The number of clusters applyMultiLasso() would create. */
    int  multiLassoRegionCount() const;
    void applyMultiLasso();
    void clearMultiLassos();
    void removeLastMultiLasso();
    /** Keeps a lasso given as the spikes it encloses (1-based feature rows), with no
     *  outline: the headless self-test's way to drive applyMultiLasso. */
    void keepMultiLassoRows(const QSet<dataType>& rows);

    /** Toggles autoscale-to-visible-clusters.  Public for the same reason:
     *  the A key is dispatched by the application filter. */
    void toggleAutoscale();

    /** Toggle the manual-lineage overlay (Shift+E, dispatched by the app key
     *  filter like Shift+O).  When on, the open group+stage's `.wtl` forest + the
     *  session drift partition are drawn over the feature scatter: one node per
     *  median at its spikes' centroid in the CURRENT projection, child +
     *  drift-trajectory edges, and — when X is the time dimension — the region
     *  boundaries as vertical lines.  Read-only in this cut (plan §11.1); the
     *  Shift+E edit mode and direct manipulation are §11.3. */
    void toggleLineageOverlay();
    bool lineageOverlayActive() const { return lineageOverlay_; }

    /** Toggles the point-density heatmap drawn over the points (Shift+H) -- in the
     *  feature scatter and in the oblique / t-SNE embeddings alike.  Public because
     *  the key is dispatched by the application filter. */
    void toggleDensityOverlay();
    bool densityOverlayActive() const { return densityOverlay_; }

    /** Hover tracking (Shift+V, on by default): the spike drawn nearest the cursor --
     *  in the feature scatter or in the oblique / t-SNE embedding -- is ringed here and
     *  its waveform drawn over the waveform views in a colour that contrasts with its
     *  cluster's.  Only a spike within hoverRadiusPx of the cursor counts, and nothing
     *  is tracked while a button is held (a lasso or a pan in progress). */
    void toggleHoverSpike();
    /** The tracking on or off, as the preference sets it for every view. */
    void setHoverSpikeActive(bool on);
    bool hoverSpikeActive() const { return hoverSpike_; }
    /** The tracked spike's 0-based .spk index, -1 when there is none. */
    long hoveredSpike() const { return hoverRow0_; }
    /** The cluster the tracked spike is drawn in (the active layer's id), -1 when none. */
    int hoveredCluster() const { return hoverCluster_; }
    /** Track the spike nearest the viewport point @p vp, as a mouse move there does. */
    void hoverAt(const QPoint& vp);
    /** Drop the tracked spike (the cursor left, or the points it was found among changed). */
    void clearHoverSpike();
    /** Where the spike with 0-based .spk index @p row0 is drawn in the current
     *  presentation.  False when it is not among the shown points. */
    bool spikeViewportPos(long row0, QPoint& px);
    static constexpr int hoverRadiusPx = 32;

    // ── Input-binding seam (input-remapping plan P0d-4) ──────────────────────
    /** Register ClusterView's resolver-dispatched mouse GESTURES into the one app-wide
     *  registry (called once from KlustersApp::registerInputBindings).  The press
     *  trigger is bound here; the drag/commit body stays in the mouse handlers — the
     *  plan's "seam". */
    static void registerInput(input::BindingRegistry& reg);
    /** True when a plain Left press should BEGIN the overlay node-mark / lasso gesture
     *  (lineage overlay on, ZOOM tool, not in the t-SNE embedding).  The exact gate the
     *  old inline mousePressEvent branch used — see beginOverlayNodeGesture. */
    bool overlayNodeGestureArmable() const;
    /** Begin the overlay node-mark / lasso gesture at viewport point @p pos (the body —
     *  rubber-band in mouseMoveEvent, toggle/lasso-commit in mouseReleaseEvent — is
     *  unchanged).  Invoked by the registered Gesture command; was inline in the press. */
    void beginOverlayNodeGesture(const QPoint& pos);
    /** Begin a Ctrl-drag pan at viewport point @p pos (arm the ctrlPan* state, set the
     *  closed-hand cursor).  The drag body is in mouseMoveEvent and the disarm in
     *  mouseReleaseEvent — the plan's seam.  Invoked by the cluster.pan Gesture command
     *  (input-remapping plan P0d-4); was inline in the press. */
    void beginCtrlPan(const QPoint& pos);
    /** Begin a lineage region-boundary drag at viewport point @p vp (record the grabbed
     *  boundary + its live preview time, clear any half-open polygon, set the resize
     *  cursor).  The drag preview is in mouseMoveEvent, the commit in mouseReleaseEvent —
     *  the plan's seam.  Invoked by the cluster.boundaryDrag Gesture command (P0d-4); was
     *  inline in the press.  Assumes lineageBoundaryGrabAt(vp) >= 0 (enabled() ensured it). */
    void beginBoundaryDrag(const QPoint& vp);
    /** True while the tool is one of the four polygon-selection modes (DELETE_NOISE /
     *  DELETE_ARTIFACT / NEW_CLUSTER / NEW_CLUSTERS).  Gates the view.cluster.lasso scope. */
    bool inSelectionMode() const;
    /** Append a vertex to the selection polygon at viewport point @p viewportPos (and grab
     *  keyboard focus so Enter/Return closes it).  The lasso presses are Action commands —
     *  a click does one discrete thing — not drag gestures.  Invoked by cluster.lassoAddVertex
     *  (input-remapping plan P0d-4); was inline in the press.  selectionPoint() handles both
     *  the feature-scatter and the t-SNE coordinate spaces, so one body serves both. */
    void addSelectionVertex(const QPoint& viewportPos);
    /** Erase the last selection-polygon line (undo a vertex).  Invoked by
     *  cluster.lassoUndoVertex; no-op on an empty polygon. */
    void undoSelectionVertex();
    /** Jump the trace view to the time under viewport point @p viewportPos (a discrete pick,
     *  not a rubber-band window).  Invoked by cluster.pickTime — the normal-cursor plain Left
     *  click, when a time axis is shown (Overview redesign step 5; was the Select Time tool). */
    void pickSelectionTime(const QPoint& viewportPos);
    /** One Ctrl+wheel zoom step toward the cursor at viewport point @p viewportPos:
     *  @p zoomIn true zooms in by ctrlWheelZoomStep, false zooms out by its inverse.
     *  Invoked by the cluster.wheelZoomIn / cluster.wheelZoomOut Action commands; was inline
     *  in wheelEvent. */
    void wheelZoomAtCursor(bool zoomIn, const QPoint& viewportPos);
    /** Begin a horizontal drag-zoom at viewport point @p pos with @p button held: the window (in the oblique /
     *  t-SNE embedding, its view) as it is now and the world abscissa under the cursor are
     *  kept, and the cursor becomes the horizontal-resize one.  The drag body is
     *  dragZoomXTo (from mouseMoveEvent), the disarm in mouseReleaseEvent.  Invoked by the
     *  cluster.dragZoomX Gesture command (Ctrl+Right by default). */
    void beginDragZoomX(const QPoint& pos, Qt::MouseButton button);
    /** The drag of beginDragZoomX has reached viewport point @p pos: the abscissa is zoomed
     *  by 2 per dragZoomXPxPerDoubling pixels to the right of the press (out to its left),
     *  from the window of the press, the point pressed staying under its pixel; the ordinate
     *  is untouched. */
    void dragZoomXTo(const QPoint& pos);
    /** The world rectangle shown (the feature scatter's window; a self-test reads it). */
    QRect shownWorld() const { return static_cast<QRect>(window); }
    /** The template class the lineage overlay edits (auto-seed + new regions).  Set
     *  by the template palette when a class is selected; defaults to 0.  When the
     *  overlay is engaged, switching class tiles that class and repaints. */
    void setLineageActiveClass(int classId);
    int  lineageActiveClass() const { return lineageActiveClass_; }
    /** Review-mode single-node overlay (§11.5): clicking a curation-matrix template
     *  strip cell asks the waveform view to show ONLY that one node's mean±std band
     *  (instead of the whole primary class's bands).  `node` is a lineage node id;
     *  pass -1 to return to the full primary-class band.  The override is cleared
     *  whenever the primary changes, edit mode is toggled, or the marks change. */
    void overlaySingleNode(int node);
    /** Drop a deleted template class's nodes from the overlay (the palette tombstoned
     *  it in .eap/.tcl; the .wtl forest is separate), persist the pruned source, and
     *  repaint.  Resets the active class if it was the deleted one. */
    void removeLineageClass(int classId);
    /** Template-preview scale: best-fit (false) vs absolute data gain (true).  Sets
     *  the mode future pushes use and updates any live WaveformView preview. */
    void setTemplateScaleAbsolute(bool absolute);
    bool templateScaleAbsolute() const { return lineageScaleAbsolute_; }

    /** True while a selection polygon is part-drawn, in either view.  The
     *  application filter asks before deciding what Escape means. */
    bool hasOpenSelectionPolygon() const {return !selectionPolygon.isEmpty();}

    /** Discards a part-drawn selection polygon and repaints.  The armed mode
     *  is left alone: Escape cancels the shape, not the intent to cut. */
    void cancelSelectionPolygon();

    /** True while the t-SNE presentation is showing or being computed.  The
     *  application filter gates the arrow keys on this so palette navigation
     *  is untouched everywhere else. */
    bool isTsneActive() const {return tsneMode || tsneComputing;}

    /** True only while the embedding is actually ON SCREEN.  Distinct from
     *  isTsneActive(), which also covers a run in flight over the scatter: an
     *  operation that needs the feature projection visible must ask this. */
    bool isTsneShowing() const {return tsneMode;}

    /** Steps the perplexity by the configured increment (@p direction is +1
     *  for up, -1 for down) and recomputes the embedding on the same
     *  selection.  The current embedding stays on screen until the new one
     *  lands.  Refuses while a computation is already in flight. */
    void adjustTsnePerplexity(int direction);

    /**Informs if the user is currently making a selection.
  * @return true if a selection is in process, false othewise.
  */
    bool isASelectionInProcess() const{
        if(selectionPolygon.isEmpty())
            return false;
        else
            return true;
    }

    /**Returns the current abscissa dimension.
  */
    int getDimensionX() const{return dimensionX;}

    int getPointSize() const{return pointSize;}
    void setPointSize(int size){pointSize = qBound(1, size, 10); redraw();}

    int getSelectionLineWidth() const{return selectionLineWidth;}
    void setSelectionLineWidth(int w){selectionLineWidth = qBound(1, w, 10); update();}

    // ── Watershed preview overlay ────────────────────────────────────────
    // Used by KlustersApp during the "Shift+W" interactive watershed
    // preview mode.  KlustersApp computes a coloured ARGB image of the
    // basin labelling (one colour per basin, unassigned cells fully
    // transparent), passes it here together with the world-coordinate
    // bounds the watershed grid spans, and the view paints the image
    // stretched into those bounds on top of the cluster scatter.  The
    // overlay is drawn fresh in every paintEvent (never cached into the
    // doublebuffer) so the basin colouring can be re-tuned without
    // forcing a full cluster redraw.
    //
    // @param img      ARGB image; basin colours with alpha, transparent
    //                 elsewhere.  May be of any size; will be stretched
    //                 to the world rect on draw.  Pass an empty image
    //                 to clear (or call clearWatershedOverlay()).
    // @param xMin,xMax  World feature-X span the watershed grid covers
    //                   (raw, unflipped).
    // @param yMin,yMax  Same for Y (raw, unflipped — the view's
    //                   negate-Y convention is applied internally).
    // @param hud      Short status text drawn at top-left in viewport
    //                 pixels.  Pass empty string to suppress.
    void setWatershedOverlay(const QImage& img,
                             double xMin, double xMax,
                             double yMin, double yMax,
                             const QString& hud);
    void clearWatershedOverlay();
    bool hasWatershedOverlay() const { return !wsImage.isNull(); }

    /** The embedding's points, for an operation that wants to work on what the
     *  curator is actually looking at.  @p spikeRows carries each point's
     *  0-based .spk index so a result computed here can name spikes without
     *  going back through feature space.  False when no embedding is showing.*/
    bool tsneEmbeddingPoints(QVector<double>& xs, QVector<double>& ys,
                             QVector<int>& spikeRows) const;
    /** Brackets a membership edit the caller makes FROM the embedding (the
     *  watershed commit on it): while on, the embedding is not dropped by the
     *  cluster-change notifications the edit emits; turning it off recolours the
     *  points from the document in place -- positions are untouched by a
     *  membership edit -- as the embedding's own lasso does. */
    void setApplyingOwnEdit(bool on);

    // ── DipSplit post-commit HUD ─────────────────────────────────────────
    // Used by KlustersApp after a Shift+D dipsplit commits.  Draws a
    // short multi-line status block at top-left in viewport pixels
    // (dark translucent background, white text) reporting the metrics
    // of the just-committed split and the available next actions
    // ("Esc: undo   Enter: keep").  No scatter overlay — the split
    // already happened, so the source cluster is gone and both new
    // clusters are visible via normal scatter rendering.
    //
    // KlustersApp owns the lifecycle:
    //   setDipsplitPostCommitHud(text)  — draw the HUD
    //   clearDipsplitPostCommitHud()    — drop it
    void setDipsplitPostCommitHud(const QString& hud);
    void clearDipsplitPostCommitHud();
    bool hasDipsplitPostCommitHud() const { return !dsHud.isEmpty(); }

    /**Returns the current ordinate dimension.
  */
    int getDimensionY() const{return dimensionY;}

    BaseFrame::Mode getMode() const {return mode;}

public Q_SLOTS:

    /** A cluster's features were recomputed: refresh the world bounds and
     *  redraw the whole view.
     *
     *  NOT addClusterToUpdate().  That queues an INCREMENTAL paint, which draws the
     *  cluster's points on top of what is already there -- correct when a cluster
     *  gains or loses spikes, wrong when reprojection moves every point it has,
     *  because the old positions are never erased.
     *
     *  The world refresh matters because the reprojection can WIDEN the
     *  dimension extrema (Data widens them synchronously on the realign
     *  path): redrawing inside the old world clips the shifted points.
     *  Implemented in the .cpp -- it reads the document's Data. */
    void clusterFeaturesReprojected(int clusterId);

    /** The dimension-extrema recompute finished (membership edits crossing
     *  cluster 0, and their undo/redo, run it on Data's worker thread).
     *  Refresh the world bounds; repaint only when they actually moved. */
    void dimensionExtremaChanged();

    /** A renumber renamed the clusters.  It moves no spike, so the embedding
     *  stays valid: re-read the ids and recolour instead of discarding it.
     *  (Dropping here also left the cached labels stale for the next lasso.)
     *  No-op outside t-SNE. */
    void tsneInvalidate();

    /**
  * Takes into  account the update of the dimension used to present the clusters.
  * @param dimensionX
  * @param dimensionY
  */
    virtual void updatedDimensions(int dimX, int dimY) override;

    /**Updates the view only for one cluster for which the color has been changed
  * @param clusterId cluster Id for which the color have changed.
  * @param active true if the view is the active one, false otherwise.
  */
    virtual void singleColorUpdate(int clusterId,bool /*active*/) override {
        addClusterToUpdate(clusterId);
    }

    /**
  * Draws an additional cluster to those already shown.
  * This method aims to reduce the number of clusters to draw.
  * @param clusterId cluster Id to add to the clusters already drawn
  * @param active true if the view is the active one, false otherwise.
  */
    void addClusterToView(int clusterId,bool /*active*/) override {
        tsneDropIfActive();
        addClusterToUpdate(clusterId);
    }

    /**
  * Removes a cluster from those already shown. Which impose to redraw everything
  * @param clusterId cluster Id to remove.
  * @param active true if the view is the active one, false otherwise.
  */
    void removeClusterFromView(int /*clusterId*/,bool /*active*/) override {tsneDropIfActive(); redraw();}

    /**
  * Adds a newly created cluster to those already shown.
  * This method aims to reduce the number of clusters to draw.
  * @param fromClusters list of clusters from which the spikes of the new cluster are coming.
  * @param clusterId cluster Id to add to the clusters already drawn
  * @param active true if the view is the active one, false otherwise.
  */
    void addNewClusterToView(QList<int>& /*fromClusters*/,int clusterId,bool /*active*/) override {
        tsneDropIfActive();
        addClusterToUpdate(clusterId);
    }

    /**
  * Adds a newly created cluster to those already shown.
  * This method aims to reduce the number of clusters to draw.
  * @param clusterId cluster Id to add to the clusters already drawn
  * @param active true if the view is the active one, false otherwise.
  */
    void addNewClusterToView(int clusterId,bool /*active*/) override {
        tsneDropIfActive();
        addClusterToUpdate(clusterId);
    }

    /**
  * Update the content of the widget due to the removal of spikes in a cluster.
  * This method aims to reduce the number of clusters to draw.
  * @param fromClusters list of clusters from which the spikes have been taken.
  * @param active true if the view is the active one, false otherwise.
  */
    void spikesRemovedFromClusters(QList<int>& /*fromClusters*/,bool /*active*/) override {tsneDropIfActive(); redraw();}

    /**
  * Update the content of the widget due to the addition of spikes in a cluster.
  * This method aims to reduce the number of clusters to draw.
  * @param clusterId cluster Id to which the spikes have been added
  * @param active true if the view is the active one, false otherwise.
  */
    void spikesAddedToCluster(int clusterId,bool /*active*/) override {
        tsneDropIfActive();
        addClusterToUpdate(clusterId);
    }

    /**Method call when no spikes have been found in a polygon of selection
  */
    void emptySelection() override {drawContentsMode = UPDATE;}

    /**Change the current mode, call by a selection of a tool
  * @param selectedMode new mode of drawing (selection or zoom)
  */
    void setMode(BaseFrame::Mode selectedMode) override;

    /**
  * Update the clusters which have been modified by the suppression of spikes
  * (used to create a new cluster or simply move to the cluster of noise or artifact).
  * This method aims to reduce the number of clusters to draw. The view is redraw
  * only if @p isModifiedByDeletion is true.
  * @param modifiedClusters list of clusters from which spikes were taken from.
  * @param active true if the view is the active one, false otherwise.
  * @param isModifiedByDeletion true if the clusters of @p modifiedClusters have been modified
  * by the deletion of spikes (moved to cluster 0 or 1, cluster of artifact and cluster of noise respectively).
  */
    void updateClusters(QList<int>& /*modifiedClusters*/,bool /*active*/,bool isModifiedByDeletion) override {
        tsneDropIfActive();
        if(isModifiedByDeletion) redraw();
    }

    /**
  * Update the clusters which have been modified by the suppression of spikes
  * (used to create a new cluster or simply move to the cluster of noise or artifact).
  * This method is call only during an undo otherwise the updateClusters is call.
  * There are 2 functions in order to reduce the number of clusters to draw whenever possible.
  * @param modifiedClusters list of clusters from which spikes were taken from.
  * @param active true if the view is the active one, false otherwise.
  */
    void undoUpdateClusters(QList<int>& /*modifiedClusters*/,bool /*active*/) override {tsneDropIfActive(); redraw();}

    /**Updates the time interval in second and in recording unit using @p step given in second.
  * @param step the interval to use in second.
  */
    void setTimeStepInSecond(int step){
        timeStepInSecond = step;
        timeStepInRecordingUnit =  static_cast<long>((static_cast<double>(timeStepInSecond) * 1000000.0) / samplingInterval);
    }

    /**Updates the time interval between time lines. The update is made both in second and
  * in recording unit using @p step given in second. This is an overloaded member function to be called when the user changes the settings.
  * @param step the interval to use in second.
  * @param active true if the view is the active one, false otherwise.
  */
    void setTimeStepInSecond(int step,bool active){
        timeStepInSecond = step;
        timeStepInRecordingUnit =  static_cast<long>((static_cast<double>(timeStepInSecond) * 1000000.0) / samplingInterval);
        if(active)redraw();
    }

    /**Prints the currently-displayed contents to a printer via @p printPainter.
  * @param printPainter painter on a printer.
  * @param width width of the printable area in printer pixels.
  * @param height height of the printable area in printer pixels.
  * @param whiteBackground true if the printed background has to be white, false otherwise.
  */
    void print(QPainter& printPainter,int width,int height, bool whiteBackground) override;

protected:
    /** Repaints the view: blits the doublebuffer to the screen, then
     *  draws the current selection polygon and any active live-preview
     *  overlay (watershed or dipsplit) on top.
     */
    // ── BufferedView hooks (the paint lifecycle lives in the base now) ────────
    /**t-SNE / oblique embedding: paints the widget wholesale, bypassing the buffer.*/
    bool paintDirect(QPainter& p) override;
    /**Autoscale to the visible clusters before a REDRAW samples the world window.*/
    void beforeRedraw() override;
    /**Only the world window (no setViewport): the scatter draws at the buffer origin.*/
    void setupWorldTransform(QPainter& buf) override;
    /**Cached layer: axes + clusters (REDRAW) / just the changed clusters (UPDATE).*/
    void paintBuffer(QPainter& painter, DrawContentsMode level) override;
    /**Device-space content baked into the buffer: the time-axis information.*/
    void paintBufferDeviceLayer(QPainter& painter) override;
    /**Live overlays on the widget every paint: embed progress, selection polygon,
     *  watershed, dipsplit HUD, lineage overlay.*/
    void paintWidgetOverlays(QPainter& p) override;
    virtual void resizeEvent(QResizeEvent* event) override {
        //Trigger parent event
        ViewWidget::resizeEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    /** ClusterView dispatches input at the TOP of mousePressEvent, before its Ctrl-pan /
     *  Shift-boundary / lasso gestures, so it must keep the shared rubber-band ZOOM out of
     *  its scope (else an any-modifier Left would preempt those gestures at that early
     *  dispatch).  Its plain-Left zoom still works via the base's inline fall-through.
     *  (Input-remapping plan P0d-z.) */
    bool managesOwnPrimaryPress() const override { return true; }
    void mouseMoveEvent(QMouseEvent* event) override;
    /**The cursor left the view: the hovered spike is dropped.*/
    void leaveEvent(QEvent* event) override;
    /**Ctrl+wheel zooms toward the cursor (Ctrl+drag pans).  Without Ctrl the
     * event defers to the base ViewWidget/BaseFrame handling.*/
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    // Overridden for the lineage overlay (§11.3): a left double-click on a region
    // boundary starts a double-left-drag to move it; everything else defers to the
    // base.  Non-overlay behaviour is unchanged.
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    /**Treat the events informing that it is time to compute the new data
  * due to the selection polygon.
  */
    virtual void customEvent(QEvent* event) override;

private:
    /**
  * Fit the view bounds to the currently shown clusters in the current
  * (dimensionX, dimensionY) projection.  Scans spike coordinates through
  * Data::Iterator for each shown cluster, computes global min/max with
  * a 5% margin, and rewrites abscissaMin/Max, ordinateMin/Max, and the
  * zoom window — matching the bounds convention from updatedDimensions()
  * but restricted to visible clusters only.
  *
  * When called while shownClusters is empty, the method is a no-op
  * (leaves existing bounds intact — nothing to fit to).
  */
    void autoscaleToVisibleClusters();

    /** Computes the world rectangle for the current (dimensionX, dimensionY)
     *  projection from Data's dimension extrema -- the arithmetic
     *  updatedDimensions() has always used, extracted so the world can be
     *  rebuilt WITHOUT resetting the projection or the zoom. */
    void worldBoundsFromExtrema(long& aMin, long& aMax,
                                long& oMin, long& oMax) const;

    /** Rebuilds the world from the (possibly changed) Data extrema for the
     *  current projection.  Unlike updatedDimensions() it PRESERVES the
     *  user's zoom: a window that differed from the old world is re-applied,
     *  clamped into the new world; an unzoomed window follows the world.
     *  @return true when the world actually changed (callers repaint then). */
    bool recomputeWorldBounds();

    /**
  * When true, autoscaleToVisibleClusters() is called automatically in
  * paintEvent before redrawing.  Toggled by the 'A' key in
  * keyPressEvent.  When false, the view uses whatever bounds were last
  * set manually (via zoom or updatedDimensions).
  */
    bool autoscaleEnabled = false;

    // ── t-SNE alternate presentation (T key) ────────────────────────────────
    // The embedding is computed on a worker thread from a COPY of the selected
    // clusters' feature rows (all dimensions except time), so mutations can
    // proceed while it runs -- any membership/feature change simply drops the
    // presentation (tsneDropIfActive).  Interactions are display-only in this
    // state: the selection/zoom machinery works in feature-world coordinates,
    // which the embedding does not share.
    bool                 tsneMode      = false;   ///< drawing the embedding
    bool                 tsneComputing = false;   ///< worker in flight
    std::atomic<bool>    tsneCancel{false};
    QThread*             tsneThread    = nullptr;
    std::vector<double>  tsneXY;                  ///< N*2 embedding
    QList<int>           tsneRowCluster;          ///< per-point cluster id
    QVector<int>         tsneRowSpike;            ///< per-point 0-based .spk index
    // Embedding bounding box captured once when the run lands, so painting and
    // lasso hit-testing share ONE mapping.  Recomputing it per paint would be
    // equivalent today and would silently diverge the day either side changes.
    double               tsneMinX = 0, tsneMaxX = 0, tsneMinY = 0, tsneMaxY = 0;
    bool                 tsneApplyingLasso = false; ///< suppress our own drop
    /// Which layer the embedding names: false = parent clusters, true = child
    /// children.  Recorded at gather time because the two id spaces are disjoint
    /// in meaning -- relabelling or cutting with the other layer's ids would
    /// silently address unrelated spikes.
    bool                 tsneChildLayer = false;
    /// Bumped on every start.  A worker carries the id it was started with and
    /// its result is dropped if it no longer matches, which is what lets
    /// exitTsne() stop waiting for the thread on the GUI thread: a late result
    /// from an abandoned run identifies itself and is ignored.
    int                  tsneRunId = 0;
    /// What the worker last reported, painted over the scatter while it runs.
    QString              tsneProgressText;
    int                  tsneSpikeCount = 0;
    int                  tsneClusterCount = 0;
    double               tsnePerplexity = 30.0;
    // Oblique presentation reuses every embedding buffer above (tsneXY,
    // tsneRowCluster, tsneRowSpike, the bbox) and its display + lasso; these two
    // only distinguish the KIND so the label reads "oblique", the perplexity
    // arrows stay inert, and exitTsne() clears it.  Invariant: obliqueMode implies
    // tsneMode (an embedding is on screen) and never tsneComputing (synchronous).
    bool                 obliqueMode = false;
    double               obliqueCond = 0.0;   ///< Gram condition number of the basis
    // The oblique view's full coordinates, N x obliqueK (row-major), one row per
    // point in tsneRowSpike order -- the 2-D picture keeps only two directions.
    // With obliqueK >= 3, F embeds these with t-SNE instead of the features
    // (one more direction than the picture is the least worth a t-SNE run).
    std::shared_ptr<std::vector<double>> obliqueCoords;
    int                  obliqueK = 0;
    // A t-SNE of the oblique coordinates: its input is kept so a perplexity step
    // re-embeds the same coordinates rather than falling back to the features.
    bool                 tsneOnOblique = false;
    std::shared_ptr<std::vector<double>> tsneSrcX;
    std::shared_ptr<QList<int>>          tsneSrcLabels;
    std::shared_ptr<QVector<int>>        tsneSrcRows;
    int                  tsneSrcD = 0;
    int                  tsneSrcClusters = 0;
    // Pinned oblique basis (Set Oblique Basis…): the cluster ids whose templates
    // are the fixed axes.  EMPTY means the default -- the basis is the selection.
    // When non-empty, startOblique projects the selection onto these axes and
    // gathers the basis clusters too (the engine builds each basis template from
    // its gathered rows).  Unlike obliqueMode/obliqueCond this is NOT cleared by
    // exitTsne(): the pin is a persistent choice so successive thirds can be
    // examined against the same pair; startOblique re-validates it each time.
    QList<int>           obliqueBasis;

    // Temporally-restricted projection scope (claude/eap-template-class-design §7),
    // the union of the pinned basis classes' .wti drift windows, stored in RECORDING
    // units (the feature table's time column), recomputed by refreshProjectionScope().
    // The mode/hidden flags are read live from Configuration at draw time, so a prefs
    // toggle takes effect on the next repaint without a signal; these intervals change
    // only when the basis/stage does.  `spikeTimeInScope` tests a spike's time column.
    std::vector<neurosuite::projectionscope::Interval> projScopeRU;
    bool projScopeActive() const;                 ///< restricted mode AND a non-empty scope
    bool spikeTimeInScope(double tRecordingUnits) const;

    // EAP collision overlay (claude/eap-template-class-design §8): a per-spike flag
    // (indexed by 0-based .spk/.eap row) set when that spike's .eap row carries two
    // or more template classes.  Loaded once for the open stage; the feature views
    // ring these spikes when the Configuration overlay pref is on.  Empty when no
    // .eap exists for the stage.
    std::vector<char> eapCollision;
    bool resolveSessionPaths(std::string& base, int& group, std::string& tag) const;
    /** Data::setShownRows' test for a 0-based row (the embedding's points are not walked by
     *  an iterator): true without a shown set. */
    static bool rowShown(const std::shared_ptr<const std::vector<char>>& shown, long row0) {
        return !shown || (row0 >= 0 && static_cast<std::size_t>(row0) < shown->size() && (*shown)[static_cast<std::size_t>(row0)]);
    }
    void loadEapCollisions();                     ///< read the stage .eap, fill eapCollision
    bool spikeIsCollision(long spk0) const {      ///< 0-based spike row -> is a collision
        return spk0 >= 0 && spk0 < static_cast<long>(eapCollision.size()) && eapCollision[spk0];
    }

    // ── manual-lineage overlay (template-curation plan §11.1, read-only) ────────
    // Drawn over the feature scatter when `lineageOverlay_` is on: the open
    // group+stage `.wtl` forest + session partition, loaded like eapCollision.
    // Each node's WORLD position is the centroid of its spikes in the current
    // (dimensionX, dimensionY) projection (an empty placeholder is placed at its
    // region's mid-time on X); cached and recomputed when the projection changes,
    // then mapped with worldToViewport every repaint.
    struct LineageNodeDraw { int node; int classId; int parent; bool drift; bool empty; QPoint world; double a; double b; };
    bool                         lineageOverlay_ = false;

    // ── Density heatmap overlay (Shift+H) ──────────────────────────────────────
    // The density of the points the view draws, binned at screen resolution so it
    // follows zoom and pan, and drawn semi-transparently over them.  Cached: the
    // scatter rebuilds it when its buffer is repainted (paintBuffer marks it
    // dirty); the embedding rebuilds it when the embedding, its bounds or the
    // widget size change (densityKey_).  Mouse-move repaints reuse the image.
    bool                         densityOverlay_ = false;
    // Hover tracking: the spike nearest the cursor.  The scatter keeps the spike's world
    // point (mapped every repaint, so the ring follows a zoom or a pan), the embedding
    // its point index.
    bool                         hoverSpike_ = true;    ///< set from the preference in the constructor
    long                         hoverRow0_ = -1;       ///< 0-based .spk index, -1 = none
    int                          hoverCluster_ = -1;
    QPoint                       hoverWorld_;           ///< scatter: the spike's world point
    int                          hoverTsneIndex_ = -1;  ///< embedding: the point's index
    void                         publishHoverSpike();
    bool                         densityDirty_ = true;
    QImage                       densityImage_;
    QRect                        densityRect_;   ///< widget rect the image covers
    QString                      densityKey_;    ///< embedding signature the image was built for
    double                       densitySigmaUsed_ = -1.0;   ///< kernel sigma (px) the image was built with
    void paintDensityOverlay(QPainter& p, bool embedding);   ///< device coordinates
    void buildDensityImage(const QRect& area, bool embedding);
    int                          lineageActiveClass_ = -1;  ///< the PRIMARY template class (palette ★); -1 = none.
                                                            ///< Drives the waveform band's visibility and gates edit mode.
    std::set<int>                markedNodes_;              ///< node ids marked (edit-mode context menu) for the matrices;
                                                            ///< cleared whenever the primary changes / is unset.
    int                          lineageSingleNode_ = -1;   ///< review-mode single-node overlay (§11.5): when >=0 the
                                                            ///< waveform band shows only this node, not the whole class;
                                                            ///< set by a matrix strip-cell click, cleared on primary
                                                            ///< change / edit toggle / marks change.
    bool                         lineageLoaded_ = false;    ///< the .wtl forest is loaded for the open stage.  Loaded
                                                            ///< once (lazily) and kept, so switching primary never
                                                            ///< reloads and discards uncommitted in-memory edits.
    TemplateLineageStore         lineageStore_;
    std::vector<LineageNodeDraw> lineageDraw_;
    void loadLineageOverlay();                    ///< (re)load the store for the open stage
    void recomputeLineagePositions();             ///< node centroids in the current projection
    void paintLineageOverlay(QPainter& p);        ///< draw nodes / edges / boundaries on top
    QColor lineageClassColor(int classId) const;  ///< stable per-class colour
    // On entry the overlay forces the projection to time (X) × the energy-ladder
    // feature (Y) so drift reads left→right and the amplitude ladder reads
    // vertically; the prior projection is saved and restored on exit (§11.2).
    int  bestEnergyLadderDim() const;             ///< non-time feature dim with the widest spread
    int  savedDimX_ = -1, savedDimY_ = -1;        ///< projection saved on overlay entry
    bool dimsForced_ = false;                     ///< true while the overlay forced time×amplitude
    // Hit-testing (groundwork for the §11.3 double-left-drag + context menus): map
    // a viewport point to the nearest node / interior partition boundary.
    int  lineageNodeAt(const QPoint& vp, int pxTol = 8);       ///< node under vp (ribbon bar / leaf disc), or -1
    int  lineageBoundaryAt(const QPoint& vp, int pxTol = 5);   ///< nearest interior boundary index, or -1
    /** The full grab test the Shift+Left boundary-drag press uses: a generous hit near a
     *  boundary line, or — on the root ribbon off any line — the nearest interior boundary.
     *  Returns a valid boundary index, or -1 when the press grabs none.  Drives both the
     *  cluster.boundaryDrag command's enabled() (conditional consume) and its begin. */
    int  lineageBoundaryGrabAt(const QPoint& vp);
    // Screen position per node, computed exactly as paintLineageOverlay draws them
    // (drift roots on the top ribbon, leaves stacked below their root; world point
    // when X is not time).  Shared by the painter and the hit-test so clicks land
    // where the nodes are actually drawn.
    std::map<int, QPoint> lineageScreenPositions();
    // Interaction (§11.3): double-left-drag moves a boundary; right-click opens a
    // context menu.  Both gated by lineageOverlay_ and injected as guarded early-
    // returns, so the mode-driven lasso / zoom / pan is untouched when off.
    int    lineageDragBoundary_  = -1;        ///< interior boundary being double-drag-moved, or -1
    double lineageDragBoundaryT_ = 0.0;       ///< live preview time (s) while dragging
    // Left-click node marking + rectangular node lasso (§11.5).  In the overlay with
    // the default ZOOM tool a plain Left press no longer zooms: a click toggles the
    // node under the cursor, a drag rubber-bands a rectangle that marks every node
    // inside it.  (Zoom stays on Ctrl+wheel and double-click-reset.)
    bool   lineageLassoActive_  = false;      ///< a plain-Left press/drag is in progress in the overlay
    bool   lineageLassoDragged_ = false;      ///< moved past the click→drag threshold (it is a rectangle)
    QPoint lineageLassoAnchor_;               ///< press point (viewport px)
    QRect  lineageLassoRect_;                 ///< current lasso rectangle (viewport px, normalized)
    void   applyModeCursor();                 ///< set the resting cursor: a pointer in the overlay, else the tool's
    void   toggleLineageNodeMark(int node);   ///< mark/unmark one node (shared by click + the context menu path)
    void   markNodesInLineageRect(const QRect& rect);  ///< mark every populated node whose marker is inside rect
    void   showLineageContextMenu(const QPoint& vp);
    void   commitLineageOverlay();            ///< render the model (.mti/.mtf) from the forest
    // Push the ACTIVE class's populated nodes/leaves to the WaveformView(s) as a
    // translucent mean±std band, straight from the stored node summaries (no commit
    // / render needed).  Called on class-select, after an edit, on overlay-on and
    // after a commit, so the band tracks what the curator is building live.
    void   pushActiveLineageBands();
    void   clearTemplatePreviewOnViews();
    bool   lineageScaleAbsolute_ = true;      ///< WaveformView template scale: absolute (default, matches the
                                              ///< clusters' data gain) vs best-fit (normalised per template)
    bool   persistLineage();                  ///< write the .wtl; false (and a warning) when it could not be written
    static QString lineageNotSavedMessage();  ///< the status-bar text for a .wtl not written
    void   lineageEdited();                   ///< auto-save .wtl + recompute + repaint + hint
    void   lineageUndo();                     ///< step the template edit history back (store undo + persist + repaint)
    void   lineageRedo();                     ///< step the template edit history forward
    double timeAtViewport(const QPoint& vp);  ///< viewport X -> seconds (valid when X is time)
    std::vector<int64_t> shownClusterSpikes() const;   ///< displayed clusters' 0-based .spk ids

    // Highlighted template class: its .eap members are ringed in the feature views
    // (claude/eap-template-class-design §8).  The class is chosen in the template-
    // library view and pushed in via setHighlightClass (KlustersApp forwards it);
    // eapHighlightMember is the per-spike (0-based row) membership of that column.
    int highlightClassCol = -1;
    std::vector<char> eapHighlightMember;
    bool spikeIsHighlightMember(long spk0) const {
        return spk0 >= 0 && spk0 < static_cast<long>(eapHighlightMember.size()) && eapHighlightMember[spk0];
    }

    // A create-mode embedding lasso, closed and awaiting confirmation: its cut is
    // deferred while the residual preview shows in the waveform view (Enter
    // applies, Esc cancels).  pendingMode_ holds the BaseFrame::Mode (as int).
    bool                 pendingLasso_ = false;
    QSet<dataType>       pendingRows_;
    QList<int>           pendingSources_;
    int                  pendingMode_  = -1;
    int                  pendingNSel_  = 0;

    /** @p perplexityOverride > 0 pins the perplexity (the arrow-key path);
     *  0 means "pick the default for this N". */
    void startTsne(double perplexityOverride = 0.0);
    /** Launches the t-SNE worker on @p X (N x D, row-major) whose points carry
     *  @p labels and 0-based .spk @p rows; shared by the feature gather and the
     *  oblique-coordinate path of startTsne. */
    void runTsne(std::shared_ptr<std::vector<double>> X,
                 std::shared_ptr<QList<int>> labels,
                 std::shared_ptr<QVector<int>> rows,
                 int N, int D, int nClusters, double perplexityOverride,
                 unsigned seed, const QString& startMessage);
    /** Computes and shows the oblique projection of the selected clusters
     *  synchronously (no worker).  Refuses with a status message on < 2 clusters,
     *  < 2 feature dims, or a degenerate basis. */
    void startOblique();
    void exitTsne(const QString& reason = QString());
    void tsneDropIfActive();
    void onTsneFinished(int runId, bool ok, const QString& err,
                        std::vector<double> xy, QList<int> labels,
                        QVector<int> spikeRows,
                        int nSpikes, int nClusters, double perp, qint64 ms);

    /** Draws the "computing" banner over the scatter.  A status-bar line is
     *  easy to miss, and missing it makes a working key look dead -- which is
     *  exactly how this feature has been experienced on a large selection. */
    void paintTsneProgress(QPainter& painter);
    void paintTsne(QPainter& painter);

    /** Viewport position of embedded point @p i under the captured bounding
     *  box.  The single mapping used by both paintTsne and the lasso. */
    QPoint tsneViewportPos(int i) const;

    /** Same mapping for an arbitrary embedding coordinate, so an overlay
     *  computed in embedding space lands on the points it describes. */
    QPoint tsneViewportPosFor(double x, double y) const;

    // Zoom / pan of the embedding (oblique and t-SNE).  The visible part of the
    // embedding, as fractions of its full bounds [tsneMin, tsneMax] -- (0,0,1,1)
    // shows it all.  Every embedding mapping (paint, lasso hit-test, heatmap,
    // watershed overlay) goes through tsneViewportPosFor, so they follow it.
    // Reset to the whole embedding whenever a new one arrives.
    QRectF tsneView_{0.0, 0.0, 1.0, 1.0};
    QRectF tsnePanPressView_;            ///< tsneView_ at a Ctrl+drag press
    /** Embedding coordinates under viewport pixel @p px (the inverse mapping). */
    QPointF tsneEmbeddingAt(const QPoint& px) const;
    /** Shows @p vis (clamped) and keeps an in-progress lasso on the same points. */
    void setEmbeddingView(const QRectF& vis);
    void zoomEmbedding(bool zoomIn, const QPoint& viewportPos);

    /** Draws the watershed preview over the embedding.  Separate from the
     *  scatter's version because that one works in world coordinates with a
     *  negated Y, neither of which the embedding has. */
    void paintWatershedOverlayEmbedded(QPainter& p);

    /** The coordinate space selection vertices are recorded in: feature-world
     *  for the scatter, viewport pixels for the embedding (whose axes are not
     *  features).  The ONLY thing the two lassos do differently while the
     *  polygon is being drawn -- everything else is the same code. */
    QPoint selectionPoint(const QPoint& viewportPx) {
        return tsneMode ? viewportPx
                        : viewportToWorld(viewportPx.x(), viewportPx.y());
    }

    /** Closes the polygon and triggers the mode's action, in whichever view is
     *  showing.  Mirrors the scatter: the moving line is dropped, the polygon
     *  is marked closed and painted, and the work is queued so the closed
     *  shape is on screen before the document is asked to compute. */
    void closeSelectionPolygon();

    /** Clears the selection polygon and its tracking state. */
    void resetSelectionPolygon();

    /** Closes the lasso: hit-tests every embedded point, groups the hits by
     *  their CURRENT cluster and applies the active selection mode through
     *  the document's explicit-spike-list primitive. */
    void applyTsneLasso();
    /** Apply a built embedding-lasso selection through the scatter's builders —
     *  shared by the immediate delete path and the confirmed create path.
     *  @p lassoMode is a BaseFrame::Mode value. */
    void applyLassoSelection(const QSet<dataType>& rows, const QList<int>& sources,
                             int lassoMode, int nSelected);
    /** Compute the pending lasso's residual (against the pinned oblique basis, or
     *  the lassoed spikes' own mean when none) and push it to the sibling
     *  waveform view(s) as a preview. */
    void showLassoResidualPreview();
    /** Drop any pending lasso and clear the waveform preview. */
    void clearPendingLasso();

    /** Re-reads the embedded spikes' cluster ids from the document after an
     *  edit.  The positions are still valid -- features did not change, only
     *  membership -- so the embedding is recoloured in place instead of being
     *  thrown away, which is what makes iterative curation possible here. */
    void tsneRelabelFromDoc();

    // ── Ctrl+wheel zoom / Ctrl+drag pan (drives the inherited BaseFrame
    //    ZoomWindow directly, like the rubber-band zoom).  Ctrl distinguishes
    //    navigation from the selection / click-zoom modes. ──
    bool   ctrlPanArmed{false};     // Ctrl+Left seen; awaiting drag threshold
    bool   ctrlPanning{false};      // threshold crossed → actively panning
    QPoint ctrlPanAnchorPx;         // viewport pixel where the Ctrl-drag began
    long   ctrlPanPressWorldX{0};   // world point under the cursor at press
    long   ctrlPanPressWorldY{0};   // (kept fixed so the grab point tracks the cursor)
    static constexpr int   ctrlPanDragThreshold{3};   // px before a press becomes a pan
    // ── Horizontal drag-zoom (cluster.dragZoomX): everything is computed from the state
    //    at the press, so a drag back to the press point restores the window exactly. ──
    bool   dragZoomXArmed{false};
    Qt::MouseButton dragZoomXButton{Qt::RightButton};   // the button that began it (it can be rebound)
    QPoint dragZoomXAnchorPx;       // viewport pixel of the press
    QRect  dragZoomXPressWindow;    // the world window at the press
    long   dragZoomXAnchorWorldX{0};// world abscissa under the cursor at the press
    QRectF dragZoomXPressView;      // the embedding's view at the press (oblique / t-SNE)
    static constexpr double dragZoomXPxPerDoubling{120.0};   // px of drag per factor of 2
    static constexpr float ctrlWheelZoomStep{1.25f};  // zoom factor per wheel notch

Q_SIGNALS:
    void moveToTime(long startTime);
    /** The set of marked lineage nodes changed (mark/unmark, or a primary/edit that
     *  cleared them).  KlustersApp refreshes the curation matrices' template columns. */
    void lineageMarksChanged();

public:
    /** Marked nodes of the PRIMARY class as curation-matrix template columns
     *  (classId, window [a,b] seconds, channel-major mean waveform) — the data the
     *  augmented matrices need for their cluster×template cells.  Empty when there
     *  is no primary or no marks. */
    std::vector<MatrixTemplateCol> markedTemplates() const;

private:
    /** Rebuild the matrix template columns from the current marks and push them to
     *  this display's curation matrices (via KlustersView).  Wired to
     *  lineageMarksChanged in the ctor. */
    void pushMarkedTemplatesToMatrices();

    //Color for the different selection modes
    static const QColor NEW_CLUSTER_COLOR;
    static const QColor DELETE_NOISE_COLOR;
    static const QColor DELETE_ARTIFACT_COLOR;

    // One kept multi-lasso: its spikes, and its outline in the space it was drawn in
    // (feature-world coordinates of the dimX/dimY projection, or embedding
    // coordinates of embedding generation `generation`), only for drawing.
    struct MultiLasso {
        QSet<dataType> rows;        ///< 1-based feature rows it enclosed
        bool     embedding = false;
        int      dimX = -1, dimY = -1;
        quint64  generation = 0;
        QPolygonF outline;
    };
    QList<MultiLasso> multiLassos_;
    long        multiLassoSpikeCount_ = -1;   ///< spike count when the first lasso was kept
    quint64     tsneGeneration_ = 0;          ///< bumped for every new embedding
    static constexpr int maxMultiLassos = 32;
    /** Resolves the just-closed polygon to its spikes and keeps it (MULTI_LASSO). */
    void keepMultiLasso();
    QSet<dataType> rowsInScatterPolygon(const QPolygon& worldPolygon);
    QSet<dataType> rowsInEmbeddingPolygon(const QPolygon& viewportPolygon);
    void paintMultiLassos(QPainter& p, bool embedding);

    /**
  * Draws the spikes of the clusters in the list @p clustersList on the given painter
  * @param painter painter on which to draw the spikes
  * @param clustersList list of clusters to draw
  */
    void drawClusters(QPainter& painter,const QList<int>& clustersList,bool drawCircles = false);

    /**
  * Returns the color associated with one of the selection mode. This color will
  * be use to draw the polygon of selection.
  * @return color to be used
  */
    QColor selectPolygonColor(Mode selMode){
        switch(selMode){
        case DELETE_NOISE:
            return DELETE_NOISE_COLOR;
        case DELETE_ARTIFACT:
            return DELETE_ARTIFACT_COLOR;
        case NEW_CLUSTER:
            return NEW_CLUSTER_COLOR;
        case NEW_CLUSTERS:
            return NEW_CLUSTER_COLOR;
        case MULTI_LASSO:
            return NEW_CLUSTER_COLOR;
        case ZOOM:
            break; //nothing to do
        }
        //never reach
        return QColor(0,0,0);
    }


    /** Erases the last segment of the selection polygon by overdrawing
     *  it in the doublebuffer.  Called from mousePressEvent when the
     *  user backs out of the most recently committed polygon vertex.
     */
    void eraseTheLastDrawnLine();

    /** Erases the last segment drawn by mouseMoveEvent (the rubber-band
     *  preview line that follows the cursor before a vertex is
     *  committed).  Same overdraw mechanism as eraseTheLastDrawnLine.
     */
    void eraseTheLastMovingLine();

    /**
  * Adds a cluster to the list of clusters to update
  * @param clusterId id of the cluster to update.
  */
    void addClusterToUpdate(int clusterId);


    /**Draws the axis for the current dimensions
  * @param painter painter on which to draw the axes
  */
    void drawAxes(QPainter& painter);

    /**Set of instructions need it in order to enable a correct redraw when the drawContents
  is called*/
    void redraw(){
        drawContentsMode = REDRAW;

        //The points changed under the cursor: the hovered spike may be gone or elsewhere.
        clearHoverSpike();

        //Clear the update list
        clusterUpdateList.clear();

        //reset the information on the polygon to enable a mousetrack in mousemovEvent
        polygonClosed = false;
    }

    /**Draws information on the time axis.
  * @param painter painter on which to draw the information
  */
    void drawTimeInformation(QPainter& painter);

    //Members

    /**
  * Points defining the selection polygon.
  */
    QPolygon selectionPolygon;

    /**
  * Number of points defining the selection polygon.
  */
    uint nbSelectionPoints;

    /**Boolean used to know if there is a closing line for the polygon and so if it is necessary to remove it*/
    bool polygonClosed;

    /**Minimal abscissa  in window coordinate*/
    long abscissaMin;

    /**Maximal abscissa in window coordinate*/
    long abscissaMax;

    /**Minimal ordinate in window coordinate*/
    long ordinateMin;

    /**Maximal ordinate in window coordinate*/
    long ordinateMax;

    /**The abscissa dimension*/
    int dimensionX;

    /**The ordinate dimension*/
    int dimensionY;

    /**The dimension of the time.*/
    int timeDimension;

    /**Sampling rate (time between two samples) in micro second.*/
    double samplingInterval;

    /**The step, in second, used to draw information mark on the time axis.
  * The default is 60 second.
  */
    int timeStepInSecond;

    /**The step, in recording unit, used to draw information mark on the time axis.*/
    long timeStepInRecordingUnit;

    /**Size of scatter plot points in pixels (default: 2, range 1-10).*/
    int pointSize;
    /**Width of the selection polygon line in pixels (default: 1, range 1-10).*/
    int selectionLineWidth;

    QCursor newClusterCursor;
    QCursor newClustersCursor;
    QCursor deleteNoiseCursor;
    QCursor deleteArtifactCursor;


    class ComputeEvent;
    friend class ComputeEvent;

    /**Returns a new ComputeEvent.*/
    ComputeEvent* getComputeEvent(QPolygon polygon){
        return new ComputeEvent(polygon);
    }

    /**
  * Internal class use to inform the Cluster View that it is time to compute the new data
  * corresponding to the polygon of selection. The aim of this event is to allow the view
  * to close the polygon of selection before asking for the computation.
  *@author Lynn Hazan
  */
    class ComputeEvent : public QEvent{
        //Only the method getComputeEvent of ClusterView has access to the private part of ComputeEvent,
        //the constructor of ComputeEvent being private, only this method con create a new ComputeEvent
        friend ComputeEvent* ClusterView::getComputeEvent(QPolygon selectionPolygon);

    public:
        ~ComputeEvent(){}
        QPolygon polygon(){return selectionPolygon;}

    private:
        explicit ComputeEvent(QPolygon polygon):QEvent(QEvent::Type(QEvent::User + 700)),selectionPolygon(polygon){}

        QPolygon selectionPolygon;
    };

private:
    // Watershed preview overlay state (see setWatershedOverlay).
    QImage  wsImage;
    double  wsXMin = 0.0, wsXMax = 0.0;
    double  wsYMin = 0.0, wsYMax = 0.0;
    QString wsHud;

    // DipSplit post-commit HUD state (see setDipsplitPostCommitHud).
    // Just a text string drawn over the doublebuffer in viewport pixels.
    QString         dsHud;

    // Helper called from paintEvent after the doublebuffer blit.  Draws
    // the overlay image stretched into the world rect, then writes the
    // HUD text in viewport pixels.
    void paintWatershedOverlay(QPainter& p, const QRect& worldRect);

    // Helper called from paintEvent after the doublebuffer blit.  Draws
    // the dipsplit post-commit HUD text at top-left in viewport pixels.
    void paintDipsplitPostCommitHud(QPainter& p);

};

#endif
