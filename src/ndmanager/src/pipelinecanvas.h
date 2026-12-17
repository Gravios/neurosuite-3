/***************************************************************************
 * pipelinecanvas.h
 *
 * The canvas of the Pipeline tab: the nodes, their ports and edges, the loop
 * frames and the marks of a run, drawn with QPainter; selecting, dragging,
 * connecting, deleting, dropping from the palette; zoom, pan and fit.
 *
 * It reads the lists of the model (pipelinegraph.h) and changes them only
 * after its edit guard has said yes; what it did it says with a signal, and
 * the page records it.
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#pragma once

#include <cmath>
#include <functional>
#include <QColor>
#include <QHash>
#include <QList>
#include <QMap>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QVector>
#include <QWidget>

#include "pipelinedefs.h"
#include "pipelinegraph.h"

class QImage;

/** What a run says of one step of a node (`ndm status --json`). */
struct PipelineStepState {
    QString key;       ///< n4@r2, n5@r1#2
    int     round = 0; ///< 0 outside a loop
    QString status;    ///< done, running, waiting, released, pending, failed, ...
    QString time;      ///< ISO time the status was recorded
    QString base;      ///< the signal base it runs on (rat01-es1)
    QString note;
    QStringList deps;  ///< the keys of the steps it is made from
};
/** Node id -> its steps, in run order. */
using PipelineRunState = QHash<QString, QVector<PipelineStepState>>;

// ── PipelineCanvas ────────────────────────────────────────────────────────────

/** Custom-painted canvas for the node graph.
 *
 *  Coordinate systems
 *  ──────────────────
 *    World:  nodes[i].pos is in world coords.
 *    Screen: screen = world * zoom + pan.
 *
 *  Interactions
 *  ────────────
 *    Left-drag node body     → move node
 *    Left-drag output port   → draw pending edge; release on input port = connect
 *                              (refused, with edgeRejected, into the root or
 *                              when it would close a cycle)
 *    Left-click empty space  → deselect
 *    Right-drag / mid-drag   → pan (so does a left-drag on empty space)
 *    Wheel                   → pan vertically; Shift+wheel horizontally
 *    Ctrl+wheel, + / -       → zoom about the cursor / the centre
 *    F                       → fit the graph;  0 → 100 %
 *    Left-click edge stripe  → select edge (shown highlighted; Delete removes it)
 *    Delete / Backspace      → remove selected node (and its edges) or edge
 *    Double-click empty      → (no-op; add via palette)
 *    Drop from palette       → create node at drop position
 */
class PipelineCanvas : public QWidget
{
    Q_OBJECT
public:
    explicit PipelineCanvas(QWidget* parent = nullptr);

    // ── Data binding ──────────────────────────────────────────────────────────
    /** Bind to the page's node/edge/loop lists (non-owning). */
    void bind(QList<PipelineNode>* nodes, QList<PipelineEdge>* edges,
              QList<PipelineLoop>* loops = nullptr);

    /** Clear and lay out @p types as a horizontal chain. */
    void loadPreset(const QVector<QString>& types);

    void deleteSelected();

    // ── View ────────────────────────────────────────────
    static constexpr double ZOOM_MIN = 0.2;
    static constexpr double ZOOM_MAX = 2.0;
    double zoomFactor() const { return zoom; }
    /** Set the zoom, keeping the world point under @p anchor (screen
     *  coordinates) where it is. */
    void setZoom(double z, const QPointF& anchor);
    /** Zoom by @p factor about the centre of the canvas. */
    void zoomBy(double factor);
    /** Show the whole graph: zoom out as far as needed (never in beyond
     *  100 %) and centre it.  The fit is kept across resizes until the view
     *  is panned or zoomed by hand. */
    void fitToGraph();
    /** Connectors on the top and bottom of a node (a vertical tree) instead
     *  of left and right.  The ports of a multi-node's rows are then at the
     *  right end of its bottom edge, numbered. */
    void setVertical(bool on) { vertical = on; update(); }
    bool isVertical() const { return vertical; }
    /** Asked before an edit of the pipeline itself (an edge, a node added or
     *  removed); false refuses it.  Moving a node is not asked about. */
    void setEditGuard(std::function<bool()> guard) { editGuard = std::move(guard); }
    /** Whether a step of the node is running, by the run state shown. */
    bool nodeRunning(const PipelineNode& n) const;
    bool anyRunning() const;
    /** The running nodes' outline alternates between two strengths. */
    void setRunPulse(bool strong) { if (runPulse != strong) { runPulse = strong; update(); } }
    /** Snap to grid: a node that is dragged or dropped lands on a multiple
     *  of GRID / 2 (the grid's squares are GRID wide at 100 %). */
    void setSnap(bool on) { snap = on; }
    bool snaps() const { return snap; }
    static constexpr double GRID = 40.0;
    static QPointF snapped(const QPointF& pos) {
        const double s = GRID / 2.0;
        return QPointF(std::round(pos.x() / s) * s, std::round(pos.y() / s) * s);
    }
    /** A node position of the left-to-right layout as its place in the
     *  top-to-bottom one, and back (the same mapping both ways): a node is
     *  wider than high, so steps across shrink and steps down widen. */
    static QPointF transposed(const QPointF& pos) { return QPointF(pos.y() * 2.5, pos.x() / 2.5); }
    /** The nodes and loop frames, in world coordinates (null when empty). */
    QRectF graphRect() const;

    /** The run's state, drawn on the nodes (a mark per round) and told in
     *  their tooltips; empty = no run known. */
    void setRunState(const PipelineRunState& state) { runState = state; update(); }
    /** The mark of a node's round: its steps' statuses folded into one
     *  (the one that most needs attention); empty when the node has none. */
    static QString foldStatus(const QVector<PipelineStepState>& steps, int round);

    /** Drop every selection / drag / connection / pan-in-progress state.
     *  Called whenever the bound node list is replaced wholesale (load,
     *  setPrograms, clearGraphToRoot), so no id from the previous graph
     *  survives to be deleted, dragged or connected from. */
    void resetInteraction();

    /** Advance the id counter past every "n<digits>" id in the bound node
     *  list, so ids kept from a loaded file never collide with freshly
     *  allocated ones. */
    void reserveIds();

    QString selectedNodeId()  const { return selNodeId; }
    /** Height of a node: its header plus one line per row. */
    static float nodeHeight(const PipelineNode& n) { return NH + ROWH * float(n.rows.size()); }
    QString selectedEdgeKey() const { return selEdgeKey; }

signals:
    void nodeSelected(const QString& id);
    void selectionCleared();
    void graphModified();
    /** An edge drag was refused; @p reason is user-facing. */
    void edgeRejected(const QString& reason);
    /** A node was moved: the layout changed, the pipeline did not. */
    void layoutModified();
    /** An edge was drawn (before graphModified). */
    void edgeAdded(const QString& from, const QString& to);
    /** The zoom changed (the toolbar shows it). */
    void zoomChanged(double zoom);
    /** A loop's round badge was clicked: @p round of loop @p loopId is shown (0 = every round). */
    void loopRoundChanged(const QString& loopId, int round);
    /** A node was right-clicked (it is selected first): the page shows its context menu at @p globalPos. */
    void nodeContextMenuRequested(const QString& id, const QPoint& globalPos);

protected:
    bool event(QEvent*) override;      // tooltips: a node's steps and their state
    void resizeEvent(QResizeEvent*) override;
    void showEvent(QShowEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dropEvent(QDropEvent*) override;
    void wheelEvent(QWheelEvent*) override;

public:
    // Node geometry — public so PipelineDesignerPage can use them
    static constexpr float NW    = 200.f;
    static constexpr float NH    = 56.f;
    static constexpr float PR    = 6.f;
    static constexpr float CR    = 8.f;   // corner radius
    static constexpr float HBAR  = 4.f;   // header stripe height
    static constexpr float ROWH  = 16.f;  // one multi-node row
    static constexpr float LOOPPAD = 22.f; // loop frame margin around its nodes

    /** Allocate the next unique node id (e.g. "n42").  Never returns an
     *  id already present in the bound node list. */
    QString allocateId();

    /** Programmatically select a node by id and update the display. */
    /** The round of a loop the canvas and the inspector show (0 = every round, the node's own values). */
    int  loopRound(const QString& loopId) const;
    /** Forget the rounds shown of loops that are gone or have fewer rounds now (0 = every
     *  round again).  True when one was forgotten. */
    bool pruneRounds();
    /** Show round @p round of the loop (its badge highlighted); emits loopRoundChanged. */
    void setLoopRound(const QString& loopId, int round);
    void selectNode(const QString& id) {
        selNodeId  = id;
        selEdgeKey.clear();
        update();
        emit nodeSelected(id);
    }

private:

    QList<PipelineNode>* nodes = nullptr;
    QList<PipelineEdge>* edges = nullptr;
    QList<PipelineLoop>* loops = nullptr;

    QString selNodeId;
    QString selEdgeKey;   // "fromId→toId"
    PipelineRunState runState;
    void drawRunMarks(QPainter& p, const PipelineNode& n);
    /** The round badges of each loop, in world coordinates, as last drawn: (rect, loop, round). */
    struct RoundBadge { QRectF rect; QString loop; int round; };
    QVector<RoundBadge> roundBadges;
    QHash<QString, int> shownRound;

    // drag state
    QString  dragId;
    QPointF  dragOffset;
    QPointF  dragStartPos;
    bool     panActive = false;
    QPointF  panStart;
    QPointF  pan = {40, 40};
    double   zoom = 1.0;
    bool     fitPending = false;   ///< refit at the next resize / show

    // connection state
    bool    connecting = false;
    QString connectFrom;
    int     connectRow = 0;   ///< the row port dragged from (0 = main)
    QPointF connectCursor;

    int idSeq = 0;
    QString newId() { return allocateId(); }
    bool hasNodeId(const QString& id) const;

    /** True when adding from→to would close a cycle: @p to already
     *  reaches @p from (or they are the same node). */
    bool wouldCreateCycle(const QString& from, const QString& to) const;

    // coord helpers
    QPointF w2s(const QPointF& w) const { return w * zoom + pan; }
    QPointF s2w(const QPointF& s) const { return (s - pan) / zoom; }

    QRectF  nodeRect(const PipelineNode& n) const;
    QPointF outPort(const PipelineNode& n)  const;
    QPointF inPort(const PipelineNode& n)   const;
    /** The output port of row @p row (1-based); the main port for 0. */
    QPointF rowPort(const PipelineNode& n, int row) const;
    const PipelineNode* findNode(const QString& id) const;
    /** A loop's frame in world coordinates (its nodes' rects, padded). */
    QRectF  loopRect(const PipelineLoop& l) const;

    // hit testing
    PipelineNode* nodeAt(const QPointF& world);
    /** The output port under @p w: 0 the main one, k row k, -1 none. */
    int           hitOutPort(const PipelineNode& n, const QPointF& w) const;
    bool          hitOut(const PipelineNode& n, const QPointF& w) const;
    bool          hitIn(const PipelineNode& n,  const QPointF& w) const;
    QString       edgeAt(const QPointF& world) const;    // returns "from→to" or ""

    // drawing
    void drawGrid(QPainter& p);
    void drawLoops(QPainter& p);
    void drawEdge(QPainter& p, const PipelineEdge& e, bool selected);
    void drawNode(QPainter& p, const PipelineNode& n);
    void drawPending(QPainter& p);

    // edge bezier path (drawn in world coords, under the painter's transform)
    QPainterPath edgePath(const QPointF& p1, const QPointF& p2) const;
    bool vertical = false;
    bool runPulse = false;
    std::function<bool()> editGuard;
    bool mayEdit() const { return !editGuard || editGuard(); }
    bool snap = false;
};
