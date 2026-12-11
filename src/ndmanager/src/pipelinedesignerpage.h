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
 * The parts live in files of their own (doc/design/pipeline-tab-architecture.md):
 *   pipelinegraph  the model: nodes, edges, loops, and the record of edits
 *   pipelinerun    the run: `ndm status`, start, stop, the log
 *   pipelinecanvas the canvas
 *   pipelinedefs   the plugins' definitions, links, profiles, category styles
 *   pipelinetheme  the colours under the theme in use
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
#include "pipelinedefs.h"
#include "pipelinegraph.h"
#include "pipelinerun.h"
#include "pipelinecanvas.h"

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

// ── Pipeline data model ────────────────────────────────────────────────────────

// The nodes, edges and loops, and the model that owns them: pipelinegraph.h

/** Per plugin type, the (name, value) parameters edited in the inspector
 *  since the last Apply — see PipelineDesignerPage::applyRequested. */
using PipelineParamEdits = QHash<QString, QVector<QPair<QString,QString>>>;


// ── PipelineDesignerPage ──────────────────────────────────────────────────────

class PipelineDesignerPage : public QWidget
{
    Q_OBJECT
public:
    explicit PipelineDesignerPage(QWidget* parent = nullptr);

    /** Populate the canvas from a programs list (called by initialize()). */
    void setPrograms(const QList<ProgramInformation>& programs);

    /** Empty-out the graph and synthesise a single ndm_start root node.
     *  Used when no pipeline file exists for the current session — the
     *  user starts from a clean slate with just the orchestrator entry,
     *  not a graph pre-populated from the YAML's parameter-only
     *  programs: block. */
    /** Back to just the root.  startAnew: as after a load (history dropped);
     *  otherwise an edit like any other, which Undo takes back. */
    void clearGraphToRoot(bool startAnew = true);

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
    /** Take back the last edit, or make it again.  An edit of the plan asks
     *  the guard as any other edit does; false when refused or none is left. */
    bool undo();
    bool redo();
    /** "<steps taken back from>/<steps> undo='..' redo='..'" (for tests). */
    QString historyLine() const;
    /** The model of the pipeline (its record of edits; for tests). */
    const PipelineGraph& model() const { return graph; }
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

    /** True when the graph differs from what its pipeline file holds (the
     *  model compares; see pipelinegraph.h): after any edit, until a
     *  successful savePipelineFile, a load, or going back to the saved state
     *  (Undo).  Apply does not change it — Apply does not write the file
     *  ndm_start reads. */
    bool isModified() const { return graph.unsaved(); }
    /** The run's state by name: idle, running, paused, failed, stopped, finished (for tests). */
    QString runStateName() const;
    /** Nodes that carry a mark of the run (for tests). */
    int markedNodes() const { return int(runState.size()); }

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
    /** The pipeline being edited.  Its lists are read through the three
     *  references below; an edit is announced (mayEdit) and then recorded
     *  (commitGraph) - see pipelinegraph.h. */
    PipelineGraph graph;
    /** The run of the pipeline file: where it is, starting and stopping it,
     *  its log (pipelinerun.h).  The page shows what it says. */
    PipelineRun run;
    QList<PipelineNode>& nodes;
    QList<PipelineEdge>& edges;
    QList<PipelineLoop>& loops;
    /** The edit just made, recorded in the model (with the canvas's direction). */
    PipelineGraph::Change commitGraph();
    /** The graph was loaded or cleared: the model starts anew from it. */
    void resetGraph();
    /** The graph was written to its file. */
    void graphSaved();
    /** Graph edited since the last Apply (drives the Apply button). */
    bool                applyPending = false;
    /** Graph edited since the last pipeline-file load / save. */
    QString             lastFailedLoad;
    QString             currentFile;
    /** The comment lines a loaded pipeline file starts with (a template's
     *  explanation, a user's notes): written back at the top by a save. */
    QStringList&        fileHeader;    ///< the model's header (it comes back with an undone Clear)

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
    bool    editConfirmed = false; ///< the question was answered yes for this state of the file
    bool    lockShown = false;
    bool    askingEdit = false;    ///< the question is open (a field losing focus to it is not a second edit)
    std::function<bool()> askEdit;
    std::function<bool()> sessionModified;
    void onLayoutModified();
    void applyLockState();
    void revertInspector();
    QPushButton* clearBtnPtr = nullptr;
    QPushButton* undoBtn = nullptr;
    QPushButton* redoBtn = nullptr;
    void onGraphRestored(int kind);
    void refreshHistoryButtons();
    QPushButton* runBtn = nullptr;
    class QPlainTextEdit* console = nullptr;
    QLabel*      consoleTitle = nullptr;
    class QTimer* runTimer = nullptr;
    int     runTicks = 0;
    void onRun();
    void onRunTick();
    void refreshRunButton();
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
    void showRunStatus();

    QString inspectedId;
};
