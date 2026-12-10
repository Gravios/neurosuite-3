# 1. Processing the raw `.dat`

From an acquisition file to a recording that is ready for spike detection:
one wide-band `.dat`, a session file that knows the probe, the EMG removed,
the filtered `.fil` and the LFP. Nothing here depends on a sort.

```
acquisition files ──convert──► rat01.dat ──ndm_setupgroups──► groups in rat01.yaml
                                   │
                                   ├─ ndm_lfp ───────────► rat01.lfp        (a first LFP, for inspection)
                                   └─ ndm_extractemg ────► rat01-e.dat      (EMG removed; optional)
                                                               │
                                                               └─ ndm_hipass ► rat01-e.fil
```

Next: [2. Spike ELT](spike-elt.md).

## 1. Get one `.dat`

Convert the acquisition files with the step for the system. Each writes
`SESSION.dat` (interleaved int16, [format](../ndmanager-plugins/formats/dat.md))
and fills the session file from the recording's header where it can.

| System | Step |
|---|---|
| Plexon | [`ndm_plx2dat`](../ndmanager-plugins/commands/ndm_plx2dat.md) |
| AlphaOmega | [`ndm_aom2dat`](../ndmanager-plugins/commands/ndm_aom2dat.md) |
| Neuralynx, CED/Spike2, Amplipex | [format conversion](../ndmanager-plugins/commands/format-conversion.md) |
| EDF (clinical EEG; gives an `.lfp`, no `.dat`) | [`ndm_edf2lfp`](../ndmanager-plugins/commands/ndm_edf2lfp.md) |

```sh
cd /data/rat01
ndm_plx2dat rat01.yaml
```

Several files, systems or sampling rates become one `.dat` with the
[channel steps](../ndmanager-plugins/commands/channel-manipulation.md):
`ndm_resample`, `ndm_mergedat`, `ndm_extractchannels`,
`ndm_reorderchannels`, `ndm_concatenate`. For many days at once,
[`ndm_start`](../ndmanager-plugins/commands/ndm_start.md) converts, merges
and concatenates each day from a template session file.

The raw `.dat` is never modified by any later step.

## 2. Describe the probe

[`ndm_setupgroups`](../ndmanager-plugins/commands/ndm_setupgroups.md) turns
the session file's `probes:` list into anatomical groups and spike groups
with site positions ([`.probe` files](../ndmanager-plugins/formats/probe.md)).
The spike groups decide what is detected and sorted together, so check them
in ndmanager (or open the `.dat` in NeuroScope) before going on.

A new session file says `databank: {layout: units, version: 1}`: each spike
group's files go into their own directory, and the `.dat`, `.fil`, `.lfp`
and `.yaml` stay at the top
([databank layout](../ndmanager-plugins/formats/databank.md)).

## 3. Look at it

```sh
ndm_lfp rat01.yaml        # → rat01.lfp
neuroscope rat01.yaml
```

A first LFP makes the recording quick to browse: dead channels, saturation,
the order of the sites. This LFP still contains the spikes; the LFP made
after the cleaning rounds
([3. Multi-round curation](two-round-cleaning.md)) does not.

## 4. Remove the EMG (optional)

[`ndm_extractemg`](../ndmanager-plugins/commands/ndm_extractemg.md) finds
the component every channel of a probe shares, removes it, and writes its
events.

```sh
ndm_extractemg rat01.yaml     # → rat01-e.dat, rat01.emg.<probe>, rat01.res.emg.<probe>, …
```

The cleaned recording is a [signal base](../ndmanager-plugins/commands/ndm_lineage.md):
`rat01-e`, the session's name with the code `e` for "EMG removed". Every
later step runs on it under that name, and its products take the name
(`rat01-e.fil`, `rat01-e.res.standard.3`). `rat01.lineage` records how it was
made. Set `emgClean: no` to get the EMG events without a cleaned recording.

## 5. Filter

```sh
ndm_hipass rat01-e     # → rat01-e.fil   (ndm_hipass rat01.yaml without the EMG step)
```

[`ndm_hipass`](../ndmanager-plugins/commands/signal-processing.md) is a
zero-phase Butterworth high-pass by default; `filter: median` gives the
median filter. `ndm_bandpass` is the alternative. Run one of them: the
second finds the `.fil` and skips.

## Running it as one pipeline

Each step skips (exit 10) when its output exists, so the commands above can
be re-run after an interruption. To run them as one unit, draw them in
ndmanager's Pipeline tab and save the graph as `rat01.ndm.<name>.pipeline`;
[`ndm_start`](../ndmanager-plugins/commands/ndm_start.md) runs it in graph
order and places each step on the signal base the graph has reached at that
point. The shipped `templates/pipelines/two-round-cleaning.pipeline` starts
with exactly these steps.

## What is on disk afterwards

| File | From | Kept |
|---|---|---|
| `rat01.dat` | conversion | always |
| `rat01.yaml` | conversion, `ndm_setupgroups`, ndmanager | always |
| `rat01.lfp` | `ndm_lfp` | until the spike-free LFP replaces it |
| `rat01-e.dat`, `rat01-e.yaml` (a link) | `ndm_extractemg` | until round 1 is subtracted in place |
| `rat01.emg.*`, `rat01.res.emg.*`, `rat01.emg.meta.yaml` | `ndm_extractemg` | always |
| `rat01-e.fil` | `ndm_hipass` | until round 1 is subtracted |
| `rat01.lineage` | `ndm_extractemg` | always |

## See also

- [Pipeline overview](../ndmanager-plugins/pipeline.md), steps 1–3
- [Parameters](../ndmanager-plugins/parameters.md): how a step is configured
- [`ndm_clean`](../ndmanager-plugins/commands/ndm_clean.md): removing intermediate files
