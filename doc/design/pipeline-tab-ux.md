# Pipeline tab: state, and a plan for ease of use

Status: **plan** (2026-12-10; last brought up to date 2026-12-11 after pipeline audit 8). Built
items are marked *(done ...)* in "Planned features"; section E lists the gaps that audit saw.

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
| To Plugins list, then called Apply Pipeline (plugins appear in the Plugins tree) | done |

Not checked in a window: Save As, the presets, deleting nodes and edges, a release of a gate
that is waiting (covered on the command line by `test_ndm_status.sh`).

What the pass showed, still open:

1. *(done 2026-12-10: stage line and marks)* The tab showed the design only. Nothing on it
   said whether the pipeline ran, where it stopped or what to do next.
2. *(done 2026-12-10)* Two nodes of one plugin look the same (three *fiber-kit* nodes: sort, assign, merge).
   A node's subtitle shows `method`, not what tells these apart (the profile and its overrides).
3. The loop table and the rows are typed as text (`n4.thresholdFactor = 4.5 | 3.5`,
   `method=standard; ...`). The node ids in the table (`n4`, `n12`) are not shown on the nodes.
4. *(partly done 2026-12-11: help on hover, a list of values for the fiber-kit profile)*
   Parameters are plain text fields: no list of allowed values, no default shown (an empty
   field means "the plugin's default", which the field does not say), no help.
5. *(undo done 2026-12-11)* No undo. Delete is immediate. No copy, no multi-select, no tidy-up of positions.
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
3. **One place per fact.** A per-round value is kept in the loop's table. It is edited there,
   or on the node in a round's view (the round badges), which writes the same entry; under
   *all* the node shows it read-only.
4. **Defaults are visible.** An unset parameter shows the plugin's default in gray.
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
| A3 | *(done 2026-12-11: Run Pipeline, Stop, a console, the log `<session>.ndm.<name>.log`, the running node outlined, the pipeline locked while it runs)* **Run from the tab.** *Run* starts `ndm_start` as a process with a log pane; exit 12 is shown as "paused at gate", not as an error. | M |
| A4 | **Gate → Klusters.** A waiting gate offers *Open in Klusters* for the signal base and the stage to curate (round 1: `<base>.clu.<method>.N`; round 2: the `.r1` stage). | S |
| A5 | **Plan preview.** A panel with the unrolled steps (the table `ndm status` prints) before the first run: which step runs on which signal base in which round. | S |

### B. Set a pipeline up without knowing the file format (parts 1 and 2)

| # | Feature | Size |
|---|---|---|
| B1 | *(partly, 2026-12-22: the combo lists the pipeline files after the chains, the comment as tooltip; still to do: the start page, and the built-in chains go)* **Templates instead of presets.** The combo lists `templates/pipelines/*.pipeline` (first comment line as tooltip); a session without a pipeline file opens on "Start from a template". The hard-coded presets go. | S |
| B2 | *(done 2026-12-10)* **Node subtitles that tell nodes apart**: method, or profile and overrides (as `ndm status` shows), plus a round badge (`r1`, `r2`) and the node id. | S |
| B3 | *(partly, 2026-12-11: the catalog's help on hover; profiles that fill a plugin's parameters, for Detect Spikes; parameters that follow the steps before; a list of values for a parameter that has one, the fiber-kit node's `profile` first ([parameter-choices.md](../ndmanager/parameter-choices.md)). Still to do: choices for `method`, `subtractionMode`, `waitFor`, checkboxes, Add parameter)* **Typed parameters.** A choice for enumerated values (`method`, `subtractionMode`, `waitFor`), a checkbox for booleans, the default as gray placeholder, the catalog's help as tooltip, and *Add parameter* from the catalog (`parametercatalog.inc` has all of this). | M |
| B4 | **Workflow lanes.** Three light bands behind the nodes (Raw `.dat`, Spike ELT, Curation rounds), named as in `doc/workflows/`; the palette gets a search field. | M |

### C. Loops and rows as tables (part 3)

| # | Feature | Size |
|---|---|---|
| C1 | *(partly, 2026-12-11: the round badges on a loop's frame show one round's values in the inspector, where a value entered is that round's own, as an entry of the loop table)* **Loop table as a grid**: one row per parameter, one column per round; a cell is edited in place. *Vary per round* on a node's parameter (the ⟳ mark becomes a button) adds its row. | M |
| C2 | **Make a loop by hand**: select nodes, *Make loop*; the frame carries the rounds stepper and can be dragged as a whole. | M |
| C3 | **Rows as a grid** on a multi-node, with *Add row*. | S |
| C4 | **Fold a loop on the canvas**: the frame collapses to one element ("L1 · 2 rounds · 12 nodes") with the edges that cross it; a wide pipeline then fits at a readable zoom. | M |

### D. Safety and comfort

| # | Feature | Size |
|---|---|---|
| D1 | *(done 2026-12-11)* **Undo / redo** (`QUndoStack`) for every edit, including Clear. | M |
| D2 | **Multi-select** (rubber band, Shift+click), copy / paste / duplicate, move together. | M |
| D3 | **Tidy**: layered left-to-right layout from the graph, loops kept together. | M |
| D4 | **Check while editing**: `ndm_pipeline.py check` after each edit (debounced); problems in a list, a click selects the node. | S |
| D5 | *(done 2026-12-10)* Follow Settings → Theme (light and dark), as the other pages do. | — |
| D6 | **Minimap** for graphs that are small when fitted; unsaved mark in the tree entry. | S |

### E. Gaps seen in pipeline audit 8 (2026-12-11)

What a person setting up and following the standard path still has to do by hand, or cannot
see. Most valuable first.

| # | Feature | Why | Size |
|---|---|---|---|
| E1 | **Rounds made for you.** *Add a curation round* on a sort node: makes the loop, the gate, and the fiber-kit `assign` and `merge` nodes with the `rounds` profile and the per-round stage names. | The loop of the two-round path was the one thing that could not be set up from the tab without help: nothing says that round 2 needs the assign and merge nodes to take round 1's clusters, or what `cluStage` to name | M |
| E2 | **What the next run will do**, before it does it: on Run Pipeline, the steps that will run, the ones run again because they changed, and the files they replace (a sort is kept as `.prev`, one generation). The table of A5 with a "replaces" column. | A changed parameter upstream reruns hours of work and replaces a curated sort; today the warning is one line in the stage bar | S |
| E3 | **Run from here / only this step / up to here** on a node (context menu), instead of the whole pipeline. | Trying a threshold means running Detect and Extract, not the three steps after them | M |
| E4 | **Time on the nodes**: how long each step took (the run already records it), how long the running one has been going, and a notification (desktop, optional sound) when the run ends, fails or reaches a gate. | Runs take hours; the person is not looking at the tab | S |
| E5 | **From a node to its log**: selecting a node scrolls the console to that step's lines; a failed node shows its last error line in the tooltip and opens the console there. | A failure is found today by reading the console from the end | S |
| E6 | **Why is this step stale**: the node's tooltip names the parameter (and the node) whose change made it stale, with the old and new value. | "changed" is shown; what changed is not | S |
| E7 | **Changed values stand out** in the inspector (a mark where the value differs from the profile or the default, *Reset* per parameter, *Show changed only*). | A node holds 20 to 40 parameters; what was tuned is not visible | S |
| E8 | *(partly, 2026-12-11: the fiber-kit node's `profile` field lists fiber-kit's shipped profiles)* **Profiles for the other plugins** (fiber-kit's shipped profiles, Extract Spikes' waveform lengths, KlustaKwik) and *Save as profile* for one's own. | One plugin has them | S |
| E9 | **Use this pipeline for other sessions**: copy the pipeline file to sessions picked from the database, and run them one after the other (a queue with a line per session). | A pipeline file is per session; a day's recordings are several sessions | M |
| E10 | **Disk space before the run**: what the run will write (from the recording's size and the steps), against what is free; *Remove intermediates* on the Data management page (working copies, `.prev`, stripped bases that a later round replaced). | A two-round run multiplies the recording; a full disk fails a step hours in | M |
| E11 | **A run on another machine**: the tab shows it (the lock names the host) but can neither stop it nor read its console unless the log is on a shared disk; say which, and offer the command for that host. | Sorting runs on g7/g8, editing on a desk | S |

Already in the plan and more wanted since the audit: **D1 undo** (a profile, a followed parameter
and Clear each change many values at once, and none can be taken back), **A4 Open in Klusters**
at a gate, **D4 check while editing** (it would have said that a node inside the loop runs once
per round, and that an LFP step belongs after it), **B1 templates** (a new session opens on a
lone `ndm_start`).

## Order

1. **A2, A1, B2** first — built 2026-12-10 (about two sessions were planned): with `ndm status` in place they are mostly
   display, and they answer the question the person has most often in part 3: where is it,
   what do I do now.
2. **A3** (built 2026-12-11), **A4**: the tab then covers a whole round without a terminal.
   Then **E1, E2**: the round can be set up, and run again, without knowing the file format.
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
