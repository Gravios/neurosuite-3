# `ndm` — one command for the steps

## Synopsis

```bash
ndm <step> [arguments]            # run ndm_<step>: ndm detectspikes = ndm_detectspikes
ndm create [flat|hierarchy] [session]  # a new SESSION.yaml from the project template (= ndm init)
ndm status [session]              # where the run of a pipeline file is
ndm configure [session]           # open the session in ndmanager
ndm list probes [session]         # probes: entries, their files, the groups on them
ndm list spikegroups [session]    # spike groups: channels, window, site positions
ndm list programs [session]       # the steps under programs:, with the values set
ndm list clusters [session] [-g GROUP] [--stage STAGE] [-m METHOD]
                                  # the sorts on disk; of one sort, the spikes of each cluster
ndm list steps                    # every step, by stage
ndm help [step]                   # the overview, or the step's own help
ndm version [--json]              # neurosuite-3's version, the contract with fiber-kit, the lexicon
ndm doctor [--json]               # check the installation
ndm completion bash|zsh|install   # tab completion: print the script, or install it
```

`[session]` is `SESSION.yaml` (the extension may be left out) or the session
folder, as a word or as `-s/--session SESSION`. Every listing, `status`,
`version` and `doctor` take `--json`. The words, options and exit codes are
those of the command-line lexicon `ndm` shares with fiber-kit's `fk`, FreeDLC's
`fdlc` and mufasa ([cli-lexicon](https://github.com/Gravios/cli-lexicon);
`cli-lexicon.toml` at the top of the source tree). Without it, the session is the one named after the current folder, as
for every step: in `rat01-20261015/` it is `rat01-20261015.yaml`. The steps' options are
lowercase words joined by `-` (`--input-extension`, `--method-order`, `--res-file`, `--res-method`,
`--all-methods`, `--wire-diameter-um`, `--estimate-known`); the camelCase spellings they had
(`--inputExtension`, ...) still work, and are no longer shown.

## Description

`ndm` is a front end to the `ndm_*` steps and to ndmanager; apart from
`ndm init`, it changes nothing itself.

- **`ndm <step> [arguments]`** runs `ndm_<step>` with the arguments unchanged,
  so `ndm pca 3 --method stderiv` is `ndm_pca 3 --method stderiv`. The full name
  works too (`ndm ndm_pca`). The step is looked up beside `ndm` first (where an
  install puts them), then on `PATH`. A step that does not exist is refused
  with the closest names ("did you mean: detectspikes …"), exit status 2. The
  deprecated aliases (`extractspikes_sdiff`, `extractspikes_stderiv`,
  `pca_stderiv`) still run but are not listed.
- **`ndm init [flat | hierarchy] [session]`** writes a new `SESSION.yaml` from the
  project template ([below](#ndm-init)).
- **`ndm status [session]`** shows where a pipeline run is ([below](#ndm-status)).
- **`ndm configure [session]`** starts `ndmanager` with the session; without one,
  ndmanager opens the current folder's session itself.
- **`ndm help`** (or `ndm` alone) prints the usage and every step by stage, with
  one line each. **`ndm help <step>`** prints the step's own `--help`.
- **`ndm list steps`** prints the same step table.

### `ndm init`

```bash
ndm init [flat | hierarchy] [--template FILE] [--force] [SESSION]
```

Writes `SESSION.yaml`: a copy of the project template (`templates/template.yaml`,
the file ndmanager's *File > New from Project Template* uses), comments included,
with today's date in `generalInfo.date`.

```console
$ ndm init hierarchy rat01
ndm: wrote rat01.yaml (from /home/me/.local/share/ndmanager/templates/session-template.yaml)
  layout: hierarchy (each spike group's files in units/probe_NNNN/spk_group_NNNN/)
  next: fill in the empty fields: ndm configure rat01.yaml
```

- **`SESSION`** is a name or a path (`rat01`, `rat01.yaml`, `data/rat01`). The file
  is written where that says: `ndm init rat01` writes `rat01.yaml` into the current
  folder, beside a session directory `rat01/`, which is where
  [`ndm_start`](ndm_start.md) expects it. Without `SESSION`, the file is named after
  the current folder and written into it. The directory must exist.
- **`flat`** (the default): every file of the session is in the session directory.
  The file gets no `databank:` key, which is what flat means.
- **`hierarchy`**: each spike group's files are in
  `units/probe_<PPPP>/spk_group_<GGGG>/`. The file gets
  `databank: {layout: units, version: 1}` after its `parameters:` block
  ([databank layout](../formats/databank.md)). The programs make the directories
  when they write into them. A session that has files already is moved with
  [`ndm_databank migrate`](ndm_databank.md), not with `init`.
- `--flat` and `--hierarchy` do the same as the words. The word is the layout only
  as the first argument, so a session called `flat` is `ndm init flat flat` or
  `ndm init ./flat`.
- **`--template FILE`** copies `FILE` instead. Without it the template is
  `$NEUROSUITE_SESSION_TEMPLATE`, else `share/ndmanager/templates/session-template.yaml`
  of the install (beside `ndm`, then `$XDG_DATA_HOME`, `$XDG_DATA_DIRS`), else
  `templates/template.yaml` of the source tree `ndm` is run from. A template that has
  a `databank:` key keeps it, unless a layout is named.
- **An existing `SESSION.yaml`** (or `.yml`) is kept and the command exits 1.
  `--force` replaces a `.yaml` and keeps the old one as `SESSION.yaml.prev`.

Exit status: 0; 1 when the file exists, the directory or the template is missing, or
the path has a blank; 2 for a wrong command line.

### `ndm version`, `ndm doctor`

```bash
ndm version [--json]
ndm doctor [--json]
```

`ndm version` prints neurosuite-3's version, the contract number it keeps with
fiber-kit (`contract.yaml`) and the version of the command-line lexicon it keeps
(`cli-lexicon.toml`); an install reads them from `share/neurosuite-3/`.

`ndm doctor` checks the installation, one line each: every step of the table
found, python3 with PyYAML and numpy, `ndmanager`, `klusters`, `neuroscope`,
KiloKlustaKwik on `PATH`, the project template, the tab completion (and whether
it was made by this version), the session named after the current folder.
`FAIL` lines make the exit status 1; `warn` lines do not.

Exit status: 0; 1 when a check fails; 2 for a wrong command line.

### `ndm completion`, `ndm install completion`

```bash
ndm completion bash | zsh
ndm install completion [--shell bash|zsh] [-n | --dry-run]
```

`ndm completion` prints the completion script, stamped with the version (zsh: the
bash script through `bashcompinit`); `ndm install completion` installs it in
`~/.local/share/bash-completion/completions/ndm`, adding a line that sources it
to `~/.bashrc` (`~/.bash_profile` on macOS, `~/.zshrc` for zsh) only where
bash-completion does not load it by itself. A startup file is copied to
`<file>.ndm-backup` before its first change.

### `ndm status`

```bash
ndm status [--pipeline NAME] [--short | --json] [SESSION [DIRECTORY ...]]
```

Where the run of a [pipeline file](ndm_start.md#the-pipeline-file) is. It reads the pipeline file, the
run's `.state` and its `.gates`, and changes nothing. Run it where you run `ndm_start`
(beside the parameter file, with the same arguments), or inside the session directory with
no argument.

```text
$ ndm status rat01
rat01: pipeline default (rat01.ndm.default.pipeline)
Stage:    paused at gate n11@r1 (gate, round 1 of 2) on rat01-e, since 2026-12-10 14:36
          curate round 1 in Klusters, then ndm_gate --release <key>
Go on:    ndm_gate --release 'n11@r1' rat01, then ndm_start rat01
Progress: 9 of 24 steps done

  before the loop
    + n2       extractemg                rat01        done         2026-12-10 13:02  4 min
  L1 round 1 of 2
    + n3@r1    hipass                    rat01-e      done         2026-12-10 13:09  7 min
    + n4@r1    detectspikes [standard]   rat01-e      done         2026-12-10 13:12  3 min
    ...
    + n9@r1    klustakwik [stderiv]      rat01-e      done         2026-12-10 14:36  1.2 h
    | n11@r1   gate                      rat01-e      waiting      2026-12-10 14:36
    . n12@r1   stripdat [stderiv]        rat01-e      pending
  L1 round 2 of 2
    . n3@r2    hipass                    rat01-es1    pending
    ...
```

- **Stage** is one of: *not started*; *running* a step (since when); *paused at gate*
  (with the gate's note); *gate … is released* (with the next step); *stopped: … failed*
  or *lacked its inputs*; *stopped before* a step (interrupted, or its parameters changed);
  *finished*.
- **Go on** is the command to type next, as it is typed where `ndm_start` is run. Inside the
  session directory it is marked `(in ../)`. For a gate that waits for a file
  (`waitFor: newer:…`) it names the file that opens the gate, then the release by hand.
- **Each step** has its key, its plugin with what tells two nodes of one plugin apart (the
  method, or the profile and its overrides), the [signal base](ndm_lineage.md) it runs on,
  its status, when that was recorded and how long the step took.

| Status | Mark | Meaning |
|---|---|---|
| `done` | `+` | finished; the next run skips it |
| `running` | `>` | an `ndm_start` is in it now |
| `waiting` / `released` | `\|` | a gate the run paused at / one released that the next run passes |
| `pending` | `.` | not run yet |
| `failed` / `missing` | `x` | it failed / lacked its inputs; the next run tries it again |
| `blocked` | `x` | a step it needs did not complete |
| `changed` | `~` | done, but its parameters or base changed in the file: the next run runs it again |
| `stale` | `~` | done from what is no longer there: a step before it changed or ran again, or its recording was replaced ([`ndm_start`](ndm_start.md#the-pipeline-file), *Stale steps*); the next run does not redo it (`NDM_RERUN=1` runs all) |
| `interrupted` | `~` | recorded as running by an `ndm_start` that is gone; the next run runs it again |
| `partial` | `%` | partly done (exit 13: fiber-kit with some spike groups failed); the steps after it ran on what it made, and the next run runs it again for what failed |

A conversion step (`ncs2dat`, `mergedat`, …) runs once per raw piece of the session; its pieces
are listed under it: `+` done, `x` failed, `-` no input of this kind, `>` running.

`--short` prints the stage, how to go on and the progress only. `--json` prints, per
session, `stage` (`state`, `step`, `next`, `done`, `steps`) and every step (`key`, `type`,
`round`, `rounds`, `loop`, `base`, `base_name`, `status`, `time`, `seconds`, `note`,
`detail`), and `text` (`stage`, `go_on`, `progress`: the lines of the report, for a display — the
Pipeline tab shows them). `--pipeline NAME` reads `<session>.ndm.NAME.pipeline` (default `$NDM_PIPELINE`,
else `default`). In a batch, name the directories as for `ndm_start`
(`ndm status tpl.yaml day1 day2`): one report per directory. Without directories, every directory
beside the parameter file in which a run of the pipeline left its state is reported.

A **Warning** line appears when a step's parameters changed since it ran: the next `ndm_start`
runs it again and **replaces its outputs** (files that can be made again are removed; a sort is
kept as `<file>.prev`; see [`ndm_start`](ndm_start.md#the-pipeline-file), *A step run again makes its outputs
again*). `--json` gives it as `text.warning`.

A **Lock** line appears when the session's [run lock](ndm_start.md#the-pipeline-file) is what holds the next
run back: it is held on another host, an `ndm_start` that is gone left its step running, or it is
stale (the next run removes it). `--json` gives it as `lock` (`state`: `alive`, `step`, `stale`,
`other-host`; `pid`, `host`, `since`, `pipeline`).

The pipeline file is found as `ndm_start` finds it: beside the parameter file, else in the
session directory; when both exist and differ, a line on stderr names the one used.

Exit status: 0; 1 when there is no such pipeline file or session directory; 2 for a wrong
option. *Running* is told from the process that wrote the state (`<pid>@<host>`); on another
host the step is shown as running, with a note naming that host.

### `ndm list probes`

One row per `probes:` entry: its id, `probeFile`, `channelOffset`, where the
file was found, vendor and model, shanks, sites, layout, substrate, and the
spike groups on it (`group/shank`, or the entry's `anatomicalGroups` when no
group names a `probeId`). Probe files are found as
[`ndm_setupgroups`](ndm_setupgroups.md) finds them: the session folder,
`probes/` in it, `probeLibraryPath`, `$NEUROSUITE_PROBE_PATH`, then the data
directories. The notes column flags:

- `not found`: no such file on that search path;
- `estimated <date>`: written by [`ndm_estimategeometry`](ndm_estimategeometry.md);
- `template`: a wire-bundle layout drawn, not measured;
- `geometry_backup`: the file keeps an earlier layout.

### `ndm list spikegroups`

One row per spike group: channels (as ranges, e.g. `16-18,20`), how many,
`nSamples`, `peakSampleIndex`, `nFeatures`, `probeId/shankIndex`, where the
site positions come from, and the skipped channels. The positions come from
`sitePositions_um` in the group, the probe file (marked estimated or template),
or nowhere (`none`, or why the probe file did not give them).

### `ndm list programs`

Every step under `programs:`, how many of its parameters have a value, and
those values (long ones cut at 70 characters).

### `ndm list clusters`

```bash
ndm list clusters rat01                                    # every sort (.clu) of the session
ndm list clusters rat01 -g 6                               # those of spike group 6
ndm list clusters rat01 -g 6 --stage fc_cluster_final      # one sort: its clusters
```

Without a choice, one row per `.clu` of the session and of the recordings derived from it (`rat01-e`,
`rat01-es1`, ...), in the session's folder, beside the parameter file and in a databank layout's group
folders: spikes, clusters (0 and 1 aside), the spikes in 0 and in 1, the median cluster and when it was
written. When `-g/--group`, `--stage` and `-m/--method` leave one sort, its clusters instead: the spikes of
each, their share, and the rate between the group's first and last spike. `--stage ''` is the `.clu` without
a stage. `--json` gives every cluster of every sort chosen. Text `.clu` files of old sorts are read too.

### `ndm list groupids`

One line per spike group: its number, a tab, and its channels as ranges
(`16-18,20`). For scripts and the tab completion. The numbers are the ones the steps take.

## Tab completion

In bash, Tab completes:

| After | Completes |
|---|---|
| `ndm ` | `help`, `create`, `init`, `configure`, `list`, `status`, `version`, `doctor`, `completion`, `install` and every step |
| `ndm create ` / `ndm init ` | `flat`, `hierarchy` and the folders; after `-` its options |
| `ndm completion ` | `bash`, `zsh` |
| `ndm install ` | `completion`; then `--shell`, `-n`, `--dry-run` |
| `ndm status ` | the sessions; after `-` its options |
| `ndm list ` / `ndm help ` | the `list` targets / the steps |
| `ndm <step> -` | the step's options, and `--help` |
| `ndm <step> --method ` | the option's values: `standard sdiff stderiv`; `--method-order` 0–3, `--layout` `bundle free` |
| `ndm <step> --input-extension ` | the extensions of the session's files (`dat`, `fil`, `lfp`, …) |
| `ndm <step> ` | session files; for a step that takes a spike group, the session's group numbers too |
| `ndm pca rat01 ` | the group numbers of `rat01.yaml` |

The steps that take a group are those whose usage line names one:
`applydrift` (a source group, then any number of
targets), `autoklusta`, `denoiseuniform`, `estimategeometry`, `klustakwik`,
`localise`, `pca`, `pca_multichannel`, `refeaturize`, `spikecleaner` and
`subcluster_unmatched`. The group numbers come from the session named on the
command line, else the folder's own; nothing is offered without one.

The options are read from the usage line each step prints on a wrong command
line, so a new step or option completes without a change to the completion
script.

## Files

- `ndm` (bash) and `ndm_list.py` (Python 3 with `pyyaml`; it uses
  `probe_geometry.py` and `process_setupgroups.py`), installed with the steps.
- Tab completion: `share/bash-completion/completions/ndm` (see
  [Tab completion](#tab-completion)). bash-completion loads it by name the
  first time `ndm` is completed; without bash-completion, `source` it from
  `~/.bashrc`. It completes `ndm`, not the `ndm_*` names.

## See also

- [Command reference](README.md) — every step
- [`ndm_start`](ndm_start.md) — run a whole pipeline

---

*Part of the [ndmanager-plugins](../README.md) reference.*
