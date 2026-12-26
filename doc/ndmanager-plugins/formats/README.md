# File formats

The files the `ndm_*` steps read and write. Per-group spike files follow one
naming scheme, `SESSION.<type>.<method>.N` — start with
[file naming](naming.md).

## Continuous signals

| File | Description |
|---|---|
| [`.dat` / `.fil` / `.lfp`](dat.md) | Interleaved int16 signals (wide-band, filtered, LFP; also the cleaned signal bases `-e.dat`, `-es1.dat` ([`ndm_lineage`](../commands/ndm_lineage.md)), `.emgclean`, slices) |
| [`.px<stream>`](pxstream.md) | Extra Plexon continuous streams (`.pxai`, `.pxfp`, …) |
| [`.sub.N`](sub.md) | What a strip subtracted from a recording, per spike group: the stripped recording is the one before it less these records, sample for sample |
| [EMG files](emg.md) | `-e.dat` (`-emgclean.dat` with `naming: legacy`), `.emg.<probe>`, the flat component, envelope, bursts, events and metadata from `ndm_extractemg` |

## Spikes and clusters

| File | Description |
|---|---|
| [Naming convention](naming.md) | `<base>.<type>.<method>.<group>` and how readers resolve it |
| [Databank layout](databank.md) | Which directory each file is in: `databank:` in the session YAML, `flat` and `units/probe_<PPPP>/spk_group_<GGGG>/` |
| [`.res.<method>.N`](res.md) | Spike times (shared by all methods of a group) |
| [`.rsf.<method>.N`](rsf.md) | The sub-sample part of each spike time, beside the `.res` |
| [`.spk.<method>.N`](spk.md) | Spike waveforms |
| [`.fet.<method>.N`](fet.md) | Feature vectors |
| [`.pca.<method>.N`](pca.md) | PCA basis |
| [`.nst.<method>.N`](nst.md) | Noise statistics (mean + covariance of spike-free windows) of a waveform space |
| [`.clu.<method>.N`](clu.md) | Cluster assignments |
| [`.clc.<method>.N`](clc.md) | Child (atom) clusters of a hierarchical clustering |
| [`.clp.<method>.N`](clp.md) | Atom → fiber map |
| [`.cli.<method>.N`](cli.md) | Cluster information (structure, type, quality, notes) of one clustering |
| [`.pxres` / `.pxclu` / `.pxspk.N`](pxspikes.md) | Plexon's online spikes |

## Post-sorting

| File | Description |
|---|---|
| [`.col.<method>.N`](col.md) | Collision decomposition results |
| [`.eap.N`](eap.md) | Template-class membership and offsets |
| [`.spkc.<method>.N`](spkc.md) | Sparse corrected waveforms of collision rows |
| [`.spkr.<method>.N`](spkr.md) | Sparse residual waveforms: the partner's spike of a collision row |
| [`.fetr.<method>.N`](fetr.md) | Sparse residual features: the `.spkr` records in a feature space |
| [`.addrows.N.<stage>`, `<type>add`](addedrows.md) | A stage that keeps only the rows it added: their index and per-file deltas |
| [`.pct.<method>.N`](pct.md) | The tree of local PCA spaces of a curation: a per-channel basis for each cluster after each step |
| [`.spkx.<method>.N`](spkx.md) | Extended records of rows the recording does not hold (residual spikes added as rows) |
| [`.tcl.N`](tcl.md) | Template-class registry |
| [`.wti.N`](wti.md) | Template-waveform index |
| [`.wtf.<method>.N`](wtf.md) | Template-waveform stack |
| [`.wtl.N`](wtl.md) | Manual template-lineage forest |
| [`.loc.N`](loc.md) | Per-spike source locations |
| [`.drift`](drift.md) | Probe drift trajectories (and `.dat.drift.P`) |
| [`.chunks.N`](chunks.md) | Drift-adaptive KiloKlustaKwik chunk boundaries |

## Session, probes, events

| File | Description |
|---|---|
| [`.probe`](probe.md) | Probe geometry and channel binding |
| [`.evt`](evt.md) | Timestamped events (text) |
| [`.pos`](pos.md) | Video tracking positions |

## Documented elsewhere

| File | Where |
|---|---|
| `.cur.<method>.N` | Klusters' curation log: [Klusters, files read and written](../../klusters/README.md#files-read-and-written) |
| `.klg.N`, `.model.N` | KiloKlustaKwik's run log and model: [KiloKlustaKwik, output files](../../kiloklustakwik/README.md#output-files) |
| `.mti.N`, `.mtf.<method>.N` | The committed template model: the [`.wti`](wti.md) / [`.wtf`](wtf.md) layouts, rendered from the [`.wtl`](wtl.md) |
| `<session>.lineage` | The cleaning history and the curated sort of each base: [`ndm_lineage`](../commands/ndm_lineage.md#sessionlineage) |
| fiber-kit's own files (`.cpos`, `.fk-cpos`, the `fiber-morpho` tables, stage reports, ...) | fiber-kit [`docs/files.md`](https://github.com/Gravios/fiber-kit/blob/main/docs/files.md) |

The session parameter file `SESSION.yaml` is described in
[parameters](../parameters.md) and `templates/template.yaml`.

---

*Part of the [ndmanager-plugins](../README.md) reference.*
