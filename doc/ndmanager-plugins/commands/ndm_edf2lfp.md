# `ndm_edf2lfp` — EDF / EDF+ → `.lfp` + `.evt` + `.yaml` metadata

## Synopsis

```bash
ndm_edf2lfp [session.yaml]
```

**Input:** `edfFile` (a European Data Format recording: EDF, EDF+C, or discontinuous EDF+D — clinical EEG, polysomnography)

**Output:** `session.lfp`, `session.edf.evt`, `session.edf.yaml`; the session `.yaml` is updated in place

## Description

Exports the data channels of an EDF file as a neurosuite [`.lfp`](../formats/dat.md)
at the file's own sampling rate, its annotations as an [`.evt`](../formats/evt.md),
and its header into the session YAML, so the recording opens in NeuroScope
with its events. An EEG at a few hundred Hz has no wide-band `.dat`; the
`.lfp` is the session's signal file.

Two helpers do the work:

- **`process_edfconvert.py`** (numpy, PyYAML) reads the file, writes
  `session.lfp`, `session.edf.evt` and the metadata file `session.edf.yaml`.
- **`process_sourceyaml.py`**, the same merge [`ndm_plx2dat`](ndm_plx2dat.md)
  uses, merges that metadata into the session YAML. With `ruamel.yaml`
  installed the YAML keeps its comments and layout.

### The `.lfp`

The file's int16 counts — no rescaling — interleaved, sample-major. The µV
value of a count is `sourceRecording.export.channels[].uvPerCount`.

**Polarity.** EDF scales each channel by
`(physicalMax − physicalMin) / (digitalMax − digitalMin)`. Some clinical
systems export the physical range inverted (minimum `+8711`, maximum
`−8711`), a negative gain. Such a channel is **negated** on export, so a
positive count is a positive physical value as on every other channel;
`−32768` has no positive counterpart and becomes `32767` (counted in the
findings). Each channel's `polarity` is recorded.

**Timeline.** In EDF+ each data record carries its onset (the time-keeping
annotation). Records are placed at `round((onset − t0) × fs)`, `t0` being
the earliest record onset (`export.firstRecordOnset_s`), so the gaps of an EDF+D file are zero-filled at
their true place and listed under `sourceRecording.export.gaps`; the
contiguous pieces are in `export.segments`. A plain EDF has no onsets and is
contiguous.

**Channels.** By default every data channel sampled at the highest rate is
exported, in file order; slower channels (SpO2, a 1 Hz position) are named
in the findings. `channels` picks and orders them by index or label.

### The `.evt`

Every EDF+ annotation, one `"<ms>\t<text>"` line each, **time-sorted**, in
milliseconds from `.lfp` sample 0. An annotation with a duration adds a
second line, `<text> end`, at its end; a time-keeping annotation's own texts
(`Recording starts`) are kept. Zero-filled gaps add `gap start` / `gap end`
markers. Annotations before the first record get negative times and are
counted in `sourceRecording.eventFile.beforeLfpStart`. The id (`edf`) is the
`evtId` parameter; NeuroScope requires a 3-character id that is not all
digits.

### What goes into the YAML

| Block | Contents |
|---|---|
| `acquisitionSystem` | `nBits`, `nChannels`, `samplingRate`, `voltageRange` / `amplification` (chosen so `voltageRange·10⁶ / (2¹⁶·amplification)` = µV per count of the first channel), `offset`, plus `bitResolution_uV`, `nSamples`, `duration_s`. Each change is printed. |
| `fieldPotentials` | `lfpSamplingRate` = the file's rate. |
| `files` | The `lfp` entry at the file's rate (NeuroScope reads an `.lfp`'s rate from it); other entries are kept. |
| `generalInfo` | `date` from the recording start (the 4-digit year of the EDF+ `Startdate` when present) and `description` from the EDF+ recording id's administration code, equipment and additional fields (never the technician) — **only when still empty**. |
| `sourceRecording` | `header` (format, start, recording id, record count and duration, sizes), `signals` (every signal's label, transducer, unit, physical and digital range, prefilter, samples per record, rate, whether exported), `export` (file, time origin, segments, gaps, and per exported channel: label, µV per count, offset in µV, polarity), `eventFile` (counts), `findings` (every inconsistency found). |

The same `sourceRecording` block stays in `session.edf.yaml`.

**Personal data.** The patient field (EDF+: code, sex, birth date, name) is
**not** copied: `header.patientId` says so. Nor is the technician's name, the
fourth subfield of an EDF+ recording id: it reads `withheld` in
`header.recordingId`, and the description never uses it. `keepPatientId:
true` copies both. A plain-EDF recording id is free text with no defined
fields and is copied as it is. The `.lfp` and `.evt` contain neither.

**A rerun** whose outputs exist skips the conversion (exit 10). If the
session YAML does not hold `session.edf.yaml`'s `sourceRecording` block — an
earlier run was interrupted between the conversion and the merge, or the
merge failed — it completes the merge first (`process_sourceyaml.py
--check`), so nothing needs deleting.

Anatomical and spike-detection groups are **not** written — use
[`ndm_setupgroups`](ndm_setupgroups.md) or the Probes tab in ndmanager after
conversion.

### Findings

Problems are reported, not ignored: a record count that disagrees with the
file size (a truncated file keeps its complete records), bytes after the last
complete record, records without a time-keeping annotation (each placed
right after the record before it), onsets off the
sample grid (rounded) or out of order, overlapping records (the later one
wins), an EDF+C file whose onsets are not contiguous, channels left out,
inverted channels, clipped samples, channels with different µV per count
(`acquisitionSystem` uses the first one's), an offset above one count (not
applied), a unit that is not a voltage.

The outputs appear only when the conversion is complete (they are written
under `.partial` names first), so a failed run never leaves a file that
makes the next run skip itself. The step stops with an error on: a file that is not
EDF (a BDF file is named as such), a header whose size does not match its
signal count, a file without data channels or complete records, an EDF+
file without an `EDF Annotations` signal, chosen channels with different
rates, an unknown channel in `channels`, and an `evtId` that is not 3
letters, digits, `_` or `-`.

## Parameters

```yaml
- name: ndm_edf2lfp
  parameters:
  - {name: edfFile,       value: recording.edf, status: Mandatory}
  - {name: channels,      value: ~,             status: Optional}
  - {name: evtId,         value: edf,           status: Optional}
  - {name: keepPatientId, value: 'false',       status: Optional}
```

| Parameter | Default | Meaning |
|---|---|---|
| `edfFile` | — | Path to the `.edf`, absolute or relative to the session directory. |
| `channels` | every data channel at the highest rate | Subset and order: 1-based indices and ranges counting data channels only, and/or labels, e.g. `1-19,EKGl`. The chosen channels must share one rate. |
| `evtId` | `edf` | Id of the event file `session.<evtId>.evt`: 3 letters, digits, `_` or `-`, not all digits. |
| `keepPatientId` | `false` | Copy the EDF patient field into `sourceRecording.header.patientId`, and the technician's name into `header.recordingId`. |

## Validation

The test `src/ndmanager-plugins/test/test_edf2lfp.py` writes synthetic EDF
files with its own encoder, runs the step end to end and compares the `.lfp`,
the `.evt` and the YAML with independently computed expectations: an EDF+D
file with a gap and inverted channels (including `−32768`), annotations with
and without durations, inside the time-keeping annotation and before the
first record; records out of time order and a record without its
time-keeping annotation; channel selection by label and index; a plain EDF; the patient
field and the technician's name absent from every output unless asked for. Negative controls: a
truncated file, a failure after the `.lfp` is written (no output left), an
`evtId` with a path separator, a non-EDF file, an EDF+D file without annotations, mixed
rates, existing outputs.

## See also

- [`ndm_plx2dat`](ndm_plx2dat.md) — Plexon equivalent, and the same metadata merge
- [`.lfp` format](../formats/dat.md), [`.evt` format](../formats/evt.md)
- [`ndm_setupgroups`](ndm_setupgroups.md) — build channel groups after conversion

---

*Part of the [ndmanager-plugins](../README.md) reference.*
