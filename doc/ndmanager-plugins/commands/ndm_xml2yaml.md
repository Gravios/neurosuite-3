# `ndm_xml2yaml` — convert a legacy parameter file (`.xml` → `.yaml`)

## Synopsis

```bash
ndm_xml2yaml SESSION.xml [OUTPUT.yaml]
```

**Input:** an ndManager / NeuroScope XML parameter file

**Output:** `OUTPUT.yaml`, or `SESSION.yaml` next to the input (an `.xml` /
`.XML` extension is replaced); an existing file is overwritten without asking

## Description

A one-off migration tool (Python), not a pipeline step: it reads no
`programs:` parameters and does not use the `ndm_*` exit-code conventions.
It exits 0 on success or with `-h`/no argument (prints usage), and 1 if the
input does not exist. The XML file is not modified.

Sections converted:

| XML | YAML |
|---|---|
| root `version`, `creator` | `parameters: {version, creator}` |
| — | `databank: {layout, version}` ([databank layout](../formats/databank.md)): `units`, or `flat` when the directory already holds the session's group files in the flat layout |
| `generalInfo` | `generalInfo` (`date`, `experimenters`, `description`, `notes`); written with `~` values when the XML has none, as ndmanager writes it |
| `acquisitionSystem` | `acquisitionSystem` (`nBits`, `nChannels`, `samplingRate`, `voltageRange`, `amplification`, `offset`) |
| `fieldPotentials` | `fieldPotentials.lfpSamplingRate` |
| `files` | `files` (`samplingRate`, `extension`, `channelMapping`); an entry without an extension is left out |
| `anatomicalDescription` | `channelGroups` with `channels: [{id, skip}]` |
| `spikeDetection` | `channelGroups` with `channels`, `nSamples`, `peakSampleIndex`, `nFeatures` (missing values: 52, 26, 3) |
| `units` | `units` (dash-only placeholders such as `--` become null); `units: ~` when absent |
| `neuroscope` | `neuroscope`: `miscellaneous`, `video`, `spikes`, `channels.colors`, `channels.offsets` |
| `programs` | `programs` (`name`, `parameters`, `help`); `true`/`false` and numbers become YAML booleans and numbers; a parameter without a value has no `value` key, a program without parameters or help no `parameters` / `help` key, as ndmanager writes them |

**Numbers** are written as the file has them: `samplingRate`, `voltageRange`, `amplification`,
`lfpSamplingRate` and a file's `samplingRate` are an int when whole (`20000.0` → `20000`) and a
float otherwise (`32552.083`, `2.5`).  A value that is not a number is reported on stderr and the
default written (`samplingRate` 0, `voltageRange` 20, `amplification` 1000).

**Files.** A `<file>` without an `<extension>` names no file (NeuroScope's own `.xml` lists one,
empty, per channel colour slot); every reader keys the list by extension, so such entries are left
out, with their count on stderr.  A `<channelMapping>` — one `<originalChannels>` per channel of the
file, in order — becomes `channelMapping: [{original: 1, mapped: [...]}, {original: 2, ...}]`, the
form ndmanager writes and reads.

Not converted: anything outside these sections. A channel group with no
channels is kept as `channels: []`, so every group keeps its number and still
matches its `.spk.N` / `.clu.N` files; `ndm_detectspikes` and
`ndm_extractspikes` skip such a group. The XML format has no `probes:`
section, so the output has no probe geometry.

### After conversion

To give the session probe geometry (needed by `ndm_estimatedrift`,
`ndm_driftcorrect` and `ndm_localise`), add a `probes:` section and run
[`ndm_setupgroups`](ndm_setupgroups.md) with `overwrite: true` — the converted
file already has groups, and `ndm_setupgroups` refuses to replace them
otherwise. This rebuilds both group lists from the probe library.

Use the YAML from then on. The shared readers in
[`ndm_functions`](ndm_functions.md) prefer `SESSION.yaml` over
`SESSION.xml` when both exist; the XML path is kept only for old sessions
and does not carry newer fields (`probes:`, per-group `klustakwik:` or
`sdiffPairs`, method tokens).

## Parameters

None. The template's `ndm_xml2yaml` block has an empty parameter list.

## See also

- [`ndm_setupgroups`](ndm_setupgroups.md)
- [`.probe` format](../formats/probe.md)
- [ndmanager](../../ndmanager/README.md) — opens XML and saves YAML

---

*Part of the [ndmanager-plugins](../README.md) reference.*
