# `ndm_start` — runs a session's pipeline

## Synopsis

```bash
ndm_start [--log] [template.yaml] [base1 base2 ...]
NDM_PIPELINE=<name> ndm_start [template.yaml] [base1 ...]
NDM_RERUN_STEPS=n9@r1 ndm_start [template.yaml]   # run that step again, done or not
ndm_start --unlock [template.yaml] [base1 ...]     # remove the run lock of a run that is over
```

**Input:** a template parameter file (`.yaml` or `.yml`) in the
current directory, the pipeline file `<template>.ndm.<name>.pipeline`, and the
data directories `<base>-<suffix>/` beside them

**Output:** one directory `<base>/` per recording day holding `<base>.yaml`,
one `<session>.yaml` per session, every file the dispatched plugins write, and
(with `--log`) a log file `<base>-YYYY-MM-DD-HH:MM:SS.log` in the current
directory

## Description

`ndm_start` runs a session's pipeline: the graph saved in ndmanager's Pipeline
tab, over every recording directory under the current directory. It does
nothing else and has no parameters of its own. What is run, in which order and
with which values is the pipeline's: every step is a node, with its own
parameters. `ndm_start` prepares each directory and calls the steps one after
another. Without a pipeline file it stops (exit 11): the session file's
`programs:` list holds the plugins' parameters and is not run.

Run it from the directory that holds the template and the data directories.
Only the base name of the first argument is used (`.yaml`, `.yml` are
stripped), and the parameter file is looked up in the current directory as
`<name>.yaml`, then `.yml`. Without arguments the template is named after the
current directory. If no parameter file is found, `ndm_start` exits with 11; a
template that is only a legacy `<name>.xml` exits 1 with the command that
converts it ([`ndm xml2yaml`](ndm_xml2yaml.md)).

### Directory layout

Data directories are named `<prefix>-YYYYMMDD[-description]-<suffix>`, one
per acquisition system recording in parallel; the files inside are named
`<prefix>-YYYYMMDD-nn-<description>-<suffix>[-NNN].<ext>`. The suffixes are
those of the pipeline's conversion nodes (`ndm_ncs2dat`, `ndm_smr2dat`, …): each
node's own `suffixes`, or, for a node that sets none, its plugin's entry in the
session file; a leading `-` is ignored. The first one finds the bases.

```
RadialMaze.yaml                          template
RadialMaze-Rat-15-20090718-wideband/     data for base RadialMaze-Rat-15-20090718
RadialMaze-Rat-15-20090718-filtered/
RadialMaze-Rat-15-20090719-wideband/
...
```

The bases to process are the names given on the command line, or, without
them, every `*-<suffix>` entry for the **first** suffix with that suffix
removed. If there are none (or the parameter file names no suffix) and a
directory named like the parameter file is there, that one is processed:
`ndm_start rat01` beside `rat01.yaml` and `rat01/` runs `rat01/`. Typed inside
`rat01/` itself (the parameter file one level up), `ndm_start` runs from the
directory above and says so. A session kept in one directory (`rat01/rat01.yaml`
with its pipeline file, and no `rat01.yaml` beside the directory, as ndmanager
opens and saves a session) is run in place, typed inside it: the session's own
parameter file is used, nothing is copied, and the file is not written to. Otherwise
`ndm_start` stops with an error (exit 1).

For each base `B` (a name that exists as a regular file is skipped with a
warning):

1. Create `B/` if needed, copy the template into it and `cd` there.
2. Write the date found in `B` (`YYYYMMDD` or `YYYY-MM-DD`) into the `date:`
   field; warn if the name holds no date.
3. Rename the copy to `B.yaml`. If `B.yaml` already exists and differs in more
   than its `date:` line, warn and ask (`mv -i`) before replacing it.
4. List the sessions: the file names in every `../B-<suffix>/`, cut before
   `-<suffix>`. For each session `S`, copy `B.yaml` to `S.yaml`; if `S.yaml`
   exists and differs, warn and ask (`cp -i`).
5. Run the pipeline (see [The pipeline file](#the-pipeline-file)), then return to the parent directory.

Edit the template, not `B.yaml`: a re-run offers to overwrite `B.yaml` with the
template. Answer `n` to keep changes made inside `B/` — including the channel
groups that [`ndm_setupgroups`](ndm_setupgroups.md) writes into `B.yaml`.

### The pipeline file

`<name>` is `$NDM_PIPELINE`, or `default` when the
variable is unset. The file is looked for beside the parameter file first,
then in the directory named like it (`rat01/rat01.ndm.default.pipeline`,
where ndmanager saves it when the session is opened from its own directory).
When both exist and differ, the one beside the parameter file is used and a
warning names both.

The parameter file of one session: `rat01.yaml` is copied to `rat01/rat01.yaml`
on the first run, and that copy is the session's own file from then on (steps
write into it, as `ndm_setupgroups` does). `ndm_start` remembers what it copied
(`rat01/rat01.ndm.template.sum`, a checksum without the date line) and at each
run goes by which of the two changed since:

| Changed since the last copy | What happens |
|---|---|
| neither | nothing |
| only `rat01.yaml` | it is copied in again, with a line saying so: an edit reaches the run |
| only `rat01/rat01.yaml` | kept and used, silently: a step wrote into it |
| both | `rat01/rat01.yaml` is kept and used, with a warning; on a terminal `ndm_start` asks whether to replace it |

A session from before the checksum existed has none: a copy that differs is kept, said once, and
tracked from then on. The file is the one ndmanager's Pipeline tab writes with
**Save Pipeline** / **Save Pipeline As…** (see
[ndmanager → Pipeline tab](../../ndmanager/README.md#pipeline-tab--editable-node-graph)):

```yaml
nodes:
  - {id: n1, type: ndm_start,  enabled: true, pos: [60, 80],  params: {...}}
  - {id: n2, type: ndm_hipass, enabled: true, pos: [320, 80], params: {...}}
edges:
  - {from: n1, to: n2}
```

The per-directory steps run **node by node** (`ndm_pipeline.py` unrolls the
file; nodes are sorted with Kahn's algorithm, ties in file order):

- **Each node's own parameters** reach its plugin. `ndm_start` writes them
  to a file and runs the plugin with `NDM_NODE_PARAMS` pointing at it; a value
  set there wins over the plugin's `programs:` entry (an empty one does not).
  Two nodes of one plugin (two `ndm_pca`, a second `ndm_detectspikes` with
  other thresholds) therefore differ. `NDM_NODE` is the step's key.
- **The parameters of the steps before it** reach a plugin as well
  (`NDM_UPSTREAM_PARAMS`). A step that asks for another step's parameter gets
  what that step's node was given: `ndm_extractspikes` names the `.res` it cuts
  at from `ndm_detectspikes`' `method`, so the Extract Spikes nodes after a
  Detect Spikes node with its own method find its `.res`, whatever the session
  file's `ndm_detectspikes` entry says. For each plugin the nearest node
  before the step counts (fewest edges back); where two are equally near, a
  parameter counts only when both set it to the same value. A value that is
  not set there, and a plugin with no node before the step, are answered by the
  session file as before.
- **Multi-nodes.** A node with `rows:` (a list of parameter sets) runs once
  per row. An edge with `row: k` hangs its child on row *k* only; an edge
  without one runs the child once per row. A child inherits the row as its
  context: a parameter `${name}` takes the context's value (nothing if the
  context has none; `${base}` is left to the step). An empty parameter stays
  empty, the plugin's default. A step's key is `<node>[@r<round>]`, with
  `#<row>` where the node runs once per row (`n6#1`, `n6#2`) or has rows of
  its own; a node on one row is keyed by itself (`n7@r1`, the gate `n11@r1`).
- **Loops.** `loops:` lists the nodes of a loop, its `rounds` and a `table`
  of `<node>.<param>` values per round. The loop's nodes run round after round
  (`NDM_ROUND`, `${round}`); a node with `rounds: '2'` runs in that round
  only. A node after the loop follows its last round.
- **Nodes that do not run.** A disabled node, and a node left out of a round,
  pass their parents on to their children. Each parent stays a dependency of
  its own: a child behind a left-out node with two parents runs once and waits
  for both. Only the rows of one multi-node run a child once per row. Every
  step of a plan has its own key; a plan with two steps under one key is
  refused.
- **Signal bases.** A signal step (filtering, detection, extraction, features,
  sorting, drift, `ndm_stripdat`, `ndm_lfp`, gates) runs on the [signal
  base](ndm_lineage.md) the plan has reached at that step (`B-e` after
  `ndm_extractemg`, `B-es1` after round 1's `ndm_stripdat`, …), so a re-run of
  round 1 still runs on `B-e`. Its node's `base:` can say `root`, `current` (the
  newest on disk) or a lineage. Every other step (conversion, wide-band
  preparation, channel grouping, `ndm_extractemg`, `ndm_clean`) runs on `B`;
  `ndm_pipeline.py` lists both (`SIGNAL_STEPS`, `SESSION_STEPS`).
- **Gates.** An [`ndm_gate`](ndm_gate.md) node pauses the run (exit 12)
  until it is released or what it waits for is saved.
- **Partly done.** A step that exits 13 made part of its work and failed on the
  rest (fiber-kit: some spike groups failed): the steps after it run on what it
  made, the step is recorded as `partial`, not done, and the next run runs it
  again; with the parameters it had, fiber-kit then sorts only the groups not
  sorted yet (with new ones, all of them). The steps it runs see
  `NDM_PARTLY_DONE=13`.
- **Run state.** `B.ndm.<name>.state` records each step as running, done, failed,
  missing, partial or paused, with a digest of its type, signal base and parameters,
  and a chain digest that also covers every step before it (a `running` line
  also names the process, `<pid>@<host>`). [`ndm status`](ndm.md#ndm-status)
  shows it: the stage the run is at, how to go on, and every step.
- **One run at a time.** A run holds the session's lock, the directory
  `B.ndm.lock` (made with `mkdir`, which is atomic also on NFS). It names the
  run (`owner`: process, host, when the process started, pipeline) and, while a
  step runs, the step's process group (`step`). A second `ndm_start` on the
  session is refused (exit 1) whatever its pipeline name, also with
  `NDM_RERUN=1`: two runs would write the same files, an in-place strip twice.
  - A lock is **stale** when its `ndm_start` is gone (the process is not there,
    or the pid now belongs to a process started at another time) and nothing of
    its step's process group is left. The next run removes a stale lock itself
    (under a second, short-lived lock, `B.ndm.lock.takeover`, so that of several
    runs started at once only one takes it over).
  - A run that was killed outright may leave its **step running**. The next run
    is then refused and names the process group; wait for it or stop it
    (`kill -- -<group>`).
  - A lock of **another host** cannot be checked from here and is never taken
    over. When that run is over: `ndm_start --unlock B`.
  - Ctrl-C, `TERM` or a closed terminal (`HUP`) stops the step with the run and releases the lock; the
    step is then shown as *interrupted* and runs again next time.
  - Each step runs in a process group of its own with no terminal input: a step
    that asks a question gets no answer instead of holding the run.
  The next run skips the steps done before with the same digest and goes on
  after a released gate. A step whose node's parameters changed since runs
  again.

  **A step run again makes its outputs again.** Most steps skip when their
  output is there. When `ndm_start` runs a step a second time on purpose (its
  parameters changed, or `NDM_RERUN=1`), it tells the step to replace what is
  there (`NDM_OVERWRITE=1`), so the files match the parameters the state
  records:
  - an output that can be made again (`.fil`, `.fet`, `.lfp`, …) is removed and
    made anew;
  - a sort (`.clu`) may hold curation: the one that was there is kept as
    `<file>.prev` (one generation);
  - a recording (`.dat`) is set aside as `<file>.prev` until the step has made
    the new one, and put back when the step fails or is interrupted;
  - a step with a rule of its own may still keep its output (`ndm_stripdat`
    does, for a recording carried on in place, and says what to do). It is
    then not recorded as done under the new parameters: it stays *changed*,
    and the next run tries again.

  A first run replaces nothing: an output that is there before the step ever
  ran in this state is kept, as always.

  > **Warning: running a step again deletes files.** Before any step runs,
  > `ndm_start` names the steps it will run again (with `NDM_RERUN=1`: all of
  > them) and what becomes of their outputs; at a terminal it then waits five
  > seconds, in which Ctrl-C stops the run with nothing replaced.
  > [`ndm status`](ndm.md#ndm-status) and the Pipeline tab's stage line give the
  > same warning before the run, for the steps whose parameters changed. To
  > keep a file as it is, copy it away first. A curated sort is not lost (it
  > becomes `<file>.prev`), but only the last one is kept.

  **Stale steps.** A step done before is *stale* when what it was made from is
  no longer what is there. The state records, for each done step, enough to
  tell in every later run:

  | What changed | How it is known |
  |---|---|
  | the parameters of a step before it (in the pipeline file) | its chain digest no longer matches |
  | a step it depends on has run again since (a new raw piece was converted, a step was made good after a failure) | the state names the execution of each such step it was made from (`made`, `from`) |
  | the recording it ran on (`<base>.dat`) was replaced or changed (a conversion with `overwrite`, a copy put there by hand) | the file's size and time when the step ended (`stamp`) |
  | a step it depends on is stale itself | by the above, step after step |

  A stale step is named in the output of every run, and marked in
  [`ndm status`](ndm.md#ndm-status) and the Pipeline tab, until it is run again.
  It is not run again by itself: `NDM_RERUN=1` runs all. A gate among stale
  steps closes again, since what it let pass has changed; release it once the
  new result is curated. A gate's own parameters (the waiting rule, the note)
  make nothing stale, nor does passing it again.

  Limits: the recording is known by size and time, so a copy of the same bytes
  with a new time counts as changed, and a step run by hand outside `ndm_start`
  is seen only through the recording. A state written before these records
  existed calls nothing stale on their account.

  `NDM_RERUN=1` runs them all again, and moves the state and
  `B.ndm.<name>.gates` to `*.prev`, so the gates pause again. A step that fails or lacks its inputs stops the steps that depend
  on it; the others still run, and `ndm_start` exits 1 (before a pause's 12).
- **Conversion steps.** The per-session plugins (below) are steps of the plan
  too. A node of one runs once per raw piece of the session (the files of
  `../B-<suffix>/`), each time with the node's own parameters, so two nodes of
  one plugin can differ. Each piece has a state line of its own
  (`<key>/<piece>`), and the step's line holds the outcome over all pieces and
  the pieces it was made for:
  - a piece done before is not converted again; a new piece is;
  - a piece that fails fails the step, and the steps that depend on it are not
    run; the next run converts only that piece;
  - a piece without input of this kind (the plugin's exit 3) is recorded as
    `missing` and does not fail the step.

  With no raw pieces (one session that starts from its `.dat`) the step does
  nothing, and says so. The plugins that skip when their output exists
  (`ndm_ncs2dat`, `ndm_smr2dat`, `ndm_aom2dat`, `ndm_nev2evt`,
  `ndm_extractleds`, `ndm_transcodevideo`, `ndm_mergedat`) take
  **`overwrite: true`**: the output is replaced instead. Under `ndm_start` a
  step done in the run's state is not run again, so `overwrite` replaces only
  what the run did not make itself; with `NDM_RERUN=1` everything is made
  again. Replacing the recording after a cleaning round leaves the cleaned
  bases and every step after them made from the old data: `ndm_start` warns,
  and those steps are stale from then on (above).
  Rows, loops and gates do not apply to conversion nodes.
- **Limit.** ndmanager's Plugins tab (and **To Plugins list**) shows one entry per
  plugin, with the first node's values; the run uses each node's own.

```yaml
nodes:
  - {id: n4, type: ndm_detectspikes, params: {thresholdFactor: '4.5'}}
  - {id: n5, type: ndm_extractspikes, params: {method: ''}, rows: [{method: standard}, {method: stderiv}]}
  - {id: n7, type: ndm_pca, params: {method: stderivex}}
  - {id: n9, type: ndm_gate, params: {waitFor: 'newer:${base}.clu.*', note: curate round ${round}}}
edges:
  - {from: n4, to: n5}
  - {from: n5, to: n7, row: 2}
loops:
  - {id: L1, rounds: 2, nodes: [n4, n5, n7, n9], table: {n4.thresholdFactor: ['4.5', '3.5']}}
```

Edges to unknown ids are ignored. A file with `ndm_start` alone has no step:
the directories are still set up (the parameter file copied in, its date set)
and nothing is run. When the pipeline file does not exist, `ndm_start` stops
with an error (exit 11) and names it; with `NDM_PIPELINE` set it names that
file, and never runs another pipeline instead.

```bash
ndm_start RadialMaze.yaml                          # RadialMaze.ndm.default.pipeline
NDM_PIPELINE=best ndm_start RadialMaze.yaml        # RadialMaze.ndm.best.pipeline
```

Each plugin is classed as per-session or per-directory:

- **Per-session** — the conversion steps `ndm_ncs2dat`, `ndm_smr2dat`,
  `ndm_aom2dat`, `ndm_smr2evt`, `ndm_nev2evt`, `ndm_extractleds`,
  `ndm_transcodevideo`, `ndm_extractchannels`, `ndm_mergedat`, `ndm_resample`.
  A node of one of them runs as `plugin S` once per raw piece of the session.
- **Per-directory** — everything else. Run as `plugin B` once per directory.
  A plugin that is not on `PATH` fails its step.

Removing intermediate files is a node too: [`ndm_clean`](ndm_clean.md).

### Running one step again

`NDM_RERUN_STEPS=n9@r1 ndm_start S.yaml` runs that step again although it is
done with the same parameters, as if its parameters had changed: it is told to
replace its outputs (`NDM_OVERWRITE=1`; a sort is kept as `<file>.prev`), and
the warning before the run names it "asked for".  A key (`n9@r1`, `n5@r1#2`)
names one step; a node id (`n9`) every round and row of it; several are
separated by commas.  The steps after it are not run again: they are stale, as
after a changed step.  Steps not done yet run as in any run.

Refused before anything runs (exit 1): a name that is no step of the pipeline;
a gate (it is released, not run); a step made from a step that is not done
(what it is made from is not there; stale or changed counts as done, its
outputs are there).  The Pipeline tab offers the same on a node's context menu
(right click: **Run this step again**), enabled only then.

### Failures and re-runs

Each plugin is judged with `step_completed`: exit 0, 10 (outputs exist) and 11
(inputs missing) count as success, anything else as failure.

A step that fails (or exits 11) stops the steps that depend on it
(`<key> (<plugin>): not run, <key> did not complete`); the others run. A gate
that pauses ends the directory's run; `ndm_start` then exits 12.

`ndm_start` is safe to re-run. Every plugin checks for its outputs first and
exits 10 if they exist, so a second run skips what is done and resumes at the
first step whose outputs are missing. To redo a step, delete its outputs (or
use that plugin's `overwrite` / `--force` option where it has one). `ndm_start`
exits 12 when a gate paused a run, else 0; read the log for the steps.

### Logging

With `--log` (or `NDM_START_LOG=1`), all output of each directory (stdout and stderr) is copied
with `tee` to `B-YYYY-MM-DD-HH:MM:SS.log` in the current directory. The file
holds terminal color codes; read it with `less -R` or `cat`.

## Parameters

None. The `ndm_start` entry of a session file has an empty parameter list, and
the `ndm_start` node of a pipeline has no parameters. What used to be set here:

| Was | Now |
|---|---|
| `suffixes` | the `suffixes` of the pipeline's conversion nodes |
| `log` | `ndm_start --log`, or `NDM_START_LOG=1` |
| `clean` | a [`ndm_clean`](ndm_clean.md) node |
| `wideband`, `events`, `video`, `concatenation`, `spikes`, `lfp` | the steps are the pipeline's nodes: leave a node out, or disable it |

A session file that still sets them is read without complaint; they are not
used. ndmanager drops them from the `ndm_start` node of a pipeline file it
loads, and says so.

**Environment:** `NDM_PIPELINE` selects the pipeline file
`<template>.ndm.$NDM_PIPELINE.pipeline` (default `default`); `NDM_RERUN=1`
starts the run state and the gates over; `NDM_RERUN_STEPS=<key|node>[,...]`
runs those steps again (see below); `NDM_START_LOG=1` is `--log`. Set for each step:
`NDM_NODE`, `NDM_NODE_PARAMS`, `NDM_UPSTREAM_PARAMS`, `NDM_ROUND`, `NDM_BASE`, `NDM_GATES`.

## See also

- [Pipeline overview](../pipeline.md) — what the plugins do, in order
- [ndmanager → Pipeline tab](../../ndmanager/README.md#pipeline-tab--editable-node-graph) — building and saving pipeline files
- [Design: `ndm_start` as the pipeline root](../../design/ndm-start-root.md)
- [`ndm_functions`](ndm_functions.md) — `step_completed`, exit codes, session listing

---

*Part of the [ndmanager-plugins](../README.md) reference.*
