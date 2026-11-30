# `ndm_xml2yaml` — convert a legacy parameter file (`.xml` → `.yaml`)

## Synopsis

```bash
ndm_xml2yaml SESSION.xml [OUTPUT.yaml]
```

**Input:** an ndManager / NeuroScope XML parameter file, or a Klusters plugin
descriptor (see [Plugin descriptors](#plugin-descriptors))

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

### Plugin descriptors

Klusters reads YAML plugin descriptors only
([PLUGIN_API.md §3](../../../src/klusters/docs/PLUGIN_API.md#3-descriptor-schema-ndmanager-program--a-klusters-block));
for an `.xml` in a plugin directory it shows `ndm xml2yaml NAME.xml`. An XML whose root is
`<program>`, or `<parameter>` holding a `<program>`, is converted as a descriptor:

| XML | YAML |
|---|---|
| `<program><n>` | `program: name:` |
| `<parameters><parameter>` | `program: parameters:` — `name`, `value`, `status`, and `type`, `min`, `max`, `step`, `choices` (a list; the empty "unset" entry kept), `help` when present |
| `<help>` | `program: help:` as a literal block, its line breaks kept |
| `<klusters>` (beside `<program>` or inside it) | `klusters:` — `kind`, `input`, `consumes`, `produces`, `integration`, `selection`, `command` (its white space folded to single spaces) |

Values are kept as their text (`0.125`, `4.0`, an empty value as `""`; no number or boolean
conversion), quoted where YAML would read them otherwise (`"%variant"`, `"@CONFIG@"`). XML comments
are not carried over. Put the YAML beside the XML (the default) and *Plugins → Reload Plugins*:
the `.xml` is then passed over.

### After conversion

To give the session probe geometry (needed by `ndm_estimatedrift`,
`ndm_driftcorrect` and `ndm_localise`), add a `probes:` section and run
[`ndm_setupgroups`](ndm_setupgroups.md) with `overwrite: true` — the converted
file already has groups, and `ndm_setupgroups` refuses to replace them
otherwise. This rebuilds both group lists from the probe library.

Use the YAML from then on: neurosuite-3 reads no XML parameter file. A step
whose session has only `SESSION.xml` stops with a message naming this
converter ([`ndm_functions`](ndm_functions.md)); with `SESSION.yaml` beside
it, the XML is ignored.

## Parameters

None. The template's `ndm_xml2yaml` block has an empty parameter list.

## See also

- [`ndm_setupgroups`](ndm_setupgroups.md)
- [`.probe` format](../formats/probe.md)
- [ndmanager](../../ndmanager/README.md) — refuses an XML file and names this converter

---

*Part of the [ndmanager-plugins](../README.md) reference.*
