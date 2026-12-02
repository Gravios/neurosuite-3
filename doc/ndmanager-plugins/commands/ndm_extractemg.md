# `ndm_extractemg` — per-probe EMG removal and EMG events (`.dat` → `-emgclean.dat`, `.res.emg.<probe>`)

## Synopsis

```bash
ndm_extractemg [session.yaml]
```

**Input:** `SESSION.dat`; from the session YAML `acquisitionSystem.nChannels` / `samplingRate`, `probes:` and `anatomicalDescription.channelGroups` (or `spikeDetection.channelGroups`)

**Output:** `SESSION-emgclean.dat` (+ link `SESSION.emgclean`); per probe `SESSION.emg.<probe>`, `SESSION.res.emg.<probe>`, `SESSION.spk.emg.<probe>`; `SESSION.emg.meta.yaml` — see [EMG files](../formats/emg.md)

## Description

Muscle (EMG) activity reaches every channel of a probe with nearly the
same weight. `ndm_extractemg` finds that component with FastICA, one
probe at a time, subtracts it from the recording, and writes the EMG
bursts out as events in the same layout as spikes. It is a C++ port
(`process_extractemg`) of the core of the labbox MATLAB EMG-removal
toolbox (Chen 2019), in its default configuration: deflation FastICA with
the pow3 nonlinearity on high-pass filtered data.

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

### Processing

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
detectors': `ICA` (identification, steps 1–2 — the reads of the ID window
and each accepted FastICA component, summed over the groups), `CLEAN` (the
streaming passes over `SESSION.dat`, steps 2–4: two when the cleaned
recording is written) and `WRITE` (events and
waveforms, one step per group), ending with ✓, or ✗ where it failed. It is
drawn on the terminal itself, so it shows even when the output is logged;
without a terminal it prints a line every 5 %.

The waveform shape comes from the first spike group
(`spikeDetection.channelGroups[1].nSamples` and `peakSampleIndex`),
defaulting to 32 and 16.

### Using the cleaned recording

`.dat` itself is never modified. The script links `SESSION.emgclean` →
`SESSION-emgclean.dat`, so a later step reads the cleaned recording with
`inputExtension: emgclean`:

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
plus `.spk.emg.<probe>`, `.emg.<probe>` and `-emgclean.dat` when enabled
— the script only (re)creates the link and exits 0. `.emg.meta.yaml` is
not checked. If any is missing, all outputs are rewritten. A missing
`SESSION.dat` or parameter file skips the step (exit 11).

### Compute backend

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
| `hpFreq` | 100 | High-pass cutoff (Hz) of the identification data. |
| `traceHpFreq` | `hpFreq` | Zero-phase high-pass (Hz) of the EMG trace before it is subtracted and its events detected; 0 = full band. |
| `thresholdFactor` | 5.0 | Event threshold in units of 1.4826 · median(\|EMG\|) of the high-passed trace over the identification window. |
| `envelopeWindowMs` | 20 | Boxcar width (ms) for smoothing \|EMG\| before event detection. |
| `refractoryPeriod` | 0 | Minimum samples between events; 0 = `envelopeWindowMs` in samples. |
| `peakSearchLength` | 0 | Samples after a crossing searched for the peak; 0 = `refractoryPeriod`. |
| `downsample` | 3 | Keep every n-th sample of the identification data. |
| `idStart` | 0 | Start (s) of the identification window. |
| `idDuration` | 60 | Length (s) of the identification window. |
| `chunkSamples` | 1048576 | Samples per channel per streaming chunk (minimum 4096). |
| `icaSearch` | `uniform` | `uniform`: one FastICA component from the uniform start, the full search when it is not uniform enough; `all`: the full search always. |
| `traceMethod` | `robust` | `robust`: the trace is the clipped mean over the channels of the high-passed signal divided by the loading, so spikes stay out of it; `projection`: the unmixing row applied to the channels (carries spikes into every channel). |
| `minFlatness` | 0.9 | A group is cleaned only when cos(loading, uniform) is at least this; else it is copied unchanged. 0 cleans every group. |
| `backend` | `auto` | `auto`, `cpu`, `cuda`, `hip` or `sycl`. |
| `emgClean` | `yes` | Write `SESSION-emgclean.dat` (and the link). |
| `emgTrace` | `yes` | Write `SESSION.emg.<probe>`. |
| `emgWaveforms` | `yes` | Write `SESSION.spk.emg.<probe>`. |

All are optional. For the three output switches only the value `no`
turns the output off.

```yaml
- name: ndm_extractemg
  parameters:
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
