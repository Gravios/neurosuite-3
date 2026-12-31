# 3. Multi-round curation with fiber-kit (two cleaning rounds)

Before: [1. Processing the raw `.dat`](raw-dat-processing.md) and
[2. Spike ELT](spike-elt.md); their steps are the first nodes of this
workflow's pipeline file.

Clean a recording in rounds from one pipeline file. First remove the EMG.
Then, in round 1, sort and curate, and subtract the curated units. Detect again
at lower thresholds, because the large spikes are gone. Sort that second round,
curate it, and subtract it too. Finally make the LFP from what is left. The
whole chain is one pipeline file. It stops where you curate. It never keeps more
than two recordings on disk, or three files of that size with the round's `.fil`,
and when it is done no `.fil` is left.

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
| 1 | `rat01-e.dat` | `rat01-e.fil`, `rat01-e.res.standard.N`, `rat01-e.spk.standard.N` (raw), `rat01-e.spk.stderiv.N`, `rat01-e.clu.stderiv.N` |
| 2 | `rat01-es1.dat` | `rat01-es1.fil`, `rat01-es1.res.standard.N`, …, `rat01-es1.clu.<fiber-kit method>.N` |
| LFP | `rat01-es1s2.dat` | `rat01-es1s2.lfp` |

`ndm_stripdat` subtracts **in place**: `rat01-e.dat` becomes `rat01-es1.dat`,
and the round's `rat01-e.fil` is removed (`retireFil: no` keeps it). Only the
raw and the newest cleaned recording are on disk, with at most the current
round's `.fil`: three recording-size files at any step, and no `.fil` once the
last round is subtracted.
`rat01.lineage` records every step. `ndm_lineage show rat01-es1s2` prints
the chain. `ndm_lineage replay rat01-es1` rebuilds a retired recording
from the raw one, for instance to look at round 1's traces again.

## The pipeline

[`templates/pipelines/two-round-cleaning.pipeline`](../../templates/pipelines/two-round-cleaning.pipeline)
holds the chain. Copy it as `rat01.ndm.default.pipeline` beside the parameter file
`rat01.yaml`, in the directory that holds the session directory `rat01/` (with `rat01/rat01.dat`),
and open it in ndmanager's
[Pipeline tab](../ndmanager/README.md#run-flow-multi-nodes-loops-gates) -- or choose it there in the
**Preset** combo. *Two cleaning rounds with the cluster-gates sort*
([`two-round-cluster-gates.pipeline`](../../templates/pipelines/two-round-cluster-gates.pipeline)) is the
same chain with fiber-kit's `cluster-gates` profile in both rounds: in round 1 curate its `fc_cluster_final`,
in round 2 `r1`. (Since fiber-kit 0.200.0 the profile goes on after `fc_cluster_final`: the spikes no row holds become rows and its last stage is `fc_cluster_grown_final`, a [stage with added rows](../ndmanager-plugins/formats/addedrows.md). The strip and `fiber-rounds` do not read such a stage, so `fc_cluster_final` stays the one to curate in a round; `fc_cluster_grown_final` is the one to curate in a sort that is not stripped.) It ends with a [last pass](#the-last-pass) that takes out what the rounds left. The first one:

- **Extract Spikes** is a multi-node with rows `standard` and `stderiv`.
- *PCA* `standard` hangs on row 1, and two *PCA* nodes (`stderiv`, `stderivex`) hang on row 2.
- The **loop** `L1` runs two rounds:
  - *Detect Spikes* takes `thresholdFactor` 4.5 in round 1 and 3.5 in round 2 (the loop's table);
  - KiloKlustaKwik sorts in round 1, fiber-kit in round 2 (`rounds:` on each node);
  - fiber-kit writes `fiber-kit-r2.yaml` from its `klusters` profile (`profile`, `profileFile`; the profile
    the ground-truth sorts were made with) and runs with it;
  - in round 2, fiber-kit's `rounds` profile gives the new spikes to round 1's units before the gate and merges the rounds after it ([below](#merging-the-rounds)).
- The **gate** pauses each round for curation. *Strip DAT* subtracts the curated units (`subtractionMode: knn`, `method: stderiv`): from each spike the median of the 100 spikes of its unit nearest in time, with every collided spike [held out](../ndmanager-plugins/commands/ndm_stripdat.md#which-spikes-make-a-template), those with a second spike within 4 samples too (`pairFit`). `method` names the sort; the waveforms it subtracts are the raw ones (`.spk.standard.N`, from the `standard` row of *Extract Spikes*).
- The strip of round 1 leaves the spikes that are in no unit (clusters 0 and 1, and the reserved clusters of a fiber-kit sort) in the recording, so round 2 can detect and sort them. The strip of the **last round** takes them out too, each with its stored window (`stripRest: windows`, from the loop's table), so no detected spike stays in `rat01-es1s2.dat`. See [`ndm_stripdat`](../ndmanager-plugins/commands/ndm_stripdat.md#the-last-round-the-spikes-that-are-not-stripped).
- *Strip DAT* takes out the whole spike (`lowPart: yes`): the `.spk` waveforms are high-passed, and without it what the spikes have below that filter stays in the recording and in the LFP. `rat01-es<r>.dat.low` lists, per unit, what was found and what is left. Set it to `no` to compare. [How it works](../ndmanager-plugins/commands/ndm_stripdat.md#the-part-of-a-spike-below-the-filter).

Run it from that directory (`ndm_start rat01` processes the directory named like the parameter file):

```bash
ndm_start rat01                           # runs to the gate of round 1, exits 12
ndm status rat01                          # where the run is, and the command to go on
#   curate rat01-e.clu.stderiv.N in Klusters
ndm_gate --release n11@r1 rat01           # (or Release gate in the Pipeline tab)
ndm_start rat01                           # strip round 1, round 2 up to its gate
#   curate rat01-es1.clu.stderiv.N.r1 (round 2, given to round 1's units)
ndm_gate --release n11@r2 rat01
ndm_start rat01                           # merge the rounds, strip round 2, then the LFP
```

> **Changing a node after it ran deletes files.** When you change a node's parameters and run
> `ndm_start` again, that step is run again and its outputs are replaced: filtered data, features
> and the like are removed and made anew, and a sort is made anew with the one that was there
> (also a curated one) kept as `<file>.prev`. `NDM_RERUN=1` does this for every step. `ndm_start`
> and `ndm status` warn before it happens
> ([`ndm_start`](../ndmanager-plugins/commands/ndm_start.md#the-pipeline-file)).

Each run skips the steps the earlier runs finished (`rat01/rat01.ndm.default.state`).
[`ndm status rat01`](../ndmanager-plugins/commands/ndm.md#ndm-status) shows the stage at any
time, also while a step runs: *running n9@r1 (klustakwik, round 1 of 2) on rat01-e*, *paused at
gate n11@r1* with the release command, *finished*; and every step as done, pending, failed or stale.
A gate with `waitFor: newer:${base}.clu.*` opens by itself once you save the
curated `.clu` (in a `units` databank the pattern needs the group directories,
`units/*/*/${base}.clu.*`).

## Merging the rounds

Round 2 finds spikes that round 1 missed, and most of them belong to round-1
units. fiber-kit's `fiber-rounds` stage (fiber-kit 0.106 or later; its
`rounds` profile) does the assignment, so the old units are not sorted a
second time. The template runs it twice in round 2:

- **n14, before the gate** (`FK_ROUNDS_DO=assign`). Each round-2 spike is
  judged against round 1's curated units: `rat01-e`'s newest `.clu`, with
  examples from round 1's raw `.spk`. fiber-cnn's net (or the nearest
  template, without JAX) names a unit, and the answer counts only when
  subtracting it leaves a residual as small as a round-1 spike's own.
  - A refractory guard and a per-unit cap keep the residues of the
    subtraction and over-absorbing units out.
  - The result is `rat01-es1.clu.stderiv.N.r1`. A spike given to a unit is in
    that unit's cluster, with the same id as in round 1. Residues are in one
    cluster above round 1's ids. The rest keep their cluster from round 2's
    fiber-kit sort (`FK_ROUNDS_IN=fc_unmix`).
- **Curate** that stage in Klusters at the gate of round 2. Round 2's *Strip DAT*
  reads it (`cluStage: r1` in round 2, from the loop's table).
- **n15, after the gate** (`FK_ROUNDS_DO=merge`). Both curated rounds become
  one sort on round 1's base, stage `rounds`: `rat01-e.res.N.rounds`,
  `.clu.stderiv.N.rounds`, `.spk…rounds`, `.rnd…rounds` (each spike's round)
  and the `.fet` through round 1's PCA basis.
  - A round-2 cluster keeps its id only when it is a round-1 unit the assign
    step could give spikes to. Any other cluster, such as one Klusters made in
    round 2, gets a new id.
  - The stage holds full copies of round 1's rows;
    [`process_compactstage`](../ndmanager-plugins/commands/process_compactstage.md)
    turns it into an [added-rows stage](../ndmanager-plugins/formats/addedrows.md).
  - The merge runs **before** round 2's *Strip DAT*: the pipeline has an edge
    from n15 to the strip (n12). It cuts the records of the round-2 spikes near
    a round-1 spike from round 2's `.fil`, which the strip then retires. If the
    merge fails, the strip waits for it. Without the edge the two steps had no
    order of their own and ran in the order the file lists its nodes.
  - The merged sort has **no `.fil` under it**. Round 1's strip retired
    `rat01-e.fil`, and the merge does not make it again (`FK_ROUNDS_REFIL=off`
    on n15): the `.fil` is not needed once the pipeline is done. Making it means
    replaying `rat01-e.dat` and filtering it, a fourth and a fifth
    recording-size file on disk while that runs and four once it is done.
    Klusters opens the merged stage from its own files, and cuts a moved
    round-2 row near a round-1 spike from the stage's `.spkx`. To realign or
    re-featurize other rows there, or to see its traces, make the `.fil` by
    hand: `ndm_lineage refil rat01-e`. fiber-kit's merge runs that command
    itself when the override is left out (its default, `FK_ROUNDS_REFIL=auto`).

The guards, the ids and the merge rules are in fiber-kit's `docs/stages.md`
(`fiber-rounds`).

## The last pass

After the last round the recording still holds spikes that have no row: a
second spike beside one that is subtracted now, and what a detection finds only
on the cleaned recording. *Two cleaning rounds with the cluster-gates sort*
ends with a pass that takes them out, four nodes after its loop:

| Node | Step | Runs on | What it does |
|---|---|---|---|
| n19 | *High-pass* | `rat01-es1s2` | filters the recording the last round made, as the rounds do |
| n20 | *Detect Spikes* | `rat01-es1s2` | detects once more; its `thresholdFactor` is the pass's one setting |
| n21 | *Extract Spikes* | `rat01-es1s2` | cuts the raw windows (`method: standard`) |
| n22 | *Strip DAT* | `rat01-es1s2` | takes every detection's stored window out, without a sort: `rat01-es1s2s3.dat` |

- The strip has `cluStage: base` and `allowNoClusters: yes`. There is no `.clu`
  on that base, so every detected spike is subtracted with its stored window. It
  names no `round`: its code is the next one, `s3`. Without `cluStage: base` it
  would look for the stage that the fiber-kit step before it ends with.
- The pass's detections stay on disk, unsorted, as `rat01-es1s2.res.<method>.N`
  and `rat01-es1s2.spk.standard.N`: a place to look for units that no round
  sorted.
- The LFP is made from `rat01-es1s2s3.dat`.
- On disk during the pass: the raw recording, `rat01-es1s2.dat` and
  `rat01-es1s2.fil`. Its strip removes that `.fil`, so the raw recording and
  `rat01-es1s2s3.dat` are left.
- The pass filters, detects and extracts the whole recording once more. To leave
  it out, disable the four nodes: the LFP is then made from `rat01-es1s2.dat`.
- To add it to another pipeline file, the first preset included, put the same
  four nodes between the loop's *Strip DAT* and *LFP*.

## See also

[`ndm_start`](../ndmanager-plugins/commands/ndm_start.md#the-pipeline-file) ·
[`ndm_gate`](../ndmanager-plugins/commands/ndm_gate.md) ·
[`ndm_lineage`](../ndmanager-plugins/commands/ndm_lineage.md) ·
[`ndm_stripdat`](../ndmanager-plugins/commands/ndm_stripdat.md) ·
[Iterative refinement](iterative-refinement.md)
