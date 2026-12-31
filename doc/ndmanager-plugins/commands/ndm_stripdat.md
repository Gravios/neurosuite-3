# `ndm_stripdat` — subtract sorted spikes from a recording (`<base>.dat` → `<base>s<round>.dat`)

## Synopsis

```bash
ndm_stripdat [session.yaml]
```

**Input:** `base.dat` — the session, or a [signal base](ndm_lineage.md) such as
`session-e`; per group `base.res.N` and `base.spk.N` (required),
`base.clu.N` (optional); with `method`, `base.res.<method>.N`,
`base.clu.<method>.N` and the raw waveforms `base.spk.standard.N`; optional
`base.strip.N` sidecars, `session.dat.drift.P` drift signals and the YAML
`units:` block

**Output:** `<base>s<round>.dat` (`session-s1.dat`, `session-es1.dat`,
`session-es1s2.dat`; recorded in `session.lineage`, with `<base>s<round>.yaml`
linked to the session's parameter file), or `session-spkclean.dat` with
`naming: legacy`; `base.autostrip.N` lists generated from the YAML curation

## Description

Runs `process_subtractspikes`, which subtracts each selected spike's
waveform from `base.dat` and writes the result to the next [signal
base](ndm_lineage.md): the base with the units of round *r* subtracted,
`<base>s<r>`. *r* is `round`, else 1 + the highest round already in the base.
The raw recording is never modified. A cleaned input (`session-e.dat`,
`session-es1.dat`) is subtracted **in place** (`inPlace: auto`): it becomes
the output, so only the raw and the newest cleaned recording are on disk. An
interrupted in-place run leaves `<output>.partial` and the step refuses to
start until the input is rebuilt with `ndm_lineage replay`.

Two rounds run on two bases: round 1 on `session-e` (the sort under
`session-e.*`) writes `session-es1.dat`; filter, detect and sort it as
`session-es1`, and round 2 on `session-es1` writes `session-es1s2.dat`.
On a signal base the YAML `units:` block is not used for `autoStrip`
(it does not say which base's sort a unit belongs to); give the clusters by
sidecar or `stripClusters`.

The cleaned file is used by:

- [`ndm_lfp`](signal-processing.md), run on the base (`ndm_lfp
  session-es1s2` writes `session-es1s2.lfp`); run on the session it takes
  the newest spike-cleaned base (or `session-spkclean.dat`) instead of
  `session.dat` when it exists (unless `inputExtension` names another source);
- [`ndm_redetectspikes`](ndm_redetectspikes.md), which looks for spikes
  hidden under larger neighbors in the first pass.

The per-group files are read under their **untagged** names
(`base.res.N`, `base.spk.N`, `base.clu.N`), or with `method` set under the
sort's names: `base.res.<method>.N` (any detection method's, as every step
finds it) and `base.clu.<method>.N` (strict; see
[file naming](../formats/naming.md)).

**The waveforms are always the raw ones**, whatever the method:
`base.spk.standard.N`, else the untagged `base.spk.N`. The recording is raw, and
an extractor writes `base.spk.<method>.N` in its own domain (`stderiv`: the
spatial and temporal derivative), so the sort's own waveform file does not
cancel a spike: subtracted, it leaves the spikes in and alters the recording.
The step names the file it reads. A group that has the sort's waveform file
but no raw one stops the step (exit 11): extract it with `method: standard`.

Every group in `spikeDetection.channelGroups` must have its `.res` and `.spk`,
otherwise the script exits 11 without writing anything. A group without a
`.clu` (or whose `.clu` length does not match the `.res`) is stripped with its
raw waveforms, all spikes included.

If the output already exists and `overwrite` is not `true` (or the step would
run in place), the step is skipped (exit 10). A cleaned recording that was
subtracted in place is gone (`SESSION-e.dat` became `SESSION-es1.dat`): run on
it again, the step says so and is skipped too (exit 10). To subtract that round
again, remove the newer one first (two recordings at most stay on disk), rebuild its input with
`ndm_lineage replay SESSION-e`, and run the step again. The lineage then holds a second record of the
base, marked `remade`.

When `session.dat.drift.P` (written by
[`ndm_estimatedrift`](ndm_estimatedrift.md)) exists for the group's probe, it
is passed for drift compensation; `P` is the 1-based position of the group's
`probeId` in the YAML `probes:` list (1 when there is no such list).

### Subtraction modes

| `subtractionMode` | Method |
|---|---|
| `raw` (default) | Subtract each spike's own `.spk` snippet. Near-exact cancellation at spike windows, leaving a "hole" in the noise; no modeling, fast. It removes everything inside each stripped window, including spikes the detector missed there (collision partners within its dead time), so a re-detection cannot find those; use `model` when it should. |
| `model` | Per-cluster templates: Layer 1 (mean template scaled by L2 projection, ISI-based burst templates) or Layer 2 (asymmetric-exponential PC1 shape model) when the cluster has enough spikes. Templates are built from spikes without overlapping neighbors. Each spike's template is fitted in amplitude and in a sub-sample shift (up to half a sample, by a slope term; `process_subtractspikes --no-subsample-shift` turns the shift off). Preserves the noise baseline; suited to LFP extraction. |
| `knn` | Model mode with local templates: each spike's template is the per-sample median of the `knnK` spikes of its unit nearest to it in time, the spike itself left out and every [collided spike held out](#which-spikes-make-a-template). The unit is the spike's `.clc` child within its cluster (`knnBy: atom`; its cluster when there is no `.clc` of the right length) or its cluster (`knnBy: cluster`). Follows drift, slow shape change and clusters holding several cells without a model; no drift shift is applied. The neighbors are not chosen by likeness to the spike, which would copy its noise and any small spike on it into the template. The amplitude and sub-sample fit, `cleanedSpk` and `pairFit` are model mode's; a child with fewer than 10 other clean spikes takes its cluster's, a cluster with fewer keeps model mode's cluster template. |
| `botm` | Bayes-optimal template matching (Pröpper 2015, §3.4): noise covariance *C* from between-spike periods, matched filter *f* = *C*⁻¹ξ per cluster, amplitude *a* = (xᵀf)/(ξᵀf). Preserves the baseline; slower than `model` (one covariance inversion per group). |

`model`, `knn` and `botm` need a `.clu`; without one the group falls back to raw
subtraction. In `model` mode every spike is fitted once, before the
recording is read; a cluster with fewer than 5 spikes (too few to model) is
subtracted with its stored windows.

A stored window is set into the recording, as the recording minus the stored
waveform, after the group's fits are subtracted. It is not added up. So where
two stored windows overlap, or a fitted unit's window overlaps one, the shared
samples lose the stored signal once. This holds for `raw` mode, for a group
without a `.clu`, for a cluster too small to model and for
[`stripRest: windows`](#the-last-round-the-spikes-that-are-not-stripped).

### Collision-cleaned windows

With `cleanedSpk: yes` (`model` mode), each group also gets
`<group base>.spk.dc.<g>` (`X.spk.standard_dc.N` when the raw waveforms are
`X.spk.standard.N`: the name follows the file read):
every spike's window with every other subtracted spike's fitted template
removed and its own spike left in. This is DARTsort's collision-cleaned
waveform (the residual plus the spike's own fit). It has the `.spk`'s layout
and row order, so `ndm_pca` and Klusters can use it as a waveform space. A
window with no other spike in it is written unchanged.

Cleaning removes only spikes that are rows. Run it after
[`ndm_redetectspikes`](ndm_redetectspikes.md) has made rows of the spikes the
first detection missed. On 0316 group 7 (minutes 30–45), with the hidden
spikes added as rows, the unit spikes whose window leaves more than 1,028 ADU
against their unit's template fell from 3,069 to 2,517. On the windows it
changed, 15-nearest-neighbour unit identity rose from 0.807 to 0.832. Without
the added rows it changed 3.6 % of windows and 4 % of those spikes.

### Which spikes make a template

A collided spike makes no template, in `model`, `knn` and `botm` mode. Collided is:

- a spike with another detected spike in its window;
- a row the sort records as a collision: two classes in the stage's [`.eap`](../formats/eap.md) (written by
  fiber-kit's `fiber-place-collided`, Klusters' **Mark Collisions**, `ndm_decomposecollisions`). A stage without
  its own takes the group's; without that, the other stages' of the group are read, whose rows are the same;
- with `pairFit: yes` in `knn` mode, a spike found to hold a second one within `pairMaxLag` samples: the local
  templates are made again without these.

In `knn` mode there is no exception. In `model` and `botm` mode a cluster of which under 30 % are clean falls
back to a trimmed mean of all its spikes.

On 0312 group 6 the leftover of a spike less its template hardly changes from 75 neighbors on (its energy is
within 0.4 % from 75 to 200, 1 % more at 50, 3 % more at 25), and over 200 the units that drift most get worse.

### Near-synchronous partners

A spike of another unit within about 3 samples of a detected spike sits on
its trough, so neither the first detection nor a re-detection after
subtraction finds it. With `pairFit: yes` (`model` mode), each unit spike is
also fitted jointly with one partner: every other unit's mean template at
every lag up to `pairMaxLag`, the best one kept. The fit is joint because
fitting one template and then the next fails at such lags (Hall, Herzfeld &
Lisberger 2021). The partner is accepted when:

- its lag is within `pairMaxLag` (lags 2 further are searched, so a partner
  further out is not fitted at the edge with the wrong time);
- its gain on the mean template is between 0.5 and 2;
- the fit improves by more than the controls do, per host unit, at their
  (1 − `pairFpr`) quantile. The controls are the same fit with the partner
  templates sign-flipped, and with the spike's own template as its partner
  2 or more samples away (a neuron cannot fire twice that close). Both
  measure how much of a spike's own shape variability a partner template
  absorbs.

An accepted partner is subtracted when its unit is stripped, and it is taken
out of the cleaned windows. Every accepted partner is listed in
`<outputDat>.pairs`, a tab-separated file with the columns `group` (the
electrode group's number, from its `.res` name), `row`,
`time`, `unit`, `partner_unit`, `lag`, `partner_time`, `partner_gain`,
`delta` (the improvement, in units of the cluster's residual variance per
sample) and `threshold`.

On 0316 group 7 (minutes 30–45) it accepted 251 partners. The controls
predict about 34 of them to be false, and the units' cross-correlograms
expect at most 169 real ones, so an estimated 65 to 86 % are real. Most of
the false ones are partners of the largest unit, whose spikes vary most. The
troughs over 1,200 ADU left at unit spikes fell from 254 to 131. Treat the
list as one to review, not as spikes to add.

### The part of a spike below the filter

The `.spk` waveforms are cut from the high-passed recording, and the recording
they are subtracted from is not high-passed. So what a spike has below the
filter's edge, and what lies outside the `.spk` window, stays in the
recording, and in the LFP made from it. `lowPart: yes` (`knn` mode) subtracts it too.

- It is measured on the recording being stripped, for every spike a template
  can be made from: the window from 1 ms before to 2.5 ms after the spike,
  less the signal interpolated under it from 10 ms on each side, less the
  spike's `.spk` waveform. The interpolation is the best linear one for the
  recording's own spectrum (generalized least squares). This is the local
  form of the model of Zanos, Mineault & Pack 2011
  ([doi](https://doi.org/10.1152/jn.00642.2010)): a spike of limited length on
  a background of known spectrum.
- Each spike loses the mean of this over its template's own neighbors (the
  `knnK` nearest in time, itself left out,
  [collided ones held out](#which-spikes-make-a-template)), times its fitted
  amplitude. An accepted [partner](#near-synchronous-partners) loses its unit's.
- What is subtracted in the `.spk` window's band is the same as without it.
- A spike taken out with its stored window (`stripRest`, a cluster with too
  few spikes, a group without a sort) has no template, so its low part stays.
- It takes more memory: for each such spike 3.5 ms of the group's channels
  as 16-bit samples, about twice the `.spk`.

Both two-round pipeline files set it, in both rounds.

**The table `<outputDat>.low`** (tab-separated) says what it did:

- `#band` lines: the power of the recording per group and band (1–30, 30–80,
  80–140, 140–200, 200–420 Hz) before and after the step, and the change in
  percent. The change is that of the whole step.
- one line per unit, on its largest channel: `peak` of the whole spike;
  `low_part`, the largest value of the part the `.spk` waveform does not hold,
  which stays without the option; `left`, the largest value of what is left
  now. `left` is measured on `checked` spikes that no template was made from
  (the collided ones, 30 to 1,000 of them; `-` with fewer), so it does not
  follow from how the template is made. `chance` is the same measured 70 to
  190 ms away from those spikes: what the averaging alone leaves. A `left` far
  above `chance` means the unit's waveform does not fit the window, or the
  sort is mixed there.

Limits: a field that is the same around every spike of a unit within those
3.5 ms cannot be told from the spike and goes with it. The spikes of cells
that were not detected stay.

On three simulated recordings (4 channels, 200 s, 8 cells each, waveforms of
CA1 cell models, firing locked to theta, gamma and ripples, 420 Hz filter) the
strip without it removed 7 to 17 % of the spikes' power below 200 Hz, with it 63
to 97 %. The error left in the ripple band (140–200 Hz) fell from 11–38 % of the
LFP's power there to 0.8–1.8 %. The lowest of these is a cell whose waveform begins
2 ms before its trough, outside the window. It has not been measured on a real
wideband recording yet.

### Which clusters are stripped

For each group the first match wins:

1. `session.strip.N` — hand-written list, one cluster ID per line; blank
   lines and `#` comments allowed.
2. `session.autostrip.N` — when `autoStrip` is `true` and the YAML `units:`
   block has at least one unit for the group whose `quality` matches
   `qualityTags` (case-insensitive, trimmed). The file is regenerated on
   every run with a provenance header; edit `session.strip.N` instead.
3. `stripClusters`.

If the group is curated in `units:` but no unit matches `qualityTags`, no
`autostrip` file is written and `stripClusters` applies. To strip nothing for
such a group, create an empty `session.strip.N`.

`stripClusters` accepts:

| Value | Clusters stripped |
|---|---|
| `default`, `-` or empty | the units: every cluster except 0 (artifact), 1 (MUA) and the [reserved ids](../formats/clu.md#reserved-ids) |
| `all` | every cluster, including 0, 1 and the reserved ids |
| `2,3,5` | the listed IDs (a reserved id that is listed is stripped) |
| `@/path/to/file` | IDs read from the file, one per line |

A reserved cluster (16777116 to 16777215) holds spikes a sort did not sort: a
chunk fiber-kit left out, or the collided spikes that fit no unit (16777215,
R99 in Klusters). It is a mixture, so its template would be subtracted from
spikes it does not fit. By default its spikes stay in the recording, where
the next round can detect them, and the step's log gives their number. With
`pairFit` such a cluster is neither a partner nor a host.

**The sort must be of the group's rows**: one entry per spike of the group's
`.res`. A `.clu` that is named and is not there, cannot be read or has another
number of entries stops the step before the recording is touched; the message
gives both counts. It used to be a warning, after which every detected spike of
the group was subtracted with its stored window, clusters 0 and 1 and the
reserved ones included. A [stage with added rows](../formats/addedrows.md)
(Klusters' *Add Residual Spikes as Clusters*, fiber-kit's `fiber-pursue` and
`fiber-partner-rows`, and the stages made from theirs: `fc_cluster_grown_final`) is
such a sort, and is refused by name: strip with the stage it was made from, and
curate that one. To subtract every spike of a group on purpose, give it no
`.clu` (`allowNoClusters: yes`).

### The last round: the spikes that are not stripped

`stripRest` says what happens to the spikes of the clusters that are not
stripped: by default 0, 1 and the reserved ids, and with a list every cluster
that is not on it.

| Value | Those spikes |
|---|---|
| `no` (default) | stay in the recording, where the next round can detect and sort them |
| `windows` | each one's stored window (`.spk`) is taken out of the recording |

Use `windows` in the last round, after which the recording is to hold no
detected spike. Such a cluster is a mixture and has no template to subtract.
The stored window is the spike as the extraction cut it from the filtered
recording, so the window loses that band and keeps the slow signal under it.

- The window's samples are set to the recording minus the stored waveform,
  after the group's other subtractions. They are set and not added up, as
  every stored window is: a sample that two such windows share, or that a
  stripped unit's window shares, loses the stored signal once.
- A spike with no row is not touched: a second spike beside a stripped unit's
  spike stays, and so does anything below the detection threshold. A second
  spike inside a window that is taken out goes with it.
- It works in every `subtractionMode`. The log gives the number of such
  spikes by kind (cluster 0, cluster 1, reserved, other clusters), and the
  lineage records `stripRest: windows`.

Both two-round pipeline files set it in their last round.

**A last pass for the spikes with no row.** After the last round, filter the
recording it made, detect once more, extract the raw windows, and run this step
with no sort: `cluStage: base` and `allowNoClusters: yes`, no `round` (the next
one). Every detection's stored window is then taken out: the second spike beside
a stripped one, and what a detection finds only on the cleaned recording.
`two-round-cluster-gates.pipeline` has it as four nodes after its loop; see
[the workflow](../../workflows/two-round-cleaning.md#the-last-pass).

## Parameters

Set in the `ndm_stripdat` block (see [parameters](../parameters.md)):

| Name | Default | Meaning |
|---|---|---|
| `redetectSpikes` | `no` | `yes`: run [`ndm_redetectspikes`](ndm_redetectspikes.md) after writing the cleaned file. |
| `stripClusters` | `default` | Fallback cluster list (see above). |
| `stripRest` | `no` | `windows`: take the stored window of every spike that is not stripped out of the recording, for [the last round](#the-last-round-the-spikes-that-are-not-stripped). `no`: leave those spikes in. |
| `overwrite` | `false` | `true`: regenerate the output even if it exists (not in place). |
| `naming` | `lineage` | `lineage`: write the next [signal base](ndm_lineage.md), `<base>s<round>.dat`. `legacy`: `session-spkclean.dat`. |
| `round` | *(next)* | The round *r* of `s<r>`; default 1 + the highest in the base, or `NDM_ROUND`. |
| `inPlace` | `auto` | `auto`: in place for a cleaned input, a copy for the raw recording. `yes` / `no` force it (`yes` is refused on the raw recording). |
| `cluStage` | `""` | The curated stage whose `.clu` is read, e.g. `r1`: `SESSION.clu.<method>.N.r1`, as Klusters saves a stage. A missing stage file stops the step (it would otherwise strip without clusters). Empty: the curated sort recorded for the base and group in `<session>.lineage` ([`ndm_gate`](ndm_gate.md#the-curated-sort) records it when released; it must be a `.clu` of this group and method, beside it, else it is not used); without one, in a pipeline run, the stage the nearest fiber-kit step ends with; by hand, the `.clu` itself. `base`: the `.clu` itself. |
| `retireFil` | `yes` | After an in-place run, remove the input's `.fil` (`session-e.fil`, filtered for the round just subtracted), recorded in the lineage as `retiredFil`. `no` keeps it. A copy keeps it. Its `.fil.params` stays: `ndm_lineage refil` makes the `.fil` again (fiber-kit's round merge does by default, for Klusters; the two-round pipeline files switch that off). |
| `method` | *(empty)* | The sort's method token: its `.res.<m>.N` and `.clu.<m>.N` are read. The waveforms are the raw ones whatever the method (`.spk.standard.N`, else `.spk.N`). Empty: the untagged names. |
| `subtractionMode` | `raw` | `raw`, `model`, `knn` or `botm`; anything else is an error. |
| `knnK` | `100` | `knn` only: neighbors in time per template, at least 10. The template's noise is about 1.25 sd / sqrt(`knnK`). |
| `knnBy` | `atom` | `knn` only: `atom` (the spike's `.clc` child within its cluster) or `cluster`. |
| `botmRidge` | `1e-3` | `botm` only: fraction of trace(*C*)/dim added to the covariance diagonal before inversion. Raise it if inversion fails on short recordings. |
| `cleanedSpk` | `no` | `model` and `knn` only. `yes`: also write the [collision-cleaned windows](#collision-cleaned-windows). |
| `pairFit` | `no` | `model` and `knn` only. `yes`: fit [near-synchronous partners](#near-synchronous-partners) and list them in `<outputDat>.pairs`. |
| `pairMaxLag` | `3` | Largest partner lag in samples. |
| `pairFpr` | `1e-3` | Share of the control fits above the acceptance threshold, per host unit. |
| `lowPart` | `no` | `knn` only. `yes`: subtract also [the part of each spike below the filter](#the-part-of-a-spike-below-the-filter) of the `.spk` waveforms, and list it in `<outputDat>.low`. For a recording the LFP is made from. |
| `autoStrip` | `true` | Generate `session.autostrip.N` from the YAML `units:` block. Not done when the session has no YAML. |
| `qualityTags` | `good,great,excellent` | Comma-separated `quality` labels that count as strip-worthy for `autoStrip`. |

`nChannels`, `samplingRate` and `nBits` (default 16) come from
`acquisitionSystem`; `channels`, `nSamples` and `peakSampleIndex` of each
group from `spikeDetection.channelGroups`.

## Typical iterative workflow

```
ndm_extractemg  s                           # s-e.dat
ndm_hipass s-e → detect → extract → pca → sort s-e  → (curate in Klusters)
ndm_stripdat    s-e                         # s-e.dat becomes s-es1.dat (round 1)
ndm_hipass s-es1 → detect (lower thresholds) → extract → pca → sort s-es1 → (curate)
ndm_stripdat    s-es1                       # s-es1.dat becomes s-es1s2.dat (round 2)
ndm_lfp         s-es1s2                     # s-es1s2.lfp
```

## See also

- [`ndm_redetectspikes`](ndm_redetectspikes.md) — usual next step
- [Iterative refinement](../../workflows/iterative-refinement.md) — strip → re-detect → re-sort recipe
- [BOTM subtraction](../../design/subtractspikes-botm.md), [model vs BOTM](../../design/modeling-l1-vs-botm.md) — design notes
- [`.sub`](../formats/sub.md) — the record of what a strip subtracted, per group (`process_subtractspikes --sub-record`; the step has no parameter for it yet)
- [Pipeline overview](../pipeline.md)

---

*Part of the [ndmanager-plugins](../README.md) reference.*
