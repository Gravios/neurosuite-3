/***************************************************************************
 * pipelinedesignerpage.cpp
 ***************************************************************************/
#include "pipelinedesignerpage.h"
#include "parametercatalog.h"
#include "plugincategory.h"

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

// ═══════════════════════════════════════════════════════════════════════════
// Script definitions
// ═══════════════════════════════════════════════════════════════════════════

const QVector<NdmScriptDef>& ndmScriptDefs()
{
    // One entry per placeable plugin, in palette order.  Parameters (names,
    // default values, status) come from templates/template.yaml; labels,
    // tooltips and categories from src/ndmanager/tools/pipeline_script_defs.py,
    // which generates this list — edit those and regenerate, not the .inc.
    static const QVector<NdmScriptDef> s_defs = {
#include "pipelinescriptdefs.inc"
    };
    return s_defs;
}

const NdmScriptDef* ndmScriptDef(const QString& type)
{
    for (const NdmScriptDef& d : ndmScriptDefs())
        if (d.type == type) return &d;
    return nullptr;
}

// ── Parameters that depend on other parameters ──────────────────────────────
// tools/parameter_conditions.yaml says which; tools/parameter_conditions.py is
// the same evaluation in Python (test_parameter_conditions.py compares them).

namespace {

struct CondTerm { QString name; QString op; QStringList values; };

// A condition as alternatives (||) of conjunctions (&&) of terms.
QVector<QVector<CondTerm>> parseCondition(const QString& when)
{
    static const QRegularExpression term(QStringLiteral("^([A-Za-z][\\w.]*)\\s*(!=|<=|=|>)\\s*(.*)$"));
    QVector<QVector<CondTerm>> alts;
    for (const QString& alt : when.split(QStringLiteral("||"))) {
        QVector<CondTerm> terms;
        for (const QString& t : alt.split(QStringLiteral("&&"))) {
            const QRegularExpressionMatch m = term.match(t.trimmed());
            if (!m.hasMatch()) continue;
            CondTerm c{ m.captured(1), m.captured(2), {} };
            if (c.op == QLatin1String(">") || c.op == QLatin1String("<=")) c.op += QLatin1Char('0');
            else for (const QString& v : m.captured(3).split(QLatin1Char('|'))) c.values << v.trimmed();
            terms.append(c);
        }
        alts.append(terms);
    }
    return alts;
}

// * = anything, ? = one character, the rest literally (fnmatch without sets).
bool globMatches(const QString& pattern, const QString& text)
{
    QString re = QRegularExpression::escape(pattern);
    re.replace(QLatin1String("\\*"), QLatin1String(".*")).replace(QLatin1String("\\?"), QLatin1String("."));
    return QRegularExpression(QLatin1String("\\A(?:") + re + QLatin1String(")\\z"),
                              QRegularExpression::DotMatchesEverythingOption).match(text).hasMatch();
}

}  // namespace

bool ndmConditionHolds(const QString& when, const std::function<QString(const QString&)>& value)
{
    static const QRegularExpression sep(QStringLiteral("[,\\s]+"));
    for (const QVector<CondTerm>& terms : parseCondition(when)) {
        bool ok = !terms.isEmpty();
        for (const CondTerm& c : terms) {
            const QString v = value(c.name);
            if (c.op == QLatin1String(">0") || c.op == QLatin1String("<=0")) {
                bool isNumber = false;
                const double d = v.trimmed().toDouble(&isNumber);
                const bool positive = isNumber && d > 0;
                ok = (c.op == QLatin1String(">0")) ? positive : !positive;
            } else {
                QStringList items = v.trimmed().split(sep, Qt::SkipEmptyParts);
                if (items.isEmpty()) items << QString();
                bool hit = false;
                for (const QString& item : items)
                    for (const QString& pattern : c.values)
                        if (globMatches(pattern, item)) hit = true;
                ok = (c.op == QLatin1String("=")) ? hit : !hit;
            }
            if (!ok) break;
        }
        if (ok) return true;
    }
    return false;
}

bool ndmParamApplies(const NdmScriptDef& def, const QString& name,
                     const std::function<QString(const QString&)>& value, int depth)
{
    QString when;
    for (const NdmParamDef& p : def.params)
        if (p.name == name) { when = p.when; break; }
    if (when.isEmpty() || depth > 8) return true;
    auto effective = [&](const QString& n) {
        const QString v = value(n).trimmed();
        if (!v.isEmpty()) return v;
        for (const auto& a : def.assume)
            if (a.first == n) return a.second;
        return QString();
    };
    if (!ndmConditionHolds(when, effective)) return false;
    for (const QVector<CondTerm>& terms : parseCondition(when))
        for (const CondTerm& c : terms)
            if (!ndmParamApplies(def, c.name, value, depth + 1)) return false;
    return true;
}

QString ndmConditionWords(const QString& when)
{
    QStringList alts;
    for (const QVector<CondTerm>& terms : parseCondition(when)) {
        QStringList parts;
        for (const CondTerm& c : terms) {
            QStringList shown;
            for (const QString& v : c.values) shown << (v.isEmpty() ? QObject::tr("empty") : v);
            const QString values = shown.join(QObject::tr(" or "));
            if (c.op == QLatin1String("="))       parts << QObject::tr("%1 is %2").arg(c.name, values);
            else if (c.op == QLatin1String("!=")) parts << QObject::tr("%1 is not %2").arg(c.name, values);
            else if (c.op == QLatin1String(">0")) parts << QObject::tr("%1 is over 0").arg(c.name);
            else                                  parts << QObject::tr("%1 is 0").arg(c.name);
        }
        alts << parts.join(QObject::tr(" and "));
    }
    return alts.join(QObject::tr("; or "));
}

// Sticky-root identifier.  ndm_start is the pipeline entry point: always
// present in the graph, always position 0 of the exported program list,
// undeletable, and rejects incoming edges.
static const QString kRootType = QStringLiteral("ndm_start");

/** Returns the index of the ndm_start node in @p nodes, or -1 if absent. */
static int rootIndexIn(const QList<PipelineNode>& nodes)
{
    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes[i].type == kRootType) return i;
    }
    return -1;
}

// ── Theme ────────────────────────────────────────────────────────────────────
// The tab was designed dark: every colour in this file is the dark one.  Under
// the light theme (Settings > Theme, neurosuite::Theme) each is mapped to its
// light counterpart by one rule -- the lightness is mirrored, the hue kept --
// so the two looks cannot drift apart.  tc() maps a colour, themedSheet() the
// #rrggbb colours of a style sheet or of rich text; setSheet() also keeps the
// dark sheet on the widget, so the page can restyle itself when the theme
// changes while it is open.

namespace {

bool pipelineDark()
{
    return neurosuite::isDark(neurosuite::currentTheme());
}

QColor tc(const QColor& dark)
{
    if (pipelineDark()) return dark;
    float h, sat, l, a;
    dark.getHslF(&h, &sat, &l, &a);
    float out = 1.0f - l;
    // backgrounds (very dark -> very light): a hint of the hue only
    if (out > 0.82f) { out = 0.90f + (out - 0.82f) * 0.5f; sat *= 0.55f; }
    // mid tones are text and lines on a light ground: darker, for contrast
    else if (out > 0.30f) out -= 0.10f;
    // light text on dark (-> dark text): not pure black
    else out = qMax(out, 0.12f);
    QColor c = QColor::fromHslF(h < 0 ? 0 : h, qBound(0.0f, sat, 1.0f), qBound(0.0f, out, 1.0f));
    c.setAlphaF(a);
    return c;
}

QString themedSheet(const QString& dark)
{
    if (pipelineDark()) return dark;
    static const QRegularExpression hex(QStringLiteral("#[0-9a-fA-F]{6}\\b"));
    QString out;
    out.reserve(dark.size());
    int last = 0;
    auto it = hex.globalMatch(dark);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += dark.mid(last, m.capturedStart() - last);
        out += tc(QColor(m.captured())).name();
        last = m.capturedEnd();
    }
    return out + dark.mid(last);
}

const char* const kDarkSheet = "pipelineDarkSheet";

void setSheet(QWidget* w, const QString& dark)
{
    w->setProperty(kDarkSheet, dark);
    w->setStyleSheet(themedSheet(dark));
}

}  // namespace

const QMap<QString, CategoryStyle>& categoryStyles()
{
    static const QMap<QString, CategoryStyle> s_styles {
        // Orchestrator — gold accent, distinct from any other category, so the
        // ndm_start root node reads as the entry point at a glance.
        { "orchestrator",{ "Orchestrator",QColor(0x2a,0x1d,0x05), QColor(0xfa,0xc1,0x5c) } },
        // Control — run-flow nodes (gates): slate with a white accent.
        { "control",     { "Control",     QColor(0x1c,0x21,0x2b), QColor(0xe2,0xe8,0xf0) } },
        { "conversion",  { "Conversion",  QColor(0x1e,0x1a,0x3d), QColor(0x81,0x8c,0xf8) } },
        { "preparation", { "Preparation", QColor(0x0f,0x23,0x3a), QColor(0x60,0xa5,0xfa) } },
        { "grouping",    { "Grouping",    QColor(0x0a,0x28,0x26), QColor(0x2d,0xd4,0xbf) } },
        { "detection",   { "Detection",   QColor(0x0b,0x2e,0x18), QColor(0x4a,0xde,0x80) } },
        { "alignment",   { "Alignment",   QColor(0x1a,0x2a,0x04), QColor(0xa3,0xe6,0x35) } },
        { "features",    { "Features",    QColor(0x2d,0x1f,0x04), QColor(0xfb,0xbf,0x24) } },
        { "sorting",     { "Sorting",     QColor(0x2d,0x12,0x03), QColor(0xfb,0x92,0x3c) } },
        { "postprocess", { "Post-sort",   QColor(0x2d,0x07,0x14), QColor(0xfb,0x71,0x85) } },
        { "analysis",    { "Analysis",    QColor(0x23,0x07,0x28), QColor(0xe8,0x79,0xf9) } },
        { "lfp",         { "LFP",         QColor(0x03,0x1a,0x22), QColor(0x22,0xd3,0xee) } },
        { "output",      { "Output",      QColor(0x18,0x18,0x18), QColor(0x94,0xa3,0xb8) } },
    };
    return s_styles;
}

QStringList ndmCategoryOrder()
{
    QStringList order;
    for (const NdmScriptDef& d : ndmScriptDefs())
        if (!order.contains(d.category)) order << d.category;
    return order;
}

QString ndmCategoryLabel(const QString& category)
{
    const auto& m = categoryStyles();
    const QString key = plugincategory::normalize(category);
    if (m.contains(key)) return m[key].label;
    return plugincategory::fallbackLabel(key);
}

static CategoryStyle catStyle(const QString& cat)
{
    const auto& m = categoryStyles();
    CategoryStyle cs = m.contains(cat) ? m[cat] : CategoryStyle{ cat, QColor(0x20,0x25,0x35), QColor(0x64,0x74,0x8b) };
    cs.bg     = tc(cs.bg);          // the table holds the dark colours
    cs.accent = tc(cs.accent);
    return cs;
}

// ═══════════════════════════════════════════════════════════════════════════
// PipelineCanvas
// ═══════════════════════════════════════════════════════════════════════════

PipelineCanvas::PipelineCanvas(QWidget* parent) : QWidget(parent)
{
    // Tab reaches the canvas too (it was click-only), so Delete can remove the
    // selected node or edge from the keyboard.
    setFocusPolicy(Qt::StrongFocus);
    setAcceptDrops(true);
    setMinimumSize(400, 300);
    setMouseTracking(true);
    // the background is painted (paintEvent), in the theme's colour
    setAutoFillBackground(false);
}

void PipelineCanvas::bind(QList<PipelineNode>* nodes_, QList<PipelineEdge>* edges_,
                          QList<PipelineLoop>* loops_)
{
    this->nodes = nodes_;
    this->edges = edges_;
    this->loops = loops_;
    update();
}

const PipelineNode* PipelineCanvas::findNode(const QString& id) const
{
    if (!nodes) return nullptr;
    for (const PipelineNode& n : *nodes)
        if (n.id == id) return &n;
    return nullptr;
}

QRectF PipelineCanvas::loopRect(const PipelineLoop& l) const
{
    QRectF r;
    for (const QString& id : l.nodes)
        if (const PipelineNode* n = findNode(id))
            r = r.isNull() ? nodeRect(*n) : r.united(nodeRect(*n));
    return r.isNull() ? r : r.adjusted(-LOOPPAD, -LOOPPAD - 14.0, LOOPPAD, LOOPPAD);
}

bool PipelineCanvas::hasNodeId(const QString& id) const
{
    if (!nodes) return false;
    for (const PipelineNode& n : *nodes)
        if (n.id == id) return true;
    return false;
}

QString PipelineCanvas::allocateId()
{
    // The counter alone is not enough: a loaded pipeline file keeps its own
    // ids, which may be ahead of idSeq.  reserveIds() moves the counter past
    // them; the membership check guards any id the counter cannot see
    // (non-numeric ids, ids added behind the canvas's back).
    QString id;
    do {
        id = QStringLiteral("n%1").arg(++idSeq);
    } while (hasNodeId(id));
    return id;
}

void PipelineCanvas::reserveIds()
{
    if (!nodes) return;
    static const QRegularExpression numericId(QStringLiteral("^n(\\d{1,9})$"));
    for (const PipelineNode& n : *nodes) {
        const QRegularExpressionMatch m = numericId.match(n.id);
        if (m.hasMatch())
            idSeq = qMax(idSeq, m.captured(1).toInt());
    }
}

bool PipelineCanvas::wouldCreateCycle(const QString& from, const QString& to) const
{
    if (from == to) return true;
    if (!edges) return false;
    // Does `to` already reach `from`?  Then from→to closes a cycle.
    QSet<QString> seen{ to };
    QStringList stack{ to };
    while (!stack.isEmpty()) {
        const QString cur = stack.takeLast();
        for (const PipelineEdge& e : *edges) {
            if (e.from != cur || seen.contains(e.to)) continue;
            if (e.to == from) return true;
            seen.insert(e.to);
            stack.append(e.to);
        }
    }
    return false;
}

void PipelineCanvas::resetInteraction()
{
    selNodeId.clear();
    selEdgeKey.clear();
    dragId.clear();
    connecting = false;
    connectFrom.clear();
    if (panActive) {
        panActive = false;
        setCursor(Qt::ArrowCursor);
    }
    update();
}

void PipelineCanvas::loadPreset(const QVector<QString>& types)
{
    if (!nodes) return;
    nodes->clear();
    edges->clear();
    selNodeId.clear();
    selEdgeKey.clear();
    connecting = false;

    const float startX = 60.f;
    const float startY = 80.f;
    const float stepX  = NW + 60.f;

    // Build the type list with ndm_start prepended (or hoisted if the
    // preset already includes it — defensive against future presets).
    QVector<QString> withRoot;
    withRoot.reserve(types.size() + 1);
    withRoot.append(kRootType);
    for (const QString& t : types) {
        if (t != kRootType) withRoot.append(t);
    }

    for (int i = 0; i < withRoot.size(); ++i) {
        const NdmScriptDef* def = ndmScriptDef(withRoot[i]);
        PipelineNode n;
        n.id      = newId();
        n.type    = withRoot[i];
        n.pos     = QPointF(startX + i * stepX, startY);
        if (vertical) n.pos = transposed(n.pos);
        n.enabled = true;
        if (def)
            for (const NdmParamDef& p : def->params)
                n.params.append({ p.name, p.defaultValue });
        nodes->append(n);
    }

    for (int i = 0; i + 1 < nodes->size(); ++i)
        edges->append({ (*nodes)[i].id, (*nodes)[i + 1].id });

    update();
    emit graphModified();
}

void PipelineCanvas::deleteSelected()
{
    if (!nodes) return;
    if (!selNodeId.isEmpty()) {
        // ndm_start is the sticky root.  Silently refuse to delete it —
        // the user can still remove edges or rearrange children, but the
        // entry point is permanent.
        for (const PipelineNode& n : *nodes) {
            if (n.id == selNodeId && n.type == kRootType) {
                return;
            }
        }
        if (!mayEdit()) return;
        // remove edges touching this node
        edges->removeIf([&](const PipelineEdge& e) {
            return e.from == selNodeId || e.to == selNodeId;
        });
        nodes->removeIf([&](const PipelineNode& n) { return n.id == selNodeId; });
        // and the node from its loop (its table entries with it; an empty
        // loop goes)
        if (loops) {
            for (PipelineLoop& l : *loops) {
                l.nodes.removeAll(selNodeId);
                const QString prefix = selNodeId + QLatin1Char('.');
                l.table.removeIf([&](const QPair<QString, QStringList>& t) {
                    return t.first.startsWith(prefix);
                });
            }
            loops->removeIf([](const PipelineLoop& l) { return l.nodes.isEmpty(); });
        }
        selNodeId.clear();
        emit selectionCleared();
        emit graphModified();
        update();
        return;
    }
    if (!selEdgeKey.isEmpty()) {
        if (!mayEdit()) return;
        const QStringList parts = selEdgeKey.split(QChar(0x2192)); // →
        if (parts.size() == 2) {
            edges->removeIf([&](const PipelineEdge& e) {
                return e.from == parts[0] && e.to == parts[1];
            });
        }
        selEdgeKey.clear();
        emit graphModified();
        update();
    }
}

// ── Geometry helpers ─────────────────────────────────────────────────────────

QRectF PipelineCanvas::nodeRect(const PipelineNode& n) const
{
    return QRectF(n.pos.x(), n.pos.y(), NW, nodeHeight(n));
}

QPointF PipelineCanvas::rowPort(const PipelineNode& n, int row) const
{
    if (row <= 0 || row > n.rows.size()) return outPort(n);
    // top-down: along the bottom edge, at its right end, in the rows' order
    if (vertical)
        return QPointF(n.pos.x() + NW - 14.f - 18.f * float(n.rows.size() - row), n.pos.y() + nodeHeight(n));
    return QPointF(n.pos.x() + NW, n.pos.y() + NH + ROWH * (float(row) - 0.5f));
}

int PipelineCanvas::hitOutPort(const PipelineNode& n, const QPointF& w) const
{
    if (hitOut(n, w)) return 0;
    for (int k = 1; k <= n.rows.size(); ++k)
        if ((rowPort(n, k) - w).manhattanLength() <= PR * 2.0f) return k;
    return -1;
}

QPointF PipelineCanvas::outPort(const PipelineNode& n) const
{
    if (vertical) return QPointF(n.pos.x() + NW * 0.5f, n.pos.y() + nodeHeight(n));
    return QPointF(n.pos.x() + NW, n.pos.y() + NH * 0.5f);
}

QPointF PipelineCanvas::inPort(const PipelineNode& n) const
{
    if (vertical) return QPointF(n.pos.x() + NW * 0.5f, n.pos.y());
    return QPointF(n.pos.x(), n.pos.y() + NH * 0.5f);
}

bool PipelineCanvas::hitOut(const PipelineNode& n, const QPointF& w) const
{
    return (outPort(n) - w).manhattanLength() <= PR * 2.5f;
}

bool PipelineCanvas::hitIn(const PipelineNode& n, const QPointF& w) const
{
    return (inPort(n) - w).manhattanLength() <= PR * 2.5f;
}

PipelineNode* PipelineCanvas::nodeAt(const QPointF& world)
{
    if (!nodes) return nullptr;
    // iterate reversed so front-most node wins
    for (int i = nodes->size() - 1; i >= 0; --i) {
        if (nodeRect((*nodes)[i]).contains(world))
            return &(*nodes)[i];
    }
    return nullptr;
}

QPainterPath PipelineCanvas::edgePath(const QPointF& p1, const QPointF& p2) const
{
    // leaves the output's side and arrives against the input's: sideways
    // (left to right), or downwards with the connectors on top and bottom
    const float dx = qAbs(float(p2.x() - p1.x())) * 0.55f + 60.f;
    const float dy = qAbs(float(p2.y() - p1.y())) * 0.55f + 40.f;
    const QPointF pull = vertical ? QPointF(0, dy) : QPointF(dx, 0);
    QPainterPath path;
    path.moveTo(p1);
    path.cubicTo(p1 + pull, p2 - pull, p2);
    return path;
}

QString PipelineCanvas::edgeAt(const QPointF& world) const
{
    if (!nodes || !edges) return {};
    QPainterPathStroker stroker;
    stroker.setWidth(10.0 / zoom);          // 10 px on screen at any zoom
    for (const PipelineEdge& e : *edges) {
        const PipelineNode* fn = nullptr;
        const PipelineNode* tn = nullptr;
        for (const PipelineNode& n : *nodes) {
            if (n.id == e.from) fn = &n;
            if (n.id == e.to)   tn = &n;
        }
        if (!fn || !tn) continue;
        const QPointF p1 = rowPort(*fn, e.row);
        const QPointF p2 = inPort(*tn);
        QPainterPath stroke = stroker.createStroke(edgePath(p1, p2));
        if (stroke.contains(world))
            return fn->id + QChar(0x2192) + tn->id;
    }
    return {};
}

// ── Drawing ──────────────────────────────────────────────────────────────────

void PipelineCanvas::drawGrid(QPainter& p)
{
    // Drawn in screen coordinates (before the world transform), so the
    // lines stay hairlines; zoomed far out, every other line is dropped.
    float step = 40.f * float(zoom);
    while (step < 16.f) step *= 2.f;
    const float ox   = float(std::fmod(pan.x(), step));
    const float oy   = float(std::fmod(pan.y(), step));
    const QColor lineColor = tc(QColor(0x1a, 0x22, 0x32));
    p.setPen(QPen(lineColor, 0.5));
    for (float x = ox; x < width();  x += step) p.drawLine(QPointF(x,0), QPointF(x,height()));
    for (float y = oy; y < height(); y += step) p.drawLine(QPointF(0,y), QPointF(width(),y));
}

void PipelineCanvas::drawLoops(QPainter& p)
{
    if (!loops) return;
    for (const PipelineLoop& l : *loops) {
        const QRectF wr = loopRect(l);
        if (wr.isNull()) continue;
        const QRectF r((wr.topLeft()), wr.size());
        p.setBrush(tc(QColor(0x22, 0x2c, 0x3c, 70)));
        p.setPen(QPen(tc(QColor(0x94, 0xa3, 0xb8)), 1.2, Qt::DashLine));
        p.drawRoundedRect(r, 10.0, 10.0);
        QFont f = p.font();
        f.setPointSizeF(7.5);
        f.setWeight(QFont::Bold);
        p.setFont(f);
        p.setPen(tc(QColor(0xcb, 0xd5, 0xe1)));
        p.drawText(QRectF(r.x() + 10, r.y() + 3, r.width() - 20, 14), Qt::AlignLeft | Qt::AlignVCenter,
                   tr("⟳ loop %1 · %n round(s)", nullptr, l.rounds).arg(l.id));
    }
}

void PipelineCanvas::drawEdge(QPainter& p, const PipelineEdge& e, bool selected)
{
    if (!nodes) return;
    const PipelineNode* fn = nullptr;
    const PipelineNode* tn = nullptr;
    for (const PipelineNode& n : *nodes) {
        if (n.id == e.from) fn = &n;
        if (n.id == e.to)   tn = &n;
    }
    if (!fn || !tn) return;

    const QPointF p1 = (rowPort(*fn, e.row));
    const QPointF p2 = (inPort(*tn));
    const QPainterPath path = edgePath(p1, p2);

    // Glow on hover/selected
    if (selected) {
        p.setPen(QPen(tc(QColor(0x4a, 0x9e, 0xff, 80)), 6, Qt::SolidLine, Qt::RoundCap));
        p.drawPath(path);
    }
    // Main line
    QColor lineColor = selected ? tc(QColor(0x7b, 0xc8, 0xff)) : tc(QColor(0x3a, 0x7e, 0xd8, 180));
    p.setPen(QPen(lineColor, 2, Qt::SolidLine, Qt::RoundCap));
    p.drawPath(path);

    // Arrow at endpoint
    const QPointF dir  = path.pointAtPercent(1.0) - path.pointAtPercent(0.98);
    const double  ang  = std::atan2(dir.y(), dir.x());
    const float   alen = 9.f, awid = 5.f;
    QPolygonF arr;
    arr << p2
        << QPointF(p2.x() - alen * std::cos(ang - awid * std::numbers::pi / 180.0),
                   p2.y() - alen * std::sin(ang - awid * std::numbers::pi / 180.0))
        << QPointF(p2.x() - alen * std::cos(ang + awid * std::numbers::pi / 180.0),
                   p2.y() - alen * std::sin(ang + awid * std::numbers::pi / 180.0));
    p.setBrush(lineColor);
    p.setPen(Qt::NoPen);
    p.drawPolygon(arr);
    p.setBrush(Qt::NoBrush);
}

void PipelineCanvas::drawNode(QPainter& p, const PipelineNode& n)
{
    const CategoryStyle cs  = catStyle(ndmScriptDef(n.type) ?
                                       ndmScriptDef(n.type)->category : "output");
    const bool    isSel     = (n.id == selNodeId);
    const QRectF  r         = QRectF((n.pos), QSizeF(NW, nodeHeight(n)));

    // Shadow
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 60));
    p.drawRoundedRect(r.adjusted(3, 4, 3, 4), CR, CR);

    // Body
    QColor bodyColor = n.enabled ? cs.bg : tc(QColor(0x15, 0x1a, 0x28));
    p.setBrush(bodyColor);
    p.setPen(QPen(isSel ? tc(QColor(0x4a, 0x9e, 0xff)) :
                  n.enabled ? cs.accent.darker(160) : tc(QColor(0x2a, 0x35, 0x45)),
                  isSel ? 2.0 : 1.0));
    p.drawRoundedRect(r, CR, CR);

    // Header stripe
    if (n.enabled) {
        p.setPen(Qt::NoPen);
        p.setBrush(cs.accent);
        QPainterPath stripe;
        stripe.addRoundedRect(QRectF(r.x(), r.y(), NW, HBAR + CR), CR, CR);
        stripe.addRect(QRectF(r.x(), r.y() + CR, NW, HBAR));
        p.drawPath(stripe);
    }

    // Text
    const NdmScriptDef* def = ndmScriptDef(n.type);
    const QString label = def ? def->label : n.type;

    p.setPen(n.enabled ? cs.accent.lighter(130) : tc(QColor(0x55, 0x66, 0x78)));
    QFont labFont = p.font();
    labFont.setPointSizeF(8.5);
    labFont.setWeight(QFont::Bold);
    p.setFont(labFont);
    // the node's id (what the loop table and `ndm status` call it) and the
    // rounds it runs in, right of the label
    QString tag = n.type == kRootType ? QString() : n.id;
    if (!n.rounds.isEmpty()) tag += QStringLiteral(" · r") + QString(n.rounds).replace(QLatin1Char(' '), QString());
    QFont tagFont = p.font();
    tagFont.setPointSizeF(6.5);
    tagFont.setWeight(QFont::Normal);
    const qreal tagW = tag.isEmpty() ? 0.0 : QFontMetricsF(tagFont).horizontalAdvance(tag) + 6.0;
    p.drawText(QRectF(r.x() + 12, r.y() + HBAR + 5, NW - 24 - tagW, 18),
               Qt::AlignLeft | Qt::AlignVCenter,
               p.fontMetrics().elidedText(label, Qt::ElideRight, int(NW - 24 - tagW)));
    if (!tag.isEmpty()) {
        p.setFont(tagFont);
        p.setPen(tc(QColor(0x7a, 0x8c, 0xa5)));
        p.drawText(QRectF(r.right() - 10 - tagW, r.y() + HBAR + 5, tagW, 18),
                   Qt::AlignRight | Qt::AlignVCenter, tag);
    }

    p.setPen(tc(QColor(0x50, 0x65, 0x80)));
    QFont subFont = p.font();
    subFont.setPointSizeF(7.0);
    subFont.setWeight(QFont::Normal);
    p.setFont(subFont);
    // What tells two nodes of one plugin apart, as `ndm status` shows it: the
    // method, or the profile and what it overrides (three fiber-kit nodes:
    // best / rounds FK_ROUNDS_DO=assign / rounds FK_ROUNDS_DO=merge).  The
    // plugin's name only when there is nothing else to say.
    QStringList what;
    for (const char* name : { "method", "profile", "profileOverrides", "waitFor" })
        for (const auto& pv : n.params)
            if (pv.first == QLatin1String(name) && !pv.second.isEmpty()) what << pv.second;
    QString sub = what.isEmpty() ? n.type : what.join(QStringLiteral(" · "));
    if (!n.base.isEmpty()) sub += QStringLiteral("  · base %1").arg(n.base);
    p.drawText(QRectF(r.x() + 12, r.y() + HBAR + 22, NW - 24, 14),
               Qt::AlignLeft | Qt::AlignVCenter,
               p.fontMetrics().elidedText(sub, Qt::ElideRight, int(NW - 24)));

    // Multi-node rows: "k  name=value; ..." and a port each
    for (int k = 1; k <= n.rows.size(); ++k) {
        QStringList kv;
        for (const auto& pv : n.rows[k - 1]) kv << pv.first + QLatin1Char('=') + pv.second;
        const QRectF rr(r.x() + 8, r.y() + NH + ROWH * float(k - 1), NW - 22, ROWH);
        p.setPen(tc(QColor(0x2a, 0x35, 0x45)));
        p.drawLine(QPointF(rr.left(), rr.top()), QPointF(rr.right() + 6, rr.top()));
        p.setPen(n.enabled ? cs.accent.lighter(110) : tc(QColor(0x55, 0x66, 0x78)));
        p.drawText(rr, Qt::AlignLeft | Qt::AlignVCenter,
                   p.fontMetrics().elidedText(QStringLiteral("%1  %2").arg(k).arg(kv.join(QStringLiteral("; "))),
                                              Qt::ElideRight, int(rr.width())));
    }

    // Ports
    const QColor portFill   = isSel ? cs.accent : cs.accent.darker(200);
    const QColor portBorder = cs.accent;

    const bool isRoot = (n.type == kRootType);

    // Input (left) — suppressed for the root node, which can't have
    // incoming edges by construction.
    if (!isRoot) {
        p.setPen(QPen(portBorder, 1.5));
        p.setBrush(connecting && !connectFrom.isEmpty() ? portFill.lighter(150) : portFill);
        p.drawEllipse((inPort(n)), PR, PR);
    }

    // Output (right), and one per row
    p.setPen(QPen(portBorder, 1.5));
    p.setBrush(connecting && connectFrom == n.id && connectRow == 0 ? cs.accent : portFill);
    p.drawEllipse((outPort(n)), PR, PR);
    for (int k = 1; k <= n.rows.size(); ++k) {
        p.setBrush(connecting && connectFrom == n.id && connectRow == k ? cs.accent : portFill);
        p.drawEllipse((rowPort(n, k)), PR * 0.75, PR * 0.75);
    }
    // top-down: the rows' ports are not beside their rows, so each is numbered
    if (vertical && !n.rows.isEmpty()) {
        QFont f = p.font();
        f.setPixelSize(8);
        p.setFont(f);
        p.setPen(portBorder);
        for (int k = 1; k <= n.rows.size(); ++k) {
            const QPointF at = rowPort(n, k);
            p.drawText(QRectF(at.x() - 8, at.y() - PR - 11, 16, 10), Qt::AlignCenter, QString::number(k));
        }
    }

    // Root badge — small "ROOT" pill in the top-right corner of the
    // header stripe, drawn in the orchestrator accent on a dark backing.
    if (isRoot) {
        QFont badgeFont = p.font();
        badgeFont.setPointSizeF(6.5);
        badgeFont.setWeight(QFont::Bold);
        QFontMetricsF bfm(badgeFont);
        const QString badgeText = QStringLiteral("★ ROOT");
        const qreal bw = bfm.horizontalAdvance(badgeText) + 10.0;
        const qreal bh = bfm.height() + 2.0;
        const QRectF bRect(r.right() - bw - 6.0, r.top() + 4.0, bw, bh);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 140));
        p.drawRoundedRect(bRect, 4.0, 4.0);
        p.setPen(cs.accent.lighter(120));
        p.setFont(badgeFont);
        p.drawText(bRect, Qt::AlignCenter, badgeText);
    }

    // Disabled overlay — never applied to the root node, which is always
    // active (it's the orchestrator itself).
    if (!n.enabled && !isRoot) {
        p.setBrush(QColor(0, 0, 0, 100));
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(r, CR, CR);
    }

    // a step of the node is running: a bright outline that breathes
    if (nodeRunning(n)) {
        QColor c = tc(QColor(0x4a, 0x9e, 0xff));
        c.setAlpha(runPulse ? 255 : 150);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(c, runPulse ? 3.5 : 2.5));
        p.drawRoundedRect(nodeRect(n).adjusted(-3, -3, 3, 3), CR + 3, CR + 3);
        QColor halo = c; halo.setAlpha(runPulse ? 70 : 35);
        p.setPen(QPen(halo, 7.0));
        p.drawRoundedRect(nodeRect(n).adjusted(-6, -6, 6, 6), CR + 6, CR + 6);
    }
    drawRunMarks(p, n);
}

// ── Run state ───────────────────────────────────────────────────────────────

namespace {
struct RunMark { const char* status; int rank; QColor colour; const char* glyph; };
// rank: which status a round shows when its steps differ (the highest)
const RunMark kRunMarks[] = {
    { "failed",      11, QColor(0xef, 0x44, 0x44), "✕" },
    { "missing",     10, QColor(0xef, 0x44, 0x44), "?" },
    { "running",      9, QColor(0x4a, 0x9e, 0xff), "▶" },
    { "waiting",      8, QColor(0xfb, 0xbf, 0x24), "‖" },
    { "interrupted",  7, QColor(0xfb, 0x92, 0x3c), "!" },
    { "changed",      6, QColor(0xfb, 0x92, 0x3c), "Δ" },
    { "stale",        5, QColor(0xfb, 0x92, 0x3c), "~" },
    { "blocked",      4, QColor(0xb4, 0x53, 0x53), "⊘" },
    { "released",     3, QColor(0xa3, 0xe6, 0x35), "›" },
    { "pending",      2, QColor(0x64, 0x74, 0x8b), "·" },
    { "done",         1, QColor(0x4a, 0xde, 0x80), "✓" },
};
const RunMark* runMark(const QString& status)
{
    for (const RunMark& m : kRunMarks)
        if (status == QLatin1String(m.status)) return &m;
    return nullptr;
}
}  // namespace

QString PipelineCanvas::foldStatus(const QVector<PipelineStepState>& steps, int round)
{
    const RunMark* top = nullptr;
    for (const PipelineStepState& st : steps) {
        if (st.round != round) continue;
        const RunMark* m = runMark(st.status);
        if (m && (!top || m->rank > top->rank)) top = m;
    }
    return top ? QString::fromLatin1(top->status) : QString();
}

bool PipelineCanvas::nodeRunning(const PipelineNode& n) const
{
    const auto it = runState.constFind(n.id);
    if (it == runState.constEnd()) return false;
    for (const PipelineStepState& st : *it)
        if (st.status == QLatin1String("running")) return true;
    return false;
}

bool PipelineCanvas::anyRunning() const
{
    if (!nodes) return false;
    for (const PipelineNode& n : *nodes) if (nodeRunning(n)) return true;
    return false;
}

void PipelineCanvas::drawRunMarks(QPainter& p, const PipelineNode& n)
{
    const auto it = runState.constFind(n.id);
    if (it == runState.constEnd() || it->isEmpty()) return;
    QVector<int> rounds;
    for (const PipelineStepState& st : *it)
        if (!rounds.contains(st.round)) rounds << st.round;
    // one pill per round, right-aligned on the node's bottom line: the colour
    // and a glyph (not the colour alone), the round's number when in a loop
    QFont f = p.font();
    f.setPointSizeF(6.5);
    f.setWeight(QFont::Bold);
    p.setFont(f);
    const qreal ph = 12.0, gap = 3.0;
    qreal x = n.pos.x() + NW - 10.0;
    const qreal y = n.pos.y() + NH - ph - 3.0;
    for (int i = rounds.size() - 1; i >= 0; --i) {
        const RunMark* m = runMark(foldStatus(*it, rounds[i]));
        if (!m) continue;
        const QString text = (rounds[i] > 0 ? QString::number(rounds[i]) + QLatin1Char(' ') : QString())
                             + QString::fromUtf8(m->glyph);
        const qreal pw = QFontMetricsF(f).horizontalAdvance(text) + 8.0;
        const QRectF pill(x - pw, y, pw, ph);
        const QColor c = tc(m->colour);
        QColor fill = c; fill.setAlpha(m->rank == 2 ? 30 : 60);
        p.setPen(QPen(c, 1.0));
        p.setBrush(fill);
        p.drawRoundedRect(pill, 4.0, 4.0);
        p.setPen(pipelineDark() ? c.lighter(125) : c.darker(140));
        p.drawText(pill, Qt::AlignCenter, text);
        x -= pw + gap;
    }
    // the node a run is in, or waits at, stands out at any zoom
    for (const PipelineStepState& st : *it)
        if (st.status == QLatin1String("running") || st.status == QLatin1String("waiting")) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(tc(runMark(st.status)->colour), 2.5));
            p.drawRoundedRect(nodeRect(n).adjusted(-3, -3, 3, 3), CR + 2, CR + 2);
            break;
        }
}

bool PipelineCanvas::event(QEvent* ev)
{
    if (ev->type() == QEvent::ToolTip && nodes) {
        auto* he = static_cast<QHelpEvent*>(ev);
        const PipelineNode* n = nodeAt(s2w(QPointF(he->pos())));
        QStringList lines;
        if (n) {
            const NdmScriptDef* def = ndmScriptDef(n->type);
            lines << QStringLiteral("%1  (%2, %3)").arg(def ? def->label : n->type, n->id, n->type);
            for (const PipelineStepState& st : runState.value(n->id)) {
                QString line = QStringLiteral("%1   %2").arg(st.key, st.status);
                if (!st.base.isEmpty()) line += tr("   on %1").arg(st.base);
                if (!st.time.isEmpty() && st.status != QLatin1String("pending"))
                    line += QStringLiteral("   ") + st.time.left(16).replace(QLatin1Char('T'), QLatin1Char(' '));
                if (!st.note.isEmpty()) line += QStringLiteral("\n      ") + st.note;
                lines << line;
            }
        }
        if (lines.isEmpty()) { QToolTip::hideText(); ev->ignore(); }
        else QToolTip::showText(he->globalPos(), lines.join(QLatin1Char('\n')), this);
        return true;
    }
    return QWidget::event(ev);
}

void PipelineCanvas::drawPending(QPainter& p)
{
    if (!connecting || connectFrom.isEmpty() || !nodes) return;
    for (const PipelineNode& n : *nodes) {
        if (n.id != connectFrom) continue;
        const QPointF p1 = (rowPort(n, connectRow));
        p.setPen(QPen(tc(QColor(0x4a, 0x9e, 0xff, 180)), 2, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawPath(edgePath(p1, s2w(connectCursor)));
        break;
    }
}

void PipelineCanvas::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.fillRect(rect(), tc(QColor(0x0d, 0x13, 0x1f)));

    drawGrid(p);

    if (!nodes || !edges) return;

    // Hint when empty (screen coordinates)
    if (nodes->isEmpty()) {
        p.setPen(tc(QColor(0x2a, 0x38, 0x50)));
        QFont f = p.font();
        f.setPointSizeF(10);
        p.setFont(f);
        p.drawText(rect(), Qt::AlignCenter,
                   tr("Drag scripts from the palette\nor load a preset pipeline."));
        return;
    }

    // Everything below is drawn in world coordinates.
    p.translate(pan);
    p.scale(zoom, zoom);

    // Loop frames (behind everything)
    drawLoops(p);

    // Edges (behind nodes)
    for (const PipelineEdge& e : *edges) {
        const QString key = e.from + QChar(0x2192) + e.to;
        drawEdge(p, e, key == selEdgeKey);
    }

    drawPending(p);

    // Nodes
    for (const PipelineNode& n : *nodes)
        drawNode(p, n);
}

// ── Mouse events ─────────────────────────────────────────────────────────────

void PipelineCanvas::mousePressEvent(QMouseEvent* ev)
{
    if (!nodes) return;
    setFocus();
    const QPointF world = s2w(ev->position());

    if (ev->button() == Qt::MiddleButton ||
        (ev->button() == Qt::RightButton)) {
        panActive = true;
        panStart  = ev->position() - pan;
        setCursor(Qt::ClosedHandCursor);
        return;
    }

    if (ev->button() == Qt::LeftButton) {
        // Check output ports first
        for (PipelineNode& n : *nodes) {
            const int port = hitOutPort(n, world);
            if (port >= 0) {
                connecting   = true;
                connectFrom  = n.id;
                connectRow   = port;
                connectCursor = ev->position();
                selNodeId.clear();
                selEdgeKey.clear();
                emit selectionCleared();
                update();
                return;
            }
        }
        // Check input ports (ignore — only drag from output)
        // Check node bodies
        PipelineNode* hit = nodeAt(world);
        if (hit) {
            selNodeId  = hit->id;
            selEdgeKey.clear();
            dragId     = hit->id;
            dragOffset = world - hit->pos;
            dragStartPos = hit->pos;
            emit nodeSelected(hit->id);
            update();
            return;
        }
        // Check edges
        const QString ekey = edgeAt(world);
        if (!ekey.isEmpty()) {
            selEdgeKey = ekey;
            selNodeId.clear();
            emit selectionCleared();
            update();
            return;
        }
        // Deselect
        selNodeId.clear();
        selEdgeKey.clear();
        panActive = true;
        panStart  = ev->position() - pan;
        setCursor(Qt::ClosedHandCursor);
        emit selectionCleared();
        update();
    }
}

void PipelineCanvas::mouseMoveEvent(QMouseEvent* ev)
{
    if (panActive) {
        pan = ev->position() - panStart;
        fitPending = false;
        update();
        return;
    }
    if (!dragId.isEmpty() && nodes) {
        const QPointF world = s2w(ev->position());
        for (PipelineNode& n : *nodes) {
            if (n.id == dragId) {
                n.pos = world - dragOffset;
                n.pos.setX(qMax(0.0, n.pos.x()));
                n.pos.setY(qMax(0.0, n.pos.y()));
                if (snap) n.pos = snapped(n.pos);
                update();
                return;
            }
        }
    }
    if (connecting) {
        connectCursor = ev->position();
        update();
    }
}

void PipelineCanvas::mouseReleaseEvent(QMouseEvent* ev)
{
    setCursor(Qt::ArrowCursor);
    panActive = false;

    if (!dragId.isEmpty()) {
        // A click that selects a node is not an edit; only a real move is.
        bool moved = false;
        if (nodes) {
            for (const PipelineNode& n : *nodes)
                if (n.id == dragId) { moved = (n.pos != dragStartPos); break; }
        }
        dragId.clear();
        if (moved) emit layoutModified();      // the pipeline is the same, its drawing is not
        return;
    }

    if (connecting && ev->button() == Qt::LeftButton && nodes && edges) {
        const QPointF world = s2w(ev->position());
        for (PipelineNode& n : *nodes) {
            if (n.id != connectFrom && hitIn(n, world)) {
                // ndm_start is the entry node — it must have indegree 0
                // so the topological sort always emits it first.  Reject
                // any attempt to connect *into* it.
                if (n.type == kRootType) {
                    emit edgeRejected(tr("ndm_start is the pipeline root; it cannot "
                                         "have an incoming edge."));
                    break;
                }
                // Prevent duplicate edges
                bool dup = false;
                for (const PipelineEdge& e : *edges)
                    if (e.from == connectFrom && e.to == n.id) { dup = true; break; }
                if (dup) break;
                // A cycle has no run order: the GUI topo sort would append
                // its nodes at the end while ndm_start's would skip them
                // (and everything after them) altogether.
                if (wouldCreateCycle(connectFrom, n.id)) {
                    emit edgeRejected(tr("Edge refused: %1 already leads to the node you "
                                         "dragged from, so this edge would close a cycle.")
                                      .arg(n.type));
                    break;
                }
                if (!mayEdit()) break;
                edges->append({ connectFrom, n.id, connectRow });
                emit edgeAdded(connectFrom, n.id);
                emit graphModified();
                break;
            }
        }
        connecting  = false;
        connectFrom.clear();
        connectRow  = 0;
        update();
    }
}

void PipelineCanvas::keyPressEvent(QKeyEvent* ev)
{
    if (ev->key() == Qt::Key_Delete || ev->key() == Qt::Key_Backspace)
        deleteSelected();
    else if (ev->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        QWidget::keyPressEvent(ev);         // shortcuts: not swallowed
    else if (ev->key() == Qt::Key_Plus || ev->key() == Qt::Key_Equal)
        zoomBy(1.25);
    else if (ev->key() == Qt::Key_Minus)
        zoomBy(0.8);
    else if (ev->key() == Qt::Key_0)
        setZoom(1.0, QPointF(width() / 2.0, height() / 2.0));
    else if (ev->key() == Qt::Key_F)
        fitToGraph();
    else
        QWidget::keyPressEvent(ev);         // Tab, shortcuts: not swallowed
}

// ── View: zoom and fit ───────────────────────────────────────────────────────

QRectF PipelineCanvas::graphRect() const
{
    QRectF r;
    if (nodes)
        for (const PipelineNode& n : *nodes)
            r = r.isNull() ? nodeRect(n) : r.united(nodeRect(n));
    if (loops)
        for (const PipelineLoop& l : *loops) {
            const QRectF lr = loopRect(l);
            if (!lr.isNull()) r = r.isNull() ? lr : r.united(lr);
        }
    return r;
}

void PipelineCanvas::setZoom(double z, const QPointF& anchor)
{
    z = qBound(ZOOM_MIN, z, ZOOM_MAX);
    if (qFuzzyCompare(z, zoom)) return;
    const QPointF world = s2w(anchor);
    zoom = z;
    pan  = anchor - world * zoom;           // the anchored point stays put
    fitPending = false;
    update();
    emit zoomChanged(zoom);
}

void PipelineCanvas::zoomBy(double factor)
{
    setZoom(zoom * factor, QPointF(width() / 2.0, height() / 2.0));
}

void PipelineCanvas::fitToGraph()
{
    // The fit holds until the view is panned or zoomed by hand: it is redone
    // at every resize, so a page that is laid out after its file was loaded
    // (or a window that is resized) still shows the whole graph.
    fitPending = true;
    if (width() < 120 || height() < 120) return;      // not laid out yet
    const QRectF g = graphRect();
    const double margin = 30.0;
    double z = 1.0;
    if (!g.isNull() && width() > 2 * margin && height() > 2 * margin)
        z = qMin(1.0, qMin((width()  - 2 * margin) / g.width(),
                           (height() - 2 * margin) / g.height()));
    z = qBound(ZOOM_MIN, z, ZOOM_MAX);
    const bool changed = !qFuzzyCompare(z, zoom);
    zoom = z;
    if (g.isNull()) {
        pan = QPointF(40, 40);
    } else {
        // Centred when it leaves room; never with its top-left corner cut.
        const double px = qMax(margin, (width()  - g.width()  * zoom) / 2.0);
        const double py = qMax(margin, (height() - g.height() * zoom) / 2.0);
        pan = QPointF(px, py) - g.topLeft() * zoom;
    }
    update();
    if (changed) emit zoomChanged(zoom);
}

void PipelineCanvas::resizeEvent(QResizeEvent* ev)
{
    QWidget::resizeEvent(ev);
    if (fitPending) fitToGraph();
}

void PipelineCanvas::showEvent(QShowEvent* ev)
{
    QWidget::showEvent(ev);
    if (fitPending) fitToGraph();
}

void PipelineCanvas::wheelEvent(QWheelEvent* ev)
{
    // Ctrl+wheel zooms about the cursor; the wheel pans vertically, and
    // horizontally with Shift (or with a horizontal wheel / touchpad).
    // (a touchpad may report pixels only: 120 "angle" units stand for one notch)
    QPoint d = ev->angleDelta();
    if (d.isNull()) d = ev->pixelDelta() * 2;
    if (d.isNull()) { ev->ignore(); return; }
    if (ev->modifiers() & Qt::ControlModifier) {
        const int steps = d.y() != 0 ? d.y() : d.x();
        setZoom(zoom * std::pow(1.15, steps / 120.0), ev->position());
        ev->accept();
        return;
    }
    QPointF move(d.x() / 120.0 * 60.0, d.y() / 120.0 * 60.0);
    // Qt already swaps the axes for Alt; do the same for Shift.
    if ((ev->modifiers() & Qt::ShiftModifier) && d.x() == 0)
        move = QPointF(move.y(), 0);
    pan += move;
    fitPending = false;
    update();
    ev->accept();
}

// ── Drag-and-drop from palette ────────────────────────────────────────────────

void PipelineCanvas::dragEnterEvent(QDragEnterEvent* ev)
{
    if (ev->mimeData()->hasText())
        ev->acceptProposedAction();
}

void PipelineCanvas::dropEvent(QDropEvent* ev)
{
    if (!nodes || !ev->mimeData()->hasText()) return;
    const QString type = ev->mimeData()->text();
    if (!ndmScriptDef(type)) return;
    if (!mayEdit()) { ev->ignore(); return; }

    // Refuse to add a second ndm_start.  The root is auto-inserted by
    // setPrograms / loadPreset; the palette entry for it should be
    // hidden, but if the drop happens anyway (legacy palette, manual
    // mime payload, etc.) we silently ignore it.
    if (type == kRootType && rootIndexIn(*nodes) >= 0) {
        ev->ignore();
        return;
    }

    const NdmScriptDef* def = ndmScriptDef(type);
    const QPointF world = s2w(ev->position());

    PipelineNode n;
    n.id      = newId();
    n.type    = type;
    n.pos     = QPointF(qMax(0.0, world.x() - NW / 2.0),
                         qMax(0.0, world.y() - NH / 2.0));
    if (snap) n.pos = snapped(n.pos);
    n.enabled = true;
    if (def)
        for (const NdmParamDef& p : def->params)
            n.params.append({ p.name, p.defaultValue });

    nodes->append(n);
    selNodeId  = n.id;
    selEdgeKey.clear();
    emit nodeSelected(n.id);
    emit graphModified();
    ev->acceptProposedAction();
    update();
}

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
    setSheet(toolbar, "background:#0d1117;border-bottom:1px solid #1e2736;");
    auto* tbox = new QHBoxLayout(toolbar);
    tbox->setContentsMargins(8, 0, 8, 0);
    tbox->setSpacing(8);

    auto* presetLabel = new QLabel(tr("Preset:"));
    setSheet(presetLabel, "color:#6b7280;font-size:11px;");

    presetCombo = new QComboBox;
    presetCombo->setFixedWidth(220);
    setSheet(presetCombo,
        "QComboBox{background:#131e2d;border:1px solid #2a3650;"
        "color:#8899aa;padding:2px 6px;font-size:11px;border-radius:3px;}"
        "QComboBox::drop-down{border:none;}"
        "QComboBox QAbstractItemView{background:#131e2d;color:#8899aa;border:1px solid #2a3650;}");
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
    connect(presetCombo, QOverload<int>::of(&QComboBox::activated),
            this, &PipelineDesignerPage::onPresetChanged);

    auto* clearBtn = new QPushButton(tr("Clear"));
    clearBtn->setFixedWidth(60);
    setSheet(clearBtn,
        "QPushButton{background:#1e0a0a;border:1px solid #5c1a1a;color:#ef4444;"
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
            "QPushButton{background:#1c2333;border:1px solid #2a3650;color:#cbd5e1;"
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
    connect(graph.history(), &QUndoStack::indexChanged, this, [this]() { refreshHistoryButtons(); });
    connect(&graph, &PipelineGraph::restored, this, [this](int kind) { onGraphRestored(kind); });

    tbox->addWidget(presetLabel);
    tbox->addWidget(presetCombo);
    tbox->addWidget(undoBtn);
    tbox->addWidget(redoBtn);
    tbox->addWidget(clearBtn);

    // View: fit the graph, and the zoom (a click on it = 100 %).
    const char* viewStyle =
        "QPushButton{background:#131e2d;border:1px solid #2a3650;color:#8899aa;"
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
        + QStringLiteral("QPushButton:checked{background:#143060;border-color:#4a9eff;color:#7bc8ff;}"));
    tbox->addWidget(verticalBtn);
    snapBtn = new QPushButton(tr("Snap"));
    snapBtn->setObjectName(QStringLiteral("pipelineSnap"));
    snapBtn->setCheckable(true);
    snapBtn->setToolTip(tr("Snap to grid: a node that is dragged or dropped lands on the grid\n"
                           "(every half square).  Nodes that are not moved stay where they are."));
    setSheet(snapBtn, QString::fromLatin1(viewStyle)
        + QStringLiteral("QPushButton:checked{background:#143060;border-color:#4a9eff;color:#7bc8ff;}"));
    tbox->addWidget(snapBtn);
    tbox->addWidget(fitBtn);
    tbox->addWidget(zoomBtn);

    // The hint gives way first when the window is narrow.
    auto* helpLabel = new QLabel(
        tr("Drag from the palette · connect output→input ports · click an edge to "
           "select · Delete removes · drag the background or wheel to pan · "
           "Ctrl+wheel zooms"));
    setSheet(helpLabel, "color:#4a6080;font-size:10px;");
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
        "QPushButton{background:#102a18;border:1px solid #2dd4bf;color:#2dd4bf;"
        "font-size:11px;padding:3px 10px;border-radius:3px;}"
        "QPushButton:hover{background:#163d20;}");
    connect(saveBtn, &QPushButton::clicked,
            this, &PipelineDesignerPage::savePipelineRequested);
    tbox->addWidget(saveBtn);

    auto* saveAsBtn = new QPushButton(tr("Save As…"));
    saveAsBtn->setToolTip(tr("Save pipeline under a custom name (Ctrl+Alt+Shift+P)"));
    setSheet(saveAsBtn,
        "QPushButton{background:#102a18;border:1px solid #2dd4bf;color:#2dd4bf;"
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
    runBtn->setToolTip(tr("Save the pipeline and run it (ndm_start).  What it prints is shown in the console\n"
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
        "QPushButton{background:#0d2240;border:1px solid #4a9eff;color:#4a9eff;"
        "font-size:11px;font-weight:bold;padding:4px 10px;border-radius:3px;}"
        "QPushButton:hover{background:#143060;}"
        "QPushButton:disabled{background:#0a0f18;border-color:#2a3650;color:#2a3650;}");
    connect(applyBtn, &QPushButton::clicked, this, &PipelineDesignerPage::onApply);
    tbox->addWidget(applyBtn);

    vbox->addWidget(toolbar);

    // Notice bar: load failures and warnings, refused edges.  Hidden until
    // showNotice() has something to say.
    // ── Stage line: where the run of this pipeline is, and how to go on ──────
    stageBar = new QWidget;
    stageBar->setObjectName(QStringLiteral("pipelineStageBar"));
    setSheet(stageBar, "QWidget#pipelineStageBar{background:#0f1826;border-bottom:1px solid #1e2736;}");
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
    setSheet(goOnLabel, "color:#6b7c93;font-size:10px;font-family:monospace;background:transparent;");
    stageText2->addWidget(stageLabel);
    stageText2->addWidget(goOnLabel);
    sbox->addLayout(stageText2, 1);
    stageReleaseBtn = new QPushButton(tr("Release gate"));
    stageReleaseBtn->setObjectName(QStringLiteral("pipelineStageRelease"));
    stageReleaseBtn->setToolTip(tr("Curation is done: let the next ndm_start run go past this gate"));
    setSheet(stageReleaseBtn,
        "QPushButton{background:#2a1d05;border:1px solid #fbbf24;color:#fbbf24;"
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
        "QPushButton{background:#131e2d;border:1px solid #2a3650;color:#8899aa;"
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
    setSheet(splitter, "QSplitter::handle{background:#1e2736;}");

    // ── Palette ───────────────────────────────────────────────────────────
    buildPalette();
    auto* palWrapper = new QWidget;
    palWrapper->setFixedWidth(210);
    setSheet(palWrapper, "background:#0d1117;border-right:1px solid #1e2736;");
    auto* palVbox = new QVBoxLayout(palWrapper);
    palVbox->setContentsMargins(0, 0, 0, 0);
    palVbox->setSpacing(0);
    auto* palHeader = new QLabel(tr("  Script Palette"));
    setSheet(palHeader,
        "background:#0d1117;color:#4a5568;font-size:10px;font-weight:bold;"
        "letter-spacing:2px;padding:8px 0 6px;border-bottom:1px solid #1e2736;");
    palVbox->addWidget(palHeader);
    palVbox->addWidget(palette);
    splitter->addWidget(palWrapper);

    // ── Canvas ────────────────────────────────────────────────────────────
    canvas = new PipelineCanvas;
    canvas->bind(&nodes, &edges, &loops);
    connect(canvas, &PipelineCanvas::nodeSelected,   this, &PipelineDesignerPage::onNodeSelected);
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
    buildInspector();
    splitter->addWidget(inspScroll);

    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setSizes({ 210, 600, 260 });

    // ── Console: what the run prints (the log file, followed) ────────────
    auto* consoleBox = new QWidget;
    auto* cbox = new QVBoxLayout(consoleBox);
    cbox->setContentsMargins(0, 0, 0, 0);
    cbox->setSpacing(0);
    consoleTitle = new QLabel;
    consoleTitle->setObjectName(QStringLiteral("pipelineConsoleTitle"));
    setSheet(consoleTitle, "background:#0f1826;color:#4a6080;font-size:9px;letter-spacing:1px;"
                           "padding:3px 10px;border-top:1px solid #1e2736;");
    console = new QPlainTextEdit;
    console->setObjectName(QStringLiteral("pipelineConsole"));
    console->setReadOnly(true);
    console->setTabChangesFocus(true);
    console->setMaximumBlockCount(20000);
    console->setLineWrapMode(QPlainTextEdit::NoWrap);
    console->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setSheet(console, "QPlainTextEdit{background:#080c12;color:#9fb3cc;border:none;font-size:11px;}");
    cbox->addWidget(consoleTitle);
    cbox->addWidget(console, 1);

    auto* vsplit = new QSplitter(Qt::Vertical);
    vsplit->setObjectName(QStringLiteral("pipelineConsoleSplit"));
    vsplit->setHandleWidth(3);
    vsplit->addWidget(splitter);
    vsplit->addWidget(consoleBox);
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

void PipelineDesignerPage::buildPalette()
{
    palette = new QTreeWidget;
    palette->setHeaderHidden(true);
    palette->setRootIsDecorated(true);
    palette->setIndentation(12);
    palette->setDragEnabled(true);
    palette->setDragDropMode(QAbstractItemView::DragOnly);
    setSheet(palette,
        "QTreeWidget{background:#0d1117;border:none;outline:none;}"
        "QTreeWidget::item{padding:4px 6px;}"
        "QTreeWidget::item:selected{background:#141c2a;color:#e2e8f0;}"
        "QTreeWidget::item:hover{background:#101624;}");
    palette->setIconSize(QSize(8, 8));

    // One collapsible branch per purpose, in the built-in table's order
    // (plugincategory.h); a category without a style is shown, not dropped.
    // The orchestrator root is never placed from the palette.
    QMap<QString, QVector<const NdmScriptDef*>> bycat;
    QStringList present;
    for (const NdmScriptDef& d : ndmScriptDefs()) {
        if (d.type == kRootType) continue;
        const QString cat = plugincategory::normalize(d.category);
        bycat[cat].append(&d);
        present << cat;
    }

    for (const QString& cat : plugincategory::order(ndmCategoryOrder(), present)) {
        const CategoryStyle cs = catStyle(cat);

        auto* branch = new QTreeWidgetItem(palette, QStringList(ndmCategoryLabel(cat).toUpper()));
        branch->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);   // not draggable
        QFont sepFont = branch->font(0);
        sepFont.setPointSizeF(8.0);
        sepFont.setWeight(QFont::Bold);
        branch->setFont(0, sepFont);

        for (const NdmScriptDef* def : bycat[cat]) {
            auto* item = new QTreeWidgetItem(branch, QStringList(def->label));
            item->setData(0, Qt::UserRole, def->type);
            item->setToolTip(0, def->brief);
            QFont f = item->font(0);
            f.setPointSizeF(8.5);
            item->setFont(0, f);
        }
        branch->setExpanded(true);
    }
    colourPalette();

    // Double-click adds to the canvas at a default position; so does Enter
    // (a widget shortcut, so a style that activates on a single click does
    // not add a node every time an entry is pressed to drag it).
    connect(palette, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* item, int) { onPaletteActivated(item); });
    for (const int key : { int(Qt::Key_Return), int(Qt::Key_Enter) }) {
        auto* enter = new QShortcut(QKeySequence(key), palette);
        enter->setContext(Qt::WidgetShortcut);
        connect(enter, &QShortcut::activated, this, [this]() {
            QTreeWidgetItem* item = palette->currentItem();
            if (!item) return;
            if (item->childCount() > 0) item->setExpanded(!item->isExpanded());
            else onPaletteActivated(item);
        });
    }

    // Custom drag: write program type as text mime data
    connect(palette, &QTreeWidget::itemPressed, this, [this](QTreeWidgetItem* item, int) {
        const QString type = item->data(0, Qt::UserRole).toString();
        if (type.isEmpty()) return;
        auto* drag = new QDrag(palette);
        auto* mime = new QMimeData;
        mime->setText(type);
        drag->setMimeData(mime);
        // Small drag pixmap
        QPixmap px(120, 28);
        px.fill(tc(QColor(0x13, 0x1e, 0x2d)));
        QPainter pp(&px);
        pp.setRenderHint(QPainter::Antialiasing);
        pp.setPen(tc(QColor(0x4a, 0x9e, 0xff)));
        pp.setFont(palette->font());
        pp.drawText(QRect(6, 4, 108, 20), Qt::AlignLeft | Qt::AlignVCenter, item->text(0));
        drag->setPixmap(px);
        drag->setHotSpot(QPoint(60, 14));
        drag->exec(Qt::CopyAction);
    });
}

// ── The run: stage line and marks ───────────────────────────────────────────

namespace {
QString findPipelineTool()
{
    // run with python3, so the file need not be executable (as ndm_start finds it)
    QString tool = QStandardPaths::findExecutable(QStringLiteral("ndm_pipeline.py"));
    for (const QString& dir : qEnvironmentVariable("PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
        if (!tool.isEmpty()) break;
        const QFileInfo fi(QDir(dir).filePath(QStringLiteral("ndm_pipeline.py")));
        if (fi.isFile()) tool = fi.absoluteFilePath();
    }
    return tool;
}
}  // namespace

PipelineDesignerPage::~PipelineDesignerPage()
{
    // A status question still running: its process is a child of this page,
    // and a child is destroyed after this destructor has run.  Killed there it
    // reports "finished" to the handlers below, which would then work on a page
    // that is gone (a crash on closing a session, or on quitting, while
    // `ndm status` runs).  So it is told to stop reporting, and stopped, here.
    if (statusProc) {
        statusProc->disconnect(this);
        statusProc->kill();
        statusProc->waitForFinished(1000);
        statusProc = nullptr;
    }
}

void PipelineDesignerPage::refreshRunStatus(bool wait)
{
    // <session>.ndm.<name>.pipeline, beside the parameter file or in the
    // session directory: `ndm status` finds the run from either
    static const QRegularExpression nameRe(QStringLiteral("^(.+)\\.ndm\\.([^.]+)\\.pipeline$"));
    const QFileInfo fi(currentFile);
    const QRegularExpressionMatch m = nameRe.match(fi.fileName());
    const QString tool = currentFile.isEmpty() || !m.hasMatch() ? QString() : findPipelineTool();
    if (tool.isEmpty()) { applyRunStatus(QByteArray()); return; }     // nothing to ask about
    // With the graph edited the marks would be those of another plan (and
    // onGraphModified has said so in the stage line), but whether a run is
    // going is still asked: applyRunStatus takes only that from the answer.
    if (statusProc) {                      // one question at a time; the newest wins
        statusProc->disconnect(this);
        statusProc->kill();
        statusProc->waitForFinished(1000);
        statusProc->deleteLater();
        statusProc = nullptr;
    }
    auto* proc = new QProcess(this);
    // asked from where ndm_start is typed, so "Go on" reads as it is typed
    // there: beside the parameter file, also for a pipeline file kept in the
    // session directory (rat01/rat01.ndm.default.pipeline)
    QDir home = fi.absoluteDir();
    if (home.dirName() == m.captured(1)) {
        QDir up = home;
        if (up.cdUp() && (up.exists(m.captured(1) + QStringLiteral(".yaml")) || up.exists(m.captured(1) + QStringLiteral(".yml"))))
            home = up;
    }
    proc->setWorkingDirectory(home.absolutePath());
    const QStringList args{ tool, QStringLiteral("status"), QStringLiteral("--json"),
                            QStringLiteral("--pipeline"), m.captured(2), m.captured(1) };
    if (wait) {
        proc->start(QStringLiteral("python3"), args);
        const bool ok = proc->waitForFinished(15000) && proc->exitStatus() == QProcess::NormalExit && proc->exitCode() == 0;
        applyRunStatus(ok ? proc->readAllStandardOutput() : QByteArray());
        proc->deleteLater();
        return;
    }
    statusProc = proc;
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, proc](int code, QProcess::ExitStatus how) {
        if (proc != statusProc) return;
        statusProc = nullptr;
        applyRunStatus(how == QProcess::NormalExit && code == 0 ? proc->readAllStandardOutput() : QByteArray());
        proc->deleteLater();
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError) {
        if (proc != statusProc) return;
        statusProc = nullptr;
        applyRunStatus(QByteArray());
        proc->deleteLater();
    });
    proc->start(QStringLiteral("python3"), args);
}

void PipelineDesignerPage::applyRunStatus(const QByteArray& json)
{
    const QJsonArray sessions = QJsonDocument::fromJson(json).array();
    lockPid = 0;
    if (!sessions.isEmpty()) {
        // the ndm_start that holds the run lock here: what Stop ends, when the run is not this window's
        const QJsonObject lock = sessions.first().toObject().value(QStringLiteral("lock")).toObject();
        if (lock.value(QStringLiteral("state")).toString() == QLatin1String("alive"))
            lockPid = lock.value(QStringLiteral("pid")).toString().toLongLong();
    }
    if (graph.planUnsaved()) {
        // The graph on screen is not the file the run was made from: no marks
        // (the stage line says so).  A run that began meanwhile still locks.
        if (!sessions.isEmpty()) {
            const QJsonObject stage = sessions.first().toObject().value(QStringLiteral("stage")).toObject();
            stageState = stage.value(QStringLiteral("state")).toString();
            stageDone  = stage.value(QStringLiteral("done")).toInt();
        }
        applyLockState();
        refreshRunButton();
        return;
    }
    runState.clear();
    stageState.clear();
    stageDone = 0;
    stageText.clear();
    stageGateNode.clear();
    QString goOn;
    if (!sessions.isEmpty()) {
        const QJsonObject o = sessions.first().toObject();
        for (const QJsonValue& v : o.value(QStringLiteral("steps")).toArray()) {
            const QJsonObject st = v.toObject();
            PipelineStepState ps;
            ps.key    = st.value(QStringLiteral("key")).toString();
            ps.round  = st.value(QStringLiteral("round")).toInt();
            ps.status = st.value(QStringLiteral("status")).toString();
            ps.time   = st.value(QStringLiteral("time")).toString();
            ps.base   = st.value(QStringLiteral("base_name")).toString();
            ps.note   = st.value(QStringLiteral("note")).toString();
            runState[st.value(QStringLiteral("node")).toString()].append(ps);
        }
        const QJsonObject text = o.value(QStringLiteral("text")).toObject();
        const QJsonObject stage = o.value(QStringLiteral("stage")).toObject();
        stageState = stage.value(QStringLiteral("state")).toString();
        stageDone  = stage.value(QStringLiteral("done")).toInt();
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
        watchRunFiles(o.value(QStringLiteral("directory")).toString(),
                      o.value(QStringLiteral("session")).toString() + QStringLiteral(".ndm.")
                      + o.value(QStringLiteral("pipeline")).toString());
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

void PipelineDesignerPage::watchRunFiles(const QString& directory, const QString& stem)
{
    // Ask again when the run's files change: the state (a step began or
    // ended), the gates (arrived, released), or their directory (the files
    // appear with the first run).  Changes come in bursts: wait for a pause.
    if (!runWatcher) {
        runWatcher = new QFileSystemWatcher(this);
        runRefreshTimer = new QTimer(this);
        runRefreshTimer->setSingleShot(true);
        runRefreshTimer->setInterval(400);
        connect(runRefreshTimer, &QTimer::timeout, this, [this]() { refreshRunStatus(); });
        // not restarted while it runs: a step that writes files without a
        // pause must not hold the display back until it is over
        auto soon = [this]() { if (!runRefreshTimer->isActive()) runRefreshTimer->start(); };
        connect(runWatcher, &QFileSystemWatcher::fileChanged, this, soon);
        connect(runWatcher, &QFileSystemWatcher::directoryChanged, this, soon);
    }
    QStringList want{ directory };
    for (const char* ext : { ".state", ".gates" }) {
        const QString f = QDir(directory).filePath(stem + QLatin1String(ext));
        if (QFileInfo::exists(f)) want << f;
    }
    const QStringList have = runWatcher->files() + runWatcher->directories();
    for (const QString& f : have) if (!want.contains(f)) runWatcher->removePath(f);
    for (const QString& f : want) if (!have.contains(f) && QFileInfo::exists(f)) runWatcher->addPath(f);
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

void PipelineDesignerPage::colourPalette()
{
    for (int i = 0; i < palette->topLevelItemCount(); ++i) {
        QTreeWidgetItem* branch = palette->topLevelItem(i);
        CategoryStyle cs = catStyle(QStringLiteral("output"));
        for (int k = 0; k < branch->childCount(); ++k) {
            QTreeWidgetItem* item = branch->child(k);
            const NdmScriptDef* def = ndmScriptDef(item->data(0, Qt::UserRole).toString());
            if (def) cs = catStyle(plugincategory::normalize(def->category));
            item->setForeground(0, tc(QColor(0xaa, 0xbb, 0xcc)));
            QPixmap dot(8, 8);
            dot.fill(Qt::transparent);
            QPainter dotP(&dot);
            dotP.setRenderHint(QPainter::Antialiasing);
            dotP.setBrush(cs.accent);
            dotP.setPen(Qt::NoPen);
            dotP.drawEllipse(QRectF(0.5, 0.5, 7, 7));
            item->setIcon(0, QIcon(dot));
        }
        branch->setForeground(0, cs.accent);
    }
}

void PipelineDesignerPage::restyle()
{
    // every widget styled through setSheet() takes its sheet for the theme now
    if (property(kDarkSheet).isValid()) setStyleSheet(themedSheet(property(kDarkSheet).toString()));
    for (QWidget* w : findChildren<QWidget*>())
        if (w->property(kDarkSheet).isValid())
            w->setStyleSheet(themedSheet(w->property(kDarkSheet).toString()));
    colourPalette();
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

void PipelineDesignerPage::buildInspector()
{
    inspScroll = new QScrollArea;
    inspScroll->setFixedWidth(265);
    inspScroll->setFrameShape(QFrame::NoFrame);
    inspScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    inspScroll->setWidgetResizable(true);
    setSheet(inspScroll,
        "QScrollArea{background:#0d1117;border-left:1px solid #1e2736;}"
        "QScrollBar:vertical{background:#0d1117;width:6px;border:none;}"
        "QScrollBar::handle:vertical{background:#2a3650;border-radius:3px;}"
        "QScrollBar::add-line,QScrollBar::sub-line{height:0;}");

    inspWidget = new QWidget;
    setSheet(inspWidget, "background:#0d1117;");
    inspScroll->setWidget(inspWidget);

    auto* ivbox = new QVBoxLayout(inspWidget);
    ivbox->setContentsMargins(12, 12, 12, 20);
    ivbox->setSpacing(8);

    // Header
    auto* hdrLabel = new QLabel(tr("INSPECTOR"));
    setSheet(hdrLabel,
        "color:#4a5568;font-size:10px;font-weight:bold;letter-spacing:3px;"
        "padding-bottom:4px;border-bottom:1px solid #1e2736;");
    ivbox->addWidget(hdrLabel);

    inspTitle = new QLabel(tr("Select a node to inspect"));
    inspTitle->setWordWrap(true);
    setSheet(inspTitle, "color:#6b7280;font-size:11px;padding:8px 0;");
    ivbox->addWidget(inspTitle);

    inspEnabled = new QCheckBox(tr("Enabled"));
    inspEnabled->setVisible(false);
    setSheet(inspEnabled,
        "QCheckBox{color:#a0b0c0;font-size:11px;spacing:6px;}"
        "QCheckBox::indicator{width:14px;height:14px;"
        "border:1px solid #2a3650;border-radius:3px;background:#0a0f18;}"
        "QCheckBox::indicator:checked{background:#4a9eff;border-color:#4a9eff;}");
    connect(inspEnabled, &QCheckBox::toggled, this, &PipelineDesignerPage::onEnabledToggled);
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
            "QPushButton{color:#6b7c93;font-size:9px;font-weight:bold;letter-spacing:2px;"
            "padding:6px 0 4px;border:none;border-top:1px solid #1e2736;text-align:left;"
            "background:transparent;}"
            "QPushButton:checked,QPushButton:pressed{background:transparent;border:none;border-top:1px solid #1e2736;}"
            "QPushButton:hover{color:#a0b4cc;}"
            "QPushButton:focus{color:#7bc8ff;}");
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
    const QString hintStyle = "color:#4a6080;font-size:9px;";
    const QString fieldStyle =
        "QLineEdit,QPlainTextEdit{background:#0a0f18;border:1px solid #1e2736;color:#8fa8c8;"
        "padding:3px 6px;font-size:11px;font-family:monospace;border-radius:3px;}"
        "QLineEdit:focus,QPlainTextEdit:focus{border-color:#4a9eff;}";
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
        connect(e, &QLineEdit::editingFinished, this, &PipelineDesignerPage::onFlowEdited);
    // QPlainTextEdit has no editingFinished: its text is taken when the
    // focus leaves it (eventFilter), not on every keystroke, so a row being
    // retyped does not move the edges of the row it replaces.
    rowsEdit->installEventFilter(this);
    loopTableEdit->installEventFilter(this);
    releaseBtn = new QPushButton(tr("Release gate"));
    releaseBtn->setToolTip(tr("Let the next ndm_start run go past this gate "
                              "(ndm_gate --release for each of its waiting keys)"));
    setSheet(releaseBtn,
        "QPushButton{background:#0d2240;border:1px solid #4a9eff;color:#4a9eff;"
        "font-size:11px;padding:4px 10px;border-radius:3px;}"
        "QPushButton:hover{background:#143060;}");
    connect(releaseBtn, &QPushButton::clicked, this, [this]() {
        if (!inspectedId.isEmpty()) emit releaseGateRequested(inspectedId);
    });
    flowOuter->addWidget(releaseBtn);            // outside the sections: never folded away
    ivbox->addWidget(inspFlowArea);
    ivbox->addStretch();
}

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

void PipelineDesignerPage::populateFlow(const PipelineNode& n)
{
    const bool isRoot = (n.type == kRootType);
    inspFlowArea->setVisible(!isRoot);
    if (isRoot) return;
    const PipelineLoop* lp = nullptr;
    for (const PipelineLoop& l : loops)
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

void PipelineDesignerPage::onFlowEdited()
{
    if (inspectedId.isEmpty()) return;
    PipelineNode* node = nullptr;
    for (PipelineNode& n : nodes)
        if (n.id == inspectedId) { node = &n; break; }
    if (!node || node->type == kRootType) return;
    if (!mayEdit()) { populateFlow(*node); return; }
    bool changed = false;

    const auto rows = rowsFromText(rowsEdit->toPlainText());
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
    const QString roundsText = roundsEdit->text().trimmed();
    const bool roundsOk = roundsRe.match(roundsText).hasMatch();
    markField(roundsEdit, roundsOk);
    if (!roundsOk)
        showNotice(tr("Rounds of %1: '%2' is not a list of rounds (e.g. 2 or 1,3); not taken.")
                       .arg(node->id, roundsText), true, 8000);
    else if (roundsText != node->rounds) { node->rounds = roundsText; changed = true; }
    if (baseEdit->text().trimmed() != node->base)     { node->base = baseEdit->text().trimmed(); changed = true; }

    const QString loopId = loopEdit->text().trimmed();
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
        const int r = loopRoundsEdit->text().trimmed().toInt(&ok);
        markField(loopRoundsEdit, ok && r >= 1);
        if (!(ok && r >= 1))
            showNotice(tr("Loop %1: rounds '%2' is not a whole number of at least 1; not taken.")
                           .arg(cur->id, loopRoundsEdit->text().trimmed()), true, 8000);
        else if (r != cur->rounds) { cur->rounds = r; changed = true; }
        const auto table = tableFromText(loopTableEdit->toPlainText());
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

bool PipelineDesignerPage::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::FocusOut && (watched == rowsEdit || watched == loopTableEdit))
        onFlowEdited();
    return QWidget::eventFilter(watched, event);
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

void PipelineDesignerPage::onParamEdited()
{
    if (inspectedId.isEmpty()) return;
    // editingFinished also fires on a plain focus change: only a value
    // that actually changed is an edit.
    QVector<QPair<QString, QString>> edits;
    for (const PipelineNode& n : std::as_const(nodes)) {
        if (n.id != inspectedId) continue;
        for (int i = 0; i < paramEdits.size() && i < n.params.size(); ++i)
            if (n.params[i].second != paramEdits[i]->text())
                edits.append({ n.params[i].first, paramEdits[i]->text() });
        break;
    }
    if (edits.isEmpty()) return;
    if (askingEdit) return;                // the field lost focus to the question itself
    if (!mayEdit()) { revertInspector(); return; }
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
        ? "background:#2d1010;color:#fca5a5;border-bottom:1px solid #5c1a1a;"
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
    const QStringList types = data_.toStringList();
    if (types.isEmpty()) return;
    QVector<QString> tv(types.begin(), types.end());
    fileHeader.clear();
    if (canvas) canvas->loadPreset(tv);
    if (canvas) canvas->fitToGraph();
    presetCombo->setCurrentIndex(0); // reset combo after loading
}

void PipelineDesignerPage::onPaletteActivated(QTreeWidgetItem* item)
{
    if (!item) return;
    const QString type = item->data(0, Qt::UserRole).toString();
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

void PipelineDesignerPage::populateInspector(const QString& id)
{
    inspectedId = id;
    PipelineNode* node = nullptr;
    for (PipelineNode& n : nodes)
        if (n.id == id) { node = &n; break; }
    if (!node) { clearInspector(); return; }

    const NdmScriptDef* def = ndmScriptDef(node->type);
    const CategoryStyle cs  = catStyle(def ? def->category : "output");

    inspTitle->setText(themedSheet(
        QStringLiteral("<span style='color:%1;font-weight:bold;font-size:12px;'>%2</span>"
                       "<br/><span style='color:#4a6080;font-size:9px;'>%3</span>"
                       "%4"))
        .arg(cs.accent.name())
        .arg(def ? def->label : node->type)
        .arg(node->type)
        .arg(def && !def->brief.isEmpty() ?
             QStringLiteral("<br/><span style='color:#334455;font-size:9px;'>%1</span>").arg(def->brief) :
             QString()));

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

    const QString editStyle =
        "QLineEdit{background:#0a0f18;border:1px solid #1e2736;color:#8fa8c8;"
        "padding:3px 6px;font-size:11px;font-family:monospace;border-radius:3px;}"
        "QLineEdit:focus{border-color:#4a9eff;}";
    const QString lblStyle = "color:#4a6080;font-size:9px;letter-spacing:1px;";

    // What the loop table sets for this node, per round ("<id>.<param>").
    QVector<QPair<QString, QStringList>> perRound;
    for (const PipelineLoop& l : loops) {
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
                "QComboBox{background:#0a0f18;border:1px solid #1e2736;color:#8fa8c8;"
                "padding:3px 6px;font-size:11px;border-radius:3px;}"
                "QComboBox:focus{border-color:#4a9eff;}"
                "QComboBox QAbstractItemView{background:#0d1117;color:#94a3b8;"
                "selection-background-color:#1e3a5f;}");
            inspProfile->addItem(tr("custom"), QString());
            for (const NdmParamProfile* p : std::as_const(offered)) {
                inspProfile->addItem(p->name, p->name);
                inspProfile->setItemData(inspProfile->count() - 1, p->about, Qt::ToolTipRole);
            }
            connect(inspProfile, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
                if (inspProfile) applyProfile(inspProfile->itemData(index).toString());
            });
            inspForm->addRow(lbl, inspProfile);
        }
    }

    for (const auto& pv : node->params) {
        auto* lbl = new QLabel(pv.first.toUpper());
        setSheet(lbl, lblStyle);
        auto* ed = new QLineEdit(pv.second);
        setSheet(ed, editStyle);
        ed->setCursorPosition(0);           // a long value shows its start, not its end
        // Hover help: the parameter's section of its plugin's help (the text
        // the Plugins page shows, from the session template), then what the
        // inspector knows about it here.
        QString tip = paramHelpText(node->type, pv.first);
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
        QAction* take = nullptr;
        if (ndmParamLink(node->type, pv.first)) {
            take = ed->addAction(style()->standardIcon(QStyle::SP_ArrowBack), QLineEdit::TrailingPosition);
            take->setObjectName(QStringLiteral("takeUpstream_") + pv.first);
            const QString name = pv.first;
            connect(take, &QAction::triggered, this, [this, name]() {
                // what is being typed is entered first; then the fields can
                // show the node again
                for (QLineEdit* field : std::as_const(paramEdits)) field->clearFocus();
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
            });
        }
        paramLabels.append(lbl);
        linkActions.append(take);
        connect(ed, &QLineEdit::editingFinished, this, &PipelineDesignerPage::onParamEdited);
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
        auto* ed = new QLineEdit(roundValues(t.second));
        ed->setObjectName(QStringLiteral("loopTableParam"));
        ed->setReadOnly(true);
        setSheet(ed,
            "QLineEdit{background:#0d1117;border:1px dashed #2a3650;color:#94a3b8;"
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
    setSheet(inspHiddenNote, "color:#4a6080;font-size:10px;font-style:italic;padding:4px 0;");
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

// ── Parameters that follow an earlier step ──────────────────────────────────
// tools/parameter_links.yaml says which; tools/parameter_links.py resolves a
// link the same way in Python (test_parameter_links.py compares them).

const QVector<NdmParamLink>& ndmParamLinks()
{
    static const QVector<NdmParamLink> s_links = {
#include "parameterlinks.inc"
    };
    return s_links;
}

// ── Editing while the pipeline runs, or after part of it ran ────────────────

bool PipelineDesignerPage::runLocked() const
{
    // a run started here that is still going, or one that `ndm status` reports
    // (started in a terminal).  A run paused at a gate has ended: not locked.
    return runGoing() || stageState == QLatin1String("running");
}

bool PipelineDesignerPage::otherRunGoing() const
{
#ifdef Q_OS_UNIX
    return !runGoing() && lockPid > 0 && ::kill(pid_t(lockPid), 0) == 0;
#else
    return false;
#endif
}

bool PipelineDesignerPage::partlyRun() const
{
    if (runLocked()) return false;
    return stageDone > 0 || stageState == QLatin1String("paused") || stageState == QLatin1String("released")
        || stageState == QLatin1String("failed") || stageState == QLatin1String("stopped")
        || stageState.startsWith(QLatin1String("finished"));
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
                      .arg(stageText.isEmpty() ? stageState : stageText),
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

void PipelineDesignerPage::revertInspector()
{
    // the fields and the switch show the node again, as it is
    for (const PipelineNode& n : std::as_const(nodes)) {
        if (n.id != inspectedId) continue;
        for (int i = 0; i < paramEdits.size() && i < n.params.size(); ++i)
            if (paramEdits[i]->text() != n.params[i].second) {
                paramEdits[i]->setText(n.params[i].second);
                paramEdits[i]->setCursorPosition(0);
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

void PipelineDesignerPage::applyLockState()
{
    // While the pipeline runs, what would edit it is greyed: the inspector,
    // the palette, the presets and Clear.  The canvas stays, for moving nodes.
    const bool locked = runLocked();
    for (QWidget* w : { static_cast<QWidget*>(inspParamArea), static_cast<QWidget*>(inspFlowArea),
                        static_cast<QWidget*>(inspEnabled), static_cast<QWidget*>(palette),
                        static_cast<QWidget*>(presetCombo), static_cast<QWidget*>(clearBtnPtr) })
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
    undoBtn->setToolTip(h->canUndo() ? tr("Undo: %1  (Ctrl+Z)").arg(h->undoText()) : tr("Nothing to undo"));
    redoBtn->setToolTip(h->canRedo() ? tr("Redo: %1  (Ctrl+Shift+Z)").arg(h->redoText()) : tr("Nothing to redo"));
}

// ── Running the pipeline from the tab ───────────────────────────────────────
// Run Pipeline starts `ndm_start <session>` as a process of its own, where it
// would be typed, with what it prints appended to <session>.ndm.<name>.log
// beside the pipeline file.  The console follows that file.  The run does not
// belong to ndmanager: closing the window does not end it, and the log holds
// every run.

bool PipelineDesignerPage::runPlace(QString* dir, QString* stem, QString* name, QString* error) const
{
    static const QRegularExpression nameRe(QStringLiteral("^(.+)\\.ndm\\.([^.]+)\\.pipeline$"));
    const QFileInfo fi(currentFile);
    const QRegularExpressionMatch m = nameRe.match(fi.fileName());
    if (currentFile.isEmpty() || !m.hasMatch()) {
        if (error) *error = currentFile.isEmpty()
            ? tr("The pipeline has no file yet: save it first (the session needs a file too).")
            : tr("%1 is not named <session>.ndm.<name>.pipeline, so ndm_start would not find it: save it "
                 "with Save.").arg(fi.fileName());
        return false;
    }
    if (stem) *stem = m.captured(1);
    if (name) *name = m.captured(2);
    // where the session's parameter file is: beside the pipeline file, or --
    // a pipeline file kept in the session directory -- one level up
    QDir here = fi.absoluteDir();
    auto has = [&m](const QDir& d) {
        return d.exists(m.captured(1) + QStringLiteral(".yaml")) || d.exists(m.captured(1) + QStringLiteral(".yml"));
    };
    QDir up = here;
    if (!has(here) && up.cdUp() && has(up)) here = up;
    if (!has(here)) {
        if (error) *error = tr("No %1.yaml beside %2: the session's parameter file must be saved there.")
                                .arg(m.captured(1), fi.fileName());
        return false;
    }
    if (dir) *dir = here.absolutePath();
    return true;
}

QString PipelineDesignerPage::runLogFile() const
{
    QString stem, name;
    if (!runPlace(nullptr, &stem, &name, nullptr)) return QString();
    return QFileInfo(currentFile).absolutePath() + QLatin1Char('/') + stem + QStringLiteral(".ndm.") + name
           + QStringLiteral(".log");
}

QStringList PipelineDesignerPage::runningNodes() const
{
    QStringList ids;
    if (canvas)
        for (const PipelineNode& n : nodes) if (canvas->nodeRunning(n)) ids << n.id;
    return ids;
}

QString PipelineDesignerPage::consoleText() const
{
    return console ? console->toPlainText() : QString();
}

bool PipelineDesignerPage::runGoing() const
{
#ifdef Q_OS_UNIX
    return runPid > 0 && ::kill(pid_t(runPid), 0) == 0;
#else
    return false;
#endif
}

bool PipelineDesignerPage::startRun(QString* error)
{
    auto fail = [error](const QString& why) { if (error) *error = why; return false; };
#ifndef Q_OS_UNIX
    return fail(tr("Running the pipeline from ndmanager needs a Unix system; type ndm_start in a terminal."));
#else
    if (runGoing()) return fail(tr("The run started here is still going."));
    QString dir, stem, name, why;
    if (!runPlace(&dir, &stem, &name, &why)) return fail(why);
    if (graph.unsaved()) return fail(tr("The pipeline has changes that are not saved: save it first."));
    const QString tool = QStandardPaths::findExecutable(QStringLiteral("ndm_start"));
    if (tool.isEmpty()) return fail(tr("ndm_start was not found on PATH (it is installed with the ndmanager plugins)."));
    const QString log = runLogFile();

    // The run, with a line before and after it; the colour codes ndm_start
    // prints are taken out (the filter), so the log reads in any editor.  A
    // stop (TERM to this shell) is passed on to ndm_start, which ends its step
    // and releases the run lock; the shell waits for it and for the filter,
    // then writes the last line.
    static const char script[] =
        "shopt -s extglob\n"
        "{\n"
        "  printf '==== %s  ndm_start %s  (pipeline %s) ====\\n' \"$(date '+%Y-%m-%d %H:%M:%S')\" \"$1\" \"$3\"\n"
        "  tmp=$(mktemp -d) && mkfifo \"$tmp/out\" || exit 1\n"
        "  ( trap '' TERM INT HUP\n"
        "    while IFS= read -r line || [ -n \"$line\" ]; do printf '%s\\n' \"${line//$'\\e'\\[*([0-9;])m/}\"; done < \"$tmp/out\" ) &\n"
        "  filter=$!\n"
        "  \"$4\" \"$1\" > \"$tmp/out\" 2>&1 </dev/null &\n"
        "  run=$!\n"
        "  trap 'kill -TERM \"$run\" 2>/dev/null' TERM INT\n"
        "  rc=0\n"
        "  while kill -0 \"$run\" 2>/dev/null; do wait \"$run\"; rc=$?; done\n"
        "  wait \"$filter\"\n"
        "  rm -rf \"$tmp\"\n"
        "  case $rc in 0) how=' (done)';; 12) how=' (paused at a gate, not a failure)';; 130|143) how=' (stopped)';; *) how=' (failed)';; esac\n"
        "  printf '==== %s  ended: exit %s%s ====\\n\\n' \"$(date '+%Y-%m-%d %H:%M:%S')\" \"$rc\" \"$how\"\n"
        "} >> \"$2\" 2>&1\n";
    QProcess process;
    process.setProgram(QStringLiteral("bash"));
    process.setArguments({ QStringLiteral("-c"), QString::fromLatin1(script), QStringLiteral("ndmanager-run"),
                           stem, log, name, tool });
    process.setWorkingDirectory(dir);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (name == QLatin1String("default")) env.remove(QStringLiteral("NDM_PIPELINE"));
    else env.insert(QStringLiteral("NDM_PIPELINE"), name);
    process.setProcessEnvironment(env);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    qint64 pid = 0;
    if (!process.startDetached(&pid) || pid <= 0) return fail(tr("The run could not be started (bash)."));
    runPid = pid;
    wasGoing = true;
    refreshRunButton();
    return true;
#endif
}

void PipelineDesignerPage::stopRun()
{
#ifdef Q_OS_UNIX
    // to the shell around ndm_start, which passes it on (startRun's script);
    // a run that is not this window's: to its ndm_start, which ends its step
    // and releases the lock the same way
    if (runGoing()) ::kill(pid_t(runPid), SIGTERM);
    else if (otherRunGoing()) {
        ::kill(pid_t(lockPid), SIGTERM);
        QTimer::singleShot(1500, this, [this]() { refreshRunStatus(); });
    }
#endif
}

void PipelineDesignerPage::tailLog()
{
    if (!console) return;
    const QString log = runLogFile();
    if (log != shownLog) {
        // another pipeline file: its log, from near its end
        shownLog = log;
        console->clear();
        logOffset = 0;
        const qint64 size = QFileInfo(log).size();
        if (!log.isEmpty() && size > 200000) {
            QFile f(log);
            if (f.open(QIODevice::ReadOnly) && f.seek(size - 200000)) {
                f.readLine();                               // to a line's start
                logOffset = f.pos();
                console->appendPlainText(tr("[... the log's earlier part is in the file ...]"));
            }
        }
        consoleTitle->setText(log.isEmpty() ? tr("CONSOLE")
                                            : tr("CONSOLE  ·  %1").arg(QDir::toNativeSeparators(log)));
    }
    if (log.isEmpty()) return;
    QFile f(log);
    if (!f.open(QIODevice::ReadOnly)) return;
    if (f.size() < logOffset) { console->clear(); logOffset = 0; }      // made anew
    if (f.size() == logOffset || !f.seek(logOffset)) return;
    QByteArray chunk = f.readAll();
    // whole lines only while the run writes (a line, or a character, may be half there)
    const int lastBreak = chunk.lastIndexOf('\n');
    if (lastBreak < 0) return;
    chunk.truncate(lastBreak + 1);
    logOffset += chunk.size();
    QString text = QString::fromUtf8(chunk);
    text.chop(1);
    console->appendPlainText(text);
}

void PipelineDesignerPage::refreshRunButton()
{
    if (!runBtn) return;
    const bool going = runGoing() || otherRunGoing();
    runBtn->setText(going ? tr("■  Stop the run") : tr("▶  Run Pipeline"));
    setSheet(runBtn, going
        ? "QPushButton{background:#3a1010;border:1px solid #ef4444;color:#fca5a5;"
          "font-size:11px;font-weight:bold;padding:4px 10px;border-radius:3px;}"
          "QPushButton:hover{background:#4a1515;}"
        : "QPushButton{background:#0d2240;border:1px solid #4a9eff;color:#7bc8ff;"
          "font-size:11px;font-weight:bold;padding:4px 10px;border-radius:3px;}"
          "QPushButton:hover{background:#143060;}");
}

void PipelineDesignerPage::onRunTick()
{
    tailLog();
    const bool going = runGoing();
    ++runTicks;
    if (wasGoing && !going) {
        // it ended: how, from the log's last line; the marks as they are now
        wasGoing = false;
        runPid = 0;
        static const QRegularExpression ended(QStringLiteral("ended: exit (\\d+)[^=\\n]* ===="));
        QRegularExpressionMatch last;
        auto it = ended.globalMatch(consoleText());
        while (it.hasNext()) last = it.next();
        const int code = last.hasMatch() ? last.captured(1).toInt() : -1;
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
    if (runGoing() || otherRunGoing()) {
        if (QMessageBox::question(this, tr("Stop the run"),
                tr("Stop the run?\n\nThe step that is running is ended; what it was writing is incomplete. "
                   "The steps done stay done, and Run Pipeline goes on from there."),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
            stopRun();
        return;
    }
    // what is on screen is what runs: saved first
    if (graph.unsaved() || currentFile.isEmpty()) emit savePipelineRequested();
    // ... of the pipeline.  The session file (channel groups, sampling rate,
    // the plugins' pages) is read by the run as it was last saved.
    if (sessionModified && sessionModified()
        && QMessageBox::question(this, tr("Run Pipeline"),
               tr("The session file has changes that are not saved (made on the other pages).\n\n"
                  "The run reads the file as it was last saved: those changes are not in it. "
                  "Save the session first (Ctrl+S) to run with them.\n\nRun with the saved file?"),
               QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    QString why;
    if (!startRun(&why)) { showNotice(why, true, 0); return; }
    showNotice(tr("Running: %1").arg(QFileInfo(currentFile).fileName()), false, 6000);
    tailLog();
}

// ── Hover help of a parameter ───────────────────────────────────────────────

QString PipelineDesignerPage::paramHelpText(const QString& type, const QString& name)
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

void PipelineDesignerPage::setParamTip(QWidget* field, QWidget* label, const QString& text)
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

// ── Profiles: named sets of values (tools/parameter_profiles.yaml) ──────────

const QVector<NdmParamProfile>& ndmParamProfiles()
{
    static const QVector<NdmParamProfile> s_profiles = {
#include "parameterprofiles.inc"
    };
    return s_profiles;
}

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
    for (QLineEdit* field : std::as_const(paramEdits)) field->clearFocus();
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

void PipelineDesignerPage::refreshProfile()
{
    if (!inspProfile) return;
    QString current;
    for (const PipelineNode& n : nodes) if (n.id == inspectedId) current = profileOf(n);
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

const NdmParamLink* ndmParamLink(const QString& type, const QString& param)
{
    for (const NdmParamLink& l : ndmParamLinks())
        if (l.type == type && l.param == param) return &l;
    return nullptr;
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
        for (auto& pv : n.params)
            if (pv.first == name) pv.second = value;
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
        const int index = inspProfile ? inspProfile->findData(at[1]) : -1;
        if (index < 1) return fail(tr("%1: no such profile for this node").arg(op));
        inspProfile->setCurrentIndex(index);
        emit inspProfile->activated(index);
        return true;
    } else if (op.startsWith(QLatin1String("type:")) || op.startsWith(QLatin1String("take:"))
               || op.startsWith(QLatin1String("inspect:")) || op.startsWith(QLatin1String("help:"))) {
        // through the inspector: a value typed into a node's field and
        // entered, the arrow of a field, or what the rows show
        const QString rest = op.mid(op.indexOf(QLatin1Char(':')) + 1);
        const int dot = rest.indexOf(QLatin1Char('.')), eq = rest.indexOf(QLatin1Char('='));
        const QString id = dot < 0 ? rest : rest.left(dot);
        const QString name = dot < 0 ? QString() : rest.mid(dot + 1, eq < 0 ? -1 : eq - dot - 1);
        if (!has(id) || !canvas) return fail(tr("%1: no such node").arg(op));
        if (inspectedId != id) { canvas->selectNode(id); populateInspector(id); }
        int row = -1;
        for (const PipelineNode& n : nodes)
            if (n.id == id)
                for (int i = 0; i < n.params.size() && i < paramEdits.size(); ++i)
                    if (n.params[i].first == name) row = i;
        if (op.startsWith(QLatin1String("help:"))) {
            // the hover help of the parameter's field, as text
            if (row < 0) return fail(tr("%1: no such parameter").arg(op));
            if (error) *error += QStringLiteral("help: ") + paramEdits[row]->property("tipText").toString()
                                     .replace(QLatin1Char('\n'), QStringLiteral("\nhelp: ")) + QLatin1Char('\n');
            return true;
        }
        if (op.startsWith(QLatin1String("inspect:"))) {
            if (inspProfile && error)
                *error += QStringLiteral("profile: %1 %2\n").arg(id, inspProfile->currentText());
            for (const PipelineNode& n : nodes)
                if (n.id == id)
                    for (int i = 0; i < n.params.size() && i < linkActions.size(); ++i)
                        if (linkActions[i] && error)
                            *error += QStringLiteral("row: %1 %2 | %3 | arrow %4 | %5\n")
                                .arg(id, paramLabels[i]->text(), paramEdits[i]->text(),
                                     linkActions[i]->isVisible() ? QStringLiteral("shown") : QStringLiteral("hidden"),
                                     paramLabels[i]->property("linkTip").toString());
            return true;
        }
        if (row < 0) return fail(tr("%1: no such parameter").arg(op));
        const QString before = noticeLabel ? noticeLabel->text() : QString();
        if (op.startsWith(QLatin1String("type:"))) {
            if (eq < 0) return fail(tr("%1: type:<node>.<parameter>=<value>").arg(op));
            paramEdits[row]->setText(rest.mid(eq + 1));
            emit paramEdits[row]->editingFinished();
        } else {
            if (!linkActions[row] || !linkActions[row]->isVisible()) return fail(tr("%1: no arrow in this field").arg(op));
            linkActions[row]->trigger();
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

void PipelineDesignerPage::refreshLinkMarks()
{
    const PipelineNode* node = nullptr;
    for (const PipelineNode& n : nodes)
        if (n.id == inspectedId) { node = &n; break; }
    if (!node) return;
    refreshProfile();
    auto label = [this](const QStringList& ids) {
        QStringList names;
        for (const QString& id : ids)
            for (const PipelineNode& n : nodes)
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
        if (!ed->hasFocus() && ed->text() != node->params[i].second) {
            ed->setText(node->params[i].second);
            ed->setCursorPosition(0);
        }
        if (!linkActions[i]) continue;
        const NdmLinkState st = linkState(node->id, node->params[i].first);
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

void PipelineDesignerPage::updateParamApplicability()
{
    const PipelineNode* node = nullptr;
    for (const PipelineNode& n : nodes)
        if (n.id == inspectedId) { node = &n; break; }
    if (!node || !inspHiddenNote) return;
    const NdmScriptDef* def = ndmScriptDef(node->type);
    // the values as they stand in the fields (a value being typed counts)
    auto value = [this, node](const QString& name) {
        for (int i = 0; i < node->params.size() && i < paramEdits.size(); ++i)
            if (node->params[i].first == name) return paramEdits[i]->text();
        return QString();
    };
    const QString editStyle =
        "QLineEdit{background:#0a0f18;border:1px solid #1e2736;color:#8fa8c8;"
        "padding:3px 6px;font-size:11px;font-family:monospace;border-radius:3px;}"
        "QLineEdit:focus{border-color:#4a9eff;}";
    const QString dimStyle =
        "QLineEdit{background:#0a0f18;border:1px dotted #1e2736;color:#44536a;"
        "padding:3px 6px;font-size:11px;font-family:monospace;border-radius:3px;}"
        "QLineEdit:focus{border-color:#4a9eff;}";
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
            setSheet(paramEdits[i], applies ? editStyle : dimStyle);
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

void PipelineDesignerPage::clearInspector()
{
    inspTitle->setText(tr("Select a node"));
    setSheet(inspTitle, "color:#6b7280;font-size:11px;padding:8px 0;");
    inspEnabled->setVisible(false);
    inspParamArea->setVisible(false);
    if (inspFlowArea) inspFlowArea->setVisible(false);
    while (inspForm->rowCount() > 0) inspForm->removeRow(0);
    paramEdits.clear();
    paramLabels.clear();
    linkActions.clear();
    inspProfile = nullptr;             // deleted with the form's rows
}

void PipelineDesignerPage::refreshApplyState()
{
    applyBtn->setEnabled(!nodes.isEmpty());
    setSheet(applyBtn, applyPending && !nodes.isEmpty() ?
        "QPushButton{background:#143060;border:1px solid #4a9eff;color:#7bc8ff;"
        "font-size:11px;font-weight:bold;padding:4px 10px;border-radius:3px;}"
        "QPushButton:hover{background:#1a3a70;}" :
        "QPushButton{background:#0d2240;border:1px solid #4a9eff;color:#4a9eff;"
        "font-size:11px;font-weight:bold;padding:4px 10px;border-radius:3px;}"
        "QPushButton:hover{background:#143060;}"
        "QPushButton:disabled{background:#0a0f18;border-color:#2a3650;color:#2a3650;}");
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

bool PipelineDesignerPage::readPipelineFile(const QString& path, QString* error)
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
    resetGraph();
    applyPending = false;
    refreshApplyState();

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
