# EMG files — `-e.dat` (`-emgclean.dat`), `.emg.<probe>`, `.flat.emg.<probe>`, `.env.emg.<probe>`, `.bst.emg.<probe>`, `.res.emg.<probe>`, `.spk.emg.<probe>`, `.emg.meta.yaml`

Written by [`ndm_extractemg`](../commands/ndm_extractemg.md). All binary
files are little-endian with no header. `<probe>` is the probe's `id`
from the session YAML's `probes:` section, or the 1-based spike-group
number when the session declares no probes. Under the
[variant naming convention](naming.md) the per-probe files use the
method token `emg` in place of `standard` / `stderiv`, and the probe id in
the group position.

Because the number is a probe's, not a spike group's, these files are the
session's in every [databank layout](databank.md): in a `units` session they
stay in the session directory, beside the `.dat`, and `ndm_databank migrate`
does not move them.

| File | Contents | Layout |
|---|---|---|
| `SESSION-e.dat` (`SESSION-emgclean.dat` with `naming: legacy`) | recording with the EMG component removed: the [signal base](../commands/ndm_lineage.md) `SESSION-e` | int16, `nSamples × nChannels`, sample-major (same shape as `.dat`) |
| `SESSION.emgclean` | symbolic link to the cleaned recording | — |
| `SESSION.emg.<probe>` | the EMG that was subtracted | int16, `nSamples` values, one channel |
| `SESSION.flat.emg.<probe>` | the whole flat component (`method: bands`) | int16, `nSamples` values, one channel |
| `SESSION.env.emg.<probe>` | the EMG envelope (`method: bands`) | int16, `nSamples` values, one channel |
| `SESSION.bst.emg.<probe>` | burst intervals (`method: bands`) | int64, `nBursts × 2`: first sample, sample after the last |
| `SESSION.res.emg.<probe>` | EMG event times | int64, `nEvents` sample indices |
| `SESSION.spk.emg.<probe>` | EMG event waveforms | int16, `nEvents × nSamples × nChannels(probe)`, sample-major |
| `SESSION.emg.meta.yaml` | per-probe model and diagnostics | YAML text |

## `SESSION-e.dat` (legacy: `SESSION-emgclean.dat`)

With `naming: lineage` (the default) the cleaned recording is the signal
base `SESSION-e`: later steps run on it as `SESSION-e`, their products take
that name, and `SESSION.lineage` records it. Once a round of
[`ndm_stripdat`](../commands/ndm_stripdat.md) has subtracted units from it
in place, the file carries on as `SESSION-es1.dat`. `naming: legacy` writes
`SESSION-emgclean.dat`, outside the lineage.

Same size and channel order as `SESSION.dat`, at the full sampling rate.
On each probe's channels, `clean[t,c] = raw[t,c] − A[c] · EMG[t]`, with
`A` the probe's `loading` in the metadata and `EMG` the `.emg` trace
below, rounded to the nearest integer and clipped to the int16 range; the
channel's DC offset is kept. So `raw = clean + A · EMG` (within the
rounding), and with `method: bands` the fully re-referenced recording is
`raw − A · flat`. With `method: bands` the EMG is zero outside the bursts
and has nothing under `emgBand`'s low edge or over its high edge; with
`method: ica` it is the component above `traceHpFreq` at all times. A
probe that is not cleaned (`removed: false` in the metadata: its source
is not flat, or not one source, or there are no bursts) is copied
unchanged, as are the channels outside every probe. A
[`.dat`](dat.md) reader (e.g. NeuroScope) opens it directly. Neither name
fits the `SESSION.<ext>` form that `inputExtension` selects, hence the
`SESSION.emgclean` link.

## `SESSION.emg.<probe>`

The EMG that is subtracted, one value per sample of `SESSION.dat`,
rounded to the nearest integer and clipped to the int16 range.

With `method: bands` it is in `.dat` counts (the loading has mean 1): the
sum over the EMG bands of each band's estimate times its gain (see
[`ndm_extractemg`](../commands/ndm_extractemg.md)); zero where the gain
is zero, and all zeros when the probe is not cleaned.

With `method: ica` and
`trace: robust` (the default) it is, per sample, the mean over the
probe's channels of `xh[t,c] / A[c]` — each channel de-meaned and
high-passed at `traceHpFreq` with a zero-phase 4th-order Butterworth
(forward and backward; `traceHpFreq: 0` leaves it full band) — leaving
out the channels more than 3 robust SDs (`robustSd`) from the channels'
median at that sample, so spikes stay out of it. With
`trace: projection` it is `EMG[t] = Σ_c (raw[t,c] − μ[c]) · W[c]`,
high-passed the same way. Rounded to the nearest integer and clipped to
the int16 range; no scale factor is applied. The trace is in units of
the component's standard deviation on the high-passed identification
data (`A` is in raw units per unit of it), so it is coarsely quantised;
event detection uses the unrounded values. File size = `nSamples × 2`
bytes.

## `SESSION.flat.emg.<probe>`, `SESSION.env.emg.<probe>`, `SESSION.bst.emg.<probe>`

`method: bands` only; the two traces are not written with `emgTrace: no`.

`.flat.emg`: everything with the EMG's loading, in `.dat` counts: the sum
of the estimates `w·x` of every band up to `emgBand`'s high edge — the
EMG, the reference electrode's own signal and the far field, from 0 Hz.
`raw − A · flat` is the recording re-referenced to it (`gain: full`
writes that as the cleaned file). When the probe is not cleaned it is
made with a uniform loading.

`.env.emg`: the EMG envelope the gains follow, as an amplitude in `.dat`
counts: the square root of the mean power, over `gainWindowMs`, of the
envelope bands' estimate. Its quiet level squared is `envelopeQuiet` in
the metadata.

`.bst.emg`: the bursts, pairs of `int64` sample indices into
`SESSION.dat`, ascending: the first sample of a burst and the sample after
its last. A burst is where the envelope's power is at least `burstFactor`
× `envelopeQuiet`; runs closer than four gain windows are one burst. Empty
when the probe is not cleaned. File size = `nBursts × 16` bytes.

## `SESSION.res.emg.<probe>`

Event times as sample indices into `SESSION.dat` (full sampling rate),
`int64`, ascending — the same layout as [`.res`](res.md). Each event is
the maximum of the smoothed |EMG| envelope after a threshold crossing.
File size = `nEvents × 8` bytes; empty when no event was found.

## `SESSION.spk.emg.<probe>`

One waveform per event, in `.res.emg` order: `nSamples` samples (peak at
`peakSampleIndex`) on all channels of the probe, sample-major — the same
layout as [`.spk`](spk.md). Channels are in the order the probe's
channels were gathered: the anatomical groups in the order listed under
the probe, channels in group order, `skip: 0` only. Values are raw
`SESSION.dat` samples, not filtered. Samples past either end of the file
are 0. File size = `nEvents × nSamples × nChannels(probe) × 2` bytes.
`nSamples` / `peakSampleIndex` come from the first spike group (default
32 / 16) and are recorded in `.emg.meta.yaml`.

## `SESSION.emg.meta.yaml`

Rewritten on every run. With `method: bands`:

```yaml
# Generated by process_extractemg 1.0 (2026)
samplingRate: 32552
method: bands
emgBand: [30, 2000]
gain: power                   # power, wiener or full
gainWindowMs: 50
burstFactor: 5
minRankOne: 0.8
minFlatness: 0.9
thresholdFactor: 5
envelopeWindowMs: 20
refractorySamples: 651        # after defaulting
spikeLength: 32               # nSamples of .spk.emg
peakSampleIndex: 16
groups:
  - id: 0                     # <probe>
    nEvents: 103
    removed: true             # subtracted in the cleaned recording
    # notRemovedBecause: "..."  when removed is false and a clean file was asked for
    flatness: 0.998           # cos(loading, 1)
    rankOne: 0.984            # leading eigenvalue share of the burst − quiet covariance
    windows: {all: 960, quiet: 480, burst: 44}     # 0.5 s windows
    bursts: {intervals: 391, seconds: 70.5}        # .bst.emg
    envelopeQuiet: 7669       # quiet power of the envelope bands' estimate (counts²)
    threshold: 513.6          # of the events, in counts
    medianEnvelope: 69.3      # median |envelope bands' estimate|
    channels: [0, 1, 2, 3]    # .dat channels, in .spk.emg order
    channelMean: [...]        # per channel, over the recording
    loading: [...]            # A, mean 1
    bands:
      - band: [0, 30]         # Hz
        emg: false            # true: the EMG is removed in it
        envelope: false       # true: part of the envelope
        quietPower: 975823    # N: power of the band's estimate in quiet windows
        burstExcess: -310412  # its power in the burst windows, less N
        phi: 0                # EMG power per unit of envelope power over its quiet level
        weights: [...]        # w: the estimate is w · (the channels' band)
      - band: [30, 60]
        emg: true
        ...
```

The values are from one recording, for illustration.

With `method: ica`:

```yaml
# Generated by process_extractemg 1.0 (2026)
samplingRate: 20000
method: ica
hpFreq: 100
traceHpFreq: 100              # high-pass of the EMG trace (0 = full band)
trace: robust                 # robust or projection
minFlatness: 0.9              # groups with flatness under this are not cleaned
thresholdFactor: 5
envelopeWindowMs: 20
refractorySamples: 400        # after defaulting
spikeLength: 32               # nSamples of .spk.emg
peakSampleIndex: 16
groups:
  - id: 0                     # <probe>
    nEvents: 1234
    uniformityScore: 3.98     # |Σ A/‖A‖| of the chosen component
    flatness: 0.995           # cos(A, 1) = uniformityScore / √nch
    removed: true             # subtracted in the cleaned recording (false: not flat, or no clean file)
    eigenvalueRatio: 0.41     # leading / total eigenvalue of the high-passed covariance
    threshold: 7.4            # in EMG units
    medianEnvelope: 0.99      # median |EMG| (high-passed) over the identification window
    fastica:
      search: uniform         # uniform, all, or all (uniform start rejected)
      iterations: 3           # total over all components (and the rejected start)
      converged: true         # false: fewer than K components found
    channels: [0, 1, 2, 3]    # .dat channels, in .spk.emg order
    channelMean: [...]        # μ, per channel
    loading: [...]            # A, mixing column of the EMG component
    unmixing: [...]           # W, applied to (raw − μ) to get EMG (trace: projection)
    estimateChannels: [0, 1, 2, 3]  # trace: robust — the channels it is taken over
    robustSd: [...]           # trace: robust — SD of xh / A on each of them
```

The values above are illustrative.

---

*Part of the [ndmanager-plugins](../README.md) file-format reference.*
