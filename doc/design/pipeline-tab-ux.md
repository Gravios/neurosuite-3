# Pipeline tab: state, and a plan for ease of use

Status: **plan** (2026-12-10). Nothing in "Planned features" is built yet; "State" lists what is.

The Pipeline tab of ndmanager edits a pipeline file (`<session>.ndm.<name>.pipeline`) that
[`ndm_start`](../ndmanager-plugins/commands/ndm_start.md#the-pipeline-file) runs. This note records what
the tab does today, what a first pass in a window showed, and which features would make the
[standard path](../workflows/README.md) (raw `.dat` → spike ELT → multi-round curation) easy to
set up and to follow while it runs.

## State (2026-12-10)

Checked in a window (the real binary under Xvfb, 1600 x 1000, driven by mouse and keys) on
`templates/pipelines/two-round-cleaning.pipeline`:

| Works | Checked how |
|---|---|
| Load on opening the session; nodes, row ports, edges, loop frame | seen |
| Fit on load, zoom about the cursor, pan (both axes) | seen at 39 %, 90 %, 100 % |
| Select a node; inspector with parameters and run flow | seen for Extract Spikes, Gate, Strip DAT |
| The inspector's sections (Parameters, Run flow, Loop) fold; the state is kept | folded, restarted, still folded |
| The tab follows Settings → Theme, also while open | switched Match system → Dark → Light |
| A parameter only the loop table sets is shown on its node (`CLUSTAGE ⟳  '' \| r1`) | seen |
| Drag a plugin from the palette; connect an output port to an input port | done, saved file has node and edge |
| A bad *Rounds* value: red field, notice, value not taken | done (`x9`) |
| Save: same plan, the file's leading comment kept | done; `test_pipeline_designer_roundtrip.py` |
| Release gate (no waiting run: said so in the notice bar) | done |
| Apply Pipeline (plugins appear in the Plugins tree) | done |

Not checked in a window: Save As, the presets, deleting nodes and edges, a release of a gate
that is waiting (covered on the command line by `test_ndm_status.sh`).

What the pass showed, still open:

1. *(done 2026-12-10: stage line and marks)* The tab showed the design only. Nothing on it
   said whether the pipeline ran, where it stopped or what to do next.
2. *(done 2026-12-10)* Two nodes of one plugin look the same (three *fiber-kit* nodes: sort, assign, merge).
   A node's subtitle shows `method`, not what tells these apart (the profile and its overrides).
3. The loop table and the rows are typed as text (`n4.thresholdFactor = 4.5 | 3.5`,
   `method=standard; ...`). The node ids in the table (`n4`, `n12`) are not shown on the nodes.
4. Parameters are plain text fields: no list of allowed values, no default shown (an empty
   field means "the plugin's default", which the field does not say), no help.
5. No undo. Delete is immediate. No copy, no multi-select, no tidy-up of positions.
6. The presets (Pipeline A / C / D / Full) are hard-coded lists that use the deprecated
   aliases; the shipped template is not offered. A new session starts with a lone root.
7. The check of the file (`ndm_pipeline.py check`) runs on save only.
8. *(done 2026-12-10)* The tab was dark while the rest of ndmanager followed Settings → Theme.
9. A wide pipeline is small when fitted (the template is 39 % in a 830 px canvas): readable
   only after zooming in.

## What the workflow asks of the tab

The standard path has three parts, and a person does different things in each:

| Part | What the person does | What the tab should offer |
|---|---|---|
| 1. Raw `.dat` | once per session: convert, merge, group channels | a ready chain; little to edit |
| 2. Spike ELT | choose methods and thresholds, run for hours | parameters with choices and defaults; progress |
| 3. Curation rounds | run to a gate, curate in Klusters, release, repeat | where the run is; the next action; per-round values |

Part 3 is where the tab is weakest and the gain is largest: the run stops and waits for the
person several times, and each time they need to know what to open and what to type.

## Principles

1. **The canvas reads left to right in run order.** Templates are laid out that way; a
   "Tidy" action restores it.
2. **The next action is always on screen.** A stage line says where the run is and carries
   the one button that goes on (Run, Release gate, Continue).
3. **One place per fact.** A per-round value is edited in the loop's table and shown
   (read-only) on the node; never typed in two places.
4. **Defaults are visible.** An unset parameter shows the plugin's default in grey.
5. **Nothing is lost by a slip.** Every edit can be undone; a save keeps the file's comment.
6. **The command line and the tab say the same.** The tab reads `ndm status --json`; it does
   not work out the run's state on its own.

## Planned features

Sizes: S = under a session, M = one session, L = two or more.

The command-line half of A exists: [`ndm status`](../ndmanager-plugins/commands/ndm.md#ndm-status)
gives the stage, the command to go on and every step's status, also as `--json`.

### A. Follow and drive the run (parts 2 and 3)

| # | Feature | Size |
|---|---|---|
| A1 | *(done 2026-12-10; the round switch on the loop frame is not: every round has its own mark)* **Run state on the nodes.** Each node takes a mark from `ndm status --json`: done, running, waiting, failed, stale, pending. A loop node shows the round the run is in, with a round switch on the loop frame. The tab watches the `.state` and `.gates` files and refreshes. | M |
| A2 | *(done 2026-12-10 for the stage text, the command to go on and Release gate; Run / Continue come with A3)* **Stage line** in the toolbar: the `Stage:` text of `ndm status`, and one button: *Run*, *Continue*, or *Release gate* (on the waiting gate; today it is in the inspector of whichever gate node is selected). | S |
| A3 | **Run from the tab.** *Run* starts `ndm_start` as a process with a log pane; exit 12 is shown as "paused at gate", not as an error. | M |
| A4 | **Gate → Klusters.** A waiting gate offers *Open in Klusters* for the signal base and the stage to curate (round 1: `<base>.clu.<method>.N`; round 2: the `.r1` stage). | S |
| A5 | **Plan preview.** A panel with the unrolled steps (the table `ndm status` prints) before the first run: which step runs on which signal base in which round. | S |

### B. Set a pipeline up without knowing the file format (parts 1 and 2)

| # | Feature | Size |
|---|---|---|
| B1 | **Templates instead of presets.** The combo lists `templates/pipelines/*.pipeline` (first comment line as tooltip); a session without a pipeline file opens on "Start from a template". The hard-coded presets go. | S |
| B2 | *(done 2026-12-10)* **Node subtitles that tell nodes apart**: method, or profile and overrides (as `ndm status` shows), plus a round badge (`r1`, `r2`) and the node id. | S |
| B3 | **Typed parameters.** A choice for enumerated values (`method`, `subtractionMode`, `waitFor`), a checkbox for booleans, the default as grey placeholder, the catalog's help as tooltip, and *Add parameter* from the catalog (`parametercatalog.inc` has all of this). | M |
| B4 | **Workflow lanes.** Three light bands behind the nodes (Raw `.dat`, Spike ELT, Curation rounds), named as in `doc/workflows/`; the palette gets a search field. | M |

### C. Loops and rows as tables (part 3)

| # | Feature | Size |
|---|---|---|
| C1 | **Loop table as a grid**: one row per parameter, one column per round; a cell is edited in place. *Vary per round* on a node's parameter (the ⟳ mark becomes a button) adds its row. | M |
| C2 | **Make a loop by hand**: select nodes, *Make loop*; the frame carries the rounds stepper and can be dragged as a whole. | M |
| C3 | **Rows as a grid** on a multi-node, with *Add row*. | S |
| C4 | **Fold a loop on the canvas**: the frame collapses to one element ("L1 · 2 rounds · 12 nodes") with the edges that cross it; a wide pipeline then fits at a readable zoom. | M |

### D. Safety and comfort

| # | Feature | Size |
|---|---|---|
| D1 | **Undo / redo** (`QUndoStack`) for every edit, including Clear. | M |
| D2 | **Multi-select** (rubber band, Shift+click), copy / paste / duplicate, move together. | M |
| D3 | **Tidy**: layered left-to-right layout from the graph, loops kept together. | M |
| D4 | **Check while editing**: `ndm_pipeline.py check` after each edit (debounced); problems in a list, a click selects the node. | S |
| D5 | *(done 2026-12-10)* Follow Settings → Theme (light and dark), as the other pages do. | — |
| D6 | **Minimap** for graphs that are small when fitted; unsaved mark in the tree entry. | S |

## Order

1. **A2, A1, B2** first — built 2026-12-10 (about two sessions were planned): with `ndm status` in place they are mostly
   display, and they answer the question the person has most often in part 3: where is it,
   what do I do now.
2. **A3, A4**: the tab then covers a whole round without a terminal.
3. **B1, B3**: setting up a new session.
4. **D1** before any of C: the table editors change several values at once and need undo.
5. **C1 to C4, D2 to D6, B4, A5** as they are wanted.

A1 to A4 should be tried on the first real two-round run (ROADMAP, "Two-round cleaning on a
real session"): that run is where the wording of the stage line and the gate's actions can be
judged.

## Not planned

- Editing comments inside the file's body, or keeping them across a save: the body is
  written from the graph. The leading comment is kept.
- Running steps on a remote machine from the tab.
- A second editor for the in-YAML `programs:` graph: pipeline files replace it.
