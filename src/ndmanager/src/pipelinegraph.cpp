/***************************************************************************
 * pipelinegraph.cpp - see pipelinegraph.h
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "pipelinegraph.h"

#include <QCoreApplication>
#include <QUndoCommand>
#include <QUndoStack>

namespace {

bool samePlanNode(const PipelineNode& a, const PipelineNode& b)
{
    // not pos (layout); not editedParams / offeredParams (bookkeeping of the
    // Plugins list and of the inspector, written to no pipeline file)
    return a.id == b.id && a.type == b.type && a.enabled == b.enabled && a.params == b.params
        && a.rows == b.rows && a.rounds == b.rounds && a.base == b.base;
}

bool sameEdge(const PipelineEdge& a, const PipelineEdge& b)
{
    return a.from == b.from && a.to == b.to && a.row == b.row;
}

bool sameLoop(const PipelineLoop& a, const PipelineLoop& b)
{
    return a.id == b.id && a.rounds == b.rounds && a.nodes == b.nodes && a.table == b.table;
}

const PipelineNode* nodeOf(const PipelineState& s, const QString& id)
{
    for (const PipelineNode& n : s.nodes) if (n.id == id) return &n;
    return nullptr;
}

QString tr_(const char* text) { return QCoreApplication::translate("PipelineGraph", text); }

/** One step of history: the state before an edit and the state after it. */
class StateStep : public QUndoCommand
{
public:
    StateStep(PipelineGraph* graph, const PipelineState& before, const PipelineState& after,
              PipelineGraph::Change kind)
        : graph(graph), before(before), after(after), kind(kind)
    {
        setText(after.differenceFrom(before));
    }
    int id() const override { return int(kind); }      // PipelineGraph::Change of this step
    void undo() override { graph->restore(before, kind); }
    void redo() override
    {
        if (first) { first = false; return; }          // pushed after the edit was made
        graph->restore(after, kind);
    }

private:
    PipelineGraph*        graph;
    PipelineState         before, after;
    PipelineGraph::Change kind;
    bool                  first = true;
};

} // namespace

// ── PipelineState ──────────────────────────────────────────────────────────────

bool PipelineState::samePlan(const PipelineState& o) const
{
    if (nodes.size() != o.nodes.size() || edges.size() != o.edges.size() || loops.size() != o.loops.size())
        return false;
    for (int i = 0; i < nodes.size(); ++i) if (!samePlanNode(nodes[i], o.nodes[i])) return false;
    for (int i = 0; i < edges.size(); ++i) if (!sameEdge(edges[i], o.edges[i])) return false;
    for (int i = 0; i < loops.size(); ++i) if (!sameLoop(loops[i], o.loops[i])) return false;
    return true;
}

bool PipelineState::same(const PipelineState& o) const
{
    if (vertical != o.vertical || !samePlan(o)) return false;
    for (int i = 0; i < nodes.size(); ++i) if (nodes[i].pos != o.nodes[i].pos) return false;
    return true;
}

QString PipelineState::differenceFrom(const PipelineState& before) const
{
    QStringList added, removed, changed;
    for (const PipelineNode& n : nodes) if (!nodeOf(before, n.id)) added << n.type;
    for (const PipelineNode& n : before.nodes) if (!nodeOf(*this, n.id)) removed << n.type;
    if (added.size() + removed.size() > 3)
        return tr_("%1 nodes").arg(added.size() + removed.size());
    if (!removed.isEmpty() && !added.isEmpty()) return tr_("replace %1").arg(removed.join(QStringLiteral(", ")));
    if (!removed.isEmpty()) return tr_("delete %1").arg(removed.join(QStringLiteral(", ")));
    if (!added.isEmpty())   return tr_("add %1").arg(added.join(QStringLiteral(", ")));

    for (const PipelineNode& n : nodes) {
        const PipelineNode* b = nodeOf(before, n.id);
        if (!b || samePlanNode(n, *b)) continue;
        if (n.enabled != b->enabled) { changed << tr_("%1 %2").arg(n.enabled ? tr_("enable") : tr_("disable"), n.id); continue; }
        QString what;
        for (const auto& pv : n.params) {
            bool had = false;
            for (const auto& bv : b->params)
                if (bv.first == pv.first) { had = true; if (bv.second != pv.second) what = pv.first; }
            if (!had) what = pv.first;
            if (!what.isEmpty()) break;
        }
        changed << (what.isEmpty() ? tr_("run flow of %1").arg(n.id) : QStringLiteral("%1 %2").arg(n.id, what));
    }
    if (changed.size() > 2) return tr_("%1 and %2 more").arg(changed.first()).arg(changed.size() - 1);
    if (!changed.isEmpty()) return changed.join(QStringLiteral(", "));

    if (edges.size() > before.edges.size()) {
        const PipelineEdge& e = edges.last();
        return tr_("connect %1 to %2").arg(e.from, e.to);
    }
    if (edges.size() < before.edges.size()) return tr_("disconnect");
    if (!samePlan(before)) return tr_("loops");
    if (vertical != before.vertical) return vertical ? tr_("top-down") : tr_("left to right");
    return tr_("move");
}

// ── PipelineGraph ──────────────────────────────────────────────────────────────

PipelineGraph::PipelineGraph(QObject* parent) : QObject(parent), stack(new QUndoStack(this))
{
    stack->setUndoLimit(200);
}

PipelineState PipelineGraph::state() const
{
    PipelineState s;
    s.nodes = nodes;
    s.edges = edges;
    s.loops = loops;
    s.vertical = vertical;
    s.header = header;
    return s;
}

void PipelineGraph::announce(Change kind)
{
    if (kind > open) open = kind;
}

PipelineGraph::Change PipelineGraph::commit()
{
    const PipelineState now = state();
    const Change kind = !now.samePlan(last) ? Plan : !now.same(last) ? Layout : None;
    const Change announced = open;
    open = None;
    if (kind == None) return None;
    if (kind == Plan) {
        ++nPlan;
        if (announced != Plan) {
            ++nUnannounced;
            qWarning("PipelineGraph: the plan was edited without asking the guard (%s)",
                     qPrintable(now.differenceFrom(last)));
        }
    } else {
        ++nLayout;
    }
    const PipelineState before = last;
    last = now;
    stack->push(new StateStep(this, before, now, kind));
    return kind;
}

PipelineGraph::Change PipelineGraph::undoKind() const
{
    return stack->canUndo() ? Change(stack->command(stack->index() - 1)->id()) : None;
}

PipelineGraph::Change PipelineGraph::redoKind() const
{
    return stack->canRedo() ? Change(stack->command(stack->index())->id()) : None;
}

void PipelineGraph::markSaved()
{
    saved = last;
}

void PipelineGraph::reset()
{
    last = state();
    saved = last;
    open = None;
    nPlan = nLayout = nUnannounced = 0;
    stack->clear();
}

void PipelineGraph::restore(const PipelineState& s, Change kind)
{
    // What the Plugins list was last told (To Plugins list) is of the state
    // being left.  A value this step changes is pending for it again, or the
    // plugin's page would keep the value that was just taken back.
    QList<PipelineNode> next = s.nodes;
    for (PipelineNode& n : next)
        for (const PipelineNode& now : std::as_const(nodes)) {
            if (now.id != n.id) continue;
            for (const auto& pv : std::as_const(n.params))
                for (const auto& cv : now.params)
                    if (cv.first == pv.first && cv.second != pv.second) n.editedParams.insert(pv.first);
        }
    nodes = next;
    edges = s.edges;
    loops = s.loops;
    vertical = s.vertical;
    header = s.header;
    last = state();
    open = None;
    emit restored(int(kind));
}
