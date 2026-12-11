# Pipeline tab: how the code is laid out, and where it is going

Status: **built** (2026-12-11): the seven parts below. What each leaves to do is said with it.

The Pipeline tab of ndmanager grew as one file (`pipelinedesignerpage.cpp`, about 4700 lines,
two classes). Most of the faults found in pipeline audit 8 (2026-12-11; its feature gaps are section E of [`pipeline-tab-ux.md`](pipeline-tab-ux.md)) had one of
three causes:

- a way to edit the graph that forgot one of the things every edit must do (ask the run lock,
  mark the file unsaved, tell the views);
- the state of a run kept in about ten variables of the page;
- four flags (`unsaved`, `planEdited`, `applyPending`, `editConfirmed`) set in 22 places.

This note records the parts the code is being taken into, so that each of those has one place.

## The parts

| # | Part | File | State |
|---|---|---|---|
| 1 | **The model**: the nodes, edges and loops, and the record of every edit | `pipelinegraph.h/.cpp` | built (step 1) |
| 2 | **History**: undo and redo from the model's record | `pipelinegraph.cpp`, the page | built (step 2) |
| 3 | **The run**: start, stop, the log, `ndm status`, as a state machine (idle, running, paused, failed, stopped, finished) | `pipelinerun.h/.cpp` | built (step 4) |
| 4 | **Saved or not** from the model (the plan and the layout against what was saved), in place of the flags | the model | built (step 3) |
| 5 | **The views**: canvas, inspector, console, palette as widgets of their own that talk to 1 and 3 only | one file each | the canvas (`pipelinecanvas`), the palette (`pipelinepalette`) and the console (`pipelineconsole`) and the inspector (`pipelineinspector`) are, with what they share with the page (`pipelinedefs`, `pipelinetheme`) |
| 6 | **The headless commands** (`--pipeline-links` operations) as a table of name and handler, which also prints the usage | `pipelinecommands.h/.cpp` | built |
| 7 | **Colours** from one palette, in place of the colours written into the style strings | `pipelinetheme.h/.cpp` | built for the style sheets; the canvas still writes its colours out |

## The files

| File | Lines | What |
|---|---|---|
| `pipelinedesignerpage.cpp` | 2650 | the page: toolbar, the edit handlers and the guard, parameter links and profiles, the pipeline file (load, save), the headless commands |
| `pipelineinspector.cpp` | 950 | the inspector, with a round's view of a node in a loop |
| `pipelinepalette.cpp` | 155 | the palette |
| `pipelineconsole.cpp` | 75 | the console, and the line a running step is at |
| `pipelinecanvas.cpp` | 1150 | the canvas: drawing, the mouse, zoom, the loops' round badges (which round each shows) |
| `pipelinerun.cpp` | 430 | the run, and the wrapper that keeps a step's last progress line |
| `pipelinedefs.cpp` | 290 | the plugins: generated definitions, conditions, links, profiles, lists of values, category styles |
| `pipelinegraph.cpp` | 220 | the model and its history |
| `pipelinecommands.cpp` | 310 | the commands of the tab without a window |
| `pipelinetheme.cpp` | 130 | dark colours mapped to the theme in use |

The page was 4850 lines before step 4.

## The model (step 1)

`PipelineGraph` owns the three lists. The page and the canvas read them directly. An edit has
two ends:

- **`announce(Plan)`** before it. The page's `mayEdit()` calls it once its guard has passed: the
  run lock, and the question of a partly run pipeline. A way to edit asks `mayEdit()` first, as
  before; that is now also what announces the edit.
- **`commit()`** after it. It compares the lists with the state last recorded and returns what
  kind of change was made: `Plan` (what `ndm_start` runs: nodes, parameters, edges, loops),
  `Layout` (positions, the direction), or `None`. The change is recorded as one step, named from
  the difference (`n4 thresholdFactor`, `delete ndm_pca`, `move`).

`commit()` works from the difference, so an edit cannot be left out of the record by forgetting
to describe it. An edit of the plan that was recorded **without having been announced** is
counted and warned about: it is a way to edit that did not ask the guard. `ndmanager
--pipeline-links FILE ... model` prints the record (`model: plan=3 layout=1 unannounced=0 saved=no
marks=0 run=idle`), and
`test_pipeline_graph_model.py` holds `unannounced` at 0 over every way to edit that can be
driven without a window.

## The run (step 4)

`PipelineRun` is given the pipeline file and knows the rest from it: where `ndm_start` is typed,
the log's name, the run's state. Its three questions are what the page's guard asks:

| Question | Yes when | The page then |
|---|---|---|
| `locked()` | a run it started is going, or `ndm status` says running | refuses edits of the plan |
| `partlyRun()` | steps are done, or the run is paused, failed, stopped or finished | asks before the first edit |
| `mine()` / `other()` | the run going is its own / another's on this machine | shows Stop; `stop()` ends either |

`ndmanager --pipeline-links FILE ... model` prints `run=<state>`.

## The inspector (step 5)

| The person | The inspector says | The page |
|---|---|---|
| enters a parameter field | `paramsEdited()` | `pendingEdits()`, the guard, the value and what follows it |
| toggles Enabled | `enabledToggled(on)` | the guard, the node |
| enters a run-flow or loop field | `flowEdited()` | `rows()`, `roundsText()`, `loopId()` ..., the guard, the node and the loops |
| picks a profile | `profileChosen(name)` | the guard, the profile's values |
| picks a value from a field's list | `paramsEdited()` (the field is filled in, as typed) | as for a typed value |
| clicks a linked field's arrow | `takeUpstream(param)` | the guard, the value of the step before |

A refused edit ends in `revert()` (or `populateFlow`): the fields show the node again.

**A round's view.** When the canvas shows round *r* of a loop (its badges: `loopRound()`,
`loopRoundChanged`), the inspector asks it for that round (`setRoundSource`) and its fields show
`valueShown()`: the loop table's value for round *r*, else the node's. `pendingEdits()`,
`revert()` and the link marks compare with those. The page writes an edit made there into the
loop table (`setRoundValue`), not the node, through the same guard and `onGraphModified()`.

**Adding a way to edit**: call `mayEdit()`, return when it says no, change the lists, then call
`onGraphModified()` (the plan) or `onLayoutModified()` (positions only). Both commit. Add the
edit to the test.

A load and Clear call `reset()`: the lists as they are become the state to start from.

## Order

1. The model (built). No behaviour changes.
2. History (built): Undo and Redo, from the steps the model records. A step holds the state
   before and after the edit (the graph is small), so nothing has to say how to reverse an edit;
   `restored()` tells the page to show the lists anew. A step of the plan asks `mayEdit()`.
3. Saved-or-not from the model (part 4, built): `markSaved()` at a save and a load; `unsaved()`
   and `planUnsaved()` compare the recorded state with it. The flags `unsaved` and `planEdited`
   are gone (they were set in 12 and 10 places). Going back to the saved state is saved again,
   and the run's marks, which an edit of the plan hides, come back. Left as flags of the page:
   `applyPending` (the Plugins list) and `editConfirmed` (the question was answered).
4. The run controller (part 3, built): `PipelineRun` has no widgets. It asks `ndm status`,
   watches the run's files, starts and stops `ndm_start`, reads the log, and answers `locked()`,
   `partlyRun()`, `state()`. The state is read from the run's files, never kept, so a run begun
   in a terminal or by another ndmanager is the same to it. The page shows `status()` when
   `statusChanged()` comes, and lost ten members and 254 lines.
5. The views apart (part 5). Done: the plugin definitions and the theme helpers, then the canvas,
   each in files of their own; then the palette (`PipelinePalette`: it says `activated(type)`, the
   page adds the node) and the console (`PipelineConsole`: it is given what `PipelineRun::readLog`
   returns). The code moved as it was. Last, the inspector (`PipelineInspector`): it shows
   the selected node and says what was entered with a signal; the page, which holds the edit
   guard, reads what was entered and changes the model. It asks the page two things the model's
   lists do not say: where a linked parameter stands, and which profile a node has.
6. The headless commands (part 6, built): one table in `pipelinecommands.cpp` — name, how it is
   written, what it does, the function that runs it. `ndmanager --pipeline-commands` prints it.
   The edits themselves are still made by `PipelineDesignerPage::editLinked`, which the table's
   edit commands call. **A new command**: a row in the table; an edit also needs its branch in
   `editLinked`.
7. Colours (part 7, built for the style sheets): a sheet names a colour (`@accent`, `@line`,
   `@text-caption`) and `pipelinetheme`'s palette says what it is in the dark design; the light
   theme is derived from that by one rule, as before. 21 colours are named, for 115 of the 154
   places a style sheet gave a colour. No widget's sheet changed: `sheets` printed the same 490
   lines before and after, in six states of the tab.

Each step keeps the headless tests of the tab passing unchanged; they are what says the
behaviour is the same.

## Left to do

- **The edit commands** are still branches of `PipelineDesignerPage::editLinked`; each could be a
  function of its own that the command table calls.
- **Parameter links and profiles** (`linkState`, `changeParam`, `followAfterEdge`, `applyProfile`:
  about 350 lines) are logic on the model and still live in the page.
- **The pipeline file** (load, save, the check by `ndm_pipeline.py`: about 600 lines) likewise.
- **Colours used once** (39 places, 31 colours) are still written out in the style sheets, and
  the canvas paints with about 30 colours of its own (`tc(QColor(...))`). Many are near
  duplicates (six greys for text). Folding them into the palette changes the look slightly, so
  it wants a window to judge it in.
- **`applyPending` and `editConfirmed`** are still flags of the page.
- **The count of unannounced edits** can miss one: the guard announces before the edit, and an
  edit path that asks the guard and then changes nothing leaves the announcement standing for
  the next commit.

## Audited (2026-12-11, pipeline audit 9)

The refactor was audited with the criteria of the pipeline audits. Three faults were found and
fixed: a run locked the window, not the session (older than the refactor; `PipelineRun::mineHere`);
Redo was bound to one of its two usual keys; a value taken back by Undo after To Plugins list
stayed on the plugin's page.
