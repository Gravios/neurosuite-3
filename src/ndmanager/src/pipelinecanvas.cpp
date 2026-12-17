/***************************************************************************
 * pipelinecanvas.cpp
 *
 * See pipelinecanvas.h
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "pipelinecanvas.h"
#include "parametercatalog.h"
#include "plugincategory.h"
#include "pipelinetheme.h"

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
    roundBadges.clear();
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
        // The head: the title left, the round badges right ("all", "r1", "r2" ...).  A
        // badge's click shows that round's values in the inspector, to read and edit.
        // Too many rounds for the frame's width: the title gets short, then the badges
        // become "all ‹ r5/8 ›" (the arrows step through the rounds).
        const int shown = loopRound(l.id);
        QFontMetricsF fm(f);
        const double room = r.width() - 20;
        const QString title = l.rounds == 1 ? tr("⟳ loop %1 · 1 round").arg(l.id) : tr("⟳ loop %1 · %2 rounds").arg(l.id).arg(l.rounds);
        const QString shortTitle = QStringLiteral("⟳ %1").arg(l.id);
        struct B { QString label; int round; bool on; };
        QVector<B> all;
        for (int k = 0; k <= l.rounds; ++k)
            all.append({ k == 0 ? tr("all") : QStringLiteral("r%1").arg(k), k, k == shown });
        const auto widthOf = [&](const QVector<B>& bs) {
            double w = 0;
            for (const B& b : bs) w += fm.horizontalAdvance(b.label) + 14;
            return w;
        };
        QVector<B> badges = all;
        QString head = title;
        if (fm.horizontalAdvance(title) + 8 + widthOf(all) > room) {
            head = shortTitle;
            if (fm.horizontalAdvance(shortTitle) + 8 + widthOf(all) > room) {
                const int prev = shown <= 1 ? l.rounds : shown - 1;
                const int next = shown >= l.rounds ? 1 : shown + 1;
                badges = { { tr("all"), 0, shown == 0 }, { QStringLiteral("‹"), prev, false },
                           { shown > 0 ? QStringLiteral("r%1/%2").arg(shown).arg(l.rounds)
                                       : QStringLiteral("·/%1").arg(l.rounds), shown, shown > 0 },
                           { QStringLiteral("›"), next, false } };
            }
        }
        p.setPen(tc(QColor(0xcb, 0xd5, 0xe1)));
        p.drawText(QRectF(r.x() + 10, r.y() + 3, r.width() - 20, 14), Qt::AlignLeft | Qt::AlignVCenter, head);
        double x = r.right() - 10;
        for (int i = int(badges.size()) - 1; i >= 0; --i) {
            const B& bd = badges[i];
            const double w = fm.horizontalAdvance(bd.label) + 10;
            x -= w;
            const QRectF b(x, r.y() + 3, w, 13);
            p.setPen(QPen(tc(bd.on ? QColor(0x4a, 0x9e, 0xff) : QColor(0x4a, 0x55, 0x68)), 1));
            p.setBrush(bd.on ? tc(QColor(0x14, 0x30, 0x60)) : tc(QColor(0x13, 0x1e, 0x2d)));
            p.drawRoundedRect(b, 6, 6);
            p.setPen(tc(bd.on ? QColor(0xe2, 0xe8, 0xf0) : QColor(0x94, 0xa3, 0xb8)));
            p.drawText(b, Qt::AlignCenter, bd.label);
            // the middle badge of the short form, clicked: every round again
            roundBadges.append({ b, l.id, bd.round });
            x -= 4;
        }
    }
}

int PipelineCanvas::loopRound(const QString& loopId) const
{
    // a round the loop does not have (any more) is no round shown
    const int r = shownRound.value(loopId, 0);
    if (r <= 0 || !loops) return 0;
    for (const PipelineLoop& l : std::as_const(*loops))
        if (l.id == loopId) return r <= l.rounds ? r : 0;
    return 0;
}

bool PipelineCanvas::pruneRounds()
{
    bool pruned = false;
    for (auto it = shownRound.begin(); it != shownRound.end();) {
        if (loopRound(it.key()) == 0) { it = shownRound.erase(it); pruned = true; }
        else ++it;
    }
    if (pruned) update();
    return pruned;
}

void PipelineCanvas::setLoopRound(const QString& loopId, int round)
{
    if (round < 0) return;
    if (shownRound.value(loopId, 0) == round) return;
    if (round == 0) shownRound.remove(loopId);
    else shownRound.insert(loopId, round);
    update();
    emit loopRoundChanged(loopId, round);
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
    { "failed",      13, QColor(0xef, 0x44, 0x44), "✕" },
    { "missing",     12, QColor(0xef, 0x44, 0x44), "?" },
    { "running",     11, QColor(0x4a, 0x9e, 0xff), "▶" },
    { "waiting",     10, QColor(0xfb, 0xbf, 0x24), "‖" },
    { "partial",      8, QColor(0xfb, 0x92, 0x3c), "◐" },   // partly done (exit 13): the next run retries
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
        // the node's help: what the plugin does, what its parameters as set make it do, and where its
        // steps stand
        QString html;
        if (n) {
            const NdmScriptDef* def = ndmScriptDef(n->type);
            auto esc = [](const QString& s) { return s.toHtmlEscaped(); };
            html += QStringLiteral("<b>%1</b>&nbsp;&nbsp;<span style='color:gray'>%2, %3</span>")
                        .arg(esc(def ? def->label : n->type), esc(n->id), esc(n->type));
            const QString about = ndmProgramAbout(n->type);
            if (!about.isEmpty()) html += QStringLiteral("<p>%1</p>").arg(esc(about));
            else if (def && !def->brief.isEmpty()) html += QStringLiteral("<p>%1</p>").arg(esc(def->brief));
            auto value = [n](const QString& name) {
                for (const auto& pv : n->params) if (pv.first == name) return pv.second;
                return QString();
            };
            const QVector<NdmModeLine> modes = ndmModeLines(n->type, value);
            if (!modes.isEmpty()) {
                html += QStringLiteral("<p>");
                for (const NdmModeLine& m : modes)
                    html += QStringLiteral("<b>%1</b> = %2%3: %4<br>")
                                .arg(esc(m.param), esc(m.value), m.isDefault ? tr(" (default)") : QString(), esc(m.what));
                html += QStringLiteral("</p>");
            }
            const QVector<PipelineStepState> steps = runState.value(n->id);
            if (!steps.isEmpty()) {
                html += QStringLiteral("<p>");
                for (const PipelineStepState& st : steps) {
                    QString line = QStringLiteral("%1&nbsp;&nbsp;&nbsp;%2").arg(esc(st.key), esc(st.status));
                    if (!st.base.isEmpty()) line += tr("&nbsp;&nbsp;&nbsp;on %1").arg(esc(st.base));
                    if (!st.time.isEmpty() && st.status != QLatin1String("pending"))
                        line += QStringLiteral("&nbsp;&nbsp;&nbsp;") + esc(st.time.left(16).replace(QLatin1Char('T'), QLatin1Char(' ')));
                    if (!st.note.isEmpty()) line += QStringLiteral("<br>&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;") + esc(st.note);
                    html += line + QStringLiteral("<br>");
                }
                html += QStringLiteral("</p>");
            }
            html = QStringLiteral("<table width='440'><tr><td>%1</td></tr></table>").arg(html);
        }
        if (html.isEmpty()) { QToolTip::hideText(); ev->ignore(); }
        else QToolTip::showText(he->globalPos(), html, this);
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

    // a right click on a node: its context menu (Run this step again); elsewhere it pans
    if (ev->button() == Qt::RightButton) {
        if (PipelineNode* hit = nodeAt(world)) {
            selNodeId = hit->id;
            selEdgeKey.clear();
            emit nodeSelected(hit->id);
            update();
            emit nodeContextMenuRequested(hit->id, ev->globalPosition().toPoint());
            return;
        }
    }
    if (ev->button() == Qt::MiddleButton ||
        (ev->button() == Qt::RightButton)) {
        panActive = true;
        panStart  = ev->position() - pan;
        setCursor(Qt::ClosedHandCursor);
        return;
    }

    if (ev->button() == Qt::LeftButton) {
        // a round badge of a loop: show that round (another click on it: every round again)
        for (const RoundBadge& b : std::as_const(roundBadges))
            if (b.rect.contains(world)) {
                setLoopRound(b.loop, b.round == loopRound(b.loop) && b.round > 0 ? 0 : b.round);
                return;
            }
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
