# First-time spike sort

Walks a fresh recording from raw acquisition through to a
manually-curated `.clu.<method>.N`. Assumes you have a session YAML — for
new recordings, ndmanager generates one from a template; see
[`../ndmanager/README.md`](../ndmanager/README.md).

## Steps

### 1. Acquire and convert

Convert the acquisition file to neurosuite format. For AlphaOmega:

```sh
cd /data/recording_001
ndm_aom2dat recording_001.yaml
```

Produces `recording_001.dat` (interleaved int16) and a populated
`recording_001.yaml` with calibrated per-group KiloKlustaKwik defaults.
For other systems, see [format conversion](../ndmanager-plugins/commands/format-conversion.md).

A new session YAML says `databank: {layout: units, version: 1}`: every
step below writes each spike group's files into its own directory,
`units/probe_<id+1>/spk_group_<N>/` (`recording_001/units/probe_0001/spk_group_0001/recording_001.clu.stderiv.1`, …),
while the `.dat`, `.fil`, `.lfp` and `.yaml` stay at the top. The file
names below are the same in both layouts; only the directory differs. A
session from before the layouts existed is `flat`, with every file in one
directory, and runs as it always did. `ndm_databank migrate recording_001`
moves it to `units`. See [databank layout](../ndmanager-plugins/formats/databank.md).

### 2. Preprocess

Run the standard preprocessing chain:

```sh
ndm_hipass         recording_001.yaml                   # → .fil
ndm_lfp            recording_001.yaml                   # → .lfp
ndm_detectspikes   recording_001.yaml                   # → .res.standard.N (spike times)
ndm_extractspikes  recording_001.yaml --method stderiv  # → .spk.stderiv.N (waveforms at those times)
ndm_pca            recording_001.yaml --method stderiv  # → .fet.stderiv.N
```

Detection writes the spike times; extraction reads them and writes
waveforms in the chosen transform (`standard`, `sdiff` or `stderiv`), so
the extraction method may differ from the detection method. Every later
step must use the same method as extraction, because each one reads and
writes files named `.<type>.<method>.N`. Instead of passing `--method`
on every command you can set `method` in each program's node of the
session YAML; the command-line flag wins over the YAML.

For the raw (`standard`) variant, drop `--method stderiv` everywhere
(standard is the default) and add `ndm_spikecleaner` + `ndm_denoiseuniform`
before PCA. See
[spike detection](../ndmanager-plugins/commands/spike-detection.md)
for the trade-offs.

### 3. Automatic clustering

```sh
ndm_klustakwik recording_001.yaml --method stderiv
```

Runs KiloKlustaKwik for every spike group sequentially (groups are
sequential, but KiloKlustaKwik itself is multi-threaded across chunks and
runs). It reads `recording_001.fet.stderiv.N` and writes
`recording_001.clu.stderiv.N` per group.

For details on the chunked-CEM pipeline, GPU dispatch, and Phase 2.5
subspace reclustering, see
[`../kiloklustakwik/README.md`](../kiloklustakwik/README.md).

### 4. Curate manually

Open one shank at a time:

```sh
klusters recording_001.fet.stderiv.1                                         # flat
klusters units/probe_0001/spk_group_0001/recording_001.fet.stderiv.1         # units
```

Or open the session YAML and pick a group. Standard editing
operations (split, merge, recluster, realign, nudge, dipsplit) are
documented in the [cluster-curation workflow](cluster-curation.md).

Record what you know about each unit as you go: right-click a cluster
in the palette to open its cluster information dialog (structure, type,
quality, notes — all free text).

Save with `Ctrl+S`. Klusters writes
`recording_001.clu.stderiv.N` and appends to
`recording_001.cur.stderiv.N` (no curation log is kept for the
`standard` method).

Repeat for each shank.

### 5. Validate

Open the session in NeuroScope to overlay clusters on the LFP and
event traces:

```sh
neuroscope recording_001.yaml
```

Look for clusters whose firing pattern lines up with expected event
markers (LFP ripples, behavioral events, optogenetic stimulations).
Suspect anything that fires uniformly without modulation — likely
noise or MUA.

## Next steps

After a clean first sort, you typically want:

- **[Re-extract at a lower threshold](re-extract-lower-threshold.md)** —
  recover weak units missed in step 2.
- **[Empirical priors](empirical-priors.md)** — once you have a few
  curated sessions on the same probe, train per-shank priors so
  `ndm_subcluster_unmatched` has better defaults.
- **[Iterative refinement](iterative-refinement.md)** — subtract
  curated waveforms and re-sort the residual.
- **[Drift correction](drift-correction.md)** — for chronic recordings
  spanning hours.

## See also

- [`ndm_aom2dat`](../ndmanager-plugins/commands/ndm_aom2dat.md)
- [`ndm_klustakwik`](../ndmanager-plugins/commands/ndm_klustakwik.md)
- [`../klusters/README.md`](../klusters/README.md)
- [Pipeline overview](../ndmanager-plugins/pipeline.md)
