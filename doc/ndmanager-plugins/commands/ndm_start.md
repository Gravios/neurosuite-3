# `ndm_start` — batch pipeline orchestrator (template → per-directory runs)

## Synopsis

```bash
ndm_start [template.yaml] [base1 base2 ...]
NDM_PIPELINE=<name> ndm_start [template.yaml] [base1 ...]
ndm_start --unlock [template.yaml] [base1 ...]     # remove the run lock of a run that is over
```

**Input:** a template parameter file (`.yaml` or `.yml`) in the
current directory, the data directories `<base>-<suffix>/` beside it, and
optionally a pipeline file `<template>.ndm.<name>.pipeline`

**Output:** one directory `<base>/` per recording day holding `<base>.yaml`,
one `<session>.yaml` per session, every file the dispatched plugins write, and
(with `log`) a log file `<base>-YYYY-MM-DD-HH:MM:SS.log` in the current
directory

## Description

`ndm_start` runs a list of `ndm_*` plugins over every recording directory under
the current directory. It does no processing itself: it prepares each
directory, decides which plugins to run and in which order, and calls them one
after another.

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
`<prefix>-YYYYMMDD-nn-<description>-<suffix>[-NNN].<ext>`. The suffixes come
from the `suffixes` parameter (a leading `-` is ignored).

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
directory above and says so. Otherwise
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
5. Run the plugins (see [Modes](#modes)), then return to the parent directory.

Edit the template, not `B.yaml`: a re-run offers to overwrite `B.yaml` with the
template. Answer `n` to keep changes made inside `B/` — including the channel
groups that [`ndm_setupgroups`](ndm_setupgroups.md) writes into `B.yaml`.

### Modes

The source of the plugin list is chosen once, before the directory loop, in
this order:

| # | Mode | Used when | Plugin order |
|---|---|---|---|
| 1 | Pipeline file | `<template>.ndm.<name>.pipeline` exists in the current directory (or, for one session, in `<template>/`) and lists at least one plugin | Topological sort of the file's graph |
| 2 | In-YAML graph | `programs[0]` of the template is `ndm_start` | Order of `programs:` |
| 3 | Legacy flags | neither of the above | Fixed sequence gated by the flag parameters |

The chosen mode is printed (`ndm_start: pipeline file '…'`, `in-YAML graph
mode`, or `legacy flag mode`).

**1 — Pipeline file.** `<name>` is `$NDM_PIPELINE`, or `default` when the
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
- **Run state.** `B.ndm.<name>.state` records each step as running, done, failed,
  missing or paused, with a digest of its type, signal base and parameters,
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
- **Limit.** ndmanager's Plugins tab (and **Apply**) shows one entry per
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

Edges to unknown ids are ignored. If the file parses to an empty list,
`ndm_start` warns and falls back to mode 2/3. When `NDM_PIPELINE` names a file that does
not exist, `ndm_start` stops with an error instead of running another
pipeline; a missing `default` file just selects mode 2/3.

```bash
ndm_start RadialMaze.yaml                          # RadialMaze.ndm.default.pipeline
NDM_PIPELINE=best ndm_start RadialMaze.yaml        # RadialMaze.ndm.best.pipeline
```

**2 — In-YAML graph.** Every `programs:` entry after `ndm_start` is run, in
file order. There is no
`enabled` field here: an entry in the list is run. `templates/template.yaml`
starts with `ndm_start` and lists every plugin, so a session copied from it
unchanged runs all of them; trim `programs:` or use a pipeline file. A
`general` entry is not a plugin and is skipped with a "not found on PATH"
warning.

In modes 1 and 2, each plugin is classed as per-session or per-directory:

- **Per-session** — `ndm_ncs2dat`, `ndm_smr2dat`, `ndm_aom2dat`,
  `ndm_smr2evt`, `ndm_nev2evt`, `ndm_extractleds`, `ndm_transcodevideo`,
  `ndm_extractchannels`, `ndm_mergedat`, `ndm_resample`. Run as `plugin S`
  once per session, in graph order, inside the session loop (step 4).
- **Per-directory** — everything else. Run as `plugin B` once per directory
  after all sessions. A plugin that is not on `PATH` is skipped with a warning.

The flag parameters do not gate anything in these modes; only `suffixes` and
`log` are used.

**3 — Legacy flags.** The fixed sequence of the original `ndm_start`:

| Flag | Steps |
|---|---|
| `wideband` | per session: `ndm_resample` for each `B-<suffix>.dat` present, then `ndm_mergedat`, `ndm_extractchannels` |
| `events` | per session: `ndm_smr2evt` / `ndm_nev2evt` for each `B-<suffix>.smr` / `.nev` present |
| `video` | per session: `ndm_transcodevideo`, `ndm_extractleds` |
| `concatenation` | `ndm_concatenate`, when `.dat` files other than `B.dat` exist |
| `spikes` | `ndm_hipass`, `ndm_detectspikes`, `ndm_extractspikes`, `ndm_pca` |
| `lfp` | `ndm_lfp` |
| `clean` | [`ndm_clean`](ndm_clean.md) |

In this mode the per-session steps are called with the directory base `B`, not
the session name `S`, and no format conversion (`ndm_smr2dat`,
`ndm_ncs2dat`) is run; for per-session work, use mode 1 or 2.

### Failures and re-runs

Each plugin is judged with `step_completed`: exit 0, 10 (outputs exist) and 11
(inputs missing) count as success, anything else as failure.

- **Mode 1:** a step that fails (or exits 11) stops the steps that depend on
  it (`<key> (<plugin>): not run, <key> did not complete`); the others run.
  A gate that pauses ends the directory's run; `ndm_start` then exits 12.
- **Mode 2:** a failure prints `'<plugin>' failed for '<B or S>';
  continuing` and the next plugin runs. A failed `ndm_pca` does not stop
  `ndm_lfp`, but later steps that need its output will skip with exit 11.
- **Mode 3:** a failure ends the current flag's block (e.g. a failed
  `ndm_detectspikes` skips `ndm_extractspikes` and `ndm_pca`); the next block
  still runs.

`ndm_start` is safe to re-run. Every plugin checks for its outputs first and
exits 10 if they exist, so a second run skips what is done and resumes at the
first step whose outputs are missing. To redo a step, delete its outputs (or
use that plugin's `overwrite` / `--force` option where it has one). `ndm_start`
exits 12 when a gate paused a run, else 0; read the log for the steps.

### Logging

With `log: true`, all output of each directory (stdout and stderr) is copied
with `tee` to `B-YYYY-MM-DD-HH:MM:SS.log` in the current directory. The file
holds terminal colour codes; read it with `less -R` or `cat`.

## Parameters

Set in the template's `ndm_start` program block (see
[parameters](../parameters.md)). In a pipeline file, the `ndm_start` node's
`params` are not read.

| Name | Default | Meaning |
|---|---|---|
| `suffixes` | — | Space-separated directory suffixes, e.g. `wideband filtered`. The first one finds the bases. Mandatory while `wideband` or `events` is true (the default); needed in every mode to list sessions and find bases. |
| `log` | `true` | Copy each directory's output to a log file. The template sets `false`. |
| `wideband` | `true` | Mode 3: resample, merge and extract channels. |
| `events` | `true` | Mode 3: convert `.smr` / `.nev` events. |
| `video` | `true` | Mode 3: transcode video, extract LEDs. |
| `concatenation` | `true` | Mode 3: concatenate the day's sessions. |
| `spikes` | `true` | Mode 3: high-pass, detect, extract, PCA. In every mode, `true` with no `spikeDetection.channelGroups` prints a warning. |
| `lfp` | `true` | Mode 3: create the `.lfp`. |
| `clean` | `false` | Mode 3: run `ndm_clean`. |

```yaml
- name: ndm_start
  parameters:
    - name: suffixes
      value: nlx
      status: Mandatory
    - name: log
      value: 'false'
      status: Mandatory
```

**Environment:** `NDM_PIPELINE` selects the pipeline file
`<template>.ndm.$NDM_PIPELINE.pipeline` (default `default`); `NDM_RERUN=1`
starts the run state and the gates over. Set for each step in mode 1:
`NDM_NODE`, `NDM_NODE_PARAMS`, `NDM_UPSTREAM_PARAMS`, `NDM_ROUND`, `NDM_BASE`, `NDM_GATES`.

## See also

- [Pipeline overview](../pipeline.md) — what the plugins do, in order
- [ndmanager → Pipeline tab](../../ndmanager/README.md#pipeline-tab--editable-node-graph) — building and saving pipeline files
- [Design: `ndm_start` as the pipeline root](../../design/ndm-start-root.md)
- [`ndm_functions`](ndm_functions.md) — `step_completed`, exit codes, session listing

---

*Part of the [ndmanager-plugins](../README.md) reference.*
