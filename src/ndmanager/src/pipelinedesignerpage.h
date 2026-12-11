/***************************************************************************
 * pipelinedesignerpage.h
 *
 * Node-based graphical pipeline designer for ndmanager.
 * Appears as the "Pipeline" entry in the parameter tree, alongside Plugins.
 *
 * Architecture
 * ────────────
 *   PipelineDesignerPage (QWidget)
 *   ├─ toolbar: preset combo, clear, fit / zoom, save, apply
 *   ├─ notice bar: load failures / warnings, refused edges
 *   ├─ QSplitter
 *   │   ├─ PaletteSidebar  — QTreeWidget of the ndm_ scripts by purpose, drag-enabled
 *   │   ├─ PipelineCanvas  — custom QPainter widget; nodes + bezier edges
 *   │   └─ InspectorPanel  — QFormLayout parameter editor for selected node
 *   │                        (sections Parameters / Run flow / Loop, each foldable)
 *   └─ (Apply sends the graph's program order, plus the parameters edited
 *       in the inspector, back to ParameterView::setProgramList)
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#pragma once

#include <QWidget>
#include <cmath>
#include <functional>
#include <QPointF>
#include <QRectF>
#include <QColor>
#include <QVector>
#include <QMap>
#include <QList>
#include <QPair>
#include <QString>
#include <QPainterPath>
#include <QSet>
#include <QHash>

#include <klustersshared/programinformation.h>

// ── Forward declarations ─────────────────────────────────────────────────────
class QTreeWidget;
class QTreeWidgetItem;
class QScrollArea;
class QFormLayout;
class QLabel;
class QCheckBox;
class QLineEdit;
class QComboBox;
class QPushButton;
class QSplitter;
class QPlainTextEdit;
class QImage;

// ── Script metadata ──────────────────────────────────────────────────────────

struct NdmParamDef {
    QString name;
    QString defaultValue;
    QString status;       ///< "Mandatory" or "Optional"
    /** The condition under which the plugin reads the parameter, over its
     *  other parameters ("filter = butterworth"; the grammar is described in
     *  tools/parameter_conditions.yaml); empty = always. */
    QString when;
};

struct NdmScriptDef {
    QString              type;       ///< "ndm_extractspikes"
    QString              label;      ///< "Extract Spikes"
    QString              brief;      ///< one-line tooltip
    QString              category;   ///< "detection"
    QString              startFlag;  ///< "spikes" / "wideband" / ""
    QVector<NdmParamDef> params;
    /** What an empty value of a parameter that conditions look at means:
     *  the plugin's default. */
    QVector<QPair<QString,QString>> assume;
};

/** Whether the condition @p when (NdmParamDef::when) holds; @p value gives a
 *  parameter's value. */
bool ndmConditionHolds(const QString& when, const std::function<QString(const QString&)>& value);

/** Whether the plugin reads parameter @p name with the values @p value gives:
 *  its condition holds -- an empty deciding parameter counting as the
 *  plugin's default -- and every parameter that decides it applies too. */
bool ndmParamApplies(const NdmScriptDef& def, const QString& name,
                     const std::function<QString(const QString&)>& value, int depth = 0);

// ── Parameters that follow an earlier step ──────────────────────────────────

/** A step a linked parameter follows: its parameter @c param, or -- a step
 *  without it -- the value it stands for (@c constant).  While @c suffixParam
 *  of the step is 2 or more, @c suffixText and that number are appended.
 *  With neither @c param nor @c constant: a step the value is not followed
 *  through. */
struct NdmLinkSource {
    QString type, param, constant, suffixParam, suffixText;
};

/** A parameter that names what an earlier step wrote: it follows the nearest
 *  of its sources before the node (tools/parameter_links.yaml). */
struct NdmParamLink {
    QString                type, param;
    QVector<NdmLinkSource> sources;
};

/** A named set of values for parameters of a plugin that belong together
 *  (tools/parameter_profiles.yaml); an empty value leaves the parameter to
 *  the plugin. */
struct NdmParamProfile {
    QString type, name, about;
    QVector<QPair<QString, QString>> values;
};

const QVector<NdmParamProfile>& ndmParamProfiles();

const QVector<NdmParamLink>& ndmParamLinks();
const NdmParamLink* ndmParamLink(const QString& type, const QString& param);

/** Where a linked parameter of a node stands. */
struct NdmLinkState {
    enum Kind {
        None,      ///< the parameter follows nothing
        Open,      ///< no step it follows is before the node
        Follows,   ///< it has the value the steps before give
        Differs,   ///< it has another value
        Unclear    ///< the nearest steps before do not give one value
    };
    Kind        kind = None;
    QString     value;     ///< what the steps before give (Follows, Differs)
    QStringList sources;   ///< their node ids
    QStringList values;    ///< what each gives (Unclear: more than one)
};

/** A condition in words ("filter is butterworth"). */
QString ndmConditionWords(const QString& when);

/** Returns the full list of known ndm_ script definitions (static). */
const QVector<NdmScriptDef>& ndmScriptDefs();

/** Returns the definition for @p type, or nullptr if unknown. */
const NdmScriptDef* ndmScriptDef(const QString& type);

// ── Category visual style ─────────────────────────────────────────────────────

struct CategoryStyle {
    QString label;
    QColor  bg;      ///< node body fill
    QColor  accent;  ///< header stripe, port, border when selected
};

const QMap<QString, CategoryStyle>& categoryStyles();

/** The categories of the built-in plugins, in the order the table lists them
 *  (the order purpose branches are shown in; plugincategory.h). */
QStringList ndmCategoryOrder();

/** The display name of a category ("postprocess" -> "Post-sort"); one the
 *  built-in table does not style is named from its key. */
QString ndmCategoryLabel(const QString& category);

// ── Pipeline data model ────────────────────────────────────────────────────────

struct PipelineNode {
    QString                    id;
    QString                    type;         ///< ndm_ program name
    QPointF                    pos;          ///< world coords (top-left)
    bool                       enabled = true;
    /** name → value, ordered. Index in vector = row in ProgramInformation. */
    QVector<QPair<QString,QString>> params;
    /** Names of the parameters edited in the inspector since the last
     *  Apply.  Apply pushes only these onto a plugin that is already in
     *  the Plugins tab.  Not saved in pipeline files. */
    QSet<QString> editedParams;
    /** Parameters the plugin has now that the loaded file did not list for
     *  this node: offered in the inspector, empty (the plugin's default).
     *  One that is still empty is not written back, so loading and saving a
     *  file does not change it (nor the digests of its steps). */
    QSet<QString> offeredParams;
    /** Multi-node rows: the node runs once per row, each row's values
     *  overriding its parameters; empty = an ordinary node. */
    QVector<QVector<QPair<QString,QString>>> rows;
    /** In a loop: the rounds the node runs in ("2", "1,3"); empty = all. */
    QString rounds;
    /** The signal base it runs on: "" (the step's default), root, current
     *  or a lineage (e, es1). */
    QString base;
};

/** A loop frame: its nodes run round after round (ndm_start unrolls it). */
struct PipelineLoop {
    QString     id;
    int         rounds = 2;
    QStringList nodes;
    /** "<node>.<param>" -> one value per round. */
    QVector<QPair<QString, QStringList>> table;
};

/** Per plugin type, the (name, value) parameters edited in the inspector
 *  since the last Apply — see PipelineDesignerPage::applyRequested. */
using PipelineParamEdits = QHash<QString, QVector<QPair<QString,QString>>>;

struct PipelineEdge {
    QString from;  ///< source node id
    QString to;    ///< destination node id
    int     row = 0;  ///< from that row of a multi-node (1-based); 0 = the node's main port
};

/** What a run says of one step of a node (`ndm status --json`). */
struct PipelineStepState {
    QString key;       ///< n4@r2, n5@r1#2
    int     round = 0; ///< 0 outside a loop
    QString status;    ///< done, running, waiting, released, pending, failed, ...
    QString time;      ///< ISO time the status was recorded
    QString base;      ///< the signal base it runs on (rat01-es1)
    QString note;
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

// ── PipelineDesignerPage ──────────────────────────────────────────────────────

class PipelineDesignerPage : public QWidget
{
    Q_OBJECT
public:
    explicit PipelineDesignerPage(QWidget* parent = nullptr);
    ~PipelineDesignerPage() override;

    /** Populate the canvas from a programs list (called by initialize()). */
    void setPrograms(const QList<ProgramInformation>& programs);

    /** Empty-out the graph and synthesise a single ndm_start root node.
     *  Used when no pipeline file exists for the current session — the
     *  user starts from a clean slate with just the orchestrator entry,
     *  not a graph pre-populated from the YAML's parameter-only
     *  programs: block. */
    void clearGraphToRoot();

    /** Serialise the current graph to a YAML pipeline file at @p path.
     *  Schema: { nodes: [{id, type, pos, enabled, params{}}],
     *            edges: [{from, to}] }.
     *  Returns true on success.  On failure, @p error (if non-null) is
     *  populated with a human-readable description and false is returned.
     *  @p markSaved: clear the unsaved-edits flag on success.  Pass false
     *  when writing a copy that is not the session's default pipeline (Save
     *  Pipeline As under another name): the default file is still stale. */
    bool savePipelineFile(const QString& path, QString* error = nullptr,
                          bool markSaved = true);

    /** Replace the current graph with the contents of a pipeline file.
     *  Enforces the sticky-root rules: exactly one ndm_start (synthesised
     *  if absent, extra ones dropped), no edge into it.  Also drops
     *  unknown node types and cycle-closing edges and renames duplicate
     *  ids.  Every repair is described in @p error (a warning: the call
     *  still returns true).  Node order is kept as in the file — it is
     *  the order ndm_start's topological sort breaks ties in.
     *  On failure the graph is untouched, @p error says why (python3 not
     *  starting, a timeout and a parse error are told apart) and the
     *  path is remembered as failedLoadPath(). */
    bool loadPipelineFile(const QString& path, QString* error = nullptr);

    /** Absolute path of the last pipeline file that failed to load, or
     *  empty.  Cleared by a successful load, and by a successful save to
     *  that same path.  ParameterView::savePipelineDefault asks before
     *  overwriting it: the graph on screen is not what that file holds. */
    QString failedLoadPath() const { return lastFailedLoad; }

    /** Absolute path of the pipeline file the graph was last loaded from or
     *  saved to (markSaved), or empty.  Its <name> in
     *  <session>.ndm.<name>.pipeline is the run's NDM_PIPELINE. */
    QString pipelineFile() const { return currentFile; }

    /** Take the edit in the field that has the focus (a parameter or a Run
     *  flow field takes its text when the focus leaves it), so a save by
     *  shortcut while typing saves what is typed.  The focus comes back. */
    void commitEdits();

    /** Run `ndm_pipeline.py check` (when it is on PATH) on a saved file and
     *  show what ndm_start would refuse in the notice bar.  Returns the
     *  problems (empty when none, or when the checker is not found). */
    QStringList checkSavedFile(const QString& path);

    /** Ask `ndm status --json` where the run of the pipeline on screen is and
     *  show it: the stage line under the toolbar, a mark per round on each
     *  node.  Asynchronous unless @p wait.  Without a pipeline file, or
     *  without ndm_pipeline.py on PATH, the stage line is hidden. */
    void refreshRunStatus(bool wait = false);
    /** The stage line as shown ("paused at gate n11@r1 ...  ·  9 of 24 steps
     *  done"); empty when no status is known. */
    QString runStageText() const { return stageText; }
    /** "<node> r<round>:<status>" for every mark drawn, in node order. */
    QStringList runMarks() const;
    /** One line per node, "<id> <type>: <name>[=<value>] ..." -- the
     *  parameters the inspector offers (ndmanager --pipeline-check prints
     *  them). */
    QStringList nodeParameterLines() const;
    /** Selects node number @p index (in file order) and shows it in the
     *  inspector, as a click on it does; false when there is none. */
    bool inspectNodeAt(int index);

    /** Connectors top and bottom (true) or left and right; @p moveNodes also
     *  turns the layout (PipelineCanvas::transposed).  Kept in the pipeline
     *  file (`connectors: vertical`) and, for new graphs, in the settings. */
    void setVerticalConnectors(bool on, bool moveNodes);
    bool verticalConnectors() const;
    // ── Editing while the pipeline runs, or after part of it ran ─────────
    /** A run of the pipeline is going (and not paused at a gate): the
     *  pipeline cannot be edited.  Nodes can still be moved. */
    bool runLocked() const;
    /** A run not started from this window (a terminal, another ndmanager, or
     *  this one before it was closed) is going on this machine. */
    bool otherRunGoing() const;
    /** Steps of the pipeline have run and none is running: an edit is asked
     *  about first (once, until the pipeline is saved). */
    bool partlyRun() const;
    /** Whether an edit may be made now: false while locked (said in the
     *  notice line) or when the question was answered no. */
    bool mayEdit();
    /** Whether the session file has changes that are not saved (the other
     *  pages): Run Pipeline asks first then, since the run reads the file. */
    void setSessionModifiedCheck(std::function<bool()> check) { sessionModified = std::move(check); }
    /** The question of a partly run pipeline; a QMessageBox unless set. */
    void setEditQuestion(std::function<bool()> ask) { askEdit = std::move(ask); }

    // ── Running the pipeline from the tab ───────────────────────────────
    /** Start ndm_start on the pipeline file, as Run Pipeline does (no
     *  question asked).  The run is its own process: it goes on when
     *  ndmanager closes, and writes to runLogFile().  False (and @p error)
     *  when it cannot be started. */
    bool startRun(QString* error);
    /** Stop the run started here: ndm_start is told to end (it stops its
     *  step and releases the run lock). */
    void stopRun();
    /** Whether the run started here is still going. */
    bool runGoing() const;
    /** <session>.ndm.<name>.log beside the pipeline file ("" without one). */
    QString runLogFile() const;
    /** The ids of the nodes with a step running, by the run state shown. */
    QStringList runningNodes() const;
    /** What the console shows. */
    QString consoleText() const;
    /** Read what the log gained since the last look (the console's timer does). */
    void tailLog();

    /** Snap to grid (the toolbar's Snap; kept in the settings). */
    void setSnapToGrid(bool on);
    bool snapToGrid() const;
    /** Put a node where a drag would leave it: on the grid with Snap on. */
    bool moveNode(const QString& id, const QPointF& to);

    /** Where the linked parameter @p param of node @p nodeId stands;
     *  @p without leaves one edge out of the graph. */
    NdmLinkState linkState(const QString& nodeId, const QString& param,
                           const PipelineEdge* without = nullptr) const;
    /** One line per linked parameter of every node:
     *  "<id> <type> <param>=<value> <state> [<sources> (<values>)]". */
    QStringList linkLines() const;
    /** An edit as the tab makes it, for ndmanager --pipeline-links:
     *  "set:<id>.<param>=<value>", "connect:<id>><id>", "follow:<id>.<param>";
     *  and through the inspector: "type:<id>.<param>=<value>" (typed into the
     *  field and entered), "take:<id>.<param>" (the field's arrow),
     *  "inspect:<id>" (the rows of the linked parameters).  @p error gets
     *  what the edit said ("set: ", "row: ", "notice: " lines), or -- false
     *  -- why it cannot be made. */
    bool editLinked(const QString& op, QString* error);

    /** Read current graph back as an ordered ProgramInformation list.
     *  Emits nothing — purely a data accessor. */
    QList<ProgramInformation> getPrograms() const;

    /** A plugin's parameter was changed on its Plugins page: every node of
     *  type @p type that carries @p name takes @p value, and an inspector
     *  edit of it not yet applied is dropped (the newer value wins).  The
     *  pipeline counts as unsaved; Apply is not needed (both sides agree).
     *  Returns true when a node changed. */
    bool setProgramParameter(const QString& type, const QString& name, const QString& value);

    /** Per plugin type (first enabled node of the type in run order wins),
     *  the parameters edited in the inspector since the last Apply. */
    PipelineParamEdits editedParameterValues() const;

    /** True when the graph has edits not yet written to a pipeline file:
     *  set by any edit, cleared by a successful savePipelineFile and by
     *  replacing the graph (load, setPrograms, clearGraphToRoot).  Apply
     *  does not clear it — Apply does not write the file ndm_start reads. */
    bool isModified() const { return unsaved; }

    /** Render the canvas at @p size into an image (headless checks). */
    QImage renderCanvas(const QSize& size);

    /** The loops of the graph (pipeline-file `loops:`). */
    const QList<PipelineLoop>& pipelineLoops() const { return loops; }

    /** Show @p text in the notice bar under the toolbar (red when
     *  @p isError).  Empty text hides the bar.  With @p timeoutMs > 0 the
     *  notice hides itself after that long unless replaced meanwhile. */
    void showNotice(const QString& text, bool isError = false, int timeoutMs = 0);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    /** Follows Settings > Theme: a palette change that turns the theme from
     *  dark to light (or back) restyles the page. */
    void changeEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;

signals:
    /** Emitted when "Apply Pipeline" is clicked.
     *  ParameterView connects this to setProgramList().
     *  @p programs  getPrograms(): enabled nodes in run order, each with
     *               its node parameters (used for plugins not yet in the
     *               Plugins tab).
     *  @p edited    per type, only the parameters the user edited in the
     *               inspector since the last Apply (pushed onto plugins
     *               already in the Plugins tab). */
    void applyRequested(const QList<ProgramInformation>& programs,
                        const PipelineParamEdits& edited);

    void graphModified();

    /** Emitted when the user clicks the toolbar Save button (or hits the
     *  Ctrl+Alt+P shortcut routed through ndManager).  ParameterView
     *  resolves the session base path and writes
     *  <session>.ndm.default.pipeline. */
    void savePipelineRequested();

    /** Emitted when the user clicks Save As… (Ctrl+Alt+Shift+P).
     *  ParameterView prompts for a name and writes
     *  <session>.ndm.<n>.pipeline. */
    void saveAsPipelineRequested();

    /** "Release gate" on an ndm_gate node: ParameterView runs
     *  ndm_gate --release for every waiting key of node @p nodeId. */
    void releaseGateRequested(const QString& nodeId);

private slots:
    void onNodeSelected(const QString& id);
    void onSelectionCleared();
    void onGraphModified();
    void onParamEdited();
    void onEnabledToggled(bool);
    /** Rows, rounds, base or loop fields edited in the inspector. */
    void onFlowEdited();
    void onApply();
    void onClear();
    void onEdgeRejected(const QString& reason);
    void onEdgeAdded(const QString& from, const QString& to);
    void onPresetChanged(int index);
    /** Adds the plugin of a palette entry to the graph (double-click, or
     *  Enter on it); Enter on a purpose branch opens or closes it. */
    void onPaletteActivated(QTreeWidgetItem* item);

private:
    void buildPalette();
    /** Colours of the palette entries (category dots, text) for the theme. */
    void colourPalette();
    /** Every style sheet, the palette, the inspector and the canvas again,
     *  for the theme as it is now. */
    void restyle();
    bool styledDark = true;      ///< the theme the page is styled for
    bool restyling = false;
    void buildInspector();
    bool readPipelineFile(const QString& path, QString* error);
    void populateInspector(const QString& id);
    void clearInspector();
    void refreshApplyState();

    // data
    QList<PipelineNode> nodes;
    QList<PipelineEdge> edges;
    QList<PipelineLoop> loops;
    /** Graph edited since the last Apply (drives the Apply button). */
    bool                applyPending = false;
    /** Graph edited since the last pipeline-file load / save. */
    bool                unsaved = false;
    QString             lastFailedLoad;
    QString             currentFile;
    /** The comment lines a loaded pipeline file starts with (a template's
     *  explanation, a user's notes): written back at the top by a save. */
    QStringList         fileHeader;

    // canvas
    PipelineCanvas* canvas;

    // palette
    QTreeWidget* palette;

    // inspector widgets
    QScrollArea* inspScroll;
    QWidget*     inspWidget;
    QLabel*      inspTitle;
    QCheckBox*   inspEnabled;
    QWidget*     inspParamArea;
    QFormLayout* inspForm;
    /** Parallel to the selected node's params: one QLineEdit per row. */
    QVector<QLineEdit*> paramEdits;
    /** The note under the parameters: how many do not apply (and the link
     *  that shows them, dimmed). */
    QPushButton* verticalBtn = nullptr;
    QString stageState;            ///< `ndm status`' stage: running, paused, failed, stopped, finished ...
    int     stageDone = 0;         ///< steps done
    bool    planEdited = false;    ///< the pipeline itself differs from the file (not only its layout)
    bool    editConfirmed = false; ///< the question was answered yes for this state of the file
    bool    lockShown = false;
    qint64  lockPid = 0;           ///< the ndm_start that holds the run lock on this machine (`ndm status`)
    bool    askingEdit = false;    ///< the question is open (a field losing focus to it is not a second edit)
    std::function<bool()> askEdit;
    std::function<bool()> sessionModified;
    void onLayoutModified();
    void applyLockState();
    void revertInspector();
    QPushButton* clearBtnPtr = nullptr;
    QPushButton* runBtn = nullptr;
    class QPlainTextEdit* console = nullptr;
    QLabel*      consoleTitle = nullptr;
    class QTimer* runTimer = nullptr;
    qint64  runPid = 0;
    QString shownLog;          ///< the log file the console shows
    qint64  logOffset = 0;     ///< how much of it was read
    bool    wasGoing = false;
    int     runTicks = 0;
    void onRun();
    void onRunTick();
    void refreshRunButton();
    /** Where ndm_start is typed for the pipeline file: the directory of the
     *  session's parameter file; and its session name and pipeline name. */
    bool runPlace(QString* dir, QString* stem, QString* name, QString* error) const;
    QPushButton* snapBtn = nullptr;
    QLabel* inspHiddenNote = nullptr;
    /** Per parameter row of the inspector: its label, and the "take the
     *  value of the step before" action of a linked parameter (else null). */
    /** The hover help of a parameter: its status and starting value, then its
     *  section of the plugin's help (ParameterCatalog). */
    static QString paramHelpText(const QString& type, const QString& name);
    /** Set a parameter's hover help on its field and its label. */
    static void setParamTip(QWidget* field, QWidget* label, const QString& text);
    /** The inspector's Profile drop-down (null: the plugin has no profiles). */
    QComboBox* inspProfile = nullptr;
    /** The profile whose every value the node has, or "". */
    QString profileOf(const PipelineNode& node) const;
    void applyProfile(const QString& name);
    void refreshProfile();
    QVector<QLabel*>  paramLabels;
    QVector<QAction*> linkActions;
    /** Set a parameter and, with it, the linked parameters of the nodes
     *  behind that followed it; @p followed collects what was set there. */
    void changeParam(const QString& nodeId, const QString& name, const QString& value,
                     QStringList* followed, int depth = 0);
    QVector<QPair<QString, QString>> followersOf(const QString& nodeId) const;
    /** After a new edge: the nodes behind it take what now comes before them. */
    QStringList followAfterEdge(const QString& from, const QString& to);
    void refreshLinkMarks();
    void noteFollowed(const QStringList& followed);
    bool showAllParams = false;
    void updateParamApplicability();
    // run-flow fields of the selected node
    QWidget*        inspFlowArea = nullptr;
    QPlainTextEdit* rowsEdit = nullptr;       ///< "name=value; name=value" per row
    QLineEdit*      roundsEdit = nullptr;
    QLineEdit*      baseEdit = nullptr;
    QLineEdit*      loopEdit = nullptr;       ///< the loop id the node is in
    QLineEdit*      loopRoundsEdit = nullptr;
    QPlainTextEdit* loopTableEdit = nullptr;  ///< "node.param = v1 | v2" per line
    QPushButton*    releaseBtn = nullptr;
    void populateFlow(const PipelineNode& n);
    void removeNodeFromLoops(const QString& id);

    // toolbar
    QComboBox*   presetCombo;
    QPushButton* applyBtn;
    QLabel*      noticeLabel = nullptr;
    QPushButton* zoomBtn = nullptr;      ///< shows the zoom; a click = 100 %

    // the run: stage line and what feeds it
    QWidget*     stageBar = nullptr;
    QLabel*      stageLabel = nullptr;
    QLabel*      goOnLabel = nullptr;
    QPushButton* stageReleaseBtn = nullptr;
    QString      stageText;
    QString      stageGateNode;          ///< the node of the gate the run waits at
    PipelineRunState runState;
    class QProcess* statusProc = nullptr;
    class QFileSystemWatcher* runWatcher = nullptr;
    class QTimer* runRefreshTimer = nullptr;
    void applyRunStatus(const QByteArray& json);
    void watchRunFiles(const QString& directory, const QString& stem);

    QString inspectedId;
};
