# Design notes

Deep technical references for changes that span enough surface area
to warrant a dedicated document. Each file describes the design,
trade-offs, and implementation of one substantial topic. New entries
are indexed in [`../../CHANGELOG.md`](../../CHANGELOG.md) by date.

The convention: every `CHANGELOG.md` entry that runs longer than a
paragraph gets a `doc/design/<topic>.md` sibling. The CHANGELOG is
the time-ordered index; the design docs are the durable reference.

> **Note on file naming.** Several documents below predate the
> [variant naming convention](../ndmanager-plugins/formats/naming.md) and
> describe the retired `.spkD` / `.fetD` / `.pcaD` "D-suffix" scheme (and the
> bash shims that bridged it) or untagged `.spk.N`-style names:
> `reextractspikes-v1.md`, `reextract-v2.md`, `decomposecollisions.md`,
> `template-yaml.md` and `subtractspikes-botm.md`. Several of these carry a
> dated status banner. They are kept as historical design records;
> for the current naming — `<base>.<type>.<method>.<group>` — see the naming
> reference.

## Index

| File | Topic |
|---|---|
| [`reextractspikes-v1.md`](reextractspikes-v1.md) | First spec: masked second-pass detection + shadow clustering |
| [`reextract-v2.md`](reextract-v2.md) | `ndm_reextractspikes{,_stderiv}` — extension handling, cross-pipeline shim |
| [`decomposecollisions.md`](decomposecollisions.md) | Collision decomposition algorithm and bug fixes |
| [`subtractspikes-botm.md`](subtractspikes-botm.md) | BOTM derivation (Proepper 2015) for `ndm_stripdat` |
| [`modeling-l1-vs-botm.md`](modeling-l1-vs-botm.md) | Side-by-side comparison: Layer 1/2 vs BOTM model fits |
| [`neuroscope-raster.md`](neuroscope-raster.md) | NeuroScope cluster raster / overlay stall fixes |
| [`neuroscope-audit.md`](neuroscope-audit.md) | NeuroScope full subsystem audit (2026-04-29) |
| [`template-yaml.md`](template-yaml.md) | Session YAML template parameter-block refresh |
| [`runchunkedcem-drivers.md`](runchunkedcem-drivers.md) | kiloklustakwik's two `RunChunkedCEM` drivers (`-ChunkFile` vs `-ChunkMinutes`) and where they differ |
| [`kk-prior.md`](kk-prior.md) | Per-probe empirical KK priors design (probe identity, hashes, friendly names) |
| [`ndm-start-root.md`](ndm-start-root.md) | ndmanager Pipeline tab — editable node graph with `ndm_start` as sticky root, plus the `ndm_start` dispatcher (reads `<session>.ndm.<name>.pipeline` first, falls back to the session YAML's `programs:`) |
| [`pipeline-tab-ux.md`](pipeline-tab-ux.md) | Pipeline tab: what works (first pass in a window, 2026-12-10), what is missing, and the plan for ease of use — run state on the nodes, run from the tab, templates, typed parameters, loop tables, undo |
| [`pipeline-tab-architecture.md`](pipeline-tab-architecture.md) | Pipeline tab: the parts the code is being taken into (the model `PipelineGraph` with its record of edits, history, the run controller, the views), what is built, and how to add a way to edit |
| [`optimization.md`](optimization.md) | Hardware and OS tuning recipe |
| [`substrate-labeling-refactor.md`](substrate-labeling-refactor.md) | Split the spike substrate from cluster labeling; unify flat + hierarchical as an N-layer model |
| [`errormatrix-compute-optimization.md`](errormatrix-compute-optimization.md) | Error-matrix compute — profiling and optimization roadmap |
| [`realign-gpu-batch.md`](realign-gpu-batch.md) | Cross-cluster GPU-batched PCA-Center "Align All" (design; hardware-only) |
| [`metal-backend.md`](metal-backend.md) | Apple GPU (Metal) backend: site inventory, the fp64 constraint, architecture, phases, validation; Phase 0 (Accelerate) as built |
| [`probe-maker.md`](probe-maker.md) | Probe Maker — interactive probe design and editing |

## Related

- **[CHANGELOG.md](../../CHANGELOG.md)** — date-ordered changelog,
  this index's primary cross-reference.
- **[../workflows/](../workflows/)** — task-oriented walkthroughs.
  Several design topics (priors, drift, BOTM) have a workflow
  counterpart that focuses on operational use rather than design.
- **[../../src/kiloklustakwik/CHANGES-inherited-from-canonical.md](../../src/kiloklustakwik/CHANGES-inherited-from-canonical.md)** —
  inherited canonical-engine history (v1.7 → neurosuite-3 diff). Lives in
  the source tree because it tracks code changes specific to that
  binary.
- **[../../src/kiloklustakwik/CHANGES.md](../../src/kiloklustakwik/CHANGES.md)** —
  KiloKlustaKwik-internal changes (DipSplit, time-shift merging, and other
  features that originated in the former experimental fork).
