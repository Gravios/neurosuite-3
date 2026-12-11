/***************************************************************************
 * pipelineinspector.cpp
 *
 * See pipelineinspector.h
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "pipelineinspector.h"

#include <QCompleter>
#include <QMenu>
#include "parametercatalog.h"
#include "plugincategory.h"
#include "pipelinetheme.h"
#include "pipelinepalette.h"
#include "pipelineconsole.h"

#include <QAbstractItemView>
#include <QAction>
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

namespace {
// A parameter's field; and the field of a parameter the plugin does not read
// with the node's values (shown dimmed under "Show all").
const char* const kFieldSheet =
    "QLineEdit{background:@field;border:1px solid @line;color:@text-field;"
    "padding:3px 6px;font-size:11px;font-family:monospace;border-radius:3px;}"
    "QLineEdit:focus{border-color:@accent;}";
const char* const kDimFieldSheet =
    "QLineEdit{background:@field;border:1px dotted @line;color:#44536a;"
    "padding:3px 6px;font-size:11px;font-family:monospace;border-radius:3px;}"
    "QLineEdit:focus{border-color:@accent;}";
}  // namespace

namespace {

QString rowsToText(const QVector<QVector<QPair<QString,QString>>>& rows)
{
    QStringList lines;
    for (const auto& row : rows) {
        QStringList kv;
        for (const auto& pv : row) kv << pv.first + QLatin1Char('=') + pv.second;
        lines << kv.join(QStringLiteral("; "));
    }
    return lines.join(QLatin1Char('\n'));
}

QVector<QVector<QPair<QString,QString>>> rowsFromText(const QString& text)
{
    QVector<QVector<QPair<QString,QString>>> rows;
    for (const QString& line : text.split(QLatin1Char('\n'))) {
        if (line.trimmed().isEmpty()) continue;
        QVector<QPair<QString,QString>> row;
        for (const QString& part : line.split(QLatin1Char(';'))) {
            const int eq = part.indexOf(QLatin1Char('='));
            if (eq <= 0) continue;
            row.append({ part.left(eq).trimmed(), part.mid(eq + 1).trimmed() });
        }
        if (!row.isEmpty()) rows.append(row);
    }
    return rows;
}

QString tableToText(const QVector<QPair<QString, QStringList>>& table)
{
    QStringList lines;
    for (const auto& t : table) lines << t.first + QStringLiteral(" = ") + t.second.join(QStringLiteral(" | "));
    return lines.join(QLatin1Char('\n'));
}

QVector<QPair<QString, QStringList>> tableFromText(const QString& text)
{
    QVector<QPair<QString, QStringList>> table;
    for (const QString& line : text.split(QLatin1Char('\n'))) {
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0) continue;
        QStringList vals;
        for (const QString& v : line.mid(eq + 1).split(QLatin1Char('|'))) vals << v.trimmed();
        table.append({ line.left(eq).trimmed(), vals });
    }
    return table;
}

}  // namespace

// markField: a red border on a flow field whose entry was not taken (the
// field's own style sheet is kept in a property and put back once it is)
static void markField(QLineEdit* e, bool ok)
{
    // (the sheet for the dark theme, as setSheet keeps it: the widget's own
    // styleSheet() is already mapped to the theme and must not be mapped twice)
    if (!e->property("ndmStyle").isValid()) e->setProperty("ndmStyle", e->property(kDarkSheet));
    const QString base = e->property("ndmStyle").toString();
    setSheet(e, ok ? base : base + QStringLiteral("QLineEdit{border-color:#e05252;}"));
}

PipelineInspector::PipelineInspector(const PipelineGraph* graph_, QWidget* parent)
    : QScrollArea(parent), graph(graph_)
{
    setFixedWidth(265);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWidgetResizable(true);
    setSheet(this,
        "QScrollArea{background:@panel;border-left:1px solid @line;}"
        "QScrollBar:vertical{background:@panel;width:6px;border:none;}"
        "QScrollBar::handle:vertical{background:@line-strong;border-radius:3px;}"
        "QScrollBar::add-line,QScrollBar::sub-line{height:0;}");

    inspWidget = new QWidget;
    setSheet(inspWidget, "background:@panel;");
    setWidget(inspWidget);

    auto* ivbox = new QVBoxLayout(inspWidget);
    ivbox->setContentsMargins(12, 12, 12, 20);
    ivbox->setSpacing(8);

    // Header
    auto* hdrLabel = new QLabel(tr("INSPECTOR"));
    setSheet(hdrLabel,
        "color:@text-heading;font-size:10px;font-weight:bold;letter-spacing:3px;"
        "padding-bottom:4px;border-bottom:1px solid @line;");
    ivbox->addWidget(hdrLabel);

    inspTitle = new QLabel(tr("Select a node to inspect"));
    inspTitle->setWordWrap(true);
    setSheet(inspTitle, "color:@text-muted;font-size:11px;padding:8px 0;");
    ivbox->addWidget(inspTitle);

    inspEnabled = new QCheckBox(tr("Enabled"));
    inspEnabled->setVisible(false);
    setSheet(inspEnabled,
        "QCheckBox{color:#a0b0c0;font-size:11px;spacing:6px;}"
        "QCheckBox::indicator{width:14px;height:14px;"
        "border:1px solid @line-strong;border-radius:3px;background:@field;}"
        "QCheckBox::indicator:checked{background:@accent;border-color:@accent;}");
    connect(inspEnabled, &QCheckBox::toggled, this, &PipelineInspector::enabledToggled);
    ivbox->addWidget(inspEnabled);

    // A section of the inspector: a header that folds its body away.  Whether
    // it is open is kept (QSettings), for every node and the next session.
    auto addSection = [this](QVBoxLayout* into, const QString& title, const QString& key) {
        auto* head = new QPushButton;
        head->setObjectName(QStringLiteral("inspectorSection_") + key);
        head->setCheckable(true);
        head->setFlat(true);
        head->setCursor(Qt::PointingHandCursor);
        head->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        head->setToolTip(tr("Click to fold or unfold this section"));
        setSheet(head,
            "QPushButton{color:@text-section;font-size:9px;font-weight:bold;letter-spacing:2px;"
            "padding:6px 0 4px;border:none;border-top:1px solid @line;text-align:left;"
            "background:transparent;}"
            "QPushButton:checked,QPushButton:pressed{background:transparent;border:none;border-top:1px solid @line;}"
            "QPushButton:hover{color:#a0b4cc;}"
            "QPushButton:focus{color:@accent-light;}");
        auto* body = new QWidget;
        body->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);   // no slack when a neighbour is folded
        auto* lay = new QVBoxLayout(body);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(3);
        const QString setting = QStringLiteral("pipelineInspector/open_") + key;
        auto show = [head, body, title](bool open) {
            head->setText((open ? QStringLiteral("▾  ") : QStringLiteral("▸  ")) + title);
            body->setVisible(open);
        };
        const bool open = QSettings().value(setting, true).toBool();
        head->setChecked(open);
        show(open);
        connect(head, &QPushButton::toggled, body, [show, setting](bool on) {
            show(on);
            QSettings().setValue(setting, on);
        });
        into->addWidget(head);
        into->addWidget(body);
        return lay;
    };

    // Parameter form area
    inspParamArea = new QWidget;
    inspParamArea->setVisible(false);
    auto* paramOuter = new QVBoxLayout(inspParamArea);
    paramOuter->setContentsMargins(0, 6, 0, 0);
    paramOuter->setSpacing(2);
    QVBoxLayout* paramVbox = addSection(paramOuter, tr("PARAMETERS"), QStringLiteral("parameters"));
    auto* formWidget = new QWidget;
    inspForm = new QFormLayout(formWidget);
    inspForm->setContentsMargins(0, 0, 0, 0);
    inspForm->setSpacing(6);
    inspForm->setLabelAlignment(Qt::AlignLeft);
    paramVbox->addWidget(formWidget);
    ivbox->addWidget(inspParamArea);

    // Run flow: rows of a multi-node, the rounds and base, the loop
    inspFlowArea = new QWidget;
    inspFlowArea->setVisible(false);
    auto* flowOuter = new QVBoxLayout(inspFlowArea);
    flowOuter->setContentsMargins(0, 6, 0, 0);
    flowOuter->setSpacing(3);
    QVBoxLayout* flow = addSection(flowOuter, tr("RUN FLOW"), QStringLiteral("runflow"));
    const QString hintStyle = "color:@text-caption;font-size:9px;";
    const QString fieldStyle =
        "QLineEdit,QPlainTextEdit{background:@field;border:1px solid @line;color:@text-field;"
        "padding:3px 6px;font-size:11px;font-family:monospace;border-radius:3px;}"
        "QLineEdit:focus,QPlainTextEdit:focus{border-color:@accent;}";
    auto addHint = [&](const QString& t) {
        auto* l = new QLabel(t);
        l->setWordWrap(true);
        setSheet(l, hintStyle);
        flow->addWidget(l);
    };
    addHint(tr("Rows (multi-node): one per line, name=value; name=value.  "
               "The node runs once per row; each row gets its own output port."));
    rowsEdit = new QPlainTextEdit;
    rowsEdit->setTabChangesFocus(true);      // Tab moves on; a row has no tab in it
    rowsEdit->setFixedHeight(58);
    setSheet(rowsEdit, fieldStyle);
    flow->addWidget(rowsEdit);
    addHint(tr("Rounds (in a loop): e.g. 2 or 1,3; empty = every round."));
    roundsEdit = new QLineEdit;
    setSheet(roundsEdit, fieldStyle);
    flow->addWidget(roundsEdit);
    addHint(tr("Base: root, current or a lineage (e, es1); empty = the step's default."));
    baseEdit = new QLineEdit;
    setSheet(baseEdit, fieldStyle);
    flow->addWidget(baseEdit);
    // the loop the node is in: a section of its own
    flow = addSection(flowOuter, tr("LOOP"), QStringLiteral("loop"));
    addHint(tr("Loop: the id of the loop the node is in (empty = none).  "
               "Nodes with the same id form one loop."));
    loopEdit = new QLineEdit;
    setSheet(loopEdit, fieldStyle);
    flow->addWidget(loopEdit);
    addHint(tr("The loop's rounds, and its per-round values: node.param = v1 | v2"));
    loopRoundsEdit = new QLineEdit;
    setSheet(loopRoundsEdit, fieldStyle);
    flow->addWidget(loopRoundsEdit);
    loopTableEdit = new QPlainTextEdit;
    loopTableEdit->setTabChangesFocus(true);
    loopTableEdit->setFixedHeight(58);
    setSheet(loopTableEdit, fieldStyle);
    flow->addWidget(loopTableEdit);
    for (QLineEdit* e : { roundsEdit, baseEdit, loopEdit, loopRoundsEdit })
        connect(e, &QLineEdit::editingFinished, this, &PipelineInspector::flowEdited);
    // QPlainTextEdit has no editingFinished: its text is taken when the
    // focus leaves it (eventFilter), not on every keystroke, so a row being
    // retyped does not move the edges of the row it replaces.
    rowsEdit->installEventFilter(this);
    loopTableEdit->installEventFilter(this);
    releaseBtn = new QPushButton(tr("Release gate"));
    releaseBtn->setToolTip(tr("Let the next ndm_start run go past this gate "
                              "(ndm_gate --release for each of its waiting keys)"));
    setSheet(releaseBtn,
        "QPushButton{background:@accent-bg;border:1px solid @accent;color:@accent;"
        "font-size:11px;padding:4px 10px;border-radius:3px;}"
        "QPushButton:hover{background:@accent-bg-hover;}");
    connect(releaseBtn, &QPushButton::clicked, this, [this]() {
        if (!inspectedId.isEmpty()) emit releaseGate();
    });
    flowOuter->addWidget(releaseBtn);            // outside the sections: never folded away
    ivbox->addWidget(inspFlowArea);
    ivbox->addStretch();
}

bool PipelineInspector::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::FocusOut && (watched == rowsEdit || watched == loopTableEdit))
        emit flowEdited();
    return QScrollArea::eventFilter(watched, event);
}

// ── Showing a node ─────────────────────────────────────────────────────────────

void PipelineInspector::inspect(const QString& id)
{
    inspectedId = id;
    const PipelineNode* node = nullptr;
    for (const PipelineNode& n : graph->nodes)
        if (n.id == id) { node = &n; break; }
    if (!node) { clear(); return; }

    const NdmScriptDef* def = ndmScriptDef(node->type);
    const CategoryStyle cs  = catStyle(def ? def->category : "output");
    // the round of its loop the canvas shows (its badge): the fields show that round's values
    shownLoop.clear();
    shownRoundNo = 0;
    for (const PipelineLoop& l : graph->loops)
        if (l.nodes.contains(node->id)) {
            shownLoop = l.id;
            shownRoundNo = roundOf ? roundOf(l.id) : 0;
            if (shownRoundNo > l.rounds) shownRoundNo = 0;      // never a round the loop lacks
            if (shownRoundNo > 0)
                roundsOfLoop = l.rounds;
        }
    if (shownRoundNo == 0) shownLoop.clear();

    inspTitle->setText(themedSheet(
        QStringLiteral("<span style='color:%1;font-weight:bold;font-size:12px;'>%2</span>"
                       "<br/><span style='color:#4a6080;font-size:9px;'>%3</span>"
                       "%4"))
        .arg(cs.accent.name())
        .arg(def ? def->label : node->type)
        .arg(node->type)
        .arg(def && !def->brief.isEmpty() ?
             QStringLiteral("<br/><span style='color:#334455;font-size:9px;'>%1</span>").arg(def->brief) :
             QString())
        + (shownRoundNo > 0
           ? themedSheet(QStringLiteral("<br/><span style='color:#7bc8ff;font-size:10px;font-weight:bold;'>%1</span>"
                                        "<br/><span style='color:#4a6080;font-size:9px;'>%2</span>"))
                 .arg(tr("ROUND %1 OF %2 · loop %3").arg(shownRoundNo).arg(roundsOfLoop).arg(shownLoop),
                      tr("Values of this round. What you enter is for this round only (the loop's table); "
                         "the badge \"all\" on the loop shows the node's own values."))
           : QString()));

    inspEnabled->blockSignals(true);
    inspEnabled->setChecked(node->enabled);
    inspEnabled->blockSignals(false);
    // The orchestrator root is never disable-able — toggling it has no
    // semantic meaning (the abstraction layer is always part of the run).
    inspEnabled->setVisible(node->type != kRootType);

    // Rebuild form
    while (inspForm->rowCount() > 0) inspForm->removeRow(0);
    paramEdits.clear();
    paramLabels.clear();
    linkActions.clear();
    inspProfile = nullptr;             // deleted with the form's rows

    const QString lblStyle = "color:@text-caption;font-size:9px;letter-spacing:1px;";

    // What the loop table sets for this node, per round ("<id>.<param>").
    QVector<QPair<QString, QStringList>> perRound;
    for (const PipelineLoop& l : graph->loops) {
        if (!l.nodes.contains(node->id)) continue;
        const QString prefix = node->id + QLatin1Char('.');
        for (const auto& t : l.table)
            if (t.first.startsWith(prefix)) perRound.append({ t.first.mid(prefix.size()), t.second });
    }
    auto roundValues = [](const QStringList& vals) {
        QStringList shown;
        for (const QString& v : vals) shown << (v.isEmpty() ? QStringLiteral("''") : v);
        return shown.join(QStringLiteral(" | "));
    };

    // Profile: named sets of values for the parameters that belong together
    inspProfile = nullptr;
    {
        QVector<const NdmParamProfile*> offered;
        for (const NdmParamProfile& p : ndmParamProfiles()) if (p.type == node->type) offered.append(&p);
        if (!offered.isEmpty()) {
            auto* lbl = new QLabel(tr("PROFILE"));
            setSheet(lbl, lblStyle);
            inspProfile = new QComboBox;
            inspProfile->setObjectName(QStringLiteral("paramProfile"));
            inspProfile->setProperty("profileType", node->type);
            setSheet(inspProfile,
                "QComboBox{background:@field;border:1px solid @line;color:@text-field;"
                "padding:3px 6px;font-size:11px;border-radius:3px;}"
                "QComboBox:focus{border-color:@accent;}"
                "QComboBox QAbstractItemView{background:@panel;color:@text-note;"
                "selection-background-color:#1e3a5f;}");
            inspProfile->addItem(tr("custom"), QString());
            for (const NdmParamProfile* p : std::as_const(offered)) {
                inspProfile->addItem(p->name, p->name);
                inspProfile->setItemData(inspProfile->count() - 1, p->about, Qt::ToolTipRole);
            }
            connect(inspProfile, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
                if (inspProfile) emit profileChosen(inspProfile->itemData(index).toString());
            });
            if (shownRoundNo > 0) {
                inspProfile->setEnabled(false);
                inspProfile->setToolTip(tr("A profile sets the node's own values: choose it under \"all\"."));
            }
            inspForm->addRow(lbl, inspProfile);
        }
    }

    for (const auto& pv : node->params) {
        auto* lbl = new QLabel(pv.first.toUpper());
        setSheet(lbl, lblStyle);
        auto* ed = new QLineEdit(valueShown(*node, pv.first));
        setSheet(ed, kFieldSheet);
        ed->setCursorPosition(0);           // a long value shows its start, not its end
        // Hover help: the parameter's section of its plugin's help (the text
        // the Plugins page shows, from the session template), then what the
        // inspector knows about it here.
        QString tip = paramHelpText(node->type, pv.first);
        if (shownRoundNo > 0) {
            bool own = false;
            for (const auto& t : perRound) if (t.first == pv.first) own = true;
            tip += own ? tr("\n\nRound %1: this round's own value (the loop's table).").arg(shownRoundNo)
                       : tr("\n\nRound %1: the node's value, the same in every round. Entering another one here "
                            "makes it this round's own.").arg(shownRoundNo);
        }
        for (const auto& t : perRound)
            if (t.first == pv.first) {
                lbl->setText(pv.first.toUpper() + QStringLiteral(" ⟳"));
                tip += tr("\n\nSet per round by the loop table: %1").arg(roundValues(t.second));
            }
        // a parameter the plugin reads only under a setting of another one
        if (def)
            for (const NdmParamDef& pd : def->params)
                if (pd.name == pv.first && !pd.when.isEmpty())
                    tip += tr("\n\nRead when %1.").arg(ndmConditionWords(pd.when));
        setParamTip(ed, lbl, tip);
        ed->setProperty("baseTip", tip);
        lbl->setProperty("baseText", lbl->text());
        // a parameter that names what an earlier step wrote: when it differs
        // from what that step gives, an arrow in the field takes its value
        // a parameter with choices: a list button in the field, and completion
        if (const NdmParamChoices* choice = ndmParamChoice(node->type, pv.first)) {
            QAction* list = ed->addAction(style()->standardIcon(QStyle::SP_TitleBarUnshadeButton), QLineEdit::TrailingPosition);
            list->setObjectName(QStringLiteral("choices_") + pv.first);
            list->setToolTip(tr("Choose from the list: %1").arg(choice->about));
            auto* completer = new QCompleter(ndmChoiceValues(*choice), ed);   // asks the command, in the background
            completer->setCaseSensitivity(Qt::CaseInsensitive);
            ed->setCompleter(completer);
            connect(list, &QAction::triggered, ed, [this, ed, choice]() {
                QMenu menu(ed);
                for (const QString& v : ndmChoiceValues(*choice)) {
                    QAction* a = menu.addAction(v.isEmpty() ? tr("(empty: the plugin's default)") : v);
                    a->setCheckable(true);
                    a->setChecked(v == ed->text());
                    a->setData(v);
                }
                if (QAction* chosen = menu.exec(ed->mapToGlobal(QPoint(ed->width() - 4, ed->height()))))
                    chooseInField(ed, chosen->data().toString());
            });
        }
        QAction* take = nullptr;
        if (ndmParamLink(node->type, pv.first)) {
            take = ed->addAction(style()->standardIcon(QStyle::SP_ArrowBack), QLineEdit::TrailingPosition);
            take->setObjectName(QStringLiteral("takeUpstream_") + pv.first);
            const QString name = pv.first;
            connect(take, &QAction::triggered, this, [this, name]() { emit takeUpstream(name); });
        }
        paramLabels.append(lbl);
        linkActions.append(take);
        connect(ed, &QLineEdit::editingFinished, this, &PipelineInspector::paramsEdited);
        connect(ed, &QLineEdit::editingFinished, ed, [ed]() { ed->setCursorPosition(0); });
        // the parameters that depend on this one follow it as it is typed
        connect(ed, &QLineEdit::textEdited, this, [this]() { updateParamApplicability(); });
        inspForm->addRow(lbl, ed);
        paramEdits.append(ed);
    }

    // Parameters the node does not list but the loop table sets: shown
    // (read-only; they are edited in the loop table below), not hidden.
    int tableOnly = 0;
    for (const auto& t : perRound) {
        bool listed = false;
        for (const auto& pv : node->params) if (pv.first == t.first) { listed = true; break; }
        if (listed) continue;
        ++tableOnly;
        auto* lbl = new QLabel(t.first.toUpper() + QStringLiteral(" ⟳"));
        setSheet(lbl, lblStyle);
        auto* ed = new QLineEdit(shownRoundNo > 0 && shownRoundNo <= t.second.size()
                                     ? t.second[shownRoundNo - 1] : roundValues(t.second));
        ed->setObjectName(QStringLiteral("loopTableParam"));
        ed->setReadOnly(true);
        setSheet(ed,
            "QLineEdit{background:@panel;border:1px dashed @line-strong;color:@text-note;"
            "padding:3px 6px;font-size:11px;font-family:monospace;border-radius:3px;}");
        ed->setCursorPosition(0);
        ed->setToolTip(tr("One value per round, set by the loop table (Run flow, below)."));
        inspForm->addRow(lbl, ed);
    }

    if (node->params.isEmpty() && tableOnly == 0) {
        auto* noParam = new QLabel(tr("No configurable parameters"));
        setSheet(noParam, "color:#2a3a4a;font-size:10px;font-style:italic;padding:4px 0;");
        inspForm->addRow(noParam);
    }

    // Tab: the fields follow the section's header.  They are made anew for
    // every node, which puts them at the end of the window's Tab order, after
    // Run flow and Loop.
    if (QWidget* before = findChild<QPushButton*>(QStringLiteral("inspectorSection_parameters"))) {
        if (inspProfile) {
            setTabOrder(before, inspProfile);
            before = inspProfile;
        }
        for (QLineEdit* field : std::as_const(paramEdits)) {
            setTabOrder(before, field);
            before = field;
        }
    }

    // The note on the parameters that do not apply with the current values
    // (removeRow deleted the last one with the form's rows).
    inspHiddenNote = new QLabel;
    inspHiddenNote->setWordWrap(true);
    inspHiddenNote->setTextFormat(Qt::RichText);
    inspHiddenNote->setObjectName(QStringLiteral("paramsNotApplying"));
    setSheet(inspHiddenNote, "color:@text-caption;font-size:10px;font-style:italic;padding:4px 0;");
    connect(inspHiddenNote, &QLabel::linkActivated, this, [this](const QString&) {
        showAllParams = !showAllParams;
        QSettings().setValue(QStringLiteral("PipelineDesigner/showAllParameters"), showAllParams);
        updateParamApplicability();
    });
    inspForm->addRow(inspHiddenNote);
    showAllParams = QSettings().value(QStringLiteral("PipelineDesigner/showAllParameters"), false).toBool();
    updateParamApplicability();
    refreshLinkMarks();

    inspParamArea->setVisible(true);
    populateFlow(*node);
}

void PipelineInspector::populateFlow(const PipelineNode& n)
{
    const bool isRoot = (n.type == kRootType);
    inspFlowArea->setVisible(!isRoot);
    if (isRoot) return;
    const PipelineLoop* lp = nullptr;
    for (const PipelineLoop& l : graph->loops)
        if (l.nodes.contains(n.id)) { lp = &l; break; }
    const QList<QWidget*> fields{ rowsEdit, roundsEdit, baseEdit, loopEdit, loopRoundsEdit, loopTableEdit };
    for (QWidget* w : fields) w->blockSignals(true);
    rowsEdit->setPlainText(rowsToText(n.rows));
    roundsEdit->setText(n.rounds);
    baseEdit->setText(n.base);
    loopEdit->setText(lp ? lp->id : QString());
    loopRoundsEdit->setText(lp ? QString::number(lp->rounds) : QString());
    loopRoundsEdit->setEnabled(lp != nullptr);
    loopTableEdit->setPlainText(lp ? tableToText(lp->table) : QString());
    loopTableEdit->setEnabled(lp != nullptr);
    for (QWidget* w : fields) w->blockSignals(false);
    releaseBtn->setVisible(n.type == QLatin1String("ndm_gate"));
}

void PipelineInspector::revert()
{
    // the fields and the switch show the node again, as it is
    for (const PipelineNode& n : std::as_const(graph->nodes)) {
        if (n.id != inspectedId) continue;
        for (int i = 0; i < paramEdits.size() && i < n.params.size(); ++i) {
            const QString shown = valueShown(n, n.params[i].first);
            if (paramEdits[i]->text() != shown) {
                paramEdits[i]->setText(shown);
                paramEdits[i]->setCursorPosition(0);
            }
        }
        if (inspEnabled) {
            inspEnabled->blockSignals(true);
            inspEnabled->setChecked(n.enabled);
            inspEnabled->blockSignals(false);
        }
    }
    updateParamApplicability();
    refreshProfile();
}

void PipelineInspector::clear()
{
    inspectedId.clear();
    inspTitle->setText(tr("Select a node"));
    setSheet(inspTitle, "color:@text-muted;font-size:11px;padding:8px 0;");
    inspEnabled->setVisible(false);
    inspParamArea->setVisible(false);
    if (inspFlowArea) inspFlowArea->setVisible(false);
    while (inspForm->rowCount() > 0) inspForm->removeRow(0);
    paramEdits.clear();
    paramLabels.clear();
    linkActions.clear();
    inspProfile = nullptr;             // deleted with the form's rows
}

// ── Hover help, profiles, link marks, applicability ────────────────────────────

QString PipelineInspector::paramHelpText(const QString& type, const QString& name)
{
    // "<name>   Mandatory; starts with 1.3", then its section of the help
    QString status, value;
    if (const NdmScriptDef* def = ndmScriptDef(type))
        for (const NdmParamDef& pd : def->params)
            if (pd.name == name) { status = pd.status; value = pd.defaultValue; }
    QString head = name;
    QStringList facts;
    if (!status.isEmpty()) facts << (status == QLatin1String("Mandatory") ? tr("mandatory") : tr("optional"));
    facts << (value.isEmpty() ? tr("a new node leaves it empty (the plugin's default)")
                              : tr("a new node starts with %1").arg(value));
    head += QStringLiteral("  —  ") + facts.join(QStringLiteral("; "));
    const QString help = ParameterCatalog::help(type, name).trimmed();
    return help.isEmpty() ? head + QStringLiteral("\n\n") + tr("(The plugin's help has no section for this parameter.)")
                          : head + QStringLiteral("\n\n") + help;
}

void PipelineInspector::setParamTip(QWidget* field, QWidget* label, const QString& text)
{
    // As rich text with the line breaks kept: help text names files as
    // <session>.res.<method>.N, which a plain tooltip may take for markup.
    // Wrapped here, at about 78 characters: the help of a parameter is one
    // long line per paragraph, and a tooltip as wide as the screen cannot be read.
    QStringList lines;
    for (const QString& paragraph : text.split(QLatin1Char('\n'))) {
        QString line;
        for (const QString& word : paragraph.split(QLatin1Char(' '))) {
            if (!line.isEmpty() && line.size() + 1 + word.size() > 78) {
                lines << line;
                line.clear();
            }
            line += (line.isEmpty() ? QString() : QStringLiteral(" ")) + word;
        }
        lines << line;
    }
    const QString html = QStringLiteral("<div style='white-space:pre;'>")
                       + lines.join(QLatin1Char('\n')).toHtmlEscaped() + QStringLiteral("</div>");
    for (QWidget* w : { field, label })
        if (w) {
            w->setToolTip(html);
            w->setProperty("tipText", lines.join(QLatin1Char('\n')));     // as shown
        }
}

void PipelineInspector::refreshProfile()
{
    if (!inspProfile) return;
    QString current;
    for (const PipelineNode& n : graph->nodes) if (n.id == inspectedId) current = profileOf ? profileOf(n) : QString();
    const int at = current.isEmpty() ? 0 : inspProfile->findData(current);
    inspProfile->blockSignals(true);
    inspProfile->setCurrentIndex(at < 0 ? 0 : at);
    inspProfile->blockSignals(false);
    QString about;
    for (const NdmParamProfile& p : ndmParamProfiles())
        if (p.name == current && inspProfile->property("profileType").toString() == p.type) about = p.about;
    inspProfile->setToolTip(current.isEmpty()
        ? tr("The values below are those of no profile.  Choosing a profile fills in its values.")
        : tr("%1: %2.\nChoosing another profile fills in its values.").arg(current, about));
}

void PipelineInspector::refreshLinkMarks()
{
    const PipelineNode* node = nullptr;
    for (const PipelineNode& n : graph->nodes)
        if (n.id == inspectedId) { node = &n; break; }
    if (!node) return;
    refreshProfile();
    auto label = [this](const QStringList& ids) {
        QStringList names;
        for (const QString& id : ids)
            for (const PipelineNode& n : graph->nodes)
                if (n.id == id) {
                    const NdmScriptDef* def = ndmScriptDef(n.type);
                    const QString name = def ? def->label : n.type;
                    if (!names.contains(name)) names << name;
                }
        return names.join(QStringLiteral(", "));
    };
    for (int i = 0; i < node->params.size() && i < paramEdits.size() && i < paramLabels.size()
                    && i < linkActions.size(); ++i) {
        QLineEdit* ed = paramEdits[i];
        // a value the steps before changed shows in the field
        if (!ed->hasFocus() && ed->text() != valueShown(*node, node->params[i].first)) {
            ed->setText(valueShown(*node, node->params[i].first));
            ed->setCursorPosition(0);
        }
        if (!linkActions[i]) continue;
        const NdmLinkState st = linkState ? linkState(node->id, node->params[i].first) : NdmLinkState();
        QString mark, tip;
        switch (st.kind) {
        case NdmLinkState::Follows:
            mark = QStringLiteral(" ←");
            tip = tr("Follows %1 before this step (%2): it changes when that does.").arg(label(st.sources), st.value);
            break;
        case NdmLinkState::Differs:
            mark = QStringLiteral(" ≠");
            tip = tr("%1 before this step gives %2.  While this differs it is left as it is; "
                     "the arrow in the field takes that value.").arg(label(st.sources), st.value);
            break;
        case NdmLinkState::Unclear:
            tip = tr("The steps before this one (%1) do not give one value (%2): nothing is followed.")
                      .arg(label(st.sources), st.values.join(QStringLiteral(", ")));
            break;
        default: break;
        }
        paramLabels[i]->setText(paramLabels[i]->property("baseText").toString() + mark);
        const QString base = ed->property("baseTip").toString();
        setParamTip(ed, paramLabels[i], tip.isEmpty() ? base : base + QStringLiteral("\n\n") + tip);
        paramLabels[i]->setProperty("linkTip", tip);
        // an empty field is the plugin's default: shown, faintly, while that
        // is what the steps before give
        ed->setPlaceholderText(st.kind == NdmLinkState::Follows ? st.value : QString());
        linkActions[i]->setVisible(st.kind == NdmLinkState::Differs);
        linkActions[i]->setToolTip(st.kind == NdmLinkState::Differs
            ? tr("Take %1, as %2 before this step gives it").arg(st.value, label(st.sources)) : QString());
    }
}

void PipelineInspector::updateParamApplicability()
{
    const PipelineNode* node = nullptr;
    for (const PipelineNode& n : graph->nodes)
        if (n.id == inspectedId) { node = &n; break; }
    if (!node || !inspHiddenNote) return;
    const NdmScriptDef* def = ndmScriptDef(node->type);
    // the values as they stand in the fields (a value being typed counts)
    auto value = [this, node](const QString& name) {
        for (int i = 0; i < node->params.size() && i < paramEdits.size(); ++i)
            if (node->params[i].first == name) return paramEdits[i]->text();
        return QString();
    };
    int notApplying = 0;
    for (int i = 0; i < node->params.size() && i < paramEdits.size(); ++i) {
        const bool applies = !def || ndmParamApplies(*def, node->params[i].first, value);
        if (!applies) ++notApplying;
        // the field being typed in stays, whatever its own condition says
        const bool visible = applies || showAllParams || paramEdits[i]->hasFocus();
        inspForm->setRowVisible(paramEdits[i], visible);
        if (paramEdits[i]->property("paramApplies").toBool() != applies
            || !paramEdits[i]->property("paramApplies").isValid()) {
            paramEdits[i]->setProperty("paramApplies", applies);
            setSheet(paramEdits[i], applies ? kFieldSheet : kDimFieldSheet);
        }
    }
    inspHiddenNote->setVisible(notApplying > 0);
    if (notApplying > 0)
        inspHiddenNote->setText(themedSheet(
            (notApplying == 1
                 ? (showAllParams ? tr("1 parameter (dimmed) is not read with these values.")
                                  : tr("1 parameter is not shown: it is not read with these values."))
                 : (showAllParams ? tr("%1 parameters (dimmed) are not read with these values.").arg(notApplying)
                                  : tr("%1 parameters are not shown: they are not read with these values.").arg(notApplying)))
            + QStringLiteral(" <a href='toggle' style='color:#4a9eff;'>%1</a>")
                  .arg(showAllParams ? tr("Hide them") : tr("Show all"))));
}

// ── What the page asks of it ───────────────────────────────────────────────────

void PipelineInspector::setSources(std::function<NdmLinkState(const QString&, const QString&)> linkState_,
                                   std::function<QString(const PipelineNode&)> profileOf_)
{
    linkState = std::move(linkState_);
    profileOf = std::move(profileOf_);
}

QVector<QPair<QString, QString>> PipelineInspector::pendingEdits() const
{
    // editingFinished also fires on a plain focus change: only a value
    // that actually changed is an edit.
    QVector<QPair<QString, QString>> edits;
    for (const PipelineNode& n : graph->nodes) {
        if (n.id != inspectedId) continue;
        for (int i = 0; i < paramEdits.size() && i < n.params.size(); ++i)
            if (valueShown(n, n.params[i].first) != paramEdits[i]->text())
                edits.append({ n.params[i].first, paramEdits[i]->text() });
        break;
    }
    return edits;
}

QString PipelineInspector::valueShown(const PipelineNode& n, const QString& param) const
{
    QString value;
    for (const auto& pv : n.params) if (pv.first == param) value = pv.second;
    if (shownRoundNo <= 0) return value;
    for (const PipelineLoop& l : graph->loops)
        if (l.id == shownLoop)
            for (const auto& t : l.table)
                if (t.first == n.id + QLatin1Char('.') + param && shownRoundNo <= t.second.size())
                    return t.second[shownRoundNo - 1];
    return value;
}

QString PipelineInspector::fieldText(int row) const
{
    return row >= 0 && row < paramEdits.size() ? paramEdits[row]->text() : QString();
}

void PipelineInspector::releaseFocus()
{
    for (QLineEdit* field : std::as_const(paramEdits)) field->clearFocus();
}

void PipelineInspector::setLocked(bool locked)
{
    for (QWidget* w : { static_cast<QWidget*>(inspParamArea), static_cast<QWidget*>(inspFlowArea),
                        static_cast<QWidget*>(inspEnabled) })
        if (w) w->setEnabled(!locked);
}

QVector<QVector<QPair<QString, QString>>> PipelineInspector::rows() const { return rowsFromText(rowsEdit->toPlainText()); }
QString PipelineInspector::roundsText() const      { return roundsEdit->text().trimmed(); }
QString PipelineInspector::baseText() const        { return baseEdit->text().trimmed(); }
QString PipelineInspector::loopId() const          { return loopEdit->text().trimmed(); }
QString PipelineInspector::loopRoundsText() const  { return loopRoundsEdit->text().trimmed(); }
QVector<QPair<QString, QStringList>> PipelineInspector::loopTable() const { return tableFromText(loopTableEdit->toPlainText()); }
void PipelineInspector::markRounds(bool ok)        { markField(roundsEdit, ok); }
void PipelineInspector::markLoopRounds(bool ok)    { markField(loopRoundsEdit, ok); }

// ── Driven without a window (the headless commands, the tests) ─────────────────

int PipelineInspector::rowOf(const QString& param) const
{
    for (const PipelineNode& n : graph->nodes)
        if (n.id == inspectedId)
            for (int i = 0; i < n.params.size() && i < paramEdits.size(); ++i)
                if (n.params[i].first == param) return i;
    return -1;
}

QString PipelineInspector::tipText(int row) const
{
    return row >= 0 && row < paramEdits.size() ? paramEdits[row]->property("tipText").toString() : QString();
}

void PipelineInspector::typeValue(int row, const QString& value)
{
    if (row < 0 || row >= paramEdits.size()) return;
    paramEdits[row]->setText(value);
    emit paramEdits[row]->editingFinished();
}

bool PipelineInspector::takeArrow(int row)
{
    if (row < 0 || row >= linkActions.size() || !linkActions[row] || !linkActions[row]->isVisible()) return false;
    linkActions[row]->trigger();
    return true;
}

QStringList PipelineInspector::linkRows() const
{
    QStringList out;
    for (int i = 0; i < linkActions.size() && i < paramLabels.size() && i < paramEdits.size(); ++i)
        if (linkActions[i])
            out << QStringLiteral("%1 | %2 | arrow %3 | %4")
                       .arg(paramLabels[i]->text(), paramEdits[i]->text(),
                            linkActions[i]->isVisible() ? QStringLiteral("shown") : QStringLiteral("hidden"),
                            paramLabels[i]->property("linkTip").toString());
    return out;
}

void PipelineInspector::chooseInField(QLineEdit* ed, const QString& value)
{
    // as if typed and entered: the page takes it (asking the guard) or puts the field back
    if (ed->text() == value) return;
    ed->setText(value);
    ed->setCursorPosition(0);
    emit ed->editingFinished();
}

QStringList PipelineInspector::choicesOf(int row, bool* asked, int waitMs) const
{
    if (asked) *asked = false;
    for (const PipelineNode& n : graph->nodes)
        if (n.id == inspectedId && row >= 0 && row < n.params.size())
            if (const NdmParamChoices* c = ndmParamChoice(n.type, n.params[row].first)) return ndmChoiceValues(*c, asked, waitMs);
    return {};
}

bool PipelineInspector::pickChoice(int row, const QString& value)
{
    // the list's entry chosen: only a value the list offers
    if (row < 0 || row >= paramEdits.size() || !choicesOf(row, nullptr, 30000).contains(value)) return false;   // headless: the answer
    chooseInField(paramEdits[row], value);
    return true;
}

bool PipelineInspector::hasProfiles() const { return inspProfile != nullptr; }
QString PipelineInspector::profileText() const { return inspProfile ? inspProfile->currentText() : QString(); }

bool PipelineInspector::chooseProfile(const QString& name)
{
    const int index = inspProfile ? inspProfile->findData(name) : -1;
    if (index < 1) return false;
    inspProfile->setCurrentIndex(index);
    emit inspProfile->activated(index);
    return true;
}

bool PipelineInspector::enterFlow(const QString& field, const QString& value)
{
    QString text = value;
    text.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
    if (field == QLatin1String("rows"))            rowsEdit->setPlainText(text);
    else if (field == QLatin1String("table"))      loopTableEdit->setPlainText(text);
    else if (field == QLatin1String("rounds"))     roundsEdit->setText(text);
    else if (field == QLatin1String("base"))       baseEdit->setText(text);
    else if (field == QLatin1String("loop"))       loopEdit->setText(text);
    else if (field == QLatin1String("looprounds")) loopRoundsEdit->setText(text);
    else return false;
    emit flowEdited();
    return true;
}
