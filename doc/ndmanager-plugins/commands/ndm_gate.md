# `ndm_gate` — a stop point in a pipeline (pause until curation is done)

## Synopsis

```bash
ndm_gate [session.yaml]                 # as a pipeline step (ndm_start)
ndm_gate --release KEY [session.yaml]   # let the run go past gate KEY
ndm_gate --list [session.yaml]          # the gates and their state
```

## Description

A gate node in a [pipeline file](ndm_start.md#modes) pauses the run where a
person has to act: curate a round's sort in Klusters before its units are
subtracted, check a recording. `ndm_start` stops there with exit 12. On its
next run it skips the steps done before. It runs the gate again, which then
lets the run go on once:

- **`waitFor: manual`** (default): the gate was released with
  `ndm_gate --release KEY`. `KEY` is printed when it pauses, e.g.
  `n11@r1#2` (node, loop round, row).
- **`waitFor: newer:<pattern>`**: a file matching the pattern, in the
  session's directory, is newer than the gate's first arrival.
  `${base}` is the [signal base](ndm_lineage.md) the gate runs on and
  `${round}` its loop round, so `newer:${base}.clu.*` waits for a curated
  `.clu` of that round. It can also be released by hand.

The gates are recorded in `<session>.ndm.gates`, one line per event:
`<key>`, `arrived` or `released`, the ISO time, the epoch time. The last
line of a key holds.

## Parameters

| Name | Default | Meaning |
|---|---|---|
| `waitFor` | `manual` | `manual` or `newer:<pattern>` |
| `note` | *(empty)* | What to do; printed when the gate pauses (`${round}` is replaced). |
| `id` | `gate` | The key when run on its own (`ndm_start` sets `NDM_NODE`). |

Exit 0 when the gate is open, 12 when it waits, 1 on a bad `waitFor`.

## See also

[`ndm_start`](ndm_start.md) · [`ndm_lineage`](ndm_lineage.md) ·
[Pipeline overview](../pipeline.md)
