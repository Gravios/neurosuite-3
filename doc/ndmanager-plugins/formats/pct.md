# `.pct.<method>.N[.stage]` — the tree of local PCA spaces of a curation (binary)

A curation changes clusters step by step: a merge, a split, a recluster. Each cluster after
each step can be looked at in a space of its own: the per-channel PCA fitted on that cluster's
spikes alone (as Klusters' *Local PCA of the Selection* does). The `.pct` keeps those spaces as
a tree. A node is one cluster after one step: the basis fitted on its spikes, with the
eigenvalues of every channel. Its parents are the nodes of the clusters its spikes came from.

Read top-down, the tree is the lineage of the clustering, and the space each cluster was seen
in. Why keep the spaces? On sirotaA-jg-000005-20120312 group 8 (stderiv_C5), the group-wide
per-channel basis captures a median 88 % of a cluster's own top-3 variance per channel (worst
channel 82 %). For the children of those clusters it captures 83 % (worst 75 %), while the parent
cluster's basis captures 91 % (86 %). The axes turn as a cluster is cut down.

**Naming.** Named like the `.clu` it belongs to, `.clu.` swapped for `.pct.`:
`<base>.pct.<method>.<group>[.<stage>]`. `<method>` is the waveform space the bases were fitted
in.

## Nodes

| Field | Meaning |
|---|---|
| `id` | Unique in the file |
| `parents` | The nodes the cluster's spikes came from; none for a root |
| `source` | Who recorded the node: `klusters`, `fiber-kit` |
| `session`, `step` | Klusters: the curation log's `session_id` and `action_idx` of the step ([`.cur`](../../klusters/README.md#curation-logging)); fiber-kit: its stage and step |
| `action` | `ROOT` (the whole group), `OPEN` (a cluster first used with members no node has), or the step: the curation log's action names (`GROUP`, `SPLIT`, `RECLUSTER`, `RENUMBER_PARTIAL`, ...), or fiber-kit's |
| `cluster`, `layer` | The cluster id after the step (-1: the whole group); 0 the `.clu`, 1 the children (`.clc`) |
| `status` | 0 kept, 1 undone (the step was taken back) |
| `nSpikes`, `tFirst`, `tLast` | The cluster's spike count and time span after the step |
| `members` | A hash of the cluster's rows (`membersHash`: order-free, independent of the cluster id). A cluster is found again by it after a rename or an undo, and a cluster whose members a step left as they were gets no new node |
| `nFit` | Spikes the basis was fitted on (evenly through the cluster, at most 3,000 by default); **0: an alias**. This is a step that renamed the cluster without moving a spike: it has no basis of its own and uses its first parent's |
| `maxShift`, `meanAbsShift` | The alignment's search range and the mean shift it applied (samples) |
| basis | `nCh`, `data2use`, `recShift`, `nComp`, the transform (`method`, `nInputChannels`) as in a [`.pca`](pca.md); per channel the mean and the `nComp` eigenvectors, fitted on the **aligned** spikes |
| spectra | Per channel every eigenvalue (`data2use` of them, descending): aligned, and as stored |

**Alignment.** Before the fit each spike is shifted by up to `maxShift` samples (4 by default)
to best match, in least squares, the mean of the cluster's spikes on its two largest channels.
This is done twice, the mean being taken again after the first pass. A sample shifted past the
record's end takes the record's edge value. Unaligned, a cluster's leading local components are
its alignment jitter and slow drift (cluster 227 of group 8, 2026-11-25). Both spectra are kept,
so how much of a node's variance was jitter can be read off.

## Klusters

With the curation log on (any method but `standard`), Klusters records the tree as it curates.
- **Nodes made.** Every logged step that changes members makes a node for each cluster it leaves
  whose members no node has: merges, splits, reclusters, region deletes, spike moves, watershed,
  child-layer edits. A realign or nudge moves no spike between clusters and makes none.
- **Renames.** A cluster is found by its members (`members`), so a rename — T, a sort, the
  renumber after a merge — makes none either.
- **Parents.** A node's parents are the nodes of the step's clusters it took spikes from.
- **OPEN nodes.** A cluster a step starts from that no node has gets an `OPEN` node from `ROOT`
  first, fitted on its members as they are then.
- **Undo.** An undone step's nodes are kept with status 1; the clusters it changed are found
  again by their members, as the nodes from before it.
- **Fitting.** On a thread of its own at idle priority (it never slows a realign or a recluster), from a copy of the rows, in the `.clu`'s own space: its
  `.spk` and the window and components of its `.pca` (else the whole record, and the shown
  components per channel). At most 3,000 spikes per node, aligned within ±4 samples; `ROOT` on
  20,000, not aligned.
- **Saving.** The tree is held in memory and written by Save in the same commit as the `.clu`.
  An existing `.pct` that cannot be read, or is of another space, is left as it is, and nothing
  is recorded for that clustering (the log says why).

## fiber-kit

fiber-kit (0.81) records one per pipeline step: `fiber-pipeline` runs `fiber-pcatree record`
after each plan step. A node is made for each `out:` cluster with new members, from the nodes of
the `in:` clusters it took spikes from. It is written as the `out:` stage's `.pct`, carrying on the
`in:` stage's tree when that is of the same space. A Klusters curation of that stage carries on from
it. Its nodes are steps, not the operations inside a step. See fiber-kit's `docs/pipeline.md`.

## Layout

Little-endian. Strings are a `uint32` length followed by the bytes.

| Field | Type |
|---|---|
| magic | `char[4]` `PCTR` |
| version | `uint32` 1 |
| method | string |
| group, nChannels, nSamples | `int32` each (of the `.spk` records) |
| node count | `uint64` |
| per node | `int64` id; `uint32` parent count, `int64` each parent; strings source, session, action; `int64` step; `int32` cluster; `uint8` layer; `uint8` status; `uint16` 0; `int64` nSpikes; `uint64` members; `int32` nFit; `int64` tFirst, tLast; `int32` maxShift; `float32` meanAbsShift |
| per node with `nFit` > 0 | `int32` nCh, data2use, recShift, nComp, method, nInputChannels; then per channel `float32` mean[data2use], eigenvectors[data2use × nComp] (component-major), eigenvalues aligned[data2use], as stored[data2use] |

A node is 10–15 KB for an 8-channel, 52-sample window, so a curation of a thousand steps is a
few MB. A file with bytes after its last node is not read.

**Shared with fiber-kit.** `golden.pct.1` (every value exact in float32) is written by the C++
writer, and fiber-kit's writer reproduces it byte for byte. `pct_fit_case.spk` holds integer
records from a formula; `pct_fit_case.pct` is `fitNode`'s fit of them. Both implementations fit
it again: spectra and means within 10⁻⁴ of the largest eigenvalue, and each component whose
eigenvalue stands apart from the next. These files are in `test/golden/` of both repositories,
and their hashes are in `contract.yaml` (contract 5, `pct` version 1).

**Writers / readers.** `neurosuite::pcatree` in `libneurosuite-core`
(`neurosuite/core/pcatree.hpp`): `read`, `write`, `fitNode`, `membersHash`, `pathForClu`; `Tree::basisOf`
(an alias's basis), `Tree::childrenOf`.
