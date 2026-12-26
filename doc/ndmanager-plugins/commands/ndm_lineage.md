# `ndm_lineage` — the cleaning history of a recording (signal bases, `.lineage`, replay)

## Synopsis

```bash
ndm_lineage parse BASE
ndm_lineage child BASE CODE
ndm_lineage strip-target BASE [ROUND]
ndm_lineage current SESSION
ndm_lineage ensure-yaml BASE
ndm_lineage record BASE --parent P --step S --code C [--round R] [--node N]
                   [--in-place] [--input FILE ...] [--param K=V ...] [-- COMMAND ...]
ndm_lineage curate BASE --group G [--files GB] [--stage S | --after EPOCH] [--gate KEY] [--node N]
ndm_lineage curated BASE GROUP
ndm_lineage show BASE
ndm_lineage replay BASE [--dry-run]
ndm_lineage refil BASE [--keep-dat] [--dry-run]
```

`BASE` and `SESSION` are paths without an extension (`<dir>/<name>`), as a
step's `$session`.

## Signal bases

A cleaned recording is a **signal base** `<session>-<lineage>`. `<lineage>`
lists the cleaning steps in the order they were applied, one code each:

| Code | Step | Written by |
|---|---|---|
| `e` | EMG component removed | [`ndm_extractemg`](ndm_extractemg.md) |
| `s<r>` | units sorted in round *r* subtracted | [`ndm_stripdat`](ndm_stripdat.md) |
| `c`, `a`, `w` | reserved: common reference, artifact blanking, whitening | — |

```
rat01.dat          the raw recording (never modified)
rat01-e.dat        EMG removed               round 1 is sorted under rat01-e.*
rat01-es1.dat      + round-1 units           round 2 is sorted under rat01-es1.*
rat01-es1s2.dat    + round-2 units           ndm_lfp rat01-es1s2 -> rat01-es1s2.lfp
```

Every product of a signal takes its base: `rat01-e.fil`,
`rat01-e.res.stderiv.7`, `rat01-es1.clu.fc_cnn.7`. The rounds therefore
never collide, and a name reads as its history. The [naming
convention](../formats/naming.md) is unchanged: a base may contain `-`.

A step runs on a signal base through `<base>.yaml`, a link to the session's
parameter file (`ensure-yaml`, made by the steps that write a base):
`ndm_hipass rat01-e` reads `rat01-e.dat` and writes `rat01-e.fil`.

A base is recognized as `<root>-<codes>` only when `<root>` has a real (not
linked) parameter file, so a session name that contains `-` (or ends in
`-e`) is still a root.

The programs that open a round's files read the session's parameters from the
root's file, with or without the `<base>.yaml` link: Klusters (a cleaned
round's `.clu`), and every reader through `databank.hpp` (`lineage.hpp`).
The grammar is one table, `lineage_vectors.tsv` (libneurosuite-core's tests,
`contract.yaml`), that `ndm_lineage`, `lineage.hpp`, fiber-kit's
`neuro_io.parse_signal_base` and neurobox's `neurobox.dtype.lineage` all run.

## Two recordings at most

Only the raw recording and the newest cleaned one stay on disk:
`ndm_stripdat` subtracts a cleaned input **in place**. `rat01-e.dat` becomes
`rat01-es1.dat` (via `rat01-es1.dat.partial` while it runs), with
`process_subtractspikes --in-place`. The raw recording is always copied.
The retired signal's per-group files (its sort) stay. A step that is
interrupted in place leaves `.partial`: rebuild the signal with `replay`.

With the `.fil` of the round that is being sorted, that is three
recording-size files. `ndm_stripdat` removes that `.fil` when it carries the
recording on in place (`retireFil`), so none is left after the last round. A
strip of the raw recording itself makes a copy and keeps the raw recording's
`.fil`. The shipped two-round pipeline files, which remove the EMG first,
keep to three at every step (`test_pipeline_three_recordings.sh`). `replay`
puts one more on disk; `refil` up to two while it runs and one once it is done.

## `<session>.lineage`

An append-only YAML list, one entry per base made. Each entry holds:
- `base`, `parent`, `code`, `step`, `round`;
- the pipeline `node`;
- `in_place`;
- `date`;
- `inputs`: the sort's `.res`, `.clu` and strip lists, with an MD5, or size and mtime above 512 MiB;
- `params`;
- the `command` that made it.

The last entry of a base wins. A base made again (a round redone) gets a second entry with `remade: <earlier entries>`; `show` marks it "made again".

### The curated sort of a base

When a gate is released ([`ndm_gate`](ndm_gate.md)), it records which `.clu`
of each spike group is the curated sort of its base: an entry with
`kind: curated` and `base`, `group`, `clu` (relative to the session
directory), `digest`, `gate`, `node`, `date`.  The last one of a base and
group holds; the same file with the same digest again adds no entry.  These
entries are not bases: `show` lists them after the chain, and `current`,
`replay` and `record`'s `remade` count skip them.

`curated BASE GROUP` prints that `.clu` (nothing when none is recorded); it
notes on stderr when the file changed since (edited after the gate) and fails
when it is gone.  Read by [`ndm_stripdat`](ndm_stripdat.md) (no `cluStage`
named) and fiber-kit's rounds (`assign`, `merge`).

`replay` adds a recording. When other cleaned recordings of the session are on disk it warns that more than two will be; remove the newer one first.

## Commands

| Command | Prints / does |
|---|---|
| `parse` | `<root> <code> ...` |
| `child BASE CODE` | the base `CODE` applied to `BASE` makes |
| `strip-target BASE [ROUND]` | `BASE` + `s<ROUND>`; default round 1 + the highest in `BASE`; refuses a round already there |
| `current SESSION` | the newest base whose `.dat` exists, else the session |
| `ensure-yaml BASE` | makes `BASE.yaml` (`.yml`, `.xml`) a link to the root's |
| `record ...` | appends an entry; checks that `BASE` is `CODE` applied to `--parent` |
| `curate BASE --group G ...` | records the curated sort of `G`: `--stage S` that stage's `.clu` (`<GB>.clu.[<method>.]<G>.<S>`; an error when there is none), else the newest `.clu` of the group saved after `--after EPOCH` (nothing recorded when there is none).  `--files GB`: the base of the group's files (databank layout; default `BASE`).  Prints the recorded name |
| `curated BASE GROUP` | the recorded `.clu` of `GROUP` (path), or nothing |
| `show BASE` | the chain from the raw recording, each signal on disk or retired |
| `refil BASE` | makes `BASE.fil` again after the strip retired it: replays `BASE.dat` when it is gone, runs `ndm_hipass BASE` with the settings in `BASE.fil.params` (without one: the pipeline's or the session's, with a warning), and removes the replayed `.dat` again (`--keep-dat` keeps it), so two recordings are on disk once it is done.  Refuses a `.fil` filtered from another input than `.dat`.  A failure leaves no replayed `.dat` and no partial `.fil`.  Prints the `.fil` last; `--dry-run` only says what it would do.  fiber-kit's round merge runs it by default, so Klusters can read the signal under the merged sort; the shipped two-round pipeline files switch that off (`FK_ROUNDS_REFIL=off` on the merge node), because the `.fil` is not needed once the pipeline is done and a fourth and a fifth recording-size file are on disk while it is made |
| `replay BASE` | rebuilds `BASE.dat`: from the newest ancestor on disk, runs each recorded command in the session directory, with `NDM_REPLAY=1` (the step makes its base even where the lineage says it was carried on, and `record` keeps the base's first record); warns when an input's digest changed. `--dry-run` only lists them |

Exit 1 on an error, with the reason on stderr.

## See also

[`ndm_stripdat`](ndm_stripdat.md) · [`ndm_extractemg`](ndm_extractemg.md) ·
[`ndm_lfp`](signal-processing.md#ndm_lfp--create-lfp-file-dat--lfp) ·
[file naming](../formats/naming.md)
