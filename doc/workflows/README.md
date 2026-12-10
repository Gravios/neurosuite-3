# Workflows

Task-oriented walkthroughs that span several programs of the neurosuite-3
toolchain. Each says what to run, in which order, and what is on disk
afterwards, and links to the per-program reference for the details.

## The standard path

From an acquisition file to curated units, in three parts. Each part ends
with the files the next one starts from.

| | Workflow | From → to |
|---|---|---|
| 1 | [Processing the raw `.dat`](raw-dat-processing.md) | acquisition files → `.dat`, the probe in the session file, EMG removed, `.fil`, a first `.lfp` |
| 2 | [Spike ELT](spike-elt.md) | `.fil` → spike times, waveforms and features (`.res`, `.spk`, `.fet`), named and placed so every program finds them |
| 3 | [Multi-round curation with fiber-kit](two-round-cleaning.md) | features → sort, curate, subtract, detect lower, sort again; fiber-kit gives round 2's spikes to round 1's units and merges the rounds; then the spike-free LFP |

Parts 1 and 2 are the first nodes of the pipeline file that part 3 runs
(`templates/pipelines/two-round-cleaning.pipeline`), so the three can be one
run of [`ndm_start`](../ndmanager-plugins/commands/ndm_start.md) with stops
for curation.

## Single tasks

| Workflow | Use when |
|---|---|
| [First-time spike sort](first-time-sort.md) | A new recording, one sort, one curation: convert → preprocess → KiloKlustaKwik → Klusters |
| [Cluster curation](cluster-curation.md) | Working through a `.clu.<method>.N` in Klusters: split / merge / realign / nudge / dipsplit |
| [Re-extract with a lower threshold](re-extract-lower-threshold.md) | Add weak units to a curated sort without re-sorting it |
| [Iterative refinement](iterative-refinement.md) | The strip → redetect → re-sort loop by hand, on the untagged files (the pipeline of part 3 replaces it for new sessions) |
| [Collision decomposition](collision-decomposition.md) | Resolve overlapping spikes after curation |
| [Drift correction](drift-correction.md) | Estimate probe drift from one curated shank, propagate to siblings |
| [Empirical priors](empirical-priors.md) | Train per-probe KiloKlustaKwik defaults from accumulated curation logs |

For per-program reference, see:

- [`../klusters/README.md`](../klusters/README.md)
- [`../kiloklustakwik/README.md`](../kiloklustakwik/README.md)
- [`../ndmanager/README.md`](../ndmanager/README.md)
- [`../ndmanager-plugins/README.md`](../ndmanager-plugins/README.md) (with [per-command pages](../ndmanager-plugins/commands/))
- [`../neuroscope/README.md`](../neuroscope/README.md)
