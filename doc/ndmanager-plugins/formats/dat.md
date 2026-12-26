# `.dat` / `.fil` / `.lfp` — interleaved binary signal files

The continuous signals of a session — wide-band recording, high-pass filtered
copy, LFP — and every other raw stream a step can read through
`inputExtension` share one layout: headerless, little-endian `int16`, channels
interleaved.

**Contents:** [Layout](#layout) · [The files](#the-files) ·
[Reading another file through `inputExtension`](#reading-another-file-through-inputextension) ·
[Without a `.fil`](#without-a-fil) · [Readers](#readers)

## Layout

```
value(sample t, channel c)  at  int16 index  t × nChannels + c
byte offset                 =   (t × nChannels + c) × 2
nSamples                    =   fileSize / (nChannels × 2)
```

- **Element:** signed 16-bit integer, little-endian, raw ADC counts.
- **Order:** sample-major — all channels of sample 0, then all channels of
  sample 1, … Channel `c` is the 0-based channel index used everywhere in the
  session YAML.
- **Header:** none. Channel count and sampling rate come from the session YAML,
  not the file; a wrong channel count still reads, as the wrong numbers.
- **Time:** sample `t` of a file is at `t / samplingRate` seconds. Spike times
  in [`.res`](res.md) are sample indices into the `.fil` (acquisition rate).

| File | Channels | Sampling rate (session YAML) |
|---|---|---|
| `.dat`, `.fil`, the cleaned signal bases (`-e.dat`, `-es1.dat`, …; `-emgclean.dat`, `-spkclean.dat` with `naming: legacy`) | `acquisitionSystem.nChannels` | `acquisitionSystem.samplingRate` |
| `.lfp` (legacy name `.eeg`) | `acquisitionSystem.nChannels` | `fieldPotentials.lfpSamplingRate` |
| `.px<stream>` | its own; see [`.px<stream>`](pxstream.md) | its own |

`acquisitionSystem.nBits` gives the sample width. The pipeline's filters, LFP
resampler and spike engines read and write `int16` only (`nBits` 16, or 12/14
stored in 16 bits). [`ndm_slicebinary`](../commands/signal-processing.md) also
handles 32-bit (`int32`) files and refuses any other width.

## The files

| File | Written by | Content |
|---|---|---|
| `SESSION.dat` | the format converters ([`ndm_plx2dat`](../commands/ndm_plx2dat.md), [`ndm_aom2dat`](../commands/ndm_aom2dat.md), `ndm_ncs2dat`, `ndm_smr2dat` — see [format conversion](../commands/format-conversion.md)), [`ndm_mergedat`, `ndm_concatenate`](../commands/channel-manipulation.md) | wide-band recording |
| `SESSION.fil` | [`ndm_hipass`, `ndm_bandpass`](../commands/signal-processing.md) | high-pass / band-pass filtered copy of the input (default `SESSION.dat`); same rate and channels. Spike detection and extraction read it. |
| `SESSION.lfp` | [`ndm_lfp`](../commands/signal-processing.md) | low-pass filtered and downsampled to the LFP rate |
| `SESSION.lfp` | [`ndm_edf2lfp`](../commands/ndm_edf2lfp.md) | an EDF / EDF+ recording's channels at the file's own rate (no `.dat`) |
| `SESSION.eeg` | older pipelines | legacy name for `.lfp`; NeuroScope still opens it |
| `SESSION-<lineage>.dat` | [`ndm_extractemg`](../commands/ndm_extractemg.md) (`e`), [`ndm_stripdat`](../commands/ndm_stripdat.md) (`s<round>`) | a [signal base](../commands/ndm_lineage.md): the recording with the cleaning steps its name lists, in that order (`SESSION-es1s2.dat`: EMG, then the round-1 and round-2 units removed); recorded in `SESSION.lineage`; its products take its base (`SESSION-es1.fil`, `SESSION-es1.res.<m>.N`) |
| `SESSION-spkclean.dat` | [`ndm_stripdat`](../commands/ndm_stripdat.md) `naming: legacy` | `.dat` with spike waveforms subtracted; `ndm_lfp` uses it automatically when present |
| `SESSION-emgclean.dat` | `ndm_extractemg` `naming: legacy` | `.dat` with the EMG component removed, plus the link `SESSION.emgclean` → `SESSION-emgclean.dat` (with lineage naming the link points to `SESSION-e.dat`) |
| `SESSION.px<stream>` | [`ndm_plx2dat`](../commands/ndm_plx2dat.md) | extra Plexon continuous streams; see [`.px<stream>`](pxstream.md) |
| `SESSION.<ext>.slice.<tag>` | [`ndm_slicebinary`](../commands/signal-processing.md) | a channel subset (and optional time window) of `SESSION.<ext>`; same layout with the slice's own channel count, described by a `.info` sidecar |

`.dat`, `.fil`, `.lfp` and `.eeg` are **SessionWide** types in the
[naming convention](naming.md): `<base>.<type>`, no method, no group. The other
names above are not in the custody tables; they are only ever opened by explicit
path.

## Reading another file through `inputExtension`

The steps that read a signal file take the name `SESSION.<inputExtension>`
from their `inputExtension` parameter (see [parameters](../parameters.md)):

| Step | Default input |
|---|---|
| `ndm_hipass`, `ndm_bandpass`, `ndm_lfp` | `dat` |
| `ndm_slicebinary` | `lfp` |
| `ndm_detectspikes`, `ndm_extractspikes` | `fil` |

Any file in the layout above can be named, as long as it has the session's
channel count (all of these steps take `nChannels` from `acquisitionSystem`).
Examples:

- `inputExtension: emgclean` reads the EMG-cleaned recording through the
  `SESSION.emgclean` link that `ndm_extractemg` creates.
- `inputExtension: dat.slice.shank0` reads a slice — only by steps that are
  given the slice's channel count, so in practice a slice is analyzed outside
  the pipeline.
- `inputExtension: pxfp` reads a Plexon stream — only meaningful when that
  stream has the `.dat`'s channel count and the step does not depend on the
  sampling rate (each stream has its own rate).

The input is used as given: nothing checks that its sampling rate or channel
count match the session.

## Without a `.fil`

A `.fil` holds nothing that the recording and the filter's settings do not. When
there is no `SESSION.fil`, a program that opens it with `openSignal()`
(`neurosuite/core/signalfile.hpp`) gets the same values from the recording,
filtered block by block while they are read. Nothing is written.

- **A `.fil` that is there is always used**, whatever is beside it.
- **Who does:** the programs behind `ndm_detectspikes`, `ndm_extractspikes`, `ndm_alignspikes` and
  `ndm_spikegrouper`. KiloKlustaKwik, Klusters, fiber-kit, `ndm_reextractspikes` and
  `ndm_estimategeometry` read the `.fil` itself, and `flatRunMax` in `ndm_extractspikes` needs it.
- It needs `SESSION.fil.params` and the recording it names
  (`SESSION.<inputExtension>`, default `.dat`).
  [`ndm_hipass`](../commands/signal-processing.md) writes the settings with the
  `.fil`, and they stay when the `.fil` is removed. `ndm_hipass --settings-only`
  writes them alone.
- The values are those of a `.fil` made on the CPU, sample for sample. In single
  precision (`precision: single`, or a `.fil` made on a GPU) a few values per ten
  thousand differ by one count.
- **The settings follow the [pipeline](../commands/signal-processing.md).** A step in a run
  sets a differing `.fil.params` to its filter node's before it reads. A step typed by hand
  reads with the settings that are there and warns when the pipeline has others.
- **It costs time.** Each pass over the signal filters the recording again: 250 MB in
  1.3 s on two cores, as long as `process_butterworth` takes for the file. A
  detection makes two passes (the search and the waveforms; three with the raw arm)
  and reads its noise window. An extraction makes up to one per spike group, and one more
  for the group's noise statistics. For several steps on one recording the `.fil` is
  faster.
- Refused, with the reason: no settings, no recording, the `median` filter, and a
  setting the reader does not know.
- Linux and macOS. On Windows a `.fil` is needed.

`.fil.params` is a text file: the line `program: ndm_hipass`, then one
`name<TAB>value` per line.

| Name | Meaning |
|---|---|
| `filter` | `butterworth` (default) or `median` |
| `inputExtension` | the recording: `SESSION.<inputExtension>` (default `dat`) |
| `nChannels`, `samplingRate` | its shape and rate |
| `highPassHz`, `lowPassHz`, `order`, `precision` | the Butterworth filter's, as in [`ndm_hipass`](../commands/signal-processing.md) |
| `windowHalfLength` | the median filter's |
| `recording` | another recording to filter, in place of `SESSION.<inputExtension>` |
| `subtract` | a [`.sub`](sub.md) record to take off the recording before the filter; one line per record |

`recording` and `subtract` give the filtered recording after a strip while only
the one before it is on disk. The files are named from the directory of the settings:

```
recording	rat01-e.dat
subtract	rat01-es1.sub.1
subtract	rat01-es1.sub.2
```

in `rat01-es1.fil.params` is the signal of `rat01-es1.fil`, with neither that file
nor `rat01-es1.dat`. All records are summed and subtracted before the result is
clipped to 16 bits, so it is the stripped recording exactly. A record that is
missing, not finished, or of another recording is an error. No step writes these
two lines yet: list every group's record yourself, since a group left out stays in
the signal without a word.

## Readers

- **NeuroScope** displays any of these files with the session's channel count
  and sample width. `.dat` uses the acquisition rate and `.eeg` the LFP rate;
  every other extension (`.lfp`, `.fil`, `.px<stream>`, …) takes its rate from
  the session YAML `files:` entry for its last extension token, and NeuroScope
  asks for one when there is none.
- **`neurofileio`** (`datSampleCount`, `readDatWindow`) reads any `int16`
  interleaved file regardless of extension.
- **Spike engines** (`process_extractspikes*`) read the input through a
  temporary `.fil` link; `process_spikefilter.py` reads the same source to
  check raw windows.

## See also

- [Signal processing](../commands/signal-processing.md) — `ndm_hipass`,
  `ndm_bandpass`, `ndm_lfp`, `ndm_slicebinary` (slice naming and the `.info`
  sidecar).
- [Spike detection](../commands/spike-detection.md) — what reads the `.fil`.
- [`.res`](res.md), [`.spk`](spk.md) — spike times and waveforms cut from the
  `.fil`.

---

*Part of the [ndmanager-plugins](../README.md) reference.*
