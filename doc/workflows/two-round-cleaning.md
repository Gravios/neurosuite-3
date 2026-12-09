# Two cleaning rounds (EMG, round 1, round 2, LFP)

Clean a recording in rounds from one pipeline file. First remove the EMG.
Then, in round 1, sort and curate, and subtract the curated units. Detect again
at lower thresholds, because the large spikes are gone. Sort that second round,
curate it, and subtract it too. Finally make the LFP from what is left. The
whole chain is one pipeline file. It stops where you curate, and it never keeps
more than two recordings on disk.

```
rat01.dat ──ndm_extractemg──► rat01-e.dat ──round 1──► rat01-es1.dat ──round 2──► rat01-es1s2.dat ──ndm_lfp──► rat01-es1s2.lfp
                               sort: rat01-e.*           sort: rat01-es1.*
```

## The names

A cleaned recording is a [signal base](../ndmanager-plugins/commands/ndm_lineage.md):
`<session>-<lineage>`. The lineage lists the steps in order: `e` is the EMG
removed, and `s<r>` is round *r*'s units subtracted. Every product of a round
takes its base, so the rounds never collide:

| Round | Runs on | Its files |
|---|---|---|
| 1 | `rat01-e.dat` | `rat01-e.fil`, `rat01-e.res.standard.N`, `rat01-e.spk.stderiv.N`, `rat01-e.clu.stderiv.N` |
| 2 | `rat01-es1.dat` | `rat01-es1.fil`, `rat01-es1.res.standard.N`, …, `rat01-es1.clu.<fiber-kit method>.N` |
| LFP | `rat01-es1s2.dat` | `rat01-es1s2.lfp` |

`ndm_stripdat` subtracts **in place**: `rat01-e.dat` becomes `rat01-es1.dat`,
and the round's `rat01-e.fil` is removed (`retireFil: no` keeps it). Only the
raw and the newest cleaned recording are on disk, with at most the current
round's `.fil`.
`rat01.lineage` records every step. `ndm_lineage show rat01-es1s2` prints
the chain. `ndm_lineage replay rat01-es1` rebuilds a retired recording
from the raw one, for instance to look at round 1's traces again.

## The pipeline

[`templates/pipelines/two-round-cleaning.pipeline`](../../templates/pipelines/two-round-cleaning.pipeline)
holds the chain. Copy it beside the session as
`rat01.ndm.default.pipeline` and open it in ndmanager's
[Pipeline tab](../ndmanager/README.md#run-flow-multi-nodes-loops-gates):

- **Extract Spikes** is a multi-node with rows `standard` and `stderiv`.
- *PCA* `standard` hangs on row 1, and two *PCA* nodes (`stderiv`, `stderivex`) hang on row 2.
- The **loop** `L1` runs two rounds:
  - *Detect Spikes* takes `thresholdFactor` 4.5 in round 1 and 3.5 in round 2 (the loop's table);
  - KiloKlustaKwik sorts in round 1, fiber-kit in round 2 (`rounds:` on each node);
  - fiber-kit writes `fiber-kit-r2.yaml` from its `best` profile (`profile`, `profileFile`) and runs with it.
- The **gate** pauses each round for curation. *Strip DAT* subtracts the curated units (`subtractionMode: model`, `method: stderiv`).

Run it from the session's parent directory:

```bash
ndm_start rat01                           # runs to the gate of round 1, exits 12
#   curate rat01-e.clu.stderiv.N in Klusters
ndm_gate --release n11@r1 rat01           # (or Release gate in the Pipeline tab)
ndm_start rat01                           # strip round 1, round 2 up to its gate
#   curate rat01-es1.clu.*.N
ndm_gate --release n11@r2 rat01
ndm_start rat01                           # strip round 2, then the LFP
```

Each run skips the steps the earlier runs finished (`rat01.ndm.default.state`).
A gate with `waitFor: newer:${base}.clu.*` opens by itself once you save the
curated `.clu` (in a `units` databank the pattern needs the group directories,
`units/*/*/${base}.clu.*`).

## Merging the rounds (planned)

Round 2's units are spikes that were hidden under round 1's, so most of them
belong to round-1 units. The plan is a fiber-kit step that does the
assignment:

1. Train fiber-cnn on the curated round-1 units (`rat01-e.spk` and `.clu`).
2. Classify each round-2 spike, using its collision-cleaned window
   (`ndm_stripdat cleanedSpk: yes`), as one of those units or as new.
3. Write the result as an [added-rows stage](../ndmanager-plugins/formats/addedrows.md)
   of round 1's sort, so Klusters shows the merged sort for curation.

It is not built yet.

## See also

[`ndm_start`](../ndmanager-plugins/commands/ndm_start.md#modes) ·
[`ndm_gate`](../ndmanager-plugins/commands/ndm_gate.md) ·
[`ndm_lineage`](../ndmanager-plugins/commands/ndm_lineage.md) ·
[`ndm_stripdat`](../ndmanager-plugins/commands/ndm_stripdat.md) ·
[Iterative refinement](iterative-refinement.md)
