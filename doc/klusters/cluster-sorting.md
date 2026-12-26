# Cluster sorting and reordering

**Clusters → Sort Clusters** collects the operations that change the
*order* of clusters. They fall into two families:

1. **Reorder by Similarity** — a matrix-driven seriation that places
   similar clusters next to each other.
2. **Standalone sorts** — renumber clusters by a single scalar per cluster
   (spike count, time, contamination, …).

All of these preserve clusters `0` (artifact) and `1` (noise) at the
front. Except where noted, they **renumber** clusters (a single undoable
step that rewrites the `.clu` IDs and updates every view and the palette,
via `reorderClustersByPermutation`). The curation log gets one **Sort All
Clusters** (`SORT_ALL`) entry with the old → new id map.

With the curation matrices at the child level (`V`) the same commands sort the
children of the selected parents, which exchange their ids among themselves
([Sorting at the atom level](hierarchical-clustering.md#sorting-at-the-atom-level)).

A renumbering sort leaves the open curation matrices (error, template,
residual, drift) under the old ids, so it updates them, in every display,
as `U` would; nothing is computed where no matrix is open. Undoing the
sort does not: press `U`.

## Reorder by Similarity (`Shift+S`)

Orders the non-special clusters so that similar ones are adjacent. Two
preferences (Preferences → Curation → **Cluster order**) control it.

### Algorithm — `reorderMethod`

| Value | Method | Basis |
|---|---|---|
| `0` *(default)* | Single-linkage (MST) | Seriation of the error/template similarity matrix by a minimum-spanning-tree leaf order. |
| `1` | Spectral (Fiedler) | Orders by the Fiedler vector of the similarity Laplacian — a **global** objective, so the whole layout (not just local neighbors) respects the similarity structure. |
| `2` | Feature-space (PC1) | Orders by the first principal component of the clusters' feature-space centroids. Reads the `.fet` directly; needs no matrix. |

Methods 0 and 1 need a computed error (or template) matrix in the active
display; if it is stale they recompute once and re-run automatically.

### Scope — `reorderDisplayOnly`

| Value | Effect |
|---|---|
| `false` *(default)* | **Renumber**: cluster IDs are rewritten into similarity order; every view, the palette, and the `.clu` follow. |
| `true` | **View-only**: the error-matrix rows and the (parent) cluster palette are re-laid-out into similarity order **without** changing any cluster ID. Nothing is written to `.clu`. Applies to the parent palette only; child palettes keep their natural order. |

## Standalone sorts

| Menu entry | Orders clusters by |
|---|---|
| **Sort Clusters by Spike Count** | Descending spike count (largest becomes `2`). |
| **Sort Clusters by Time** | Ascending starting-edge time (earliest-firing becomes `2`). |
| **Sort Clusters by Contamination** | Descending refractory (ISI-violation) contamination. |
| **Sort Clusters by SNR** | Descending signal-to-noise ratio of the mean waveform. |
| **Sort Clusters by Largest Amplitude** | Descending peak-to-trough amplitude of the mean waveform, on the channel where it is largest (biggest unit becomes `2`). |
| **Sort Clusters by Largest Amplitude by Channel** | Blocks of clusters, one per channel in channel order, each holding the clusters whose largest amplitude is on that channel, biggest first. |

The SNR and amplitude sorts read the cached mean waveforms; clusters
without a computed mean waveform sort last.
| **Sort Clusters by Error p-value** | The error-matrix confusion structure (needs a computed error matrix). |
| **Sort by Residual (Gated by Count)** | The residual-matrix separability, gated by spike count (needs a computed residual matrix). |
| **Sort by Nearest-Neighbour Waveform** | A greedy nearest-neighbor chain over per-sample **median** waveforms (see below). |
| **Sort by Waveform (Global / Spectral)** | Spectral (Fiedler) seriation of the median-waveform similarity (see below). |

## Waveform sorts: local vs global

The two waveform sorts share the same input — each cluster's per-sample
**median** waveform (read from `.spk`, robust to the odd artifact spike
in a way a mean is not) — and differ only in how they order it. Both are
matrix-free (no error/template matrix required) and run under a wait
cursor.

**Preferences → Curation → Cluster order → Waveform sorts** can switch
both to the per-sample **mean** waveform. The median holds each
cluster's spikes in memory and sorts every sample; the mean is a single
running sum, so it is lighter on very large clusters. An artifact spike
pulls the mean, so the median stays the default.

- **Nearest-Neighbour Waveform** walks a greedy chain: start at one
  cluster, then repeatedly step to the nearest not-yet-placed cluster by
  Euclidean waveform distance. This is **local** — each step is locally
  optimal, but with no global objective the chain can jump when a local
  neighborhood is exhausted.
- **Waveform (Global / Spectral)** orders by the Fiedler vector of the
  waveform-similarity Laplacian (similarity = `dmax − distance`). This
  minimizes a **global** objective, so the whole arrangement reflects
  which groups of clusters sit where and avoids the greedy chain's
  discontinuities.

As a rule of thumb: the greedy chain preserves exact nearest-neighbor
adjacencies; the spectral sort gives a more globally coherent layout.
Cost is dominated by reading the spikes (`O(total_spikes × waveform
length)`); the distance matrix and seriation are `O(N² …)` in the cluster
count `N`, so the spectral/NN sorts are best on moderate `N`.

---

*Part of the [klusters](README.md) documentation.*
