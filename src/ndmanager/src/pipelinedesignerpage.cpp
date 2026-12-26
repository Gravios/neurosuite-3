/***************************************************************************
 * pipelinedesignerpage.cpp
 ***************************************************************************/
#include "pipelinedesignerpage.h"
#include "parametercatalog.h"
#include "plugincategory.h"
#include "pipelinetheme.h"
#include "pipelinepalette.h"
#include "pipelineconsole.h"
#include "pipelineinspector.h"

#include <QAbstractItemView>
#include <QAction>
#include <QMenu>
#include <QHash>
#include <QStyle>
#include <numbers>
#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QImage>
#include <QPlainTextEdit>
#include <QFontDatabase>
#include <QShortcut>
#include <QUndoStack>
#include <QTreeWidget>
#include <QMap>
#include <QMimeData>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QSaveFile>
#include <QFileSystemWatcher>
#include <QHelpEvent>
#include <QToolTip>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QSettings>
#include <QRegularExpression>
#include <QShowEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSplitter>
#include <QTimer>
#include <QDateTime>
#include <QProcessEnvironment>
#include <QMessageBox>
#ifdef Q_OS_UNIX
#include <signal.h>
#endif
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <klustersshared/theme.h>

#include <cmath>

using namespace pipelinetheme;

// ═══════════════════════════════════════════════════════════════════════════
// Topological sort helper
// ═══════════════════════════════════════════════════════════════════════════

static QList<PipelineNode> topoSort(const QList<PipelineNode>& nodes,
                                    const QList<PipelineEdge>& edges)
{
    QMap<QString,QStringList> adj;
    QMap<QString,int>         indeg;
    for (const PipelineNode& n : nodes) { adj[n.id]; indeg[n.id] = 0; }
    for (const PipelineEdge& e : edges) {
        if (adj.contains(e.from) && indeg.contains(e.to)) {
            adj[e.from].append(e.to);
            indeg[e.to]++;
        }
    }
    // Seed the queue in node (= file) order, not QMap key order: ndm_start's
    // read_pipeline_file seeds Kahn's queue in YAML insertion order, and
    // the two must agree (with QMap order "n10" sorted before "n2").
    QList<QString> queue;
    for (const PipelineNode& n : nodes)
        if (indeg.value(n.id) == 0 && !queue.contains(n.id)) queue.append(n.id);

    QList<PipelineNode> result;
    QSet<QString> visited;
    while (!queue.isEmpty()) {
        const QString id = queue.takeFirst();
        visited.insert(id);
        for (const PipelineNode& n : nodes)
            if (n.id == id) { result.append(n); break; }
        for (const QString& next : adj[id])
            if (--indeg[next] == 0) queue.append(next);
    }
    // Append disconnected nodes in original order
    for (const PipelineNode& n : nodes)
        if (!visited.contains(n.id)) result.append(n);
    return result;
}

// ═══════════════════════════════════════════════════════════════════════════
// PipelineDesignerPage
// ═══════════════════════════════════════════════════════════════════════════

namespace {
QStringList leadingComment(const QString& path);             // below, with the file's reading and writing

/** The shipped pipeline files: $NEUROSUITE_PIPELINE_TEMPLATES (a folder), else
 *  <datadir>/ndmanager/templates/pipelines of the install, sorted by name. */
QStringList pipelineTemplates()
{
    const QString rel = QStringLiteral("ndmanager/templates/pipelines");
    QString dir = QString::fromLocal8Bit(qgetenv("NEUROSUITE_PIPELINE_TEMPLATES"));
    if (dir.isEmpty())
        dir = QStandardPaths::locate(QStandardPaths::GenericDataLocation, rel, QStandardPaths::LocateDirectory);
    if (dir.isEmpty())
        dir = QDir::cleanPath(QCoreApplication::applicationDirPath() + QStringLiteral("/../share/") + rel);
    QStringList files;
    const QDir folder(dir);
    for (const QString& name : folder.entryList({ QStringLiteral("*.pipeline") }, QDir::Files, QDir::Name))
        files << folder.absoluteFilePath(name);
    return files;
}

/** What the combo calls a template: its comment's first sentence, else the file's name. */
QString templateTitle(const QString& file, const QStringList& about)
{
    QString first = about.isEmpty() ? QString() : about.first().mid(1).trimmed();
    static const QRegularExpression end(QStringLiteral("\\s*(\\(|\\.(\\s|$)).*$"));
    first.remove(end);
    return first.isEmpty() ? QFileInfo(file).completeBaseName() : first;
}
}  // namespace

PipelineDesignerPage::PipelineDesignerPage(QWidget* parent)
    : QWidget(parent), fileHeader(graph.header), nodes(graph.nodes), edges(graph.edges), loops(graph.loops)
{
    setObjectName(QStringLiteral("PipelineDesignerPage"));

    // ── Outer layout: toolbar + main splitter ─────────────────────────────
    auto* vbox = new QVBoxLayout(this);
    vbox->setContentsMargins(0, 0, 0, 0);
    vbox->setSpacing(0);

    // ── Toolbar ───────────────────────────────────────────────────────────
    auto* toolbar = new QWidget;
    toolbar->setFixedHeight(40);
    setSheet(toolbar, "background:@panel;border-bottom:1px solid @line;");
    auto* tbox = new QHBoxLayout(toolbar);
    tbox->setContentsMargins(8, 0, 8, 0);
    tbox->setSpacing(8);

    auto* presetLabel = new QLabel(tr("Preset:"));
    setSheet(presetLabel, "color:@text-muted;font-size:11px;");

    presetCombo = new QComboBox;
    presetCombo->setFixedWidth(220);
    setSheet(presetCombo,
        "QComboBox{background:@raised;border:1px solid @line-strong;"
        "color:@text-button;padding:2px 6px;font-size:11px;border-radius:3px;}"
        "QComboBox::drop-down{border:none;}"
        "QComboBox QAbstractItemView{background:@raised;color:@text-button;border:1px solid @line-strong;}");
    presetCombo->addItem(tr("— select preset —"), QVariant());
    presetCombo->addItem(tr("Pipeline A  (raw → align → PCA → KK)"),
        QVariant(QStringList{"ndm_hipass","ndm_detectspikes","ndm_extractspikes","ndm_alignspikes","ndm_pca","ndm_klustakwik"}));
    presetCombo->addItem(tr("Pipeline C  (raw → align → StDeriv PCA → KK)"),
        QVariant(QStringList{"ndm_hipass","ndm_detectspikes","ndm_extractspikes","ndm_alignspikes","ndm_pca_stderiv","ndm_klustakwik"}));
    presetCombo->addItem(tr("Pipeline D  (StDeriv detect → align → PCA → KK)"),
        QVariant(QStringList{"ndm_hipass","ndm_extractspikes_stderiv","ndm_alignspikes","ndm_pca","ndm_klustakwik"}));
    presetCombo->addItem(tr("Full pipeline (D + reextract + drift + LFP)"),
        QVariant(QStringList{"ndm_hipass","ndm_denoiseuniform","ndm_extractspikes_stderiv",
                              "ndm_alignspikes","ndm_pca","ndm_klustakwik",
                              "ndm_reextractspikes","ndm_subcluster_unmatched",
                              "ndm_estimatedrift","ndm_decomposecollisions","ndm_lfp"}));
    // The shipped pipeline files (templates/pipelines), whole: loops, rows and values.
    const QStringList files = pipelineTemplates();
    if (!files.isEmpty()) presetCombo->insertSeparator(presetCombo->count());
    for (const QString& file : files) {
        const QStringList about = leadingComment(file);
        presetCombo->addItem(templateTitle(file, about), QVariant(file));
        presetCombo->setItemData(presetCombo->count() - 1, about.join(QLatin1Char('\n')), Qt::ToolTipRole);
    }
    presetCombo->view()->setMinimumWidth(presetCombo->view()->sizeHintForColumn(0) + 24);
    connect(presetCombo, QOverload<int>::of(&QComboBox::activated),
            this, &PipelineDesignerPage::onPresetChanged);

    auto* clearBtn = new QPushButton(tr("Clear"));
    clearBtn->setFixedWidth(60);
    setSheet(clearBtn,
        "QPushButton{background:#1e0a0a;border:1px solid #5c1a1a;color:@danger;"
        "font-size:11px;padding:3px 8px;border-radius:3px;}"
        "QPushButton:hover{background:#2d1010;}");
    clearBtnPtr = clearBtn;
    connect(clearBtn, &QPushButton::clicked, this, &PipelineDesignerPage::onClear);

    // Undo / Redo: the steps the model records (every edit, Clear and a
    // preset included).  Ctrl+Z in a field of the inspector stays the field's.
    undoBtn = new QPushButton(tr("Undo"));
    redoBtn = new QPushButton(tr("Redo"));
    undoBtn->setObjectName(QStringLiteral("pipelineUndo"));
    redoBtn->setObjectName(QStringLiteral("pipelineRedo"));
    for (QPushButton* b : { undoBtn, redoBtn }) {
        b->setFixedWidth(52);
        setSheet(b,
            "QPushButton{background:#1c2333;border:1px solid @line-strong;color:#cbd5e1;"
            "font-size:11px;padding:3px 6px;border-radius:3px;}"
            "QPushButton:hover{background:#263149;}"
            "QPushButton:disabled{color:#4b5563;border-color:#1f2937;}");
    }
    connect(undoBtn, &QPushButton::clicked, this, [this]() { undo(); });
    connect(redoBtn, &QPushButton::clicked, this, [this]() { redo(); });
    auto* undoKey = new QShortcut(QKeySequence::Undo, this);
    auto* redoKey = new QShortcut(QKeySequence::Redo, this);
    undoKey->setContext(Qt::WidgetWithChildrenShortcut);
    redoKey->setContext(Qt::WidgetWithChildrenShortcut);
    connect(undoKey, &QShortcut::activated, this, [this]() { undo(); });
    connect(redoKey, &QShortcut::activated, this, [this]() { redo(); });
    // QKeySequence::Redo is one of Ctrl+Shift+Z and Ctrl+Y, by platform: both
    // work here, as on the Probe Maker page (a sequence bound twice would be
    // ambiguous, so the platform's own is left out of the two)
    for (const QKeySequence& alt : { QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), QKeySequence(Qt::CTRL | Qt::Key_Y) }) {
        if (alt == QKeySequence(QKeySequence::Redo)) continue;
        auto* key = new QShortcut(alt, this);
        key->setContext(Qt::WidgetWithChildrenShortcut);
        connect(key, &QShortcut::activated, this, [this]() { redo(); });
    }
    connect(graph.history(), &QUndoStack::indexChanged, this, [this]() { refreshHistoryButtons(); });
    connect(&graph, &PipelineGraph::restored, this, [this](int kind) { onGraphRestored(kind); });
    connect(&run, &PipelineRun::statusChanged, this, [this]() { showRunStatus(); });

    tbox->addWidget(presetLabel);
    tbox->addWidget(presetCombo);
    tbox->addWidget(undoBtn);
    tbox->addWidget(redoBtn);
    tbox->addWidget(clearBtn);

    // View: fit the graph, and the zoom (a click on it = 100 %).
    const char* viewStyle =
        "QPushButton{background:@raised;border:1px solid @line-strong;color:@text-button;"
        "font-size:11px;padding:3px 8px;border-radius:3px;}"
        "QPushButton:hover{background:#1a2840;}";
    auto* fitBtn = new QPushButton(tr("Fit"));
    fitBtn->setObjectName(QStringLiteral("pipelineFit"));
    fitBtn->setToolTip(tr("Show the whole graph (F)"));
    setSheet(fitBtn, viewStyle);
    zoomBtn = new QPushButton(QStringLiteral("100 %"));
    zoomBtn->setObjectName(QStringLiteral("pipelineZoom"));
    zoomBtn->setFixedWidth(56);
    zoomBtn->setToolTip(tr("Zoom: Ctrl+wheel, + and -.  Click for 100 % (0)."));
    setSheet(zoomBtn, viewStyle);
    verticalBtn = new QPushButton(tr("Top-down"));
    verticalBtn->setObjectName(QStringLiteral("pipelineVertical"));
    verticalBtn->setCheckable(true);
    verticalBtn->setToolTip(tr("Connectors on the top and bottom of the nodes, for a tree that runs downwards.\n"
                               "Switching turns the layout with them; switching back restores it."));
    setSheet(verticalBtn, QString::fromLatin1(viewStyle)
        + QStringLiteral("QPushButton:checked{background:@accent-bg-hover;border-color:@accent;color:@accent-light;}"));
    tbox->addWidget(verticalBtn);
    snapBtn = new QPushButton(tr("Snap"));
    snapBtn->setObjectName(QStringLiteral("pipelineSnap"));
    snapBtn->setCheckable(true);
    snapBtn->setToolTip(tr("Snap to grid: a node that is dragged or dropped lands on the grid\n"
                           "(every half square).  Nodes that are not moved stay where they are."));
    setSheet(snapBtn, QString::fromLatin1(viewStyle)
        + QStringLiteral("QPushButton:checked{background:@accent-bg-hover;border-color:@accent;color:@accent-light;}"));
    tbox->addWidget(snapBtn);
    tbox->addWidget(fitBtn);
    tbox->addWidget(zoomBtn);

    // The hint gives way first when the window is narrow.
    auto* helpLabel = new QLabel(
        tr("Drag from the palette · connect output→input ports · click an edge to "
           "select · Delete removes · drag the background or wheel to pan · "
           "Ctrl+wheel zooms"));
    setSheet(helpLabel, "color:@text-caption;font-size:10px;");
    helpLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    helpLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    helpLabel->setMinimumWidth(0);
    tbox->addSpacing(8);
    tbox->addWidget(helpLabel, 1);
    tbox->addSpacing(12);

    // Save / Save As — write the current graph to a `.pipeline` YAML
    // alongside the session.  Save targets `<session>.ndm.default.pipeline`;
    // Save As prompts for a name (e.g. "best", "experimental") and
    // writes `<session>.ndm.<name>.pipeline`.  The actual filesystem path
    // resolution and prompting happen in ParameterView, which knows
    // doc->url(); we just emit signals.
    auto* saveBtn = new QPushButton(tr("💾 Save"));
    saveBtn->setToolTip(tr("Save pipeline as <session>.ndm.default.pipeline (Ctrl+Alt+P)"));
    setSheet(saveBtn,
        "QPushButton{background:#102a18;border:1px solid @ok;color:@ok;"
        "font-size:11px;padding:3px 10px;border-radius:3px;}"
        "QPushButton:hover{background:#163d20;}");
    connect(saveBtn, &QPushButton::clicked,
            this, &PipelineDesignerPage::savePipelineRequested);
    tbox->addWidget(saveBtn);

    auto* saveAsBtn = new QPushButton(tr("Save As…"));
    saveAsBtn->setToolTip(tr("Save pipeline under a custom name (Ctrl+Alt+Shift+P)"));
    setSheet(saveAsBtn,
        "QPushButton{background:#102a18;border:1px solid @ok;color:@ok;"
        "font-size:11px;padding:3px 10px;border-radius:3px;}"
        "QPushButton:hover{background:#163d20;}");
    connect(saveAsBtn, &QPushButton::clicked,
            this, &PipelineDesignerPage::saveAsPipelineRequested);
    tbox->addWidget(saveAsBtn);

    tbox->addSpacing(8);

    // Run Pipeline: ndm_start on the saved pipeline, its output in the console
    runBtn = new QPushButton(tr("▶  Run Pipeline"));
    runBtn->setObjectName(QStringLiteral("pipelineRun"));
    runBtn->setFixedWidth(140);
    runBtn->setToolTip(tr("Run the saved pipeline (ndm_start); edits that are not saved are asked about first.\n"
                          "What it prints is shown in the console\n"
                          "below and kept in <session>.ndm.<name>.log.  The run goes on if ndmanager is closed."));
    connect(runBtn, &QPushButton::clicked, this, [this]() { onRun(); });
    tbox->addWidget(runBtn);

    applyBtn = new QPushButton(tr("To Plugins list"));
    applyBtn->setObjectName(QStringLiteral("pipelineApply"));
    applyBtn->setToolTip(tr("Order the Plugins list as the graph runs and put the parameters edited here onto\n"
                            "the plugins' pages (for plugins run by hand; a run of the pipeline does not need it)."));
    applyBtn->setFixedWidth(120);
    applyBtn->setEnabled(false);
    setSheet(applyBtn,
        "QPushButton{background:@accent-bg;border:1px solid @accent;color:@accent;"
        "font-size:11px;font-weight:bold;padding:4px 10px;border-radius:3px;}"
        "QPushButton:hover{background:@accent-bg-hover;}"
        "QPushButton:disabled{background:@field;border-color:@line-strong;color:@line-strong;}");
    connect(applyBtn, &QPushButton::clicked, this, &PipelineDesignerPage::onApply);
    tbox->addWidget(applyBtn);

    vbox->addWidget(toolbar);

    // Notice bar: load failures and warnings, refused edges.  Hidden until
    // showNotice() has something to say.
    // ── Stage line: where the run of this pipeline is, and how to go on ──────
    stageBar = new QWidget;
    stageBar->setObjectName(QStringLiteral("pipelineStageBar"));
    setSheet(stageBar, "QWidget#pipelineStageBar{background:@bar;border-bottom:1px solid @line;}");
    auto* sbox = new QHBoxLayout(stageBar);
    sbox->setContentsMargins(10, 4, 8, 4);
    sbox->setSpacing(10);
    auto* stageText2 = new QVBoxLayout;
    stageText2->setSpacing(1);
    stageLabel = new QLabel;
    stageLabel->setObjectName(QStringLiteral("pipelineStage"));
    stageLabel->setTextFormat(Qt::PlainText);
    stageLabel->setWordWrap(true);
    stageLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    setSheet(stageLabel, "color:#c8d6e8;font-size:11px;background:transparent;");
    goOnLabel = new QLabel;
    goOnLabel->setObjectName(QStringLiteral("pipelineGoOn"));
    goOnLabel->setTextFormat(Qt::PlainText);
    goOnLabel->setWordWrap(true);
    goOnLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    setSheet(goOnLabel, "color:@text-section;font-size:10px;font-family:monospace;background:transparent;");
    stageText2->addWidget(stageLabel);
    stageText2->addWidget(goOnLabel);
    sbox->addLayout(stageText2, 1);
    stageReleaseBtn = new QPushButton(tr("Release gate"));
    stageReleaseBtn->setObjectName(QStringLiteral("pipelineStageRelease"));
    stageReleaseBtn->setToolTip(tr("Curation is done: let the next ndm_start run go past this gate"));
    setSheet(stageReleaseBtn,
        "QPushButton{background:#2a1d05;border:1px solid @warn;color:@warn;"
        "font-size:11px;font-weight:bold;padding:3px 12px;border-radius:3px;}"
        "QPushButton:hover{background:#3a2a08;}");
    connect(stageReleaseBtn, &QPushButton::clicked, this, [this]() {
        if (stageGateNode.isEmpty()) return;
        emit releaseGateRequested(stageGateNode);
        refreshRunStatus();
    });
    sbox->addWidget(stageReleaseBtn, 0, Qt::AlignVCenter);
    auto* stageRefresh = new QPushButton(QStringLiteral("⟳"));
    stageRefresh->setFixedWidth(26);
    stageRefresh->setToolTip(tr("Ask again where the run is (it is asked whenever the run's files change)"));
    setSheet(stageRefresh,
        "QPushButton{background:@raised;border:1px solid @line-strong;color:@text-button;"
        "font-size:12px;padding:1px 0;border-radius:3px;}"
        "QPushButton:hover{background:#1a2840;}");
    connect(stageRefresh, &QPushButton::clicked, this, [this]() { refreshRunStatus(); });
    sbox->addWidget(stageRefresh, 0, Qt::AlignVCenter);
    stageBar->setVisible(false);
    vbox->addWidget(stageBar);

    noticeLabel = new QLabel;
    noticeLabel->setWordWrap(true);
    noticeLabel->setTextFormat(Qt::PlainText);
    noticeLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    noticeLabel->setVisible(false);
    vbox->addWidget(noticeLabel);

    // ── Main splitter ─────────────────────────────────────────────────────
    auto* splitter = new QSplitter(Qt::Horizontal);
    splitter->setHandleWidth(2);
    setSheet(splitter, "QSplitter::handle{background:@line;}");

    // ── Palette ──────────────────────────────────────────────────────────────
    palette = new PipelinePalette;
    connect(palette, &PipelinePalette::activated, this, [this](const QString& type) { addFromPalette(type); });
    splitter->addWidget(palette);

    // ── Canvas ────────────────────────────────────────────────────────────
    canvas = new PipelineCanvas;
    canvas->bind(&nodes, &edges, &loops);
    connect(canvas, &PipelineCanvas::nodeSelected,   this, &PipelineDesignerPage::onNodeSelected);
    connect(canvas, &PipelineCanvas::nodeContextMenuRequested, this, &PipelineDesignerPage::onNodeContextMenu);
    connect(canvas, &PipelineCanvas::selectionCleared, this, &PipelineDesignerPage::onSelectionCleared);
    connect(canvas, &PipelineCanvas::graphModified,  this, &PipelineDesignerPage::onGraphModified);
    connect(canvas, &PipelineCanvas::edgeRejected,   this, &PipelineDesignerPage::onEdgeRejected);
    connect(canvas, &PipelineCanvas::edgeAdded,      this, &PipelineDesignerPage::onEdgeAdded);
    connect(canvas, &PipelineCanvas::layoutModified, this, [this]() { onLayoutModified(); });
    canvas->setEditGuard([this]() { return mayEdit(); });
    connect(canvas, &PipelineCanvas::zoomChanged, this, [this](double z) {
        zoomBtn->setText(QStringLiteral("%1 %").arg(qRound(z * 100.0)));
    });
    connect(fitBtn, &QPushButton::clicked, canvas, [this]() { canvas->fitToGraph(); canvas->setFocus(); });
    connect(verticalBtn, &QPushButton::clicked, this, [this](bool on) {
        setVerticalConnectors(on, true);
        QSettings().setValue(QStringLiteral("PipelineDesigner/verticalConnectors"), on);
        canvas->fitToGraph();
        canvas->setFocus();
        onLayoutModified();                // the drawing, not the pipeline
    });
    connect(snapBtn, &QPushButton::clicked, this, [this](bool on) {
        setSnapToGrid(on);
        QSettings().setValue(QStringLiteral("PipelineDesigner/snapToGrid"), on);
        canvas->setFocus();
    });
    setSnapToGrid(QSettings().value(QStringLiteral("PipelineDesigner/snapToGrid"), false).toBool());
    // a new graph starts the way the last one was switched
    setVerticalConnectors(QSettings().value(QStringLiteral("PipelineDesigner/verticalConnectors"), false).toBool(), false);
    connect(zoomBtn, &QPushButton::clicked, canvas, [this]() {
        canvas->setZoom(1.0, QPointF(canvas->width() / 2.0, canvas->height() / 2.0));
        canvas->setFocus();
    });
    splitter->addWidget(canvas);

    // ── Inspector ─────────────────────────────────────────────────────────
    inspector = new PipelineInspector(&graph);
    inspector->setSources([this](const QString& nodeId, const QString& param) { return linkState(nodeId, param); },
                          [this](const PipelineNode& n) { return profileOf(n); });
    inspector->setRoundSource([this](const QString& loopId) { return canvas ? canvas->loopRound(loopId) : 0; });
    // a loop's round badge: the inspected node of that loop shows that round's values
    connect(canvas, &PipelineCanvas::loopRoundChanged, this, [this](const QString& loopId, int) {
        if (inspectedId.isEmpty()) return;
        for (const PipelineLoop& l : std::as_const(loops))
            if (l.id == loopId && l.nodes.contains(inspectedId)) populateInspector(inspectedId);
    });
    connect(inspector, &PipelineInspector::paramsEdited,   this, &PipelineDesignerPage::onParamEdited);
    connect(inspector, &PipelineInspector::enabledToggled, this, &PipelineDesignerPage::onEnabledToggled);
    connect(inspector, &PipelineInspector::flowEdited,     this, &PipelineDesignerPage::onFlowEdited);
    connect(inspector, &PipelineInspector::profileChosen,  this, [this](const QString& name) { applyProfile(name); });
    connect(inspector, &PipelineInspector::takeUpstream,   this, [this](const QString& param) { onTakeUpstream(param); });
    connect(inspector, &PipelineInspector::releaseGate,    this, [this]() {
        if (!inspectedId.isEmpty()) emit releaseGateRequested(inspectedId);
    });
    splitter->addWidget(inspector);

    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setSizes({ 210, 600, 260 });

    // ── Console: what the run prints (the log file, followed) ────────────
    console = new PipelineConsole;

    auto* vsplit = new QSplitter(Qt::Vertical);
    vsplit->setObjectName(QStringLiteral("pipelineConsoleSplit"));
    vsplit->setHandleWidth(3);
    vsplit->addWidget(splitter);
    vsplit->addWidget(console);
    vsplit->setStretchFactor(0, 1);
    vsplit->setStretchFactor(1, 0);
    vsplit->setSizes({ 620, 170 });
    vbox->addWidget(vsplit, 1);

    runTimer = new QTimer(this);
    runTimer->setInterval(700);
    connect(runTimer, &QTimer::timeout, this, [this]() { onRunTick(); });
    runTimer->start();
    refreshRunButton();
    styledDark = pipelineDark();
}

// ── The run: stage line and marks ───────────────────────────────────────────

void PipelineDesignerPage::refreshRunStatus(bool wait)
{
    run.setFile(currentFile);
    run.refresh(wait);                     // showRunStatus follows (statusChanged)
}

void PipelineDesignerPage::showRunStatus()
{
    const PipelineRunStatus& status = run.status();
    if (graph.planUnsaved()) {
        // The graph on screen is not the file the run was made from: no marks
        // (the stage line says so).  A run that began meanwhile still locks.
        applyLockState();
        refreshRunButton();
        return;
    }
    runState.clear();
    stageText.clear();
    stageGateNode.clear();
    QString goOn;
    if (status.known) {
        const QJsonObject o = status.session;
        for (const QJsonValue& v : o.value(QStringLiteral("steps")).toArray()) {
            const QJsonObject st = v.toObject();
            PipelineStepState ps;
            ps.key    = st.value(QStringLiteral("key")).toString();
            ps.round  = st.value(QStringLiteral("round")).toInt();
            ps.status = st.value(QStringLiteral("status")).toString();
            ps.time   = st.value(QStringLiteral("time")).toString();
            ps.base   = st.value(QStringLiteral("base_name")).toString();
            ps.note   = st.value(QStringLiteral("note")).toString();
            for (const QJsonValue& d : st.value(QStringLiteral("deps")).toArray()) ps.deps << d.toString();
            runState[st.value(QStringLiteral("node")).toString()].append(ps);
        }
        const QJsonObject text = o.value(QStringLiteral("text")).toObject();
        const QJsonObject stage = o.value(QStringLiteral("stage")).toObject();
        stageText = text.value(QStringLiteral("stage")).toString().replace(QLatin1Char('\n'), QStringLiteral(" — "))
                    + QStringLiteral("  ·  ") + text.value(QStringLiteral("progress")).toString();
        goOn = text.value(QStringLiteral("go_on")).toString().replace(QLatin1Char('\n'), QLatin1Char(' '));
        // the run lock, when it is what holds the next run back (another host, a step left running)
        const QString lock = text.value(QStringLiteral("lock")).toString().replace(QLatin1Char('\n'), QLatin1Char(' '));
        if (!lock.isEmpty()) goOn = tr("Lock: %1").arg(lock) + (goOn.isEmpty() ? QString() : QStringLiteral("   |   ") + goOn);
        // what the next run will replace (changed steps are run again and replace their outputs)
        const QString warning = text.value(QStringLiteral("warning")).toString().replace(QLatin1Char('\n'), QLatin1Char(' '));
        if (!warning.isEmpty()) goOn += (goOn.isEmpty() ? QString() : QStringLiteral("   |   ")) + tr("Warning: %1").arg(warning);
        if (stage.value(QStringLiteral("state")).toString() == QLatin1String("paused"))
            stageGateNode = stage.value(QStringLiteral("step")).toObject().value(QStringLiteral("node")).toString();
    }
    if (canvas) canvas->setRunState(runState);
    applyLockState();
    refreshRunButton();
    if (!stageBar) return;
    stageLabel->setText(tr("Stage:  %1").arg(stageText));
    goOnLabel->setText(goOn.isEmpty() ? QString() : tr("Go on:  %1").arg(goOn));
    goOnLabel->setVisible(!goOn.isEmpty());
    stageReleaseBtn->setVisible(!stageGateNode.isEmpty());
    stageBar->setVisible(!stageText.isEmpty());
}

QStringList PipelineDesignerPage::runMarks() const
{
    QStringList out;
    for (const PipelineNode& n : nodes) {
        const QVector<PipelineStepState> steps = runState.value(n.id);
        QVector<int> rounds;
        for (const PipelineStepState& st : steps)
            if (!rounds.contains(st.round)) rounds << st.round;
        for (const int r : rounds) {
            const QString mark = PipelineCanvas::foldStatus(steps, r);    // none for a per-session step
            if (!mark.isEmpty()) out << QStringLiteral("%1 r%2:%3").arg(n.id).arg(r).arg(mark);
        }
    }
    return out;
}

void PipelineDesignerPage::showEvent(QShowEvent* ev)
{
    QWidget::showEvent(ev);
    refreshRunStatus();            // the run may have moved on while another page was shown
}

void PipelineDesignerPage::restyle()
{
    // every widget styled through setSheet() takes its sheet for the theme now
    if (property(kDarkSheet).isValid()) setStyleSheet(themedSheet(property(kDarkSheet).toString()));
    for (QWidget* w : findChildren<QWidget*>())
        if (w->property(kDarkSheet).isValid())
            w->setStyleSheet(themedSheet(w->property(kDarkSheet).toString()));
    palette->recolour();
    if (!inspectedId.isEmpty()) populateInspector(inspectedId);
    refreshApplyState();
    canvas->update();
}

void PipelineDesignerPage::changeEvent(QEvent* ev)
{
    QWidget::changeEvent(ev);
    // Settings > Theme (or the desktop, under "System") changed the palette
    if (ev->type() == QEvent::PaletteChange && canvas && !restyling) {
        const bool dark = pipelineDark();
        if (dark != styledDark) {
            restyling = true;
            styledDark = dark;
            restyle();
            restyling = false;
        }
    }
}




void PipelineDesignerPage::removeNodeFromLoops(const QString& id)
{
    // its per-round values go with it, as when the node is deleted: a table
    // entry of a node outside the loop is what ndm_start refuses
    const QString prefix = id + QLatin1Char('.');
    for (PipelineLoop& l : loops) {
        if (!l.nodes.removeAll(id)) continue;
        l.table.removeIf([&](const QPair<QString, QStringList>& t) { return t.first.startsWith(prefix); });
    }
    loops.removeIf([](const PipelineLoop& l) { return l.nodes.isEmpty(); });
}



// ── The inspector (pipelineinspector.h): what the page asks of it ───────────────

void PipelineDesignerPage::populateInspector(const QString& id)
{
    inspectedId = id;
    inspector->inspect(id);
}

void PipelineDesignerPage::clearInspector()            { inspector->clear(); }
void PipelineDesignerPage::revertInspector()           { inspector->revert(); }
void PipelineDesignerPage::refreshLinkMarks()          { inspector->refreshLinkMarks(); }
void PipelineDesignerPage::refreshProfile()            { inspector->refreshProfile(); }
void PipelineDesignerPage::updateParamApplicability()  { inspector->updateParamApplicability(); }
void PipelineDesignerPage::populateFlow(const PipelineNode& n) { inspector->populateFlow(n); }

bool PipelineDesignerPage::setRoundValue(const QString& nodeId, const QString& param, const QString& value)
{
    bool wrote = false;
    // Round r's value of a node's parameter, in its loop's table: an entry is
    // made with the node's value in every round, then round r's set.  An entry
    // whose rounds all have the node's value again says nothing: it goes.
    const int r = inspector->round();
    QString own;
    for (const PipelineNode& n : std::as_const(nodes))
        if (n.id == nodeId)
            for (const auto& pv : n.params) if (pv.first == param) own = pv.second;
    for (PipelineLoop& l : loops) {
        if (l.id != inspector->roundLoop() || !l.nodes.contains(nodeId) || r < 1 || r > l.rounds) continue;
        const QString key = nodeId + QLatin1Char('.') + param;
        int at = -1;
        for (int i = 0; i < l.table.size(); ++i) if (l.table[i].first == key) at = i;
        if (at < 0) {
            l.table.append({ key, QStringList(QVector<QString>(l.rounds, own).toList()) });
            at = int(l.table.size()) - 1;
        }
        QStringList& vals = l.table[at].second;
        while (vals.size() < l.rounds) vals << own;
        vals[r - 1] = value;
        wrote = true;
        bool allOwn = true;
        for (const QString& v : std::as_const(vals)) if (v != own) allOwn = false;
        if (allOwn) l.table.removeAt(at);
    }
    return wrote;
}

void PipelineDesignerPage::onTakeUpstream(const QString& name)
{
    // what is being typed is entered first; then the fields can show the node again
    inspector->releaseFocus();
    const NdmLinkState st = linkState(inspectedId, name);
    if (st.kind != NdmLinkState::Differs) return;
    if (!mayEdit()) return;
    QStringList followed;
    changeParam(inspectedId, name, st.value, &followed);
    noteFollowed(followed);
    refreshLinkMarks();
    updateParamApplicability();
    if (canvas) canvas->update();
    onGraphModified();
}

void PipelineDesignerPage::onFlowEdited()
{
    if (inspectedId.isEmpty()) return;
    PipelineNode* node = nullptr;
    for (PipelineNode& n : nodes)
        if (n.id == inspectedId) { node = &n; break; }
    if (!node || node->type == kRootType) return;
    if (!mayEdit()) { populateFlow(*node); return; }
    bool changed = false;

    const auto rows = inspector->rows();
    if (rows != node->rows) {
        node->rows = rows;
        // an edge from a row that no longer exists hangs on the main port:
        // say so, as it now runs after every row instead of one
        QStringList moved;
        for (PipelineEdge& e : edges)
            if (e.from == node->id && e.row > rows.size()) {
                moved << QStringLiteral("%1 (row %2)").arg(e.to).arg(e.row);
                e.row = 0;
            }
        if (!moved.isEmpty())
            showNotice(tr("%1 has %n row(s) now: the edges to %2 moved to its main port "
                          "(they follow every row).", nullptr, int(rows.size()))
                           .arg(node->id, moved.join(QStringLiteral(", "))), false, 10000);
        changed = true;
    }
    // rounds: whole numbers >= 1, by blanks or commas (ndm_pipeline.py
    // refuses anything else); a bad entry is shown, not taken
    static const QRegularExpression roundsRe(QStringLiteral("^\\s*([1-9]\\d*([\\s,]+[1-9]\\d*)*)?\\s*$"));
    const QString roundsText = inspector->roundsText();
    const bool roundsOk = roundsRe.match(roundsText).hasMatch();
    inspector->markRounds(roundsOk);
    if (!roundsOk)
        showNotice(tr("Rounds of %1: '%2' is not a list of rounds (e.g. 2 or 1,3); not taken.")
                       .arg(node->id, roundsText), true, 8000);
    else if (roundsText != node->rounds) { node->rounds = roundsText; changed = true; }
    if (inspector->baseText() != node->base)          { node->base = inspector->baseText(); changed = true; }

    const QString loopId = inspector->loopId();
    PipelineLoop* cur = nullptr;
    for (PipelineLoop& l : loops)
        if (l.nodes.contains(node->id)) { cur = &l; break; }
    if ((cur ? cur->id : QString()) != loopId) {
        removeNodeFromLoops(node->id);
        cur = nullptr;
        if (!loopId.isEmpty()) {
            for (PipelineLoop& l : loops)
                if (l.id == loopId) { cur = &l; break; }
            if (!cur) { loops.append(PipelineLoop{ loopId, 2, {}, {} }); cur = &loops.last(); }
            cur->nodes.append(node->id);
        }
        changed = true;
        populateFlow(*node);   // the loop's rounds and table
    } else if (cur) {
        bool ok = false;
        const int r = inspector->loopRoundsText().toInt(&ok);
        inspector->markLoopRounds(ok && r >= 1);
        if (!(ok && r >= 1))
            showNotice(tr("Loop %1: rounds '%2' is not a whole number of at least 1; not taken.")
                           .arg(cur->id, inspector->loopRoundsText()), true, 8000);
        else if (r != cur->rounds) { cur->rounds = r; changed = true; }
        const auto table = inspector->loopTable();
        if (table != cur->table) {
            cur->table = table;
            changed = true;
            // the node's parameter list shows what the table sets (the ⟳ rows):
            // fill it again, once this edit is over
            const QString id = inspectedId;
            QTimer::singleShot(0, this, [this, id]() { if (inspectedId == id) populateInspector(id); });
        }
    }
    if (changed) {
        if (canvas) canvas->update();
        onGraphModified();
    }
}


QImage PipelineDesignerPage::renderCanvas(const QSize& size)
{
    // A canvas of its own on the same graph: the page's sits in a splitter
    // that is not laid out until the page is shown.
    PipelineCanvas view;
    view.bind(&nodes, &edges, &loops);
    view.setRunState(runState);
    view.setVertical(canvas && canvas->isVertical());
    view.resize(size);
    view.fitToGraph();                      // the whole graph, not its top-left part
    QImage img(size, QImage::Format_ARGB32);
    img.fill(Qt::transparent);
    view.render(&img);
    return img;
}

// ── Public API ────────────────────────────────────────────────────────────────

void PipelineDesignerPage::setPrograms(const QList<ProgramInformation>& programs)
{
    // A session's `programs:` list holds the plugins' parameters, not the
    // steps of a graph, and ndm_start takes no parameters: whatever the list
    // holds, the graph starts with the root alone.  The pipeline is what a
    // pipeline file holds (loadPipelineFile), or what is built on the canvas.
    Q_UNUSED(programs);
    clearGraphToRoot();
}

void PipelineDesignerPage::clearGraphToRoot(bool startAnew)
{
    nodes.clear();
    edges.clear();
    loops.clear();
    fileHeader.clear();
    if (canvas) canvas->resetInteraction();
    inspectedId.clear();
    clearInspector();

    // A single root node (ndm_start has no parameters).
    PipelineNode root;
    root.id      = canvas->allocateId();
    root.type    = kRootType;
    root.pos     = QPointF(60.0, 80.0);
    root.enabled = true;
    if (const NdmScriptDef* def = ndmScriptDef(kRootType)) {
        for (const NdmParamDef& pd : def->params) {
            root.params.append({ pd.name, pd.defaultValue });
        }
    }
    nodes.append(root);

    if (canvas) canvas->update();
    if (startAnew) resetGraph();
    else editConfirmed = false;
    applyPending = false;
    refreshApplyState();
}

QList<ProgramInformation> PipelineDesignerPage::getPrograms() const
{
    const QList<PipelineNode> ordered = topoSort(nodes, edges);
    QList<ProgramInformation> result;
    int rootResultIdx = -1;
    int idx = 0;
    for (const PipelineNode& n : ordered) {
        // ndm_start must always be exported, regardless of its `enabled`
        // flag — it's the orchestrator entry point.
        if (!n.enabled && n.type != kRootType) continue;
        ProgramInformation pi;
        pi.setProgramName(n.type);
        // Build QMap<int,QStringList>
        QMap<int,QStringList> pmap;
        int row = 0;
        // Use definition to know status; fall back to "Optional"
        const NdmScriptDef* def = ndmScriptDef(n.type);
        for (const auto& pv : n.params) {
            QString status = QStringLiteral("Optional");
            if (def) {
                for (const NdmParamDef& pd : def->params)
                    if (pd.name == pv.first) { status = pd.status; break; }
            }
            pmap[row++] = QStringList{ pv.first, pv.second, status };
        }
        pi.setParameterInformation(pmap);
        if (n.type == kRootType) rootResultIdx = idx;
        result.append(pi);
        ++idx;
    }
    // Topo-sort emits ndm_start first when it has indegree 0 (which the
    // canvas enforces by rejecting incoming edges).  Belt-and-braces:
    // hoist it to position 0 of the output anyway, so a hand-edited graph
    // or any future loosening of the constraint can't move it later.
    if (rootResultIdx > 0) {
        ProgramInformation root = result.takeAt(rootResultIdx);
        result.prepend(root);
    }
    return result;
}

// ── Slots ─────────────────────────────────────────────────────────────────────

void PipelineDesignerPage::onNodeSelected(const QString& id)
{
    populateInspector(id);
}

void PipelineDesignerPage::onSelectionCleared()
{
    inspectedId.clear();
    clearInspector();
}

void PipelineDesignerPage::onLayoutModified()
{
    // A node was moved (or the layout turned): the file differs, the pipeline
    // does not.  The run's marks hold, and the run is still followed.
    commitGraph();
    applyPending = true;
    refreshApplyState();
    emit graphModified();
}

void PipelineDesignerPage::onGraphModified()
{
    commitGraph();
    pruneShownRounds();
    applyPending = true;
    // The marks belong to the plan of the saved file.  The graph on screen is
    // another plan now: say so instead of showing marks that may not hold.
    // An edit that brings the saved plan back (an Undo, the old value typed
    // again) brings the marks back.
    if (!graph.planUnsaved()) {
        refreshRunStatus();
    } else if (!runState.isEmpty() || (stageBar && stageBar->isVisible())) {
        runState.clear();
        if (canvas) canvas->setRunState(runState);
        stageGateNode.clear();
        stageText = tr("the pipeline was edited: save it to see the run's state for it");
        stageLabel->setText(tr("Stage:  %1").arg(stageText));
        goOnLabel->setVisible(false);
        stageReleaseBtn->setVisible(false);
    }
    refreshApplyState();
    emit graphModified();
}

void PipelineDesignerPage::pruneShownRounds()
{
    // A loop with fewer rounds, or none: the round its badges showed is gone.  The
    // inspector shows the node's own values again (it showed a round that is no more,
    // and an edit there would have had no round to go to).
    if (!canvas || !canvas->pruneRounds() || inspector->round() == 0) return;
    const QString id = inspectedId;
    QTimer::singleShot(0, this, [this, id]() { if (inspectedId == id) populateInspector(id); });
}

void PipelineDesignerPage::onParamEdited()
{
    if (inspectedId.isEmpty()) return;
    const QVector<QPair<QString, QString>> edits = inspector->pendingEdits();
    if (edits.isEmpty()) return;
    if (askingEdit) return;                // the field lost focus to the question itself
    if (!mayEdit()) { revertInspector(); return; }
    if (inspector->round() > 0) {
        // a round's view: the values are that round's own, in the loop's table
        bool wrote = false;
        for (const auto& e : std::as_const(edits)) wrote |= setRoundValue(inspectedId, e.first, e.second);
        if (!wrote) {   // no such round (any more): nothing is written, and the fields say so
            revertInspector();
            populateInspector(inspectedId);
            return;
        }
        const QString id = inspectedId;
        QTimer::singleShot(0, this, [this, id]() { if (inspectedId == id) populateInspector(id); });   // the ⟳ marks
        if (canvas) canvas->update();
        onGraphModified();
        return;
    }
    // with it, the linked parameters of the nodes behind that followed it
    QStringList followed;
    for (const auto& e : std::as_const(edits)) changeParam(inspectedId, e.first, e.second, &followed);
    noteFollowed(followed);
    refreshLinkMarks();
    if (!followed.isEmpty() && canvas) canvas->update();
    onGraphModified();
}

bool PipelineDesignerPage::setProgramParameter(const QString& type, const QString& name,
                                               const QString& value)
{
    bool changed = false, inspected = false;
    if (runLocked()) return false;         // the nodes of a running pipeline stay as they run
    // Not asked about on a partly run pipeline (the value was set on the
    // plugin's own page, which is the edit the person made): announced as is.
    graph.announce(PipelineGraph::Plan);
    for (PipelineNode& n : nodes) {
        if (n.type != type) continue;
        for (auto& pv : n.params) {
            if (pv.first != name || pv.second == value) continue;
            pv.second = value;
            n.editedParams.remove(name);
            changed = true;
            if (n.id == inspectedId) inspected = true;
        }
    }
    if (!changed) return false;
    if (inspected) populateInspector(inspectedId);
    if (canvas) canvas->update();
    onGraphModified();                     // recorded; the run's marks are of another plan now
    return true;
}

void PipelineDesignerPage::onEnabledToggled(bool checked)
{
    if (inspectedId.isEmpty()) return;
    if (!mayEdit()) { revertInspector(); return; }
    for (PipelineNode& n : nodes) {
        if (n.id == inspectedId) { n.enabled = checked; break; }
    }
    if (canvas) canvas->update();
    onGraphModified();
}

void PipelineDesignerPage::onApply()
{
    const QList<ProgramInformation> programs = getPrograms();
    const PipelineParamEdits edited = editedParameterValues();
    applyPending = false;   // still unsaved: Apply does not write the pipeline file
    refreshApplyState();
    emit applyRequested(programs, edited);
    // Those edits are now in the Plugins tab.  Edits on disabled nodes were
    // not exported, so they stay pending for a later Apply.
    for (PipelineNode& n : nodes)
        if (n.enabled || n.type == kRootType) n.editedParams.clear();
}

PipelineParamEdits PipelineDesignerPage::editedParameterValues() const
{
    PipelineParamEdits result;
    for (const PipelineNode& n : topoSort(nodes, edges)) {
        if (!n.enabled && n.type != kRootType) continue;   // as getPrograms()
        if (n.editedParams.isEmpty()) continue;
        QVector<QPair<QString,QString>>& out = result[n.type];
        for (const auto& pv : n.params) {
            if (!n.editedParams.contains(pv.first)) continue;
            bool have = false;
            for (const auto& o : out) if (o.first == pv.first) { have = true; break; }
            if (!have) out.append(pv);
        }
    }
    return result;
}

void PipelineDesignerPage::onClear()
{
    // Back to just the root — never an empty graph: ndm_start must stay
    // present (getPrograms would otherwise export a list without it, and
    // a saved file would lose the orchestrator entry).  Clearing is an
    // edit, so flag it after clearGraphToRoot resets the state.
    if (!mayEdit()) return;
    const bool confirmed = editConfirmed;
    clearGraphToRoot(/*startAnew=*/false); // an edit: Undo brings the graph back
    editConfirmed = confirmed;             // asked once, not again for the next edit
    onGraphModified();
}

void PipelineDesignerPage::onEdgeRejected(const QString& reason)
{
    showNotice(reason, /*isError=*/false, /*timeoutMs=*/6000);
}

void PipelineDesignerPage::showNotice(const QString& text, bool isError, int timeoutMs)
{
    if (!noticeLabel) return;
    noticeLabel->setText(text);
    setSheet(noticeLabel, isError
        ? "background:#2d1010;color:@danger-light;border-bottom:1px solid #5c1a1a;"
          "font-size:11px;padding:4px 10px;"
        : "background:#2a1d05;color:#fac15c;border-bottom:1px solid #5c4a1a;"
          "font-size:11px;padding:4px 10px;");
    noticeLabel->setVisible(!text.isEmpty());
    if (timeoutMs > 0 && !text.isEmpty()) {
        QTimer::singleShot(timeoutMs, noticeLabel, [label = noticeLabel, text]() {
            if (label->text() == text) label->setVisible(false);
        });
    }
}

void PipelineDesignerPage::onPresetChanged(int index)
{
    const QVariant data_ = presetCombo->itemData(index);
    if (!data_.isValid()) return;
    if (!mayEdit()) { presetCombo->setCurrentIndex(0); return; }
    if (data_.typeId() == QMetaType::QString) {              // a pipeline file
        presetCombo->setCurrentIndex(0);
        QString message;
        if (!loadTemplate(data_.toString(), &message) || !message.isEmpty())
            QMessageBox::warning(this, tr("Preset"), message);
        return;
    }
    const QStringList types = data_.toStringList();
    if (types.isEmpty()) return;
    QVector<QString> tv(types.begin(), types.end());
    fileHeader.clear();
    if (canvas) canvas->loadPreset(tv);
    if (canvas) canvas->fitToGraph();
    presetCombo->setCurrentIndex(0); // reset combo after loading
}

QStringList PipelineDesignerPage::presetNames() const
{
    QStringList names;
    for (int i = 1; i < presetCombo->count(); ++i)
        if (presetCombo->itemData(i).isValid()) names << presetCombo->itemText(i);
    return names;
}

bool PipelineDesignerPage::choosePreset(const QString& name)
{
    for (int i = 1; i < presetCombo->count(); ++i) {
        const QVariant what = presetCombo->itemData(i);
        const bool file = what.typeId() == QMetaType::QString;
        if (!what.isValid() || (presetCombo->itemText(i) != name
                                && !(file && QFileInfo(what.toString()).completeBaseName() == name)))
            continue;
        onPresetChanged(i);
        return true;
    }
    return false;
}

// A template into the graph as one edit (Undo brings the graph before it back).  The session's own
// pipeline file stays the current one: Save writes there, never into the template.
bool PipelineDesignerPage::loadTemplate(const QString& path, QString* error)
{
    QString message;
    const bool ok = readPipelineFile(path, &message, true);
    if (ok) {
        fileHeader = leadingComment(path);
        onGraphModified();
        if (canvas) canvas->fitToGraph();
    }
    if (error) *error = message;
    return ok;
}

void PipelineDesignerPage::addFromPalette(const QString& type)
{
    if (type.isEmpty() || !canvas) return;
    if (!mayEdit()) return;

    // Place at a sensible default position (right of last node, or center)
    float x = 80.f, y = 100.f;
    if (!nodes.isEmpty()) {
        float maxX = 0;
        for (const PipelineNode& n : nodes)
            if (float(n.pos.x()) > maxX) maxX = float(n.pos.x());
        x = maxX + PipelineCanvas::NW + 60.f;
    }

    // Manually add node (palette double-click / Enter path)
    const NdmScriptDef* def = ndmScriptDef(type);
    PipelineNode n;
    n.id      = canvas->allocateId();
    n.type    = type;
    n.pos     = QPointF(x, y);
    if (canvas->isVertical()) {
        // below the lowest node instead of right of the last
        double maxY = 0, atX = 80;
        for (const PipelineNode& o : nodes)
            if (o.pos.y() >= maxY) { maxY = o.pos.y(); atX = o.pos.x(); }
        n.pos = nodes.isEmpty() ? PipelineCanvas::transposed(n.pos) : QPointF(atX, maxY + PipelineCanvas::NH + 64.0);
    }
    if (canvas->snaps()) n.pos = PipelineCanvas::snapped(n.pos);
    n.enabled = true;
    if (def)
        for (const NdmParamDef& p : def->params)
            n.params.append({ p.name, p.defaultValue });
    nodes.append(n);
    if (canvas->selectedNodeId().isEmpty() && nodes.size() > 1) {
        // auto-connect to the previous last node
        const QString prevId = nodes[nodes.size()-2].id;
        edges.append({ prevId, n.id });
        // the new node takes what the steps before it give
        noteFollowed(followAfterEdge(prevId, n.id));
    }
    if (canvas) {
        canvas->selectNode(n.id);
        emit canvas->graphModified();
    }
}

// ── Inspector helpers ─────────────────────────────────────────────────────────


// ── Editing while the pipeline runs, or after part of it ran ────────────────

bool PipelineDesignerPage::runLocked() const    { return run.locked(); }
bool PipelineDesignerPage::otherRunGoing() const { return run.other(); }
bool PipelineDesignerPage::partlyRun() const    { return run.partlyRun(); }
bool PipelineDesignerPage::runGoing() const     { return run.mine(); }

QStringList PipelineDesignerPage::styleLines() const
{
    QStringList lines;
    for (const QWidget* w : findChildren<QWidget*>())
        if (w->property(kDarkSheet).isValid())
            lines << QStringLiteral("%1 %2 | %3").arg(QString::fromLatin1(w->metaObject()->className()), w->objectName(),
                                                     w->property(kDarkSheet).toString().simplified());
    return lines;
}

QString PipelineDesignerPage::runStateName() const
{
    switch (run.state()) {
    case PipelineRun::Running:  return QStringLiteral("running");
    case PipelineRun::Paused:   return QStringLiteral("paused");
    case PipelineRun::Failed:   return QStringLiteral("failed");
    case PipelineRun::Stopped:  return QStringLiteral("stopped");
    case PipelineRun::Finished: return QStringLiteral("finished");
    case PipelineRun::Idle:     break;
    }
    return QStringLiteral("idle");
}

QString PipelineDesignerPage::runLogFile() const
{
    const_cast<PipelineRun&>(run).setFile(currentFile);
    return run.logFile();
}

bool PipelineDesignerPage::startRun(QString* error, const QString& rerunSteps, bool leaveEdits)
{
    if (graph.planUnsaved() && !leaveEdits) {
        if (error) *error = tr("The pipeline has changes that are not saved: save it first.");
        return false;
    }
    run.setFile(currentFile);
    if (!run.start(error, rerunSteps)) return false;
    refreshRunButton();
    return true;
}

void PipelineDesignerPage::stopRun()
{
    run.setFile(currentFile);
    run.stop();
}

void PipelineDesignerPage::tailLog()
{
    if (!console) return;
    run.setFile(currentFile);
    console->append(run.readLog(), run.logFile());
    console->setProgress(run.progressLine());
}

bool PipelineDesignerPage::mayEdit()
{
    if (runLocked()) {
        showNotice(tr("The pipeline is running: it cannot be edited until the run ends or pauses at a gate. "
                      "Nodes can be moved."), true, 8000);
        return false;
    }
    if (partlyRun() && !editConfirmed) {
        if (askingEdit) return false;
        askingEdit = true;
        const bool yes = askEdit ? askEdit()
            : QMessageBox::question(this, tr("Edit a pipeline that has run"),
                  tr("Steps of this pipeline have run already (%1).\n\n"
                     "A step you change, and every step after it, is run again by the next run and "
                     "replaces what it made. Steps you do not touch stay done.\n\nEdit the pipeline?")
                      .arg(stageText.isEmpty() ? run.status().stage : stageText),
                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
        askingEdit = false;
        if (!yes) return false;
        editConfirmed = true;              // not asked again until the pipeline is saved
    }
    graph.announce(PipelineGraph::Plan);   // the edit that follows was asked about
    return true;
}

PipelineGraph::Change PipelineDesignerPage::commitGraph()
{
    graph.vertical = canvas && canvas->isVertical();
    return graph.commit();
}

void PipelineDesignerPage::resetGraph()
{
    graph.vertical = canvas && canvas->isVertical();
    graph.reset();                         // and it is what the file holds (or will: a new graph)
    editConfirmed = false;
}

void PipelineDesignerPage::graphSaved()
{
    commitGraph();                         // what was written is what is recorded
    graph.markSaved();
    editConfirmed = false;
}


void PipelineDesignerPage::applyLockState()
{
    // While the pipeline runs, what would edit it is greyed: the inspector,
    // the palette, the presets and Clear.  The canvas stays, for moving nodes.
    const bool locked = runLocked();
    if (inspector) inspector->setLocked(locked);
    for (QWidget* w : { static_cast<QWidget*>(palette), static_cast<QWidget*>(presetCombo),
                        static_cast<QWidget*>(clearBtnPtr) })
        if (w) w->setEnabled(!locked);
    refreshHistoryButtons();
    if (locked != lockShown) {
        lockShown = locked;
        if (locked)
            showNotice(tr("The pipeline is running: it is locked until the run ends or pauses at a gate. "
                          "Nodes can still be moved."), false, 0);
        else if (noticeLabel && noticeLabel->text().startsWith(tr("The pipeline is running")))
            showNotice(QString(), false, 0);
    }
}

// ── History: undo and redo ──────────────────────────────────────────────────
// The model records a step per edit (commitGraph).  Undo and Redo put the
// state before or after a step back; the views then show the lists anew.  A
// step that changed the plan is an edit of the plan: it asks the guard (the
// run lock, the question of a partly run pipeline).  A step of the layout
// (a move, the top-down switch) does not.

bool PipelineDesignerPage::undo()
{
    const PipelineGraph::Change kind = graph.undoKind();
    if (kind == PipelineGraph::None) return false;
    if (kind == PipelineGraph::Plan && !mayEdit()) return false;
    graph.history()->undo();
    return true;
}

bool PipelineDesignerPage::redo()
{
    const PipelineGraph::Change kind = graph.redoKind();
    if (kind == PipelineGraph::None) return false;
    if (kind == PipelineGraph::Plan && !mayEdit()) return false;
    graph.history()->redo();
    return true;
}

QString PipelineDesignerPage::historyLine() const
{
    const QUndoStack* h = graph.history();
    return QStringLiteral("%1/%2 undo='%3' redo='%4'").arg(h->index()).arg(h->count())
        .arg(h->undoText(), h->redoText());
}

void PipelineDesignerPage::onGraphRestored(int kind)
{
    // the lists are those of another moment: nothing held about them stands
    if (canvas) canvas->pruneRounds();     // the inspector is filled again below
    if (canvas) {
        canvas->setVertical(graph.vertical);
        const QString selected = canvas->selectedNodeId();
        bool there = false;
        for (const PipelineNode& n : std::as_const(nodes)) if (n.id == selected) there = true;
        if (!there) canvas->resetInteraction();
        canvas->reserveIds();
    }
    if (verticalBtn) verticalBtn->setChecked(graph.vertical);
    bool inspectedThere = false;
    for (const PipelineNode& n : std::as_const(nodes)) if (n.id == inspectedId) inspectedThere = true;
    if (inspectedThere) populateInspector(inspectedId);
    else { inspectedId.clear(); clearInspector(); }
    if (canvas) canvas->update();
    // and it is an edit: unsaved, and for the plan the run's marks no longer hold
    if (kind == PipelineGraph::Plan) onGraphModified();
    else onLayoutModified();
}

void PipelineDesignerPage::refreshHistoryButtons()
{
    if (!undoBtn || !redoBtn) return;
    const QUndoStack* h = graph.history();
    const bool locked = runLocked();
    // a step of the layout can be taken back while the pipeline runs
    undoBtn->setEnabled(h->canUndo() && (!locked || graph.undoKind() == PipelineGraph::Layout));
    redoBtn->setEnabled(h->canRedo() && (!locked || graph.redoKind() == PipelineGraph::Layout));
    const QString undoKeys = QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText);
    const QString redoKeys = QKeySequence(QKeySequence::Redo).toString(QKeySequence::NativeText);
    undoBtn->setToolTip(h->canUndo() ? tr("Undo: %1  (%2)").arg(h->undoText(), undoKeys) : tr("Nothing to undo"));
    redoBtn->setToolTip(h->canRedo() ? tr("Redo: %1  (%2)").arg(h->redoText(), redoKeys) : tr("Nothing to redo"));
}

// ── Running the pipeline from the tab ───────────────────────────────────────
// Run Pipeline starts `ndm_start <session>` as a process of its own, where it
// would be typed, with what it prints appended to <session>.ndm.<name>.log
// beside the pipeline file.  The console follows that file.  The run does not
// belong to ndmanager: closing the window does not end it, and the log holds
// every run.

QStringList PipelineDesignerPage::runningNodes() const
{
    QStringList ids;
    if (canvas)
        for (const PipelineNode& n : nodes) if (canvas->nodeRunning(n)) ids << n.id;
    return ids;
}

QString PipelineDesignerPage::consoleProgress() const
{
    return console ? console->progressText() : QString();
}

QString PipelineDesignerPage::consoleText() const
{
    return console ? console->text() : QString();
}

void PipelineDesignerPage::refreshRunButton()
{
    if (!runBtn) return;
    const bool going = run.mineHere() || run.other();     // a run of this session
    runBtn->setText(going ? tr("■  Stop the run") : tr("▶  Run Pipeline"));
    setSheet(runBtn, going
        ? "QPushButton{background:#3a1010;border:1px solid @danger;color:@danger-light;"
          "font-size:11px;font-weight:bold;padding:4px 10px;border-radius:3px;}"
          "QPushButton:hover{background:#4a1515;}"
        : "QPushButton{background:@accent-bg;border:1px solid @accent;color:@accent-light;"
          "font-size:11px;font-weight:bold;padding:4px 10px;border-radius:3px;}"
          "QPushButton:hover{background:@accent-bg-hover;}");
}

void PipelineDesignerPage::onRunTick()
{
    tailLog();
    const bool going = runGoing();
    ++runTicks;
    int code = -1;
    if (run.takeEnded(&code)) {
        // it ended: how, from the log's last line; the marks as they are now
        if (code == 0)       showNotice(tr("The run is over."), false, 15000);
        else if (code == 12) showNotice(tr("The run paused at a gate: do what it waits for, release the gate, then run again."), false, 0);
        else if (code == 130) showNotice(tr("The run was stopped."), false, 15000);
        else                 showNotice(tr("The run ended with a failure (exit %1): see the console.").arg(code), true, 0);
        refreshRunButton();
        refreshRunStatus();
    } else if (going && runTicks % 4 == 0) {
        refreshRunStatus();            // the marks follow the run
    }
    applyLockState();
    if (canvas) {
        if (canvas->anyRunning()) canvas->setRunPulse(runTicks % 2 == 0);
        else canvas->setRunPulse(false);
    }
}

void PipelineDesignerPage::onRun()
{
    run.setFile(currentFile);
    if (run.mineHere() || run.other()) {
        if (QMessageBox::question(this, tr("Stop the run"),
                tr("Stop the run?\n\nThe step that is running is ended; what it was writing is incomplete. "
                   "The steps done stay done, and Run Pipeline goes on from there."),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
            stopRun();
        return;
    }
    QString why;
    if (!runPipeline(&why)) {
        if (!why.isEmpty()) showNotice(why, true, 0);
        return;
    }
    showNotice(graph.planUnsaved() ? tr("Running: %1 as it was last saved; the edits here are not in it")
                                         .arg(QFileInfo(currentFile).fileName())
                                   : tr("Running: %1").arg(QFileInfo(currentFile).fileName()), false, 6000);
    tailLog();
}

bool PipelineDesignerPage::runPipeline(QString* error)
{
    if (error) error->clear();
    commitEdits();                         // what is typed in a field counts as an edit
    // The run reads the file.  It is written only when the user says so.
    const bool hasFile = !currentFile.isEmpty() && QFileInfo(currentFile).isFile();
    bool leaveEdits = false;
    if (graph.planUnsaved() || !hasFile) {
        UnsavedRun answer = UnsavedRun::Cancel;
        if (askUnsavedRun) {
            answer = askUnsavedRun(hasFile);
        } else {
            QMessageBox box(QMessageBox::Question, tr("Run Pipeline"),
                hasFile ? tr("The pipeline has changes that are not saved.\n\nThe run reads %1. Save the changes to run "
                             "with them, or run the pipeline as it was last saved: the changes stay here, not saved.")
                              .arg(QFileInfo(currentFile).fileName())
                        : tr("The pipeline is not saved yet.\n\nThe run reads the pipeline file: it has to be saved first."),
                QMessageBox::NoButton, this);
            QPushButton* save  = box.addButton(tr("Save and run"), QMessageBox::AcceptRole);
            QPushButton* saved = hasFile ? box.addButton(tr("Run as last saved"), QMessageBox::DestructiveRole) : nullptr;
            box.setDefaultButton(box.addButton(QMessageBox::Cancel));
            box.exec();
            if (box.clickedButton() == save) answer = UnsavedRun::Save;
            else if (saved && box.clickedButton() == saved) answer = UnsavedRun::SavedFile;
        }
        if (answer == UnsavedRun::Cancel || (answer == UnsavedRun::SavedFile && !hasFile)) return false;
        if (answer == UnsavedRun::Save) {
            emit savePipelineRequested();
            if (graph.planUnsaved() || currentFile.isEmpty()) return false;   // not saved: it said why
        }
        leaveEdits = answer == UnsavedRun::SavedFile;
    }
    // The session file (channel groups, sampling rate,
    // the plugins' pages) is read by the run as it was last saved.
    if (sessionModified && sessionModified()
        && QMessageBox::question(this, tr("Run Pipeline"),
               tr("The session file has changes that are not saved (made on the other pages).\n\n"
                  "The run reads the file as it was last saved: those changes are not in it. "
                  "Save the session first (Ctrl+S) to run with them.\n\nRun with the saved file?"),
               QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return false;
    return startRun(error, QString(), leaveEdits);
}

// ── Run this step again (a node's context menu) ─────────────────────────────
// A step done before runs again only when its parameters change (or with
// NDM_RERUN=1, every step).  The context menu of a node runs it again on
// purpose: ndm_start with NDM_RERUN_STEPS=<key>, its outputs replaced as for a
// changed step (a sort kept as .prev), the steps after it stale.  Offered only
// when what it is made from is there: every step it depends on is done.

QVector<PipelineDesignerPage::RerunChoice> PipelineDesignerPage::rerunChoices(const QString& id) const
{
    QVector<RerunChoice> out;
    const PipelineNode* node = nullptr;
    for (const PipelineNode& n : nodes) if (n.id == id) node = &n;
    if (!node || node->type == QLatin1String("ndm_start")) return out;
    const bool going = run.mineHere() || run.other();
    QString common;
    if (going) common = tr("a run is going: wait until it ends or pauses at a gate");
    else if (node->type == QLatin1String("ndm_gate")) common = tr("a gate is released, not run again");
    else if (graph.planUnsaved() || currentFile.isEmpty()) common = tr("save the pipeline first");
    QHash<QString, QString> statusOf;
    for (auto it = runState.cbegin(); it != runState.cend(); ++it)
        for (const PipelineStepState& s : it.value()) statusOf.insert(s.key, s.status);
    // made from what is there: a step it depends on is done (stale or changed: done, from
    // earlier inputs or with other parameters, its outputs are there)
    auto missing = [&statusOf](const PipelineStepState& s) {
        QStringList m;
        for (const QString& d : s.deps) {
            const QString st = statusOf.value(d);
            if (st != QLatin1String("done") && st != QLatin1String("stale") && st != QLatin1String("changed")) m << d;
        }
        return m;
    };
    const QVector<PipelineStepState> steps = runState.value(id);
    if (steps.isEmpty()) {
        out.append({ id, tr("Run this step again"),
                     common.isEmpty() ? tr("not in the plan the run knows yet: run the pipeline once") : common });
        return out;
    }
    QStringList all;
    for (const PipelineStepState& s : steps) {
        const QStringList m = missing(s);
        for (const QString& d : m) if (!all.contains(d)) all << d;
        const QString why = !common.isEmpty() ? common
                          : !m.isEmpty() ? tr("made from %1, which is not done").arg(m.join(QStringLiteral(", "))) : QString();
        out.append({ s.key, steps.size() > 1 ? tr("Run %1 again").arg(s.key) : tr("Run this step again (%1)").arg(s.key), why });
    }
    if (steps.size() > 1) {
        const QString why = !common.isEmpty() ? common
                          : !all.isEmpty() ? tr("made from %1, which is not done").arg(all.join(QStringLiteral(", "))) : QString();
        out.append({ id, tr("Run every step of %1 again (%2)").arg(id).arg(steps.size()), why });
    }
    return out;
}

void PipelineDesignerPage::onNodeContextMenu(const QString& id, const QPoint& globalPos)
{
    run.setFile(currentFile);
    const QVector<RerunChoice> choices = rerunChoices(id);
    if (choices.isEmpty()) return;
    QMenu menu(this);
    for (const RerunChoice& c : choices) {
        QAction* a = menu.addAction(c.why.isEmpty() ? c.label : tr("%1  —  %2").arg(c.label, c.why));
        a->setEnabled(c.why.isEmpty());
        const QString keys = c.keys;
        connect(a, &QAction::triggered, this, [this, keys]() { rerunSteps(keys); });
    }
    menu.exec(globalPos);
}

void PipelineDesignerPage::rerunSteps(const QString& keys)
{
    run.setFile(currentFile);
    if (run.mineHere() || run.other()) return;
    if (QMessageBox::question(this, tr("Run this step again"),
            tr("Run %1 again?\n\n"
               "Its outputs are replaced: files that can be made again (.fil, .fet, .lfp, ...) are removed and "
               "made anew; a sort (.clu), also a curated one, is kept as <file>.prev (one generation). "
               "Copy away what you want to keep as it is.\n\n"
               "The steps after it are not run again: they are marked stale. Steps not done yet run as with "
               "Run Pipeline.").arg(keys),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    if (sessionModified && sessionModified()
        && QMessageBox::question(this, tr("Run this step again"),
               tr("The session file has changes that are not saved (made on the other pages).\n\n"
                  "The run reads the file as it was last saved: those changes are not in it. "
                  "Save the session first (Ctrl+S) to run with them.\n\nRun with the saved file?"),
               QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    QString why;
    if (!startRun(&why, keys)) { showNotice(why, true, 0); return; }
    showNotice(tr("Running %1 again: %2").arg(keys, QFileInfo(currentFile).fileName()), false, 6000);
    tailLog();
}

// ── Hover help of a parameter ───────────────────────────────────────────────



// ── Profiles: named sets of values (tools/parameter_profiles.yaml) ──────────

QString PipelineDesignerPage::profileOf(const PipelineNode& node) const
{
    for (const NdmParamProfile& p : ndmParamProfiles()) {
        if (p.type != node.type) continue;
        bool all = true;
        for (const auto& want : p.values) {
            QString have;
            for (const auto& pv : node.params) if (pv.first == want.first) have = pv.second;
            if (have.trimmed() != want.second) { all = false; break; }
        }
        if (all) return p.name;
    }
    return QString();
}

void PipelineDesignerPage::applyProfile(const QString& name)
{
    const PipelineNode* node = nullptr;
    for (const PipelineNode& n : nodes) if (n.id == inspectedId) node = &n;
    if (!node) return;
    const NdmParamProfile* profile = nullptr;
    for (const NdmParamProfile& p : ndmParamProfiles())
        if (p.type == node->type && p.name == name) profile = &p;
    if (!profile) { refreshProfile(); return; }      // "custom": the values stay
    if (profileOf(*node) != name && !mayEdit()) { refreshProfile(); return; }
    // what is being typed is entered first; then the fields can show the node
    inspector->releaseFocus();
    const QString id = inspectedId;
    QStringList followed;
    bool changed = false;
    for (const auto& want : profile->values) {
        QString have;
        bool has = false;
        for (const PipelineNode& n : nodes)
            if (n.id == id)
                for (const auto& pv : n.params) if (pv.first == want.first) { have = pv.second; has = true; }
        if (!has || have == want.second) continue;
        changeParam(id, want.first, want.second, &followed);
        changed = true;
    }
    noteFollowed(followed);
    refreshLinkMarks();                // the fields show the node; the drop-down its profile
    updateParamApplicability();
    if (canvas) canvas->update();
    if (changed) onGraphModified();
}



namespace {

/** A value as it is compared: no blanks around it or its list items. */
QString linkNormal(const QString& value)
{
    if (!value.contains(QLatin1Char(','))) return value.trimmed();
    QStringList parts = value.split(QLatin1Char(','));
    for (QString& p : parts) p = p.trimmed();
    return parts.join(QLatin1Char(','));
}

QString paramDefault(const QString& type, const QString& name)
{
    if (const NdmScriptDef* def = ndmScriptDef(type))
        for (const NdmParamDef& p : def->params)
            if (p.name == name) return p.defaultValue;
    return QString();
}

QString pairValue(const QVector<QPair<QString, QString>>& params, const QString& name)
{
    for (const auto& pv : params) if (pv.first == name) return pv.second;
    return QString();
}

bool pairHas(const QVector<QPair<QString, QString>>& params, const QString& name)
{
    for (const auto& pv : params) if (pv.first == name) return true;
    return false;
}

/** A node's own value of a parameter: what it is given, else the default. */
QString ownValue(const PipelineNode& n, const QString& name)
{
    const QString v = pairValue(n.params, name);
    return linkNormal(v.isEmpty() ? paramDefault(n.type, name) : v);
}

/** What a source gives at a node reached through its row (0 = the main
 *  port): one value, or one per row of a multi-node whose rows set it. */
QStringList linkSourceValues(const NdmLinkSource& src, const PipelineNode& n, int row)
{
    if (!src.constant.isEmpty()) return { src.constant };
    auto pick = [&n](const QVector<QPair<QString, QString>>* rowp, const QString& name) {
        QString v = rowp ? pairValue(*rowp, name) : QString();
        if (v.isEmpty()) v = pairValue(n.params, name);
        if (v.isEmpty()) v = paramDefault(n.type, name);
        return v;
    };
    auto one = [&](const QVector<QPair<QString, QString>>* rowp) {
        QString v = linkNormal(pick(rowp, src.param));
        if (!src.suffixParam.isEmpty()) {
            const QString f = pick(rowp, src.suffixParam).trimmed();
            static const QRegularExpression digits(QStringLiteral("^\\d+$"));
            if (digits.match(f).hasMatch() && f.toInt() >= 2) {
                const QRegularExpression tagged(QRegularExpression::escape(src.suffixText)
                                                + QStringLiteral("\\d"));
                QStringList items = v.split(QLatin1Char(','));
                for (QString& i : items)
                    if (!i.isEmpty() && !tagged.match(i).hasMatch())
                        i += src.suffixText + QString::number(f.toInt());
                v = items.join(QLatin1Char(','));
            }
        }
        return v;
    };
    if (row >= 1 && row <= n.rows.size()) return { one(&n.rows[row - 1]) };
    bool rowsSet = false;
    for (const auto& r : n.rows)
        if (pairHas(r, src.param) || (!src.suffixParam.isEmpty() && pairHas(r, src.suffixParam))) rowsSet = true;
    if (rowsSet) {
        QStringList out;
        for (const auto& r : n.rows) out << one(&r);
        return out;
    }
    return { one(nullptr) };
}

} // namespace

NdmLinkState PipelineDesignerPage::linkState(const QString& nodeId, const QString& param,
                                             const PipelineEdge* without) const
{
    NdmLinkState st;
    QHash<QString, const PipelineNode*> by;
    for (const PipelineNode& n : nodes) by.insert(n.id, &n);
    const PipelineNode* node = by.value(nodeId);
    const NdmParamLink* link = node ? ndmParamLink(node->type, param) : nullptr;
    if (!link) return st;
    auto source = [link](const QString& type) -> const NdmLinkSource* {
        const NdmLinkSource* hit = nullptr;
        for (const NdmLinkSource& s : link->sources) if (s.type == type) hit = &s;
        return hit;
    };
    auto into = [this, without](const QString& id) {
        QVector<QPair<QString, int>> from;
        for (const PipelineEdge& e : edges) {
            if (e.to != id) continue;
            if (without && e.from == without->from && e.to == without->to && e.row == without->row) continue;
            from.append({ e.from, e.row });
        }
        return from;
    };
    const QString own = ownValue(*node, param);
    QSet<QString> seen { nodeId };
    QVector<QPair<QString, int>> level = into(nodeId);
    while (!level.isEmpty()) {
        QVector<QPair<QString, int>> found;
        QStringList here;
        for (const auto& lr : std::as_const(level)) {
            const PipelineNode* n = by.value(lr.first);
            if (!n) continue;
            const NdmLinkSource* src = source(n->type);
            if (src && src->param.isEmpty() && src->constant.isEmpty()) continue;   // not followed through it
            if (src) found.append(lr);
            here << lr.first;
        }
        if (!found.isEmpty()) {
            for (const auto& lr : std::as_const(found)) {
                const PipelineNode* n = by.value(lr.first);
                for (const QString& v : linkSourceValues(*source(n->type), *n, lr.second))
                    if (!st.values.contains(v)) st.values << v;
                if (!st.sources.contains(lr.first)) st.sources << lr.first;
            }
            if (st.values.size() != 1) { st.kind = NdmLinkState::Unclear; return st; }
            st.value = st.values.first();
            st.kind = own == st.value ? NdmLinkState::Follows : NdmLinkState::Differs;
            return st;
        }
        QVector<QPair<QString, int>> next;
        for (const QString& id : std::as_const(here)) {
            if (seen.contains(id)) continue;
            seen.insert(id);
            for (const auto& lr : into(id))
                if (!seen.contains(lr.first)) next.append(lr);
        }
        level = next;
    }
    st.kind = NdmLinkState::Open;
    return st;
}

QStringList PipelineDesignerPage::linkLines() const
{
    QStringList lines;
    for (const PipelineNode& n : nodes)
        for (const auto& pv : n.params) {
            if (!ndmParamLink(n.type, pv.first)) continue;
            const NdmLinkState st = linkState(n.id, pv.first);
            QString line = QStringLiteral("%1 %2 %3=%4 ").arg(n.id, n.type, pv.first, ownValue(n, pv.first));
            switch (st.kind) {
            case NdmLinkState::Follows: line += QStringLiteral("follows ") + st.sources.join(QLatin1Char(',')); break;
            case NdmLinkState::Differs: line += QStringLiteral("differs %1 (%2)").arg(st.sources.join(QLatin1Char(',')), st.value); break;
            case NdmLinkState::Unclear: line += QStringLiteral("unclear %1 (%2)").arg(st.sources.join(QLatin1Char(',')), st.values.join(QLatin1Char('|'))); break;
            default:                    line += QStringLiteral("open"); break;
            }
            lines << line;
        }
    return lines;
}

QVector<QPair<QString, QString>> PipelineDesignerPage::followersOf(const QString& nodeId) const
{
    QVector<QPair<QString, QString>> out;
    for (const PipelineNode& n : nodes) {
        if (n.id == nodeId) continue;
        for (const auto& pv : n.params) {
            if (!ndmParamLink(n.type, pv.first)) continue;
            const NdmLinkState st = linkState(n.id, pv.first);
            if (st.kind == NdmLinkState::Follows && st.sources.contains(nodeId))
                out.append({ n.id, pv.first });
        }
    }
    return out;
}

void PipelineDesignerPage::changeParam(const QString& nodeId, const QString& name, const QString& value,
                                       QStringList* followed, int depth)
{
    if (depth > 64) return;                       // a graph has no cycles; a guard all the same
    // the nodes behind that have what this node gives now: they keep doing so
    const QVector<QPair<QString, QString>> behind = followersOf(nodeId);
    for (PipelineNode& n : nodes) {
        if (n.id != nodeId) continue;
        QString old;
        bool had = false;
        for (auto& pv : n.params)
            if (pv.first == name) { old = pv.second; had = true; pv.second = value; }
        // A loop table entry holds the node's value in the rounds not given one of
        // their own (a round's view makes it so): those rounds follow the new value.
        // An entry that then says nothing (every round the node's value) goes.
        if (had && old != value)
            for (PipelineLoop& l : loops) {
                if (!l.nodes.contains(nodeId)) continue;
                const QString key = nodeId + QLatin1Char('.') + name;
                for (int i = 0; i < l.table.size(); ++i) {
                    if (l.table[i].first != key) continue;
                    bool allNew = true;
                    for (QString& v : l.table[i].second) {
                        if (v == old) v = value;
                        if (v != value) allNew = false;
                    }
                    if (allNew) l.table.removeAt(i);
                    break;
                }
            }
        n.editedParams.insert(name);
        if (depth > 0 && followed) {
            const NdmScriptDef* def = ndmScriptDef(n.type);
            *followed << QStringLiteral("%1 %2 = %3").arg(def ? def->label : n.type, name, value);
        }
        break;
    }
    for (const auto& f : behind) {
        const NdmLinkState st = linkState(f.first, f.second);
        if (st.kind == NdmLinkState::Differs) changeParam(f.first, f.second, st.value, followed, depth + 1);
    }
}

QStringList PipelineDesignerPage::followAfterEdge(const QString& from, const QString& to)
{
    QStringList followed;
    const PipelineEdge* edge = nullptr;
    for (const PipelineEdge& e : edges) if (e.from == from && e.to == to) edge = &e;
    if (!edge) return followed;
    const PipelineEdge added = *edge;
    // the node the edge leads to and every node behind it, nearest first
    QStringList order { to };
    for (int i = 0; i < order.size(); ++i)
        for (const PipelineEdge& e : edges)
            if (e.from == order[i] && !order.contains(e.to)) order << e.to;
    for (const QString& id : std::as_const(order)) {
        QStringList names;
        QString type;
        for (const PipelineNode& n : nodes)
            if (n.id == id) { type = n.type; for (const auto& pv : n.params) names << pv.first; }
        for (const QString& name : std::as_const(names)) {
            if (!ndmParamLink(type, name)) continue;
            const NdmLinkState after = linkState(id, name);
            if (after.kind != NdmLinkState::Differs) continue;
            const NdmLinkState before = linkState(id, name, &added);
            if (before.kind == after.kind && before.value == after.value) continue;   // not this edge's doing
            QString own;
            for (const PipelineNode& n : nodes) if (n.id == id) own = ownValue(n, name);
            // a value that was never chosen (the default), or one that followed
            // what came before: it takes what comes before now
            const bool untouched = own == linkNormal(paramDefault(type, name));
            if (untouched || before.kind == NdmLinkState::Follows)
                changeParam(id, name, after.value, &followed, 1);
        }
    }
    return followed;
}

void PipelineDesignerPage::noteFollowed(const QStringList& followed)
{
    if (followed.isEmpty()) return;
    showNotice(tr("Set to follow the steps before: %1").arg(followed.join(QStringLiteral(", "))), false, 8000);
}

void PipelineDesignerPage::onEdgeAdded(const QString& from, const QString& to)
{
    const QStringList followed = followAfterEdge(from, to);
    noteFollowed(followed);
    refreshLinkMarks();
}

bool PipelineDesignerPage::editLinked(const QString& op, QString* error)
{
    auto fail = [error](const QString& why) { if (error) *error = why; return false; };
    auto has = [this](const QString& id) {
        for (const PipelineNode& n : nodes) if (n.id == id) return true;
        return false;
    };
    QStringList followed;
    if ((op.startsWith(QLatin1String("set:")) || op.startsWith(QLatin1String("connect:"))
         || op.startsWith(QLatin1String("follow:"))) && !mayEdit())
        return fail(runLocked() ? tr("%1: the pipeline is running; it cannot be edited").arg(op)
                                : tr("%1: not made (the question was answered no)").arg(op));
    if (op.startsWith(QLatin1String("round:"))) {
        // round:<loop>=<n|all>: a round badge of the loop clicked
        const QStringList at = op.mid(6).split(QLatin1Char('='));
        bool ok = false;
        const int r = at.value(1) == QLatin1String("all") ? 0 : at.value(1).toInt(&ok);
        const PipelineLoop* lp = nullptr;
        for (const PipelineLoop& l : std::as_const(loops)) if (l.id == at.value(0)) lp = &l;
        if (at.size() != 2 || !lp || !canvas || (at.value(1) != QLatin1String("all") && (!ok || r < 1 || r > lp->rounds)))
            return fail(tr("%1: round:<loop>=<round|all>").arg(op));
        canvas->setLoopRound(lp->id, r);
        return true;
    }
    if (op.startsWith(QLatin1String("flow:"))) {
        // flow:<node>.<field>=<value>: a run-flow or loop field of the inspector filled in and entered
        const QString rest = op.mid(5);
        const int dot = rest.indexOf(QLatin1Char('.')), eq = rest.indexOf(QLatin1Char('='));
        if (dot < 1 || eq < dot || !has(rest.left(dot)) || !canvas)
            return fail(tr("%1: flow:<node>.<rows|rounds|base|loop|looprounds|table>=<value>").arg(op));
        const QString id = rest.left(dot);
        if (inspectedId != id) { canvas->selectNode(id); populateInspector(id); }
        const QString before = noticeLabel ? noticeLabel->text() : QString();
        if (!inspector->enterFlow(rest.mid(dot + 1, eq - dot - 1), rest.mid(eq + 1)))
            return fail(tr("%1: no such field").arg(op));
        if (error && noticeLabel && noticeLabel->text() != before)
            *error += QStringLiteral("notice: ") + noticeLabel->text() + QLatin1Char('\n');
        return true;
    }
    if (op.startsWith(QLatin1String("add:"))) {    // an entry of the palette activated: add:<plugin type>
        if (!ndmScriptDef(op.mid(4))) return fail(tr("%1: no such plugin in the palette").arg(op));
        addFromPalette(op.mid(4));
        return true;
    }
    if (op == QLatin1String("clear")) {    // the Clear button
        onClear();
        return true;
    }
    if (op.startsWith(QLatin1String("unguarded:"))) {
        // For the model's test only: a value written without asking the guard,
        // as a way to edit that forgot it would.  The model must count it.
        const QString rest = op.mid(10);
        const int dot = rest.indexOf(QLatin1Char('.')), eq = rest.indexOf(QLatin1Char('='));
        if (dot < 1 || eq < dot) return fail(tr("%1: unguarded:<node>.<parameter>=<value>").arg(op));
        graph.commit();                    // whatever was announced before is closed
        for (PipelineNode& n : nodes)
            if (n.id == rest.left(dot))
                for (auto& pv : n.params)
                    if (pv.first == rest.mid(dot + 1, eq - dot - 1)) pv.second = rest.mid(eq + 1);
    } else if (op.startsWith(QLatin1String("set:"))) {
        const QString rest = op.mid(4);
        const int dot = rest.indexOf(QLatin1Char('.')), eq = rest.indexOf(QLatin1Char('='));
        if (dot < 1 || eq < dot) return fail(tr("%1: set:<node>.<parameter>=<value>").arg(op));
        const QString id = rest.left(dot), name = rest.mid(dot + 1, eq - dot - 1);
        bool known = false;
        for (const PipelineNode& n : nodes) if (n.id == id && pairHas(n.params, name)) known = true;
        if (!known) return fail(tr("%1: no such node or parameter").arg(op));
        changeParam(id, name, rest.mid(eq + 1), &followed);
    } else if (op.startsWith(QLatin1String("connect:"))) {
        const QStringList ends = op.mid(8).split(QLatin1Char('>'));
        if (ends.size() != 2 || !has(ends[0]) || !has(ends[1])) return fail(tr("%1: connect:<node>><node>").arg(op));
        edges.append({ ends[0], ends[1] });
        followed = followAfterEdge(ends[0], ends[1]);
    } else if (op.startsWith(QLatin1String("follow:"))) {
        const QStringList at = op.mid(7).split(QLatin1Char('.'));
        if (at.size() != 2 || !has(at[0])) return fail(tr("%1: follow:<node>.<parameter>").arg(op));
        const NdmLinkState st = linkState(at[0], at[1]);
        if (st.kind != NdmLinkState::Differs) return fail(tr("%1: nothing to take").arg(op));
        changeParam(at[0], at[1], st.value, &followed);
    } else if (op.startsWith(QLatin1String("profile:"))) {
        // profile:<node>=<name>: chosen in the inspector's Profile drop-down
        const QStringList at = op.mid(8).split(QLatin1Char('='));
        if (at.size() != 2 || !has(at[0]) || !canvas) return fail(tr("%1: profile:<node>=<name>").arg(op));
        if (inspectedId != at[0]) { canvas->selectNode(at[0]); populateInspector(at[0]); }
        if (!inspector->chooseProfile(at[1])) return fail(tr("%1: no such profile for this node").arg(op));
        return true;
    } else if (op.startsWith(QLatin1String("type:")) || op.startsWith(QLatin1String("take:"))
               || op.startsWith(QLatin1String("inspect:")) || op.startsWith(QLatin1String("help:"))
               || op.startsWith(QLatin1String("choices:")) || op.startsWith(QLatin1String("pick:"))
               || op.startsWith(QLatin1String("field:"))) {
        // through the inspector: a value typed into a node's field and
        // entered, the arrow of a field, or what the rows show
        const QString rest = op.mid(op.indexOf(QLatin1Char(':')) + 1);
        const int dot = rest.indexOf(QLatin1Char('.')), eq = rest.indexOf(QLatin1Char('='));
        const QString id = dot < 0 ? rest : rest.left(dot);
        const QString name = dot < 0 ? QString() : rest.mid(dot + 1, eq < 0 ? -1 : eq - dot - 1);
        if (!has(id) || !canvas) return fail(tr("%1: no such node").arg(op));
        if (inspectedId != id) { canvas->selectNode(id); populateInspector(id); }
        const int row = inspector->rowOf(name);
        if (op.startsWith(QLatin1String("help:"))) {
            // the hover help of the parameter's field, as text
            if (row < 0) return fail(tr("%1: no such parameter").arg(op));
            if (error) *error += QStringLiteral("help: ") + inspector->tipText(row)
                                     .replace(QLatin1Char('\n'), QStringLiteral("\nhelp: ")) + QLatin1Char('\n');
            return true;
        }
        if (op.startsWith(QLatin1String("field:"))) {
            // what the field shows, and for which round
            if (row < 0) return fail(tr("%1: no such parameter").arg(op));
            if (error) *error += QStringLiteral("field: %1.%2 = %3 (%4)\n").arg(id, name, inspector->fieldText(row),
                inspector->round() > 0 ? QStringLiteral("round %1").arg(inspector->round()) : QStringLiteral("all"));
            return true;
        }
        if (op.startsWith(QLatin1String("choices:"))) {
            // what the list of the field offers, and where it came from
            if (row < 0) return fail(tr("%1: no such parameter").arg(op));
            bool asked = false;
            const QStringList values = inspector->choicesOf(row, &asked, 30000);   // headless: wait for the answer
            if (values.isEmpty()) return fail(tr("%1: the field has no list").arg(op));
            if (error) *error += QStringLiteral("choices: %1 (%2)\n")
                                     .arg(values.join(QLatin1Char(' ')), asked ? QStringLiteral("asked") : QStringLiteral("listed"));
            return true;
        }
        if (op.startsWith(QLatin1String("inspect:"))) {
            if (inspector->hasProfiles() && error)
                *error += QStringLiteral("profile: %1 %2\n").arg(id, inspector->profileText());
            if (error)
                for (const QString& line : inspector->linkRows())
                    *error += QStringLiteral("row: %1 %2\n").arg(id, line);
            return true;
        }
        if (row < 0) return fail(tr("%1: no such parameter").arg(op));
        const QString before = noticeLabel ? noticeLabel->text() : QString();
        if (op.startsWith(QLatin1String("type:"))) {
            if (eq < 0) return fail(tr("%1: type:<node>.<parameter>=<value>").arg(op));
            inspector->typeValue(row, rest.mid(eq + 1));
        } else if (op.startsWith(QLatin1String("pick:"))) {
            if (eq < 0 || !inspector->pickChoice(row, rest.mid(eq + 1)))
                return fail(tr("%1: not a value of the field's list").arg(op));
        } else {
            if (!inspector->takeArrow(row)) return fail(tr("%1: no arrow in this field").arg(op));
        }
        if (error && noticeLabel && noticeLabel->text() != before)
            *error += QStringLiteral("notice: ") + noticeLabel->text() + QLatin1Char('\n');
        return true;
    } else {
        return fail(tr("%1: not an edit").arg(op));
    }
    onGraphModified();                     // recorded, as an edit made in the window is
    for (const QString& f : std::as_const(followed)) if (error) *error += QStringLiteral("set: ") + f + QLatin1Char('\n');
    return true;
}


void PipelineDesignerPage::setVerticalConnectors(bool on, bool moveNodes)
{
    if (!canvas) return;
    if (moveNodes && on != canvas->isVertical())
        for (PipelineNode& n : nodes) n.pos = PipelineCanvas::transposed(n.pos);
    canvas->setVertical(on);
    if (verticalBtn) verticalBtn->setChecked(on);
    if (moveNodes) commitGraph();          // a change of the layout (a load resets instead)
}

void PipelineDesignerPage::setSnapToGrid(bool on)
{
    if (canvas) canvas->setSnap(on);
    if (snapBtn) snapBtn->setChecked(on);
}

bool PipelineDesignerPage::snapToGrid() const
{
    return canvas && canvas->snaps();
}

bool PipelineDesignerPage::moveNode(const QString& id, const QPointF& to)
{
    for (PipelineNode& n : nodes)
        if (n.id == id) {
            n.pos = QPointF(qMax(0.0, to.x()), qMax(0.0, to.y()));
            if (canvas && canvas->snaps()) n.pos = PipelineCanvas::snapped(n.pos);
            commitGraph();
            return true;
        }
    return false;
}

bool PipelineDesignerPage::verticalConnectors() const
{
    return canvas && canvas->isVertical();
}

QStringList PipelineDesignerPage::nodeParameterLines() const
{
    QStringList lines;
    for (const PipelineNode& n : nodes) {
        const NdmScriptDef* def = ndmScriptDef(n.type);
        auto value = [&n](const QString& name) {
            for (const auto& pv : n.params) if (pv.first == name) return pv.second;
            return QString();
        };
        QStringList ps;
        for (const auto& pv : n.params) {
            QString p = pv.second.isEmpty() ? pv.first : pv.first + QLatin1Char('=') + pv.second;
            // in brackets: not read with the node's values, so not shown
            if (def && !ndmParamApplies(*def, pv.first, value)) p = QLatin1Char('(') + p + QLatin1Char(')');
            ps << p;
        }
        lines << QStringLiteral("%1 %2: %3").arg(n.id, n.type, ps.join(QLatin1Char(' ')));
    }
    return lines;
}

bool PipelineDesignerPage::inspectNodeAt(int index)
{
    if (index < 0 || index >= nodes.size() || !canvas) return false;
    canvas->selectNode(nodes[index].id);
    populateInspector(nodes[index].id);
    return true;
}



void PipelineDesignerPage::refreshApplyState()
{
    applyBtn->setEnabled(!nodes.isEmpty());
    setSheet(applyBtn, applyPending && !nodes.isEmpty() ?
        "QPushButton{background:@accent-bg-hover;border:1px solid @accent;color:@accent-light;"
        "font-size:11px;font-weight:bold;padding:4px 10px;border-radius:3px;}"
        "QPushButton:hover{background:#1a3a70;}" :
        "QPushButton{background:@accent-bg;border:1px solid @accent;color:@accent;"
        "font-size:11px;font-weight:bold;padding:4px 10px;border-radius:3px;}"
        "QPushButton:hover{background:@accent-bg-hover;}"
        "QPushButton:disabled{background:@field;border-color:@line-strong;color:@line-strong;}");
}

// ─────────────────────────────────────────────────────────────────────────────
// Pipeline file I/O
// ─────────────────────────────────────────────────────────────────────────────
//
// Pipeline files live alongside the session YAML as `<session>.ndm.<name>.pipeline`
// (default name is "default", e.g. session.ndm.default.pipeline).  They are
// minimal YAML carrying only the graph — node positions, edges, parameter
// values — independent of the session-wide schema in session.yaml.  This
// lets a user maintain multiple named pipelines per session
// (default / new / best / experimental etc.) and switch between them
// without touching the session YAML's parameter pool.
//
// Schema:
//   nodes:
//     - id: n1
//       type: ndm_start
//       pos: [60, 80]
//       enabled: true
//       params:
//         wideband: 'true'
//         events:   'true'
//         ...
//     - id: n2
//       type: ndm_hipass
//       ...
//   edges:
//     - {from: n1, to: n2}
//
// Implementation note: we hand-roll the writer/reader rather than pulling
// in yaml-cpp because the schema is simple, the bash side already uses
// PyYAML for its own reads, and the format is human-editable enough that
// adding a third parser dependency just for the GUI would be overkill.

#include <QJsonParseError>
#include <QTextStream>

namespace {

// True for a UTF-16 unit that PyYAML will not read back unchanged inside a
// single-quoted scalar: C0 controls (tab, newline and CR included — a
// newline inside a flow scalar is folded to a space), DEL and the C1 block
// (U+0085 NEL is a YAML 1.1 line break), the U+2028/U+2029 line/paragraph
// separators, BOM and U+FFFE/U+FFFF.  Surrogates are handled by the caller.
bool needsEscape(char16_t c)
{
    return c < 0x20 || (c >= 0x7f && c <= 0x9f) ||
           c == 0x2028 || c == 0x2029 || c == 0xfeff || c >= 0xfffe;
}

// Quote a string as a YAML scalar that PyYAML reads back as exactly the
// same string.  Single-quoted (only ' needs doubling) when every character
// is printable on one line; otherwise double-quoted with escapes, so tabs,
// newlines and control characters survive the round trip.
QString yamlQuote(const QString& s)
{
    bool plainOk = true;
    for (int i = 0; i < s.size() && plainOk; ++i) {
        const QChar c = s.at(i);
        if (c.isHighSurrogate() && i + 1 < s.size() && s.at(i + 1).isLowSurrogate()) {
            ++i;                      // a valid pair is a printable astral char
        } else if (c.isSurrogate() || needsEscape(c.unicode())) {
            plainOk = false;
        }
    }
    if (plainOk) {
        QString out = s;
        out.replace(QLatin1String("'"), QLatin1String("''"));
        return QLatin1Char('\'') + out + QLatin1Char('\'');
    }
    QString out;
    out.reserve(s.size() + 8);
    out += QLatin1Char('"');
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        const char16_t u = c.unicode();
        if (c.isHighSurrogate() && i + 1 < s.size() && s.at(i + 1).isLowSurrogate()) {
            out += c;
            out += s.at(++i);
        } else if (u == '\\') { out += QLatin1String("\\\\"); }
        else if (u == '"')    { out += QLatin1String("\\\""); }
        else if (u == '\n')   { out += QLatin1String("\\n"); }
        else if (u == '\t')   { out += QLatin1String("\\t"); }
        else if (u == '\r')   { out += QLatin1String("\\r"); }
        else if (c.isSurrogate() || needsEscape(u)) {
            out += (u < 0x100)
                ? QStringLiteral("\\x%1").arg(uint(u), 2, 16, QLatin1Char('0'))
                : QStringLiteral("\\u%1").arg(uint(u), 4, 16, QLatin1Char('0'));
        } else {
            out += c;
        }
    }
    out += QLatin1Char('"');
    return out;
}

// A node id, plugin type or parameter name: written bare when it is an
// identifier PyYAML reads back as that same string (not a bool / null
// word), otherwise quoted.  Generated ids (n12) and plugin / parameter
// names are always bare, so files look as before.
QString yamlName(const QString& s)
{
    static const QRegularExpression ident(QStringLiteral("^[A-Za-z_][A-Za-z0-9_.\\-]*$"));
    static const QStringList reserved{
        QStringLiteral("true"), QStringLiteral("false"), QStringLiteral("yes"),
        QStringLiteral("no"),   QStringLiteral("on"),    QStringLiteral("off"),
        QStringLiteral("null"), QStringLiteral("y"),     QStringLiteral("n") };
    if (ident.match(s).hasMatch() && !reserved.contains(s.toLower()))
        return s;
    return yamlQuote(s);
}

// Parser run by loadPipelineFile (python3 -c <this> <file>).  PyYAML is
// already a dependency of the ndm_* scripts.  It walks the composed node
// tree rather than safe_load's Python objects so a parameter value comes
// back as its YAML text — 0.50 stays "0.50", yes stays "yes", ~ becomes ""
// — instead of a Python repr; a list or mapping value becomes flow-style
// YAML text.  id / type / enabled / pos / edges are read the way the bash
// ndm_start reads them (safe_load semantics, e.g. bool(enabled)), so the
// designer shows what ndm_start will run.  The result is one JSON object on
// stdout: {"nodes": [{"id","type","pos":[x,y],"enabled","params":[[k,v]..]}],
//          "edges": [[from,to]..]} — JSON is lossless for any string, unlike
// the old tab-separated lines.
const char* const kPipelineParser = R"PY(
import sys, json, math, yaml

def main(path):
    with open(path, encoding='utf-8') as f:
        loader = yaml.SafeLoader(f.read())
    try:
        root = loader.get_single_node()

        def get(m, key):
            if isinstance(m, yaml.MappingNode):
                for k, v in m.value:
                    if isinstance(k, yaml.ScalarNode) and k.value == key:
                        return v
            return None

        def obj(node):
            return loader.construct_object(node, deep=True)

        def name(node):
            if node is None:
                return ''
            v = obj(node)
            return '' if v is None else str(v)

        def text(node):
            if isinstance(node, yaml.ScalarNode):
                if node.tag == 'tag:yaml.org,2002:null':
                    return ''
                return node.value
            return yaml.safe_dump(obj(node), default_flow_style=True,
                                  allow_unicode=True, width=1 << 30).strip()

        out = {'nodes': [], 'edges': []}
        out['connectors'] = text(get(root, 'connectors')) if get(root, 'connectors') is not None else ''
        seq = get(root, 'nodes')
        for n in (seq.value if isinstance(seq, yaml.SequenceNode) else []):
            if not isinstance(n, yaml.MappingNode):
                continue
            pos = [0.0, 0.0]
            pn = get(n, 'pos')
            if isinstance(pn, yaml.SequenceNode):
                for i, c in enumerate(pn.value[:2]):
                    try:
                        x = float(obj(c))
                        if math.isfinite(x):    # JSON has no NaN / inf
                            pos[i] = x
                    except Exception:
                        pass
            en = get(n, 'enabled')
            params = []
            pm = get(n, 'params')
            if isinstance(pm, yaml.MappingNode):
                for k, v in pm.value:
                    params.append([text(k), text(v)])
            rows = []
            rn = get(n, 'rows')
            for r in (rn.value if isinstance(rn, yaml.SequenceNode) else []):
                if isinstance(r, yaml.MappingNode):
                    rows.append([[text(k), text(v)] for k, v in r.value])
            out['nodes'].append({
                'id': name(get(n, 'id')),
                'type': name(get(n, 'type')),
                'pos': pos,
                'enabled': True if en is None else bool(obj(en)),
                'params': params,
                'rows': rows,
                'rounds': text(get(n, 'rounds')) if get(n, 'rounds') is not None else '',
                'base': text(get(n, 'base')) if get(n, 'base') is not None else '',
            })
        seq = get(root, 'edges')
        for e in (seq.value if isinstance(seq, yaml.SequenceNode) else []):
            if isinstance(e, yaml.MappingNode):
                row = 0
                try:
                    row = int(obj(get(e, 'row'))) if get(e, 'row') is not None else 0
                except Exception:
                    row = 0
                out['edges'].append([name(get(e, 'from')), name(get(e, 'to')), max(row, 0)])
        out['loops'] = []
        seq = get(root, 'loops')
        for lp in (seq.value if isinstance(seq, yaml.SequenceNode) else []):
            if not isinstance(lp, yaml.MappingNode):
                continue
            try:
                rounds = int(obj(get(lp, 'rounds'))) if get(lp, 'rounds') is not None else 1
            except Exception:
                rounds = 1
            nn = get(lp, 'nodes')
            table = []
            tn = get(lp, 'table')
            for k, v in (tn.value if isinstance(tn, yaml.MappingNode) else []):
                vals = v.value if isinstance(v, yaml.SequenceNode) else [v]
                table.append([text(k), [text(x) for x in vals]])
            out['loops'].append({
                'id': name(get(lp, 'id')),
                'rounds': rounds,
                'nodes': [name(x) for x in (nn.value if isinstance(nn, yaml.SequenceNode) else [])],
                'table': table,
            })
    finally:
        loader.dispose()
    json.dump(out, sys.stdout, ensure_ascii=True)

try:
    main(sys.argv[1])
except yaml.YAMLError as exc:
    sys.stderr.write('%s\n' % exc)
    sys.exit(2)
)PY";

}  // namespace

namespace {
// [0] heads a file with no comment of its own; [1] closes a kept comment.
const char* const kGeneratedHeader[2] = {
    "# neurosuite-3 pipeline file — generated by ndmanager",
    "# (saved by ndmanager's Pipeline tab)",
};

/** The comment lines a pipeline file starts with, without the ones a save
 *  by ndmanager wrote itself. */
QStringList leadingComment(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    QTextStream in(&f);
    QStringList lines;
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (!line.startsWith(QLatin1Char('#'))) break;
        lines << line;
    }
    if (!lines.isEmpty() && lines.first() == QString::fromUtf8(kGeneratedHeader[0])) return {};
    while (!lines.isEmpty() && (lines.last() == QString::fromUtf8(kGeneratedHeader[1])
                                || lines.last().trimmed() == QLatin1String("#")))
        lines.removeLast();
    return lines;
}
}  // namespace

bool PipelineDesignerPage::savePipelineFile(const QString& path, QString* error,
                                            bool markSaved)
{
    // Edits made before a run began (in a terminal, say) are not written
    // under it: the run reads the file step by step.  A moved node is.
    if (markSaved && graph.planUnsaved() && runLocked() && QFileInfo(path) == QFileInfo(currentFile)) {
        if (error) *error = tr("The pipeline is running: the edits can be saved when the run ends or pauses "
                               "at a gate (or under another name with Save As).");
        return false;
    }
    // Written beside the file and moved over it once complete: a save that
    // fails half way (disk full, a crash) leaves the old pipeline file.
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) {
            *error = QStringLiteral("Could not open '%1' for writing: %2")
                        .arg(path, f.errorString());
        }
        return false;
    }
    QTextStream out(&f);
    if (fileHeader.isEmpty()) {
        out << kGeneratedHeader[0] << "\n";
        out << "# Loadable via File → Load Pipeline.\n";
        out << "#\n";
        out << "# Schema: nodes[id, type, pos, enabled, params{...}, rows, rounds, base]\n";
        out << "#         + edges[from, to, row] + loops[id, rounds, nodes, table]\n";
    } else {
        // The comment the file came with (a template's explanation, the
        // user's notes) stays at its top.  Comments further down are not
        // kept: the body is written from the graph.
        for (const QString& line : fileHeader) out << line << "\n";
        out << kGeneratedHeader[1] << "\n";
    }
    out << "\n";

    // Connectors top and bottom: the positions below are of a graph that
    // runs downwards (not written for one that runs sideways).
    if (canvas && canvas->isVertical()) out << "connectors: vertical\n\n";

    // Nodes ──────────────────────────────────────────────────────────────
    out << "nodes:\n";
    for (const PipelineNode& n : nodes) {
        out << "  - id: "      << yamlName(n.id)   << "\n";
        out << "    type: "    << yamlName(n.type) << "\n";
        out << "    pos: ["    << QString::number(n.pos.x(), 'f', 1)
            << ", "            << QString::number(n.pos.y(), 'f', 1) << "]\n";
        out << "    enabled: " << (n.enabled ? "true" : "false") << "\n";
        // a parameter offered on load (not in the file) and left empty is
        // not written: the file, and its steps' digests, stay as they were
        QVector<QPair<QString,QString>> written;
        for (const auto& pv : n.params)
            if (!(pv.second.isEmpty() && n.offeredParams.contains(pv.first))) written.append(pv);
        if (written.isEmpty()) {
            out << "    params: {}\n";
        } else {
            out << "    params:\n";
            for (const auto& pv : written) {
                out << "      " << yamlName(pv.first) << ": " << yamlQuote(pv.second) << "\n";
            }
        }
        if (!n.rows.isEmpty()) {
            out << "    rows:\n";
            for (const auto& row : n.rows) {
                QStringList kv;
                for (const auto& pv : row) kv << yamlName(pv.first) + QStringLiteral(": ") + yamlQuote(pv.second);
                out << "      - {" << kv.join(QStringLiteral(", ")) << "}\n";
            }
        }
        if (!n.rounds.isEmpty()) out << "    rounds: " << yamlQuote(n.rounds) << "\n";
        if (!n.base.isEmpty())   out << "    base: " << yamlQuote(n.base) << "\n";
    }

    // Edges ──────────────────────────────────────────────────────────────
    if (edges.isEmpty()) {
        out << "edges: []\n";
    } else {
        out << "edges:\n";
        for (const PipelineEdge& e : edges) {
            out << "  - {from: " << yamlName(e.from) << ", to: " << yamlName(e.to);
            if (e.row > 0) out << ", row: " << e.row;
            out << "}\n";
        }
    }

    // Loops ──────────────────────────────────────────────────────────────
    if (!loops.isEmpty()) {
        out << "loops:\n";
        for (const PipelineLoop& l : loops) {
            QStringList ids;
            for (const QString& id : l.nodes) ids << yamlName(id);
            out << "  - id: " << yamlName(l.id) << "\n";
            out << "    rounds: " << l.rounds << "\n";
            out << "    nodes: [" << ids.join(QStringLiteral(", ")) << "]\n";
            if (l.table.isEmpty()) {
                out << "    table: {}\n";
            } else {
                out << "    table:\n";
                for (const auto& t : l.table) {
                    QStringList vals;
                    for (const QString& v : t.second) vals << yamlQuote(v);
                    out << "      " << yamlName(t.first) << ": [" << vals.join(QStringLiteral(", ")) << "]\n";
                }
            }
        }
    }

    out.flush();
    if (f.error() != QFile::NoError || !f.commit()) {
        if (error) *error = QStringLiteral("Write failed: %1").arg(f.errorString());
        return false;
    }
    // The file that failed to load now holds this graph: nothing left to
    // protect, and the failure notice no longer applies.
    if (!lastFailedLoad.isEmpty() && QFileInfo(path).absoluteFilePath() == lastFailedLoad) {
        lastFailedLoad.clear();
        showNotice(QString());
    }
    if (markSaved) {
        graphSaved();
        currentFile = QFileInfo(path).absoluteFilePath();
        refreshRunStatus();
    }
    return true;
}

bool PipelineDesignerPage::loadPipelineFile(const QString& path, QString* error)
{
    QString message;
    const bool ok = readPipelineFile(path, &message);
    if (ok) {
        lastFailedLoad.clear();
        currentFile = QFileInfo(path).absoluteFilePath();
        fileHeader  = leadingComment(path);
        resetGraph();                      // the state to start from has this header
        if (canvas) canvas->fitToGraph();
        refreshRunStatus();
    }
    else    lastFailedLoad = QFileInfo(path).absoluteFilePath();
    if (error) *error = message;
    return ok;
}

bool PipelineDesignerPage::readPipelineFile(const QString& path, QString* error, bool asEdit)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (error) {
            *error = QStringLiteral("Could not open '%1' for reading: %2")
                        .arg(path, f.errorString());
        }
        return false;
    }
    f.close();

    // Parse with PyYAML (see kPipelineParser) and read its JSON.
    QProcess py;
    py.start(QStringLiteral("python3"), QStringList{
        QStringLiteral("-c"), QString::fromUtf8(kPipelineParser), path });
    // Tell the failure modes apart: python3 missing / not executable, the
    // parser hanging, crashing, or rejecting the file.
    if (!py.waitForStarted(5000)) {
        if (error) {
            *error = QStringLiteral("Could not start python3 to read '%1' (%2).  "
                                    "Pipeline files are read with python3 and PyYAML, "
                                    "which must be on PATH.")
                        .arg(path, py.errorString());
        }
        return false;
    }
    if (!py.waitForFinished(15000)) {
        py.kill();
        py.waitForFinished(1000);
        if (error) {
            *error = QStringLiteral("Reading '%1' timed out: the python3 parser did not "
                                    "finish within 15 s.").arg(path);
        }
        return false;
    }
    if (py.exitStatus() != QProcess::NormalExit) {
        if (error) {
            *error = QStringLiteral("The python3 parser crashed while reading '%1'.")
                        .arg(path);
        }
        return false;
    }
    if (py.exitCode() != 0) {
        if (error) {
            *error = QStringLiteral("Failed to parse '%1':\n%2")
                        .arg(path, QString::fromUtf8(py.readAllStandardError()).trimmed());
        }
        return false;
    }
    QJsonParseError jerr;
    const QJsonDocument jdoc = QJsonDocument::fromJson(py.readAllStandardOutput(), &jerr);
    if (jerr.error != QJsonParseError::NoError || !jdoc.isObject()) {
        if (error) {
            *error = QStringLiteral("Failed to parse '%1': unexpected parser output (%2)")
                        .arg(path, jerr.errorString());
        }
        return false;
    }
    const QJsonArray jnodes = jdoc.object().value(QLatin1String("nodes")).toArray();
    const QJsonArray jedges = jdoc.object().value(QLatin1String("edges")).toArray();

    // Replace the graph atomically — only mutate nodes/edges if the
    // parse succeeds.
    QList<PipelineNode> newNodes;
    QList<PipelineEdge> newEdges;
    QHash<QString, int> nodeIdx;  // id → index in newNodes
    QStringList unknownTypes;
    QStringList renamedIds;
    QString rootParamsDropped;
    QStringList extraRoots;
    QStringList rootInEdges;
    bool haveRoot = false;
    // Fresh ids for renamed duplicates: "n<k>" above every numeric id in
    // the file, so they can't collide with a later node either.
    int freshSeq = 0;
    {
        static const QRegularExpression numericId(QStringLiteral("^n(\\d{1,9})$"));
        for (const QJsonValue& v : jnodes) {
            const QRegularExpressionMatch m =
                numericId.match(v.toObject().value(QLatin1String("id")).toString());
            if (m.hasMatch()) freshSeq = qMax(freshSeq, m.captured(1).toInt());
        }
    }
    auto uniqueFreshId = [&]() {
        QString id;
        do { id = QStringLiteral("n%1").arg(++freshSeq); } while (nodeIdx.contains(id));
        return id;
    };

    for (const QJsonValue& v : jnodes) {
        const QJsonObject o = v.toObject();
        const QString type = o.value(QLatin1String("type")).toString();
        // Drop unknown types with a warning rather than failing the load —
        // this can happen when a pipeline file references a plugin that
        // was renamed or removed since it was saved.
        if (!ndmScriptDef(type)) {
            unknownTypes.append(type.isEmpty() ? QStringLiteral("<no type>") : type);
            continue;
        }
        // One root only (the canvas never makes a second): keep the first
        // ndm_start, drop the rest together with their edges.
        if (type == kRootType && haveRoot) {
            extraRoots.append(o.value(QLatin1String("id")).toString());
            continue;
        }
        haveRoot = haveRoot || type == kRootType;
        PipelineNode n;
        n.id      = o.value(QLatin1String("id")).toString();
        n.type    = type;
        const QJsonArray pos = o.value(QLatin1String("pos")).toArray();
        n.pos     = QPointF(pos.at(0).toDouble(), pos.at(1).toDouble());
        n.enabled = o.value(QLatin1String("enabled")).toBool(true);
        if (n.id.isEmpty() || nodeIdx.contains(n.id)) {
            // A second node with the same id (or none): edges naming the id
            // belong to the first node; this one keeps its type, position
            // and parameters under a fresh id.
            renamedIds.append(QStringLiteral("%1 (%2)")
                .arg(n.id.isEmpty() ? QStringLiteral("<empty>") : n.id, n.type));
            n.id = uniqueFreshId();
        }
        for (const QJsonValue& pv : o.value(QLatin1String("params")).toArray()) {
            const QJsonArray kv = pv.toArray();
            if (kv.size() == 2)
                n.params.append({ kv.at(0).toString(), kv.at(1).toString() });
        }
        // ndm_start takes no parameters any more: a file of before (suffixes,
        // log, the step flags) loses them here, and the load says so.
        if (type == kRootType && !n.params.isEmpty()) {
            QStringList had;
            for (const auto& pv : n.params) had << (pv.second.isEmpty() ? pv.first : pv.first + QLatin1Char('=') + pv.second);
            rootParamsDropped = had.join(QStringLiteral(", "));
            n.params.clear();
        }
        // The plugin's parameters as they are now: one the file does not
        // list (the file is older than the parameter) is offered too, empty.
        // A node saved long ago otherwise keeps the list of that day.
        if (const NdmScriptDef* def = ndmScriptDef(type)) {
            QSet<QString> have;
            for (const auto& pv : n.params) have.insert(pv.first);
            for (const NdmParamDef& pd : def->params) {
                if (have.contains(pd.name)) continue;
                n.params.append({ pd.name, QString() });
                n.offeredParams.insert(pd.name);
            }
        }
        for (const QJsonValue& rv : o.value(QLatin1String("rows")).toArray()) {
            QVector<QPair<QString,QString>> row;
            for (const QJsonValue& pv : rv.toArray()) {
                const QJsonArray kv = pv.toArray();
                if (kv.size() == 2) row.append({ kv.at(0).toString(), kv.at(1).toString() });
            }
            if (!row.isEmpty()) n.rows.append(row);
        }
        n.rounds = o.value(QLatin1String("rounds")).toString();
        n.base   = o.value(QLatin1String("base")).toString();
        nodeIdx.insert(n.id, newNodes.size());
        newNodes.append(n);
    }
    for (const QJsonValue& v : jedges) {
        const QJsonArray e = v.toArray();
        if (e.size() < 2) continue;
        const QString from = e.at(0).toString(), to = e.at(1).toString();
        const int row = e.size() > 2 ? e.at(2).toInt() : 0;
        // Skip edges that reference a dropped (unknown-type) node.
        if (!nodeIdx.contains(from) || !nodeIdx.contains(to)) continue;
        // The root has indegree 0 (the canvas refuses such edges).
        if (newNodes.at(nodeIdx.value(to)).type == kRootType) {
            rootInEdges.append(from + QStringLiteral("→") + to);
            continue;
        }
        // a row the node does not have: the main port
        const int rows = int(newNodes.at(nodeIdx.value(from)).rows.size());
        newEdges.append({ from, to, row <= rows ? row : 0 });
    }

    // Drop edges that close a cycle (hand-edited files; the canvas refuses
    // them), in file order: keep an edge unless its target already reaches
    // its source through the edges kept so far.  ndm_start would skip every
    // node on or after the cycle, the canvas would append them — this way
    // both agree once the file is saved again.
    QStringList cycleEdges;
    {
        QList<PipelineEdge> kept;
        auto reaches = [&kept](const QString& a, const QString& b) {
            if (a == b) return true;
            QSet<QString> seen{ a };
            QStringList stack{ a };
            while (!stack.isEmpty()) {
                const QString cur = stack.takeLast();
                for (const PipelineEdge& e : kept) {
                    if (e.from != cur || seen.contains(e.to)) continue;
                    if (e.to == b) return true;
                    seen.insert(e.to);
                    stack.append(e.to);
                }
            }
            return false;
        };
        for (const PipelineEdge& e : newEdges) {
            if (reaches(e.to, e.from)) {
                cycleEdges.append(e.from + QStringLiteral("→") + e.to);
                continue;
            }
            kept.append(e);
        }
        newEdges = kept;
    }

    // Ensure ndm_start is present.  A hand-edited pipeline file might have
    // lost the root; re-insert it (first) rather than failing the load.  An
    // existing root stays where the file has it: node order is the order
    // Kahn's queue is seeded in, here and in ndm_start, and the root is
    // hoisted to programs[0] by getPrograms() regardless.
    if (!haveRoot) {
        PipelineNode root;
        root.id      = uniqueFreshId();
        root.type    = kRootType;
        root.pos     = QPointF(60.0, 80.0);
        root.enabled = true;
        if (const NdmScriptDef* def = ndmScriptDef(kRootType)) {
            for (const NdmParamDef& pd : def->params) {
                root.params.append({ pd.name, pd.defaultValue });
            }
        }
        newNodes.prepend(root);
    }

    // Loops: their nodes that were loaded (a node in two loops stays in
    // the first); a loop left without nodes is dropped.
    QList<PipelineLoop> newLoops;
    QStringList loopRepairs;
    {
        QSet<QString> placed;
        for (const QJsonValue& v : jdoc.object().value(QLatin1String("loops")).toArray()) {
            const QJsonObject o = v.toObject();
            PipelineLoop l;
            l.id = o.value(QLatin1String("id")).toString();
            if (l.id.isEmpty()) l.id = QStringLiteral("L%1").arg(newLoops.size() + 1);
            l.rounds = qMax(1, o.value(QLatin1String("rounds")).toInt(1));
            for (const QJsonValue& idv : o.value(QLatin1String("nodes")).toArray()) {
                const QString id = idv.toString();
                if (!nodeIdx.contains(id) || placed.contains(id)
                    || newNodes.at(nodeIdx.value(id)).type == kRootType) {
                    loopRepairs << QStringLiteral("%1 (loop %2)").arg(id, l.id);
                    continue;
                }
                placed.insert(id);
                l.nodes << id;
            }
            for (const QJsonValue& tv : o.value(QLatin1String("table")).toArray()) {
                const QJsonArray kv = tv.toArray();
                QStringList vals;
                for (const QJsonValue& x : kv.at(1).toArray()) vals << x.toString();
                l.table.append({ kv.at(0).toString(), vals });
            }
            if (!l.nodes.isEmpty()) newLoops.append(l);
        }
    }

    // Apply.
    nodes = newNodes;
    edges = newEdges;
    loops = newLoops;
    // the file says which way its graph runs; one that does not runs sideways
    setVerticalConnectors(jdoc.object().value(QLatin1String("connectors")).toString() == QLatin1String("vertical"), false);
    if (canvas) {
        canvas->resetInteraction();
        canvas->reserveIds();   // new nodes must not reuse the file's ids
    }
    inspectedId.clear();
    clearInspector();

    if (canvas) canvas->update();
    if (!asEdit) {                         // a template is an edit of the graph on screen (loadTemplate)
        resetGraph();
        applyPending = false;
        refreshApplyState();
    }

    QStringList warnings;
    if (!unknownTypes.isEmpty()) {
        warnings << QStringLiteral("Loaded with %1 unknown plugin type(s) dropped: %2")
                    .arg(unknownTypes.size())
                    .arg(unknownTypes.join(QStringLiteral(", ")));
    }
    if (!renamedIds.isEmpty()) {
        warnings << QStringLiteral("Duplicate or empty node id(s) given fresh ids "
                                   "(edges naming a duplicated id attach to its first node): %1")
                    .arg(renamedIds.join(QStringLiteral(", ")));
    }
    if (!haveRoot) {
        warnings << QStringLiteral("The file has no ndm_start node; a root was added.");
    }
    if (!rootParamsDropped.isEmpty()) {
        warnings << QStringLiteral("ndm_start takes no parameters any more; the file's were dropped (%1). "
                                   "The raw files are found by the suffixes of the conversion nodes, "
                                   "and removing intermediate files is the node ndm_clean.")
                    .arg(rootParamsDropped);
    }
    if (!extraRoots.isEmpty()) {
        warnings << QStringLiteral("Extra ndm_start node(s) dropped (only one root is "
                                   "allowed): %1").arg(extraRoots.join(QStringLiteral(", ")));
    }
    if (!rootInEdges.isEmpty()) {
        warnings << QStringLiteral("Edge(s) into the ndm_start root dropped: %1")
                    .arg(rootInEdges.join(QStringLiteral(", ")));
    }
    if (!loopRepairs.isEmpty()) {
        warnings << QStringLiteral("Loop member(s) dropped (not loaded, the root, or already "
                                   "in another loop): %1").arg(loopRepairs.join(QStringLiteral(", ")));
    }
    if (!cycleEdges.isEmpty()) {
        warnings << QStringLiteral("Edge(s) closing a cycle dropped: %1.  Until the pipeline "
                                   "is saved again, ndm_start skips the nodes on and after "
                                   "that cycle.")
                    .arg(cycleEdges.join(QStringLiteral(", ")));
    }
    if (error && !warnings.isEmpty()) *error = warnings.join(QLatin1Char('\n'));
    return true;
}

void PipelineDesignerPage::commitEdits()
{
    QWidget* w = QApplication::focusWidget();
    if (!w || !isAncestorOf(w)) return;
    // A QLineEdit emits editingFinished and the rows / loop-table editors
    // take their text (eventFilter) on the focus-out this sends.
    w->clearFocus();
    w->setFocus(Qt::OtherFocusReason);
}

QStringList PipelineDesignerPage::checkSavedFile(const QString& path)
{
    // run with python3, so the file need not be executable (as ndm_start finds it)
    QString checker = QStandardPaths::findExecutable(QStringLiteral("ndm_pipeline.py"));
    for (const QString& dir : qEnvironmentVariable("PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
        if (!checker.isEmpty()) break;
        const QFileInfo fi(QDir(dir).filePath(QStringLiteral("ndm_pipeline.py")));
        if (fi.isFile()) checker = fi.absoluteFilePath();
    }
    if (checker.isEmpty()) return {};
    QProcess p;
    p.start(QStringLiteral("python3"), QStringList{ checker, QStringLiteral("check"), path });
    if (!p.waitForStarted(5000)) return {};
    if (!p.waitForFinished(15000)) {
        p.kill();
        p.waitForFinished(1000);
        return {};
    }
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() == 0) return {};
    QStringList problems;
    const QString out = QString::fromUtf8(p.readAllStandardOutput() + p.readAllStandardError());
    for (const QString& line : out.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
        problems << line.trimmed().remove(QStringLiteral("ndm_pipeline.py: "));
    if (!problems.isEmpty())
        showNotice(tr("Saved, but ndm_start would refuse this pipeline: %1")
                       .arg(problems.join(QStringLiteral("; "))), true, 20000);
    return problems;
}
