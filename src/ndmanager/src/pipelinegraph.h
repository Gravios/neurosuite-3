/***************************************************************************
 * pipelinegraph.h
 *
 * The model of the Pipeline tab: the nodes, edges and loops of the pipeline
 * being edited, and the record of every edit made to them.
 *
 * The page and the canvas read the lists directly.  An edit has two ends:
 *
 *   announce(Plan)   before it: the page's mayEdit() calls this once its
 *                    guard has passed (the run lock, the question of a
 *                    partly run pipeline);
 *   commit()         after it: compares the lists with the state last
 *                    recorded, says what kind of change it was, and records
 *                    it (one step of history, named from the difference).
 *
 * Because commit() works from the difference, an edit cannot be left out of
 * the history by forgetting to describe it; one that changed the plan
 * without being announced is counted (unannounced()), which the tests hold
 * at zero - that is how a new way to edit is kept from going around the lock.
 *
 * Saved or not is not a flag that edits set: it is the recorded state
 * compared with the state the file holds (markSaved).
 *
 * Plan and layout: the *plan* is what ndm_start runs (nodes, parameters,
 * edges, loops); the *layout* is how it is drawn (positions, direction).  A
 * change of layout alone is never locked and never makes a step stale.
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#pragma once

#include <QObject>
#include <QList>
#include <QPair>
#include <QPointF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

class QUndoStack;

// ── Pipeline data ──────────────────────────────────────────────────────────────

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

struct PipelineEdge {
    QString from;  ///< source node id
    QString to;    ///< destination node id
    int     row = 0;  ///< from that row of a multi-node (1-based); 0 = the node's main port
};

/** A pipeline as the tab holds it at one moment. */
struct PipelineState {
    QList<PipelineNode> nodes;
    QList<PipelineEdge> edges;
    QList<PipelineLoop> loops;
    bool vertical = false;        ///< drawn top-down
    QStringList header;           ///< the file's leading comment: carried with a state, not compared

    /** The same plan: all that ndm_start reads (not positions, not the
     *  direction, not the bookkeeping of the Plugins list). */
    bool samePlan(const PipelineState& other) const;
    /** The same plan, drawn the same way. */
    bool same(const PipelineState& other) const;
    /** What differs from `before`, in a few words ("n4 thresholdFactor",
     *  "delete Detect Spikes", "move"): the name of a step of history. */
    QString differenceFrom(const PipelineState& before) const;
};

// ── The model ──────────────────────────────────────────────────────────────────

class PipelineGraph : public QObject
{
    Q_OBJECT
public:
    enum Change { None, Layout, Plan };

    explicit PipelineGraph(QObject* parent = nullptr);

    // Read anywhere; written only between announce() and commit().
    QList<PipelineNode> nodes;
    QList<PipelineEdge> edges;
    QList<PipelineLoop> loops;
    bool vertical = false;
    QStringList header;

    /** An edit of this kind is about to be made, and may be (the guard passed). */
    void announce(Change kind);
    /** The edit is made: what it changed.  Recorded as one step of history;
     *  None when the lists are as they were. */
    Change commit();
    /** The lists were replaced (a file loaded, the graph cleared): they are
     *  the state to start from, and the history is dropped. */
    void reset();

    /** The state recorded now is what the pipeline file holds (it was just
     *  written, or just read).  reset() says so too. */
    void markSaved();
    /** The recorded state differs from the file: in what ndm_start runs
     *  (planUnsaved), or at all (unsaved: also positions, the direction).
     *  Going back to the saved state, by Undo or by hand, is saved again. */
    bool unsaved() const { return !last.same(saved); }
    bool planUnsaved() const { return !last.samePlan(saved); }

    PipelineState state() const;
    /** The state last recorded (by commit, reset, or a step of history). */
    const PipelineState& recorded() const { return last; }

    /** The steps of history (undo / redo). */
    QUndoStack* history() const { return stack; }
    /** The kind of the step Undo would take back, or Redo make again (None: there is none). */
    Change undoKind() const;
    Change redoKind() const;
    /** Put a state back (a step of history does this); emits restored(). */
    void restore(const PipelineState& state, Change kind);

    /** Edits recorded since the last reset, of the plan and of the layout. */
    int planEdits() const { return nPlan; }
    int layoutEdits() const { return nLayout; }
    /** Edits of the plan that were recorded without having been announced:
     *  a way to edit that does not ask the guard.  Should stay 0. */
    int unannounced() const { return nUnannounced; }

signals:
    /** A step of history put a state back: the views show the lists anew. */
    void restored(int kind);

private:
    PipelineState last;
    PipelineState saved;
    QUndoStack*   stack = nullptr;
    Change        open = None;
    int           nPlan = 0, nLayout = 0, nUnannounced = 0;
};
