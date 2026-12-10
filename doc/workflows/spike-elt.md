# 2. Spike ELT: extract, load, transform

From the filtered recording to files a sorter and Klusters can open.

- **Extract**: detect the spikes and cut their waveforms (`.res`, `.spk`).
- **Load**: where those files are, what they are called, and how a program
  finds them.
- **Transform**: clean, align and reduce the waveforms to features (`.fet`,
  `.pca`).

```
rat01-e.fil ──ndm_detectspikes──► .res.standard.N ──ndm_extractspikes──► .spk.<method>.N
                                                                              │
                                              [ndm_spikecleaner, ndm_alignspikes]
                                                                              │
                                                                  ndm_pca ──► .fet.<method>.N, .pca.<method>.N
```

Before: [1. Processing the raw `.dat`](raw-dat-processing.md).
Next: [3. Multi-round curation with fiber-kit](two-round-cleaning.md).

The examples run on the signal base `rat01-e`. Without the EMG step, use
`rat01.yaml` in its place.

## Extract

```sh
ndm_detectspikes  rat01-e                      # → rat01-e.res.standard.N   (spike times)
ndm_extractspikes rat01-e --method stderiv     # → rat01-e.spk.stderiv.N    (waveforms at those times)
```

[`ndm_detectspikes`](../ndmanager-plugins/commands/spike-detection.md)
thresholds each spike group of the `.fil`. Its `thresholdFactor` is the one
number that decides how many spikes there are: the first round of a
multi-round sort uses a high value (large, clean spikes), the next rounds a
lower one.

[`ndm_extractspikes`](../ndmanager-plugins/commands/spike-detection.md#ndm_extractspikes--waveform-extraction-res--spk)
cuts a waveform at each time. Its `method` says what the waveform is:

| `method` | The waveform |
|---|---|
| `standard` | the `.fil` snippet as it is |
| `sdiff` | its spatial derivative across the group's channels |
| `stderiv` (and `stderiv_…` tokens) | spatial, then temporal derivative: common noise is rejected twice |

The spike times are shared: one detection serves every method of a group, so
`standard` and `stderiv` waveforms of the same spikes can sit side by side.
The raw (`standard`) waveforms are worth extracting even when the sort uses
`stderiv`: spike subtraction and fiber-kit's round assignment read them.

## Load

A spike file is named `<session>.<type>.<method>.<group>[.<stage>]`
([file naming](../ndmanager-plugins/formats/naming.md)):

| Part | Example | Meaning |
|---|---|---|
| session | `rat01-e` | the session, or a signal base of it |
| type | `res`, `spk`, `fet`, `clu` | what the file holds |
| method | `stderiv` | the waveform transform; every step of one sort uses the same one |
| group | `3` | the spike group |
| stage | `fc_unmix`, `r1` | a sorter's or a curator's version of the same rows (optional) |

Where the file is depends on the session's
[databank layout](../ndmanager-plugins/formats/databank.md): `units` (the
default for a new session) keeps each group in
`units/probe_<id+1>/spk_group_<N>/`; `flat` keeps everything beside the
`.yaml`. The names are the same in both, and every program asks the session
for the path, so the commands here do not change.
`ndm_databank migrate rat01` moves a flat session to `units`.

Open a group in Klusters by its feature or cluster file:

```sh
klusters units/probe_0001/spk_group_0003/rat01-e.fet.stderiv.3
```

## Transform

```sh
ndm_pca rat01-e --method stderiv     # → rat01-e.fet.stderiv.N, rat01-e.pca.stderiv.N
```

- Optional clean-up first: [`ndm_spikecleaner`](../ndmanager-plugins/commands/spike-detection.md#ndm_spikecleaner--drop-flat--railed-waveforms)
  drops flat and railed waveforms, `ndm_denoiseuniform` removes events that
  are the same on every channel.
- Optional alignment: [`ndm_alignspikes`](../ndmanager-plugins/commands/alignment.md)
  moves each spike to its peak before the PCA.
- [`ndm_pca`](../ndmanager-plugins/commands/pca.md) projects each channel's
  waveform onto its principal components and keeps the basis (`.pca`), so
  [`ndm_refeaturize`](../ndmanager-plugins/commands/pca.md) can project
  other spikes onto the same basis later. A second feature space over the
  same waveforms is another method token (`stderivex` over `stderiv`).

The group is now ready for a sorter: [`ndm_klustakwik`](../ndmanager-plugins/commands/ndm_klustakwik.md)
(KiloKlustaKwik) or the `ndm_fiber-kit` plugin, each writing
`.clu.<method>.N`.

## Several methods from one detection

A pipeline file can fan a step out over rows: one *Extract* node with the
rows `method: standard` and `method: stderiv`, and a *PCA* node on each row.
The two-round template does this
([`ndm_start`](../ndmanager-plugins/commands/ndm_start.md), "Multi-nodes").

## What is on disk afterwards

Per spike group *N*, under the signal base:

| File | From |
|---|---|
| `.res.standard.N` | `ndm_detectspikes` |
| `.spk.standard.N`, `.spk.stderiv.N` | `ndm_extractspikes`, one per method |
| `.fet.stderiv.N`, `.pca.stderiv.N` | `ndm_pca` |

## See also

- [Pipeline overview](../ndmanager-plugins/pipeline.md), steps 4–5
- [First-time spike sort](first-time-sort.md): the same steps, then one sort and one curation
- Formats: [`.res`](../ndmanager-plugins/formats/res.md), [`.spk`](../ndmanager-plugins/formats/spk.md), [`.fet`](../ndmanager-plugins/formats/fet.md), [`.pca`](../ndmanager-plugins/formats/pca.md)
