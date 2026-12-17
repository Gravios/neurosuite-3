# `ndm_gate` — a stop point in a pipeline (pause until curation is done)

## Synopsis

```bash
ndm_gate [session.yaml]                 # as a pipeline step (ndm_start)
ndm_gate --release KEY [session.yaml]   # let the run go past gate KEY
ndm_gate --release --force KEY [session.yaml]   # also before the run reaches it
ndm_gate --list [session.yaml]          # the gates and their state
```

## Description

A gate node in a [pipeline file](ndm_start.md#the-pipeline-file) pauses the run where a
person has to act: curate a round's sort in Klusters before its units are
subtracted, check a recording. `ndm_start` stops there with exit 12. On its
next run it skips the steps done before. It runs the gate again, which then
lets the run go on once:

- **`waitFor: manual`** (default): the gate was released with
  `ndm_gate --release KEY`. `KEY` is printed when it pauses, e.g.
  `n11@r1` (node, loop round; `#<row>` for a gate that runs once per row). A key that no run waits at is
  refused, with the keys that wait listed (a mistyped key would release
  nothing); `--force` releases it in advance.
- **`waitFor: newer:<pattern>`**: a file matching the pattern, in the
  session's directory, is newer than the gate's first arrival.
  `${base}` is the [signal base](ndm_lineage.md) the gate runs on and
  `${round}` its loop round, so `newer:${base}.clu.*` waits for a curated
  `.clu` of that round. It can also be released by hand.

A pipeline's gates are recorded in `<session>.ndm.<pipeline>.gates`, one
line per event: `<key>`, `arrived`, `released` or `reset`, the ISO time, the
epoch time. `ndm_start` writes `reset` when a step before a released gate ran
again: the gate then waits anew, counting from its next arrival. The last line of a key holds. `ndm_start` passes the file in
`NDM_GATES`; outside it, `NDM_PIPELINE` names the pipeline (default
`default`), as for `ndm_start`. `ndm_start` with `NDM_RERUN=1` moves the
file to `*.prev`: the gates of a run started over pause again.

The file is in the session's directory, where `ndm_start` runs the steps.
`ndm_gate --release KEY rat01` and `--list rat01` work both there and one
level up, beside `rat01.yaml` where `ndm_start rat01` is typed: when there is
no gates file beside the parameter file, the one in `rat01/` is used.
[`ndm status`](ndm.md#ndm-status) names the waiting gate and prints the
release command.

## Parameters

| Name | Default | Meaning |
|---|---|---|
| `waitFor` | `manual` | `manual` or `newer:<pattern>` |
| `note` | *(empty)* | What to do; printed when the gate pauses (`${round}` is replaced). |
| `id` | `gate` | The key when run on its own (`ndm_start` sets `NDM_NODE`). |
| `curatedStage` | *(empty)* | What the gate records as the curated sort when it opens (below): empty, the `.clu` saved while it waited; a stage name (`${round}` is replaced), that stage's `.clu`; `none`, nothing. |

### The curated sort

When the gate opens (released by hand, or `newer:` matched) it records, per
spike group of its base, which `.clu` is the curated sort in
`<session>.lineage` ([`ndm_lineage curate`](ndm_lineage.md#the-curated-sort-of-a-base)):
by default the group's `.clu` (any method, any stage) saved after the gate's
first arrival, the newest -- what was curated while the run waited.  A group
with none saved gets no record (said in the log).  [`ndm_stripdat`](ndm_stripdat.md)
and fiber-kit's rounds read it, so a loop table no longer has to name the
stage each round strips with (`cluStage`).

Exit 0 when the gate is open, 12 when it waits, 1 on a bad `waitFor`.

## See also

[`ndm_start`](ndm_start.md) · [`ndm_lineage`](ndm_lineage.md) ·
[Pipeline overview](../pipeline.md)
