# `ndm_extractemg` — per-probe EMG removal and EMG events (`.dat` → `-e.dat`, `.res.emg.<probe>`)

## Synopsis

```bash
ndm_extractemg [session.yaml]
```

**Input:** `SESSION.dat`; from the session YAML `acquisitionSystem.nChannels` / `samplingRate`, `probes:` and `anatomicalDescription.channelGroups` (or `spikeDetection.channelGroups`)

**Output:** `SESSION-e.dat`, the [signal base](ndm_lineage.md) `SESSION-e` (+ link `SESSION-e.yaml`, entry in `SESSION.lineage`, link `SESSION.emgclean`; `SESSION-emgclean.dat` with `naming: legacy`); per probe `SESSION.emg.<probe>`, `SESSION.flat.emg.<probe>`, `SESSION.env.emg.<probe>`, `SESSION.bst.emg.<probe>`, `SESSION.res.emg.<probe>`, `SESSION.spk.emg.<probe>`; `SESSION.emg.meta.yaml` — see [EMG files](../formats/emg.md)

## Description

Muscle (EMG) activity is a distant source: it reaches every channel of a
probe in proportion to the channel's gain, in bursts. `ndm_extractemg`
finds it one probe at a time, subtracts it from the recording, and writes
its traces, its bursts and its events (in the layout of spikes). The
program is `process_extractemg`; it follows the labbox MATLAB EMG-removal
toolbox (Chen 2019), with two methods:

- `method: bands` (default) follows the toolbox's steps with covariances
  in place of FastICA, band by band, and subtracts the EMG only in its
  band and only where its envelope says it is. Outside the bursts, and
  under `emgBand`'s low edge, the recording is unchanged.
- `method: ica` is the port of the toolbox's FastICA (deflation, pow3, on
  high-pass filtered data), subtracted above `traceHpFreq` at all times.

### Channel groups

**Per-probe mode.** Each entry of `probes:` with a `probeFile` or a
non-empty `anatomicalGroups` list is one group. Its channels are the
union of the anatomical groups it lists (`anatomicalGroups` holds 1-based
indices into `anatomicalDescription.channelGroups`), keeping only
channels with `skip: 0`. Output files are suffixed with the probe's `id`
field (`SESSION.res.emg.0`, …). A probe with no live channels is skipped
with a warning.

**Fallback.** When no such probe is declared, each
`spikeDetection.channelGroups` entry is one group (all of its channels),
and the outputs are suffixed with the 1-based group number.

Every group needs at least 2 channels, and no channel may belong to two
groups — `process_extractemg` stops with an error otherwise (in the
fallback this rules out spike groups that share channels).

### Processing: `method: bands`

The model of a probe's channels is
x[t,c] = a[c]·(e[t] + r[t]) + local[t,c]: the EMG e and everything else
that has its loading a (r: the reference electrode's own signal, the far
field), and what has spatial structure (the LFP, spikes, noise). No
spatial filter separates e from r; the bursts and the spectrum do.

1. **Bands.** Each channel is split by zero-phase 4th-order Butterworth
   low-passes at `emgBand`'s low edge, the `bandEdges` and `emgBand`'s
   high edge, each applied to what the one before left, so the bands sum
   to the signal exactly. Edges at or over 0.45 × the sampling rate are
   dropped. Under the low edge and over the high edge nothing is removed.
2. **Windows** (pass 1). The power of the probe's channel mean in the
   envelope band (from `envelopeFrom` up) per 0.5 s window. Quiet: under
   the median. Burst: over 4 × the median. Fewer than 3 s of burst
   windows, or a recording under 10 s: nothing is removed.
3. **Covariances** (pass 2). Per band, the channels' covariance in the
   quiet windows, in the burst windows, and in seven bins of the windows
   over the median (every stride-th sample, 8 × the band's upper edge per
   second).
4. **Loading.** The leading eigenvector of the burst − quiet covariance of
   the envelope bands, scaled to mean 1 (so the traces are in `.dat`
   counts). The probe is cleaned only when that excess is one source (its
   leading eigenvalue's share ≥ `minRankOne`) and the loading is flat
   (cos with the uniform vector ≥ `minFlatness`); otherwise the reason is
   reported, the channels are copied unchanged, and the traces are made
   with a uniform loading.
5. **Estimate.** Per band, weights w = C⁻¹a / (aᵀC⁻¹a) from the quiet
   covariance C (1 % diagonal loading): unit gain on the loading, least
   power from everything else. It is the unmixing row an ICA gives for a
   source of loading a, without the search. The estimate of a band is
   w·x; their sum over all bands up to `emgBand`'s high edge is the flat
   component (`.flat.emg`).
6. **Gain** (pass 3). The envelope is the power of the envelope bands'
   estimate over `gainWindowMs`. The EMG's power in a band is
   S = φ·(envelope − its quiet level), φ fitted over the windows of the top
   quarter; N is the band's estimate's power in quiet windows. The band's
   estimate is scaled by `gain: power`, 1 − √(N/(S+N)), which leaves the
   cleaned signal's band power unbiased in the bursts, or `gain: wiener`,
   S/(S+N), the least waveform error (band power comes out low in the
   bursts). Their sum is the EMG (`.emg`); cleaned = raw − a·EMG.
   `gain: full` subtracts the whole flat component at all times and
   frequencies: a re-referencing, which takes r with the EMG.
7. **Bursts.** Where the envelope's power is over `burstFactor` × its
   quiet level; runs closer than four gain windows are joined
   (`.bst.emg`). Events and waveforms as in steps 5–6 of the ica method,
   on the envelope bands' estimate.

The filters run on segments (8 margins of 8 / low edge s, at least 2¹⁵
samples) read with a margin on each side, and every sum is added in
segment order: the outputs do not depend on `chunkSamples` or on the
number of threads.

What it can and cannot remove, measured on 8 minutes of a 64-channel
Buzsaki64 probe at 32.5 kHz (EMG added with a known waveform):

| Band (Hz) | 30–60 | 60–100 | 100–200 | 200–600 | 600–2000 |
|---|---|---|---|---|---|
| EMG / channel power in the bursts | 0.04 | 0.17 | 0.64 | 4.1 | 2.7 |
| Error after cleaning / channel power | 0.03 | 0.10 | 0.19 | 0.52 | 0.27 |
| Measured power / true, uncleaned | 1.05 | 1.14 | 1.63 | 5.2 | 3.7 |
| Measured power / true, cleaned | 1.01 | 1.00 | 1.04 | 1.24 | 1.14 |

In quiet seconds the cleaned recording keeps 98–100 % of its power in
every band. Under 60 Hz the EMG is a small part of what has its loading
and stays; use the burst intervals to leave those times out. A spike on
few channels enters the estimate with its weights: on that probe 0.02–1.6 %
of the peak was subtracted in the bursts; with 8 channels it is several
times that.

Memory: one float32 trace per probe for the events (4 bytes × samples),
and per thread the samples of one segment.

The output gives the model of every probe (windows, the one-source share,
the flatness, and per band the quiet power, the EMG in the bursts and φ)
and the time of the passes (`time: the three passes … events and
waveforms`).

### Processing: `method: ica`

1. **Identification** (per group, groups in parallel). Reads `idDuration`
   seconds of `SESSION.dat` from `idStart`, removes each channel's mean,
   applies a 4th-order Butterworth high-pass at `hpFreq`, drops the
   filter's settling time (4 / `hpFreq` s), keeps every `downsample`-th
   sample (at most 1 000 000), and runs FastICA (pow3, tolerance 1e-4).
   The EMG component is the one whose loading vector is most uniform
   across channels. With `icaSearch: uniform` (the default) FastICA
   extracts that one component only, started from the direction that
   extracts a source equal on every channel, and keeps it when it
   converged and its loading is within cos 0.8 of the uniform vector
   (|Σ A / ‖A‖| ≥ 0.8 √nch). Otherwise, and always with
   `icaSearch: all`, it runs the full deflation search (K =
   max(round(0.8·nch), min(16, nch)) components, seed fixed per group so
   reruns reproduce) and keeps the one that maximises
   |Σ A[:,k] / ‖A[:,k]‖|; if it stops before finding all K components it
   warns and uses those it found. On a synthetic 8-channel recording the
   uniform start found the same component (cos 1.0000) in 3 iterations
   against 6071, and the identification took 0.16 s against 10.5 s; the
   full search spends most of its iterations on Gaussian components that
   never converge.
2. **EMG trace** (streaming, about `chunkSamples` samples per read). Only
   what is common to the channels in proportion to the loading is taken.
   Each channel is de-meaned and high-passed at `traceHpFreq` (default
   `hpFreq`) with a zero-phase 4th-order Butterworth, forward and
   backward, and divided by its loading: r[t,c] = xh[t,c] / A<sub>c</sub>.
   EMG[t] is the mean of r[t,c] over the channels within 3 robust SDs of
   the channels' median at that sample (the median when none is); a
   channel's SD is 1.4826 × the median of |r − median| over the
   identification window. A spike puts its few channels far from the
   median, so it stays out of the trace and is not subtracted. Channels
   with |A<sub>c</sub>| under a quarter of the median are not in the
   estimate (the trace is still subtracted from them). The filter runs on
   segments of 2<sup>15</sup> samples (or 8 margins) with a margin of
   10 / `traceHpFreq` s on each side, so the outputs do not depend on
   `chunkSamples`.
   With `traceMethod: projection` the trace is, as before,
   EMG[t] = Σ<sub>c</sub> (raw[t,c] − μ<sub>c</sub>) · W<sub>c</sub>,
   high-passed afterwards. That weighted sum carries a spike on a few
   channels, and its subtraction copies it onto all of them: on a
   synthetic 8-channel recording with three units (noise SD 20), 11–21 %
   of each unit's peak was removed on its own channel and copies of
   50–72 appeared on channels without it; the robust trace removed
   0.3–1.3 % and left copies of 1–4, and took out the same EMG.
   Without the high-pass the subtraction took the LFP out with the EMG
   (98 % of a volume-conducted theta's power below 20 Hz), and that LFP in
   the trace set a threshold no EMG burst reached. `traceHpFreq: 0` keeps
   the full band; the robust trace then removes the LFP too.
3. **Threshold** = `thresholdFactor` × 1.4826 × median(|EMG|) of the
   trace over the identification window. With `traceMethod: projection`
   and `traceHpFreq: 0` it is taken, as before, from the unfiltered
   identification subsample.
4. **Removal** (a second pass over `.dat`), only when the component is
   flat: cos(A, 1) = |Σ A| / (√n ‖A‖) at least `minFlatness` (0.9).
   clean[t,c] = raw[t,c] − A<sub>c</sub> · EMG[t] on the group's channels
   (the channel mean stays in the signal). A group whose component is not
   flat is copied unchanged, with a warning; its trace and events are
   still written. Channels outside every group are copied unchanged.
   Every group is computed from the original `.dat`, not from another
   group's output.
5. **Events.** |EMG| (high-passed) is smoothed with a boxcar of `envelopeWindowMs`.
   Scanning forward, the first sample at or above the threshold and at
   least `refractoryPeriod` samples after the previous event opens a
   search window of `peakSearchLength` samples; the envelope maximum in
   it is the event time. Scanning resumes `refractoryPeriod` samples
   after that event.
6. **Waveforms.** For each event, a window of `nSamples` samples (peak at
   `peakSampleIndex`) on the group's channels is cut from the original
   `SESSION.dat` — not the filtered `.fil` and not the cleaned file.
   Windows that run past the file edge are zero-padded.

The full-length EMG trace of every group is held in memory as float32
during steps 2–5: 4 bytes × samples × groups. Event detection (step 5)
adds the smoothed envelope, 8 bytes × samples per group, for all groups
at once. For 2 h at 20 kHz that is about 0.6 GB per probe for the trace
and 1.2 GB more per probe while the events are detected.

**Progress.** A stage bar shows the run on the terminal, like the spike
detectors': `ICA` (ica only: identification, steps 1–2 — the reads of the ID window
and each accepted FastICA component, summed over the groups), `CLEAN` (the
streaming passes over `SESSION.dat`: three with bands; with ica steps 2–4, two when the cleaned
recording is written) and `WRITE` (events and
waveforms, one step per group), ending with ✓, or ✗ where it failed. It is
drawn on the terminal itself, so it shows even when the output is logged;
without a terminal it prints a line every 5 %.

The waveform shape comes from the first spike group
(`spikeDetection.channelGroups[1].nSamples` and `peakSampleIndex`),
defaulting to 32 and 16.

### Using the cleaned recording

`.dat` itself is never modified. The cleaned recording is the
[signal base](ndm_lineage.md) `SESSION-e` (`SESSION-e.dat`), and the usual
way to go on is to run the next steps on it:

```sh
ndm_hipass SESSION-e        # → SESSION-e.fil; detection, extraction and the sort follow under SESSION-e
```

In a pipeline file `ndm_start` does this by itself: every step after
`ndm_extractemg` runs on `SESSION-e`.

The script also links `SESSION.emgclean` → the cleaned recording, so a step
that stays on `SESSION` can read it with `inputExtension: emgclean` (the
only way with `naming: legacy`, which writes `SESSION-emgclean.dat`):

```yaml
- name: ndm_hipass
  parameters:
    - name: inputExtension
      value: emgclean
      status: Optional
```

`ndm_hipass`, `ndm_bandpass` and `ndm_lfp` accept it (see
[signal processing](signal-processing.md) and
[parameters](../parameters.md)). Run `ndm_extractemg` before `ndm_hipass`
to detect spikes on the cleaned signal; run it after spike detection to
use the EMG events for analysis only. An existing `SESSION.emgclean` that
is a regular file, not a link, is left alone with a warning.

### Skipping and reruns

If every requested output exists — `.res.emg.<probe>` for every group,
plus `.spk.emg.<probe>`, `.emg.<probe>` and the cleaned recording when enabled,
and with `method: bands` `.bst.emg.<probe>` and the `.flat.emg.<probe>`
and `.env.emg.<probe>` traces — the script only (re)creates the link and exits 0. `.emg.meta.yaml` is
not checked. If any is missing, all outputs are rewritten. A missing
`SESSION.dat` or parameter file skips the step (exit 11).

### Compute backend (`method: ica`)

FastICA's inner kernel runs on the CPU (OpenMP) or on a GPU when the
binary is built with `USE_CUDA`, `USE_HIP` or `USE_SYCL` (CMake options;
only the first one found is built, in that order). `backend: auto` uses
the built GPU backend if a device is found, else the CPU; a named backend
that is not built or has no device falls back to the CPU with a warning.
Problems with N·nch < 100 000 samples run on the CPU regardless.

On the CPU the threads are split between the probes and each probe's
FastICA step (two probes on 16 threads: 2 × 8), and the result is the
same for any thread count. The output gives the time per FastICA
iteration for every probe and the time of each pass (`FastICA time`,
`time: identification … streaming … events and waveforms`); compare
`backend: cpu` with your GPU backend on your own recording to choose.

## Parameters

| Name | Default | Meaning |
|---|---|---|
| `method` | `bands` | `bands` or `ica` (see Processing). |
| `emgBand` | `30,2000` | bands: nothing is removed under the first or over the second frequency (Hz). |
| `bandEdges` | `60,100,200,600` | bands: the edges between (Hz); each band has its own estimate and gain. |
| `envelopeFrom` | 200 | bands: the EMG envelope is the power of the estimate from this frequency up (Hz). |
| `gain` | `power` | bands: `power` (band power unbiased in the bursts), `wiener` (least waveform error) or `full` (the whole flat component at all times: a re-referencing). |
| `gainWindowMs` | 50 | bands: smoothing of the envelope the gain follows (ms). |
| `burstFactor` | 5 | bands: a burst is where the envelope power is over this × its quiet level. |
| `minRankOne` | 0.8 | bands: a group is cleaned only when the bursts' excess covariance is one source (leading eigenvalue share at least this). |
| `hpFreq` | 100 | ica: high-pass cutoff (Hz) of the identification data. |
| `traceHpFreq` | `hpFreq` | ica: zero-phase high-pass (Hz) of the EMG trace before it is subtracted and its events detected; 0 = full band. |
| `thresholdFactor` | 5.0 | Event threshold in units of 1.4826 · median(\|EMG\|): ica, of the high-passed trace over the identification window; bands, of the envelope bands' estimate over the recording. |
| `envelopeWindowMs` | 20 | Boxcar width (ms) for smoothing \|EMG\| before event detection. |
| `refractoryPeriod` | 0 | Minimum samples between events; 0 = `envelopeWindowMs` in samples. |
| `peakSearchLength` | 0 | Samples after a crossing searched for the peak; 0 = `refractoryPeriod`. |
| `downsample` | 3 | ica: keep every n-th sample of the identification data. |
| `idStart` | 0 | ica: start (s) of the identification window. |
| `idDuration` | 60 | ica: length (s) of the identification window (bands uses the whole recording). |
| `chunkSamples` | 1048576 | Samples per channel per streaming chunk (minimum 4096). |
| `icaSearch` | `uniform` | ica: `uniform`: one FastICA component from the uniform start, the full search when it is not uniform enough; `all`: the full search always. |
| `traceMethod` | `robust` | ica: `robust`: the trace is the clipped mean over the channels of the high-passed signal divided by the loading, so spikes stay out of it; `projection`: the unmixing row applied to the channels (carries spikes into every channel). |
| `minFlatness` | 0.9 | Both methods: a group is cleaned only when cos(loading, uniform) is at least this; else it is copied unchanged. 0 cleans every group. |
| `backend` | `auto` | ica: `auto`, `cpu`, `cuda`, `hip` or `sycl`. |
| `emgClean` | `yes` | Write the cleaned recording (and the links). |
| `naming` | `lineage` | `lineage`: the cleaned recording is the signal base `SESSION-e` (`SESSION-e.dat`), recorded in `SESSION.lineage`; the next steps run on it as `ndm_hipass SESSION-e`. Once a later step has carried it on in place (`SESSION-es1.dat`), the cleaning counts as done (except under `ndm_lineage replay`, which makes it again). `legacy`: `SESSION-emgclean.dat`. |
| `emgTrace` | `yes` | Write `SESSION.emg.<probe>` (and with bands `.flat.emg.<probe>`, `.env.emg.<probe>`). |
| `emgWaveforms` | `yes` | Write `SESSION.spk.emg.<probe>`. |

All are optional. For the three output switches only the value `no`
turns the output off.

```yaml
- name: ndm_extractemg
  parameters:
    - name: method
      value: bands
      status: Optional
    - name: emgBand
      value: '30,2000'
      status: Optional
    - name: bandEdges
      value: '60,100,200,600'
      status: Optional
    - name: envelopeFrom
      value: 200
      status: Optional
    - name: gain
      value: power
      status: Optional
    - name: gainWindowMs
      value: 50
      status: Optional
    - name: burstFactor
      value: 5
      status: Optional
    - name: minRankOne
      value: 0.8
      status: Optional
    - name: hpFreq
      value: 100
      status: Optional
    - name: traceHpFreq
      value: 100
      status: Optional
    - name: thresholdFactor
      value: 5.0
      status: Optional
    - name: envelopeWindowMs
      value: 20
      status: Optional
    - name: refractoryPeriod
      value: 0
      status: Optional
    - name: peakSearchLength
      value: 0
      status: Optional
    - name: downsample
      value: 3
      status: Optional
    - name: idStart
      value: 0
      status: Optional
    - name: idDuration
      value: 60
      status: Optional
    - name: chunkSamples
      value: 1048576
      status: Optional
    - name: icaSearch
      value: uniform
      status: Optional
    - name: traceMethod
      value: robust
      status: Optional
    - name: minFlatness
      value: 0.9
      status: Optional
    - name: backend
      value: auto
      status: Optional
    - name: emgClean
      value: 'yes'
      status: Optional
    - name: emgTrace
      value: 'yes'
      status: Optional
    - name: emgWaveforms
      value: 'yes'
      status: Optional
```

Set `emgClean: no` while tuning the event parameters to avoid rewriting
the full-size cleaned file on every run; set `emgWaveforms: no` when
only the event times are needed.

## See also

- [EMG files](../formats/emg.md) — layouts of all outputs
- [Signal processing](signal-processing.md) — `inputExtension: emgclean`
- [`.res`](../formats/res.md) · [`.spk`](../formats/spk.md) · [naming](../formats/naming.md)
- [`ndm_setupgroups`](ndm_setupgroups.md) — probes and anatomical groups

---

*Part of the [ndmanager-plugins](../README.md) reference.*
