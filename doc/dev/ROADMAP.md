# neurosuite-3 roadmap

A living document tracking work in flight, queued, and considered.  Updated as
work completes, scope shifts, or priorities change.

This roadmap is descriptive of *intent*, not a contract.  Items move between
sections, get retired, or get re-scoped.  The status indicators are:

- **🔥 active** — currently being worked on
- **🎯 next** — queued for the immediate next session
- **📋 planned** — committed-to, scheduled for upcoming work
- **💭 considered** — under evaluation; may move to planned or be dropped
- **✅ done** — completed (kept for ~1 quarter for reference, then archived)
- **❌ dropped** — considered and rejected, with rationale (kept indefinitely
  so we don't relitigate)

**Contents:** [Now](#now) · [Soon](#soon) · [Later](#later) · [Done](#done) · [Dropped](#dropped) · [Cross-cutting concerns](#cross-cutting-concerns)

---

## Now

### 🔥 active

*(Nothing currently in active flight at session boundary.)*

### 🎯 next

**Workstation live pass over the compile-verified GUI work.**
Much of the October GUI work (template curation, the paint refactor, the
Klusters input/Overview redesign, NeuroScope's input adoption) is
behaviour-preserving by construction but was only compile + link verified
in the cloud build.  One pass on the reference session, following the
"Live-pass status" / "Open" notes in the 2026-10-05 → 10-09 `CHANGELOG.md`
entries: the lineage overlay (right-click menu, fold, band, ribbon, delete,
amplitude tracking), the four matrix template strips + click-to-overlay,
each repainted view after the paint refactor, and the Klusters + NeuroScope
mouse gestures and Preferences ▸ Input rebind/persist/keymap round-trip.
Since 2026-10-17 also the radial context menu on a real desktop (tested only on
Xvfb): Right-click on each view, the lineage overlay keeping its own
right-click menu, the X / Y wedges greyed in a display without a cluster
view, transparent corners under a compositor, Preferences ▸ Radial menu edits
on the reference session; and the action icons under the desktop's own icon
theme (the Standard rows now come from it).
Check Preferences ▸ Input / Reset all before suspecting a regression (a
stale saved override reads exactly like one).  Estimate: 1 session.

**Collision loop on a real session (fiber-kit + Klusters).**
Everything about collision rows (2026-11-23, see Done) was validated on
synthetic sessions and on collisions made on real spikes; no real session
had its `.fil` at hand.  The first run is sirotaA-jg-000005-20120312
group 8 with fiber-kit's two plans (flag-artifacts, flag-collisions,
fiber-session, fiber-polish -> `fc_polish`; then fiber-clean, fiber-unmix
-> `fc_unmix` with its `.eap` / `.tcl` / sparse `.spkc`).  To read off it:
the shares of the noise that `fiber-unmix` calls one / collision / shadow /
partial / unexplained, against the 71-79 % "single known unit" measured by
hand on `fs_polish`; purity and held spikes of `fc_unmix` against the
curated `cur_pl`; in Klusters, whether the corrected collision rows of a
few units look like the unit (waveform view) and sit in it (cluster view);
the size of the `.eap` and the time of the rebuild on 800,000 spikes (only
measured on 800).  The two plans are not in fiber-kit's `plans/` yet.
Started 2026-11-23 on the user's workstation: the flag steps wrote the mask
(6 artifacts, 48,978 probable collisions = 6.0 % of 815,728 spikes; 46,008
by the score, 8,099 with another detection within 26 samples); the sort was
running when this was written.  Estimate: 1 session once the run is back.

**Two-round cleaning on a real session.**
The cleaning rounds (signal bases, `ndm_lineage`, the looping pipeline file,
`ndm_gate`, in-place `ndm_stripdat`, fiber-kit's `fiber-rounds`; CHANGELOG
2026-12-09 → 12-10) were checked on stand-in steps and synthetic groups only.
First run: `templates/pipelines/two-round-cleaning.pipeline` on 0316 group 7
or 8, start to finish, with real curation at both gates.  To read off it: the
share of round 2's spikes `fiber-rounds` gives to round-1 units and how many
of those the curator takes back; the residue cluster's size; the ISIs the
merge makes across the rounds; the time of assign on a full group; disk use
at each stage against the two-recordings limit.  The Pipeline tab had its
first pass in a window on 2026-12-10 (`doc/design/pipeline-tab-ux.md`, "State");
on the real run, follow it with `ndm status` and note what the tab should have
shown.  Estimate: 1–2 sessions.

**Pipeline tab: show the run, and go on from it.**
The tab edits the pipeline but says nothing of its run.  First step of the plan
in `doc/design/pipeline-tab-ux.md` (A2, A1, B2): a stage line with the one
button that goes on (Run, Continue, Release gate), each node marked done /
running / waiting / failed / stale from `ndm status --json`, and node subtitles
that tell two nodes of one plugin apart.  Then run from the tab with a log pane
(A3) and *Open in Klusters* on a waiting gate (A4).  The rest of the plan
(templates instead of presets, typed parameters, loop and row tables, undo,
tidy, folding a loop on the canvas) is ordered there.  Estimate: 2 sessions for
A2 + A1 + B2, 1–2 for A3 + A4.

**Make the CI `-Wshadow` warnings a hard gate.**
CI exists (`.github/workflows/ci-linux.yml`, Ubuntu 24.04 / 25.10 / 26.04 /
26.10, CPU, Qt6) and builds
with `-Wall -Wextra -Wshadow`, but warnings are non-fatal: klusters and
libklustersshared are shadow-clean, the other components are not yet
audited.  Promote to `-Werror=shadow` per component as each is cleaned.
Selectively `#pragma GCC diagnostic ignored "-Wunused-parameter"` on the
few Qt slot signature sites that need it; don't blanket-disable.  Also
outstanding from the Qt 6.4–6.12 work: the per-release matrix covers
6.4, 6.9, 6.10 and 6.11; 6.12 still needs a job (none of these releases ships it).  Estimate: half a session per component.

---

## Soon

### 📋 planned

#### Pipeline runs: the fix plan of 2026-12-10

From audits 4 and 5 of the pipeline code (`claude/pipeline-code-audit-4-2026-12-10`,
`-5-` in the project).  Done the same day: the run lock per session (atomic,
across hosts, pipeline names and killed runs; `ndm_start --unlock`), the
session's parameter file following whichever copy changed, `ndm_start` typed
inside the session's directory, the conversion steps.  Left, in this order:

- *(done 2026-12-10)* **Conversion steps as plan steps**, with an `overwrite`
  parameter: a node of a per-session plugin runs once per raw piece with its
  own parameters, a state line per piece, and failures that block what depends
  on it (`ndm_start.md`, *Conversion steps*).  Not done with it: rows, loops and gates on
  conversion nodes.
- **A scripted test of the Pipeline tab**: a headless driver in ndmanager that
  performs a list of actions and prints the result, for what is checked by
  hand or not at all today (folding, the live theme switch, Release gate on a
  second gate node, a failing save, Save As, deleting nodes and edges).
  Estimate: 1 session.
- **Small ones in the tab**: two edges between the same nodes from different
  rows; the shipped templates instead of the hard-coded presets (which use the
  deprecated aliases).
- Not ours to do here: the touchpad fix (ns-0352) on such a device.

#### Cleaning rounds: what is left (2026-12-10)

Agreed on 2026-12-10: all of the list below is to be built as described, and
**the merged sort is written onto the newest base** (the first of the two ways
out named there).  Changed on 2026-12-17: it stays on round 1's base, whose
`.fil` is made again (see the item below).

From the three audits (`claude/rounds-pipeline-audit-2026-12-09`,
`claude/rounds-audit-3-neuropixels-roadmap-2026-12-10` in the project):

- ~~**A recorded pointer to the curated sort** of each base and group~~ --
  done 2026-12-17: `ndm_gate` records it in `<session>.lineage` when it opens
  (`kind: curated`, `ndm_lineage curate` / `curated`); `ndm_stripdat` reads it
  when no `cluStage` is named; fiber-kit's assign and merge read it.
- **One lineage reader for both repositories.**  fiber-kit parses a base's
  name on its own (`parent_base`) and accepts names `ndm_lineage` would not.
  With it, `ndm_lineage` as an importable module (one `python3` per call from
  bash today).
- ~~**More than two rounds as one sort.**~~  Not planned (decided
  2026-12-17): two rounds are enough.  `fiber-rounds --do merge` joins a base
  with its parent only, and that stays the rule.
- ~~**The merged sort has no signal under it**~~ -- done 2026-12-17, decided
  again: the merge stays on round 1's base, and its `.fil` is made again
  (`ndm_lineage refil`: a replayed `.dat`, filtered with the settings in
  `.fil.params`, removed again).  The newest base (decided 2026-12-10) has
  round 1's spikes subtracted from its `.fil`, so Klusters would realign and
  re-featurize them on what the subtraction left.  Decided on 2026-12-25: the
  `.fil` is not needed once the pipeline is done, and the session keeps to
  three recording-size files.  The two-round pipeline files switch the
  rebuild off (`FK_ROUNDS_REFIL=off` on the merge node); `ndm_lineage refil`
  makes the `.fil` by hand.
- **Two recording-size files** (planned 2026-12-26; the plan is
  `claude/plan-two-recording-size-files-raw-dat-and-one-fil-2026-12-26` in the
  project): the raw recording and one `.fil`, which each strip changes in
  place and renames with the base.  A cleaned `.dat` is then no file any more:
  each cleaning step leaves a record, and the filter and the resampler take
  the records out as they read the raw recording.  Done: the strip's record
  ([`.sub`](../ndmanager-plugins/formats/sub.md), `ndm_subrecord.py`,
  `process_subtractspikes --sub-record`).  Open, in this order: a reader in
  `libneurosuite-core` that subtracts the records, used by
  `process_butterworth` and `process_resample`; `ndm_lineage` on a base
  without a `.dat` (`refil`, `export`); the EMG leaving at the filter;
  `ndm_stripdat` on the `.fil`; `ndm_lfp`; the pipeline file; Klusters' Trace
  Display on the `.fil`; fiber-kit's default for `FK_ROUNDS_REFIL`.
- **The round files in the contract and the format docs**: `.rnd`, the assign
  manifest (`.rounds.<method>.<g>.<stage>.tsv`), `.lineage`, the stage names
  `r1` / `rounds`.
- **Per-session plugins** still go by plugin type in a pipeline file: see the
  fix plan above (conversion steps as plan steps).  The Plugins tab shows one
  entry per plugin with the first node's values; documented as a limit.
- A collision keeps only its first unit in the assign stage.

#### Klusters: the edit lock, what is left (2026-11-24)

While a job runs every editing action is disabled (CHANGELOG, 2026-11-24).  Left:

- **A lock per cluster.**  The automatic realign after a merge holds every edit until it is done;
  edits to clusters the realign does not touch could go on.  Needs the realign's cluster set
  held by the lock and checked by each edit.
- **Entry points that are not actions**: a mouse tool armed before the job started, the palettes'
  context menus, the Recommended-merges panel, the template palette.  Each needs
  `refuseWhileBlocked` at its commit.
- **Cancel** stops a process job and a realign of several clusters between two of them.  One
  cluster's realign cannot be stopped halfway (rows written in place, no journal of the part
  done), nor the realign job of the queue lane (the one after a merge).
- The per-state lists in `slotStateChanged` (reclusterState, realignState) are now redundant
  with the lock for the editing actions and can go once the lock has been used for a while.

#### Klusters undo: what is left after the single history (2026-11-24)

The audit fixed five faults and the single undo history closed the four behavior gaps
(CHANGELOG, 2026-11-24, two entries).  Left:

- **Memory of a large command.**  The depth counts steps, and a step keeps every level it
  pushed (up to ten times the depth): a Break Up into 100 parents holds 100 labellings until
  it leaves the history.  Wanted: one level per command, which needs `Data` to open and close
  a level explicitly and one merged edit descriptor for the views.
- **The nudge is not undoable** (Sort Spikes by Time neither: it rewrites the files and
  reopens).  A realign is, since 2026-11-25: its record holds every row as it was and as it
  left it, and Undo / Redo write them through the function the realign writes with
  (`realignApplyRows`, `KlustersDoc::applyRealignBatch`).  Open:
  - the nudge writes no record; it drops the realign steps instead (`dropRealignUndo`).
    The same record would make it a step;
  - the kept rows are in memory, capped by a preference (`realignUndoMemoryMB`, 4 GB);
    a file beside the working copies would lift the cap;
  - **validated on generated sessions only** (`test_realign_undo.py`: the saved files byte
    for byte).  `src/klusters/test/selftest/check_realign_undo_on_session.py` runs the
    same comparison on a copy of a real group; it has not been run on one.
- **Memory**: every level of the history holds one atom labeling (4 bytes a spike) next to the
  parent level: 20 levels of 2 M spikes are 160 MB.
- Tested with scripted synthetic sessions only (`test_undo_pairing.py`).

**Apple GPU (Metal) backend.**
macOS has no CUDA, HIP or SYCL, so every GPU site needs a Metal
implementation beside the others.  Decided: Apple silicon only (M1+, macOS
14+), host code on Apple's C++ wrapper (metal-cpp, vendored), kernels
embedded as source and compiled at run time (no full Xcode needed), one more
`USE_METAL` block in the existing runtime dispatchers.  Apple GPUs have no
fp64, so the sites split three ways: fp32/int16 ones port directly (KK CEM,
realign xcorr, PCA refine, decomposecollisions, medianfilter,
medianthreshold, spikegrouper, Butterworth in single precision);
the shift probe and the Grouping Assistant (FP32 option) port if a float
version validates; the spectrogram (cuFFT D2Z), EMG (Dgemv) and the fiber
mean-shift stay on the CPU, with Accelerate.  Phases: 0 Accelerate, 1
CMake + MetalContext + `process_medianthreshold`, 2 the other plugins
(medianfilter, butterworth, spikegrouper; decomposecollisions has nothing
to accelerate), 3 Klusters (realign xcorr, FP32 error matrix; PCA refine
stays on the CPU), 4 KiloKlustaKwik (CEM steps, xcorr; the shift probe is
disabled in every build, so nothing to port), 5 CI and docs (a lint of the
kernel signatures, `metal_kernels_compile`, `NS_DISABLE_METAL`,
`scripts/metal_validate.sh`) — all done 2026-10-21 and run by the macOS CI.
**Left: validation on an Apple-silicon Mac.**  Every GPU result needs
`scripts/metal_validate.sh` on the reference sessions against the CPU
paths; for KiloKlustaKwik the bar is "no further from the CPU than CUDA
is", so record the CUDA-vs-CPU figure on the workstation first.  Full plan:
[`doc/design/metal-backend.md`](../design/metal-backend.md).

**Wire the rest of `process_pca`'s exit paths to `setFailed()`.**
Three of the `exit(1)` paths in `process_pca.cpp` call `progress->setFailed()`
(checked 2026-11-23); about thirty do not, most of them before or outside the
progress bar's life.  Those that run while a bar is shown should end it with
the red ✗.  Estimate: trivial.

**Session-schema migrator chain.**
The writer and modifier already stamp `parameters.version` with
`kSessionSchema` (`"1.0"`, `version_contract.hpp`).  Still to do: have
`ParameterYamlReader` check that version and build the migrator chain
infrastructure (no migrators yet — just the chain).  Cheaper to do now,
while the schema is small, than after a breakage.  Estimate: 1 session for
infrastructure; migrators added as the schema evolves.

**Prune KiloKlustaKwik to the classic sorter.** *(decided 2026-11-24)*
KiloKlustaKwik is needed only as the KlustaKwik behind Klusters ▸ Recluster;
fiber-kit is the sorter and has a classic CEM of its own
(`fiber_kit/klustakwik.py`). Of 32,495 lines in 54 files and 219 options, the
classic sorter is about 9,500: CEM (`KK.cpp`), farthest-point and k-means++
seeding, the two-phase pass, the parallel restarts, the GPU E-step back ends,
the method-tagged file names. The rest — time chunks and their merge, time
shift and the realign port, the split stages, phase 2b, template matching,
re-featurising, VB-GMM, quality, priors, the fiber stage — goes.
Order:
1. Klusters: make the classic pass the recluster default (Preferences ▸
   Reclustering ▸ chunking "Off"; today's default is the sorter's 7-minute
   chunks) and compare the two on real selections. This is the check that
   nothing a curator relies on is in the part to be cut.
2. Cut: the 39 files, their options, tests and reference text; Klusters'
   chunking preference; add an OpenMP loop to the E-step (`KK.cpp` is serial
   on the CPU — the CPU gains today are across restarts and chunks).
3. The pipeline steps that need the cut parts: `ndm_applydrift` (chunk files),
   `kk_build_prior.py` / `kk_resolve_prior.py` (priors), and the chunking
   options of `ndm_klustakwik` and `ndm_subcluster_unmatched`.
4. Then compare the pruned C++ with fiber-kit's CEM on the same `.fet` and
   keep one, on evidence.
Open: whether the ndmanager sorting pipeline (step 3) is still used.
The pruning removes `klusters_realign.cpp`, the sorter's copy of Klusters'
realign pass, and with it the question of its two differences (rounding,
zero-filled pre-roll). It supersedes the three KiloKlustaKwik items below.
Estimate: 3-4 sessions.

**KiloKlustaKwik experimental sweeps.** *(superseded by the pruning above, if it goes ahead)*
Run with `-TimeMergeIter 100 -ChunkPreseedFraction 0.08`.  Scale vote-match
floor to `max(3, overlapSpikes/500)` in overlap merge.  Re-run
`eval_tier1.py` sweeps with corrected invocation (prior runs produced NaN
metrics).  Establishes performance baseline for ongoing algorithm work.
Estimate: 1-2 sessions including analysis writeup.

**KiloKlustaKwik 5-phase audit.** *(superseded by the pruning above, if it goes ahead)*
Run the same audit pipeline that hit klusters and libklustersshared over
`src/kiloklustakwik/`.  Expected yield: legacy code paths.  (The
`MergeThresh` and `UseFeatures` default issues once listed here are fixed:
`MergeThresh 0` auto-calibrates to χ², `UseFeatures` defaults to `"all"`.)
Estimate: 2-3 sessions.

**Refactor duplicated `_RunChunkedCEMFromPoints` body in KiloKlustaKwik.** *(superseded by the pruning above, if it goes ahead)*
From memory entries, this is duplicated.  Standalone refactor; doesn't
require the full audit.  Estimate: half a session.

**Drop the Template Library tab.**
The last planned step of template curation.  The left-column Template
palette replaced it as the editing surface; the tab
(`DisplayType::TEMPLATE_LIBRARY`, `createDisplay`, the auto-show pref) is
kept only as the advanced-CRUD fallback (merge / rename / update /
regenerate) until the palette has proven out in the live pass above.
Move or retire that CRUD first.  Estimate: 1 session.

**Templates for every feature space.**
Template generation writes a `.wtf` per `.spk` variant, but the variants other
than the `.clu`'s own can be stale after realign / nudge.  Build them at the
time of the median-waveform computation for every `.spk` type, from waveforms
synced to the current spike times (Actions → Sync Feature Spaces provides the
synced `.spk`).  Design first — when to trigger, and how the per-variant
`.wtf` relate to the method-less `.wti`.  Estimate: 1–2 sessions.

**Klusters — Recluster Against References: what the first version leaves.**
Built 2026-11-23 (Actions → Recluster → Recluster Against References…, `CHANGELOG.md`,
`doc/klusters/README.md`).  Open: a first use on a real mixed cluster; a session with a
child layer (same code path as a recluster of one atom, not run); `-MinClusters` is the
preferences' value, not the number of references; seeding the sorter with the references
instead of only pooling them; an engine other than KiloKlustaKwik; and the pool size the
sorter needs (600 spikes in 13 dimensions came back as one cluster) -- fewer features for
a small pool would be the lever.

**Klusters — collision rows in super-sampled spaces.**
A `_U<f>` space still shows the raw record of a collision row (the rebuild
skips it and says so).  Proposed: no second fit in ticks.  The base-rate
fit already knows what was subtracted (raw - corrected, at base rate);
super-sample that with the space's own interpolation at the row's phase and
subtract it from the `_U` record.  One source of truth for offset and
amplitude, and fiber-kit can write `.spkc.<method>_U<f>` the same way.
Needs the base-rate space's records and templates while a `_U` space is
shown, and the partner part is only known inside the base-rate window (the
interpolation's edge samples).  Estimate: 1 session.

### 💭 considered

**Collision rows — smaller open points** (from the 2026-11-23 work).
- *Corrected features in the `.fet`.*  They are in memory only, as the
  corrected records are (a corrected value on disk cannot be told from a raw
  one).  A sparse sidecar beside the `.spkc` would let fiber-kit stages
  cluster on them; nothing asks for it yet.
- *The partner's tail.*  A partner template ends at its own window; what
  lies beyond stays in the row (`fiber-unmix` extends by 8 samples for the
  same reason).  Longer templates for the subtraction only.
- *PCA refinement of a realign* compares raw cuts at candidate lags and
  leaves collision rows out.  It could subtract the partner part, shifted,
  from each candidate.
- *`spkc` as a custody type token*, so `parseAnchor` knows the file (today
  time-sort and dedup find it by name).
- *The `.col` decollide sidecar* is still only reported by Sort Spikes by
  Time, not rewritten.

**fiber-kit — open points noted here for want of a roadmap there.**
- `test_profiles` ("fk run --config <file> runs that file's plan") fails on
  an unpatched checkout; never looked at.
- Stages called by hand with the bare family name (`stderiv`) still stop on
  a group that holds a base-rate and a super-sampled `.spk`; the launcher
  pins the base-rate token since 0.71.5, the later stages were not run on
  such a group.
- The polish residue cluster's id has to be copied from `fiber-polish`'s log
  into `fiber-clean --junk`; the stage could record it.
- A second sorting round on the cleaned noise gave poorer units (84 %
  against 96 % pure); not pursued.  Pre-flagging collisions keeps them out
  of the units but does not improve the sort of the rest (76.5 against
  76.4 %).
- `analysis/cluster-253-two-cells` in the project is wrong about the split
  (the user separated the two cells by hand in the story space); to be
  corrected from his `.clu`.
- High-density probes: see "High-density probes (Neuropixels):
  neurosuite-3's share" below.

#### High-density probes (Neuropixels): neurosuite-3's share (2026-12-10)

The design is fiber-kit's `docs/neuropixels-plan.md` (tiles as channel
groups, a spike sorted in one tile, a linker across tiles, a drift field).
Nothing of it is built on either side, and no Neuropixels recording is in the
project.  Here already: the `.pca` reader takes more than 64 channels, and
`ndm_pca_multichannel` has `neuropixels1` / `neuropixels2` templates.

neurosuite-3's pieces, in the order they unblock the rest (plan, section 7):

1. **A converter** from SpikeGLX (`.bin` + `.meta`) and Open Ephys to `.dat`,
   writing the site selection as a `.probe` file and `probes:` entry (the
   pattern of `ndm_plx2dat`).  Nothing can be tested before it.  It is a
   session step (`SESSION_STEPS` in `ndm_pipeline.py`; the placement test
   asks for the choice).
2. **The sample-offset correction** for Neuropixels 1.0 (channels of one ADC
   are sampled in turn), before the high-pass.  It changes the signal, so it
   needs a lineage code; `c`, `a`, `w` are reserved for other steps.
3. **The tile generator** in ndmanager: `channelGroups` with `tile:` keys,
   on request.  A new session-schema version.
4. **Detection once per event**, with the centroid, the tile and the border
   band, in a transient pass that writes the sparse filtered file, the noise
   snippets and the artifact mask.
5. **Klusters on the sparse filtered file** (realign, re-featurize), and on
   groups of 10–16 channels.
6. **`contract.yaml`**: the tile keys, `.tanchors`, `.tcells`, the sparse
   filtered file.  The plan predates contract 7 and plugin protocol 2.

Where the plan meets the cleaning rounds (decisions in the plan's section
10; all open):

- `ndm_stripdat` subtracts on the group's channels.  A tile's group is
  narrower than a cell's footprint, so the subtraction has to run once per
  event on the rows around the spike, not per tile.
- The filtered data of a base are stale once the base is subtracted in
  place: one transient pass per round, and a rule for what of a base outlives
  its strip (`retireFil` today removes the whole `.fil`).
- The drift steps run on the current signal base; the drift field that
  places a spike in a tile has to be one for all rounds.
- `ndm_lfp` on the cleaned base gives nothing on Neuropixels 1.0, whose
  spike band carries no LFP (a separate 2.5 kHz stream).
- Steps, gates and the run state are per session; a shank has 48–96 tiles.
  Either a node fans out over groups, as it does over rows, or one
  `ndm_fiber-kit` node owns the tile loop.

First step without new data: the plan's phase 0 and 0b on the reference
octrode group (two tiles, then two-round cleaning across them).

**One write path for the session YAML.**
All three GUIs read and write the session `.yaml` through libklustersshared,
but through two writers: ndManager saves with `ParameterYamlWriter` (the whole
document from its model, keeping keys it does not model), NeuroScope with
`ParameterYamlModifier` (patches its own sections in place). Klusters only
reads. Both writers share `yamlformat::emitWithLayout`, so the output looks
the same, but each section's encoding exists twice. Make one a mode of the
other (e.g. `ParameterYamlWriter` with a "only these sections" set) so a
section is written by one piece of code. Also: `klusters/src/compute/driftgeometry.cpp`
and `ndmanager/src/probepage.cpp` parse the session file with yaml-cpp
themselves before handing the root to the shared `readProbesSection` (read
only; could go through `ParameterYamlReader::getRawRoot()`).

**Klusters — events from spike annotation.**
Let a user label stretches of the recording from the spiking itself and
save them as an event file: for example, mark where a unit's waveform
changes shape between network states, so the change becomes a time-stamped
event usable alongside the session's other events.  Klusters already carries
dormant event support inherited from NeuroScope's trace view
(`eventsprovider.*`, `TraceWidget::addEventProvider`, and the event drawing
in `traceview.cpp`) that nothing creates or calls today.  It is kept in place
while it stays benign: two latent bugs in it were fixed during the warning
cleanup (0834 — the loaded event count was never stored; 0835 — the
single-column layout skipped selected events), and neither could be reached
by a user.  The work would wire a provider to the trace view, add the
annotation gesture (e.g. from a waveform or time selection), and write the
result in the event file format NeuroScope reads.

**Template curation — open UX questions.**
From the template-curation live runs, none blocking:
- how to return from a single-node overlay to the full class band in
  review mode, without changing primary or toggling edit mode;
- node / class labels on the matrices' extra template cells;
- exact per-spike out-of-window shading vs the current cheap range-overlap;
- whether the template matrices should also gate under Templates mode;
- a per-node cue (shade / alpha, or roots only) so a class's overlaid node
  means are distinguishable (the circular-shift stagger was rejected);
- showing a class's unit mean±std on bare class-select, before any fold;
- the oblique-basis scope still reads `.wti`; consumers of the *final*
  templates should read `.mti`/`.mtf`.

**Input system — remaining options.**
The Klusters and NeuroScope migrations are complete.  Optional:
cross-active-scope conflict reporting (only within-scope clashes are
flagged today); the policy on an in-scope conflict (block vs steal); and
user-droppable keymap presets (an `install(DIRECTORY keymaps/ …)` rule plus
a second `loadKeymapsFromDir` scan — presets are compiled in only).

**Paint structure — optional polish.**
The three refactor tiers are done.  Only if they clearly pay: a world/device
coordinate RAII guard (instead of manual `resetTransform`), an overlay
registry (register overlay objects instead of overriding
`paintWidgetOverlays`, worthwhile only if the overlay set grows).  (The
four matrices have a shared base since 2026-11-25: `MatrixViewBase`.)

**Probe-tab branch merge.**
Half-merged probe migration polluting dead-code analysis (`getShankIndex`,
`readAnatomyGroupMeta`, `writeAnatomyGroupMeta`, `getProbeId`,
`getSiblingElectrodeGroups` all flagged as dead).  Either finish the merge
or revert the partial state.  Decision needed: does Gravio plan to land it
soon, or table it longer?

**Resolve `Validator::fixup` analyzer false positives.**
Build base-class table from `class X : public Y` declarations; exempt
matched virtual override names from dead-code reports.  ~30 lines of
analyzer script.  Improves signal/noise across all future audit passes.
Estimate: half a session.

---

## Later

### 💭 considered

**Branching discipline review.**
Audit churn suggests feature-branch-per-topic flow would help.  Current
state appears to be everything-on-main, which means regressions in topic A
ship along with topic B with no isolation.  May be unnecessary if Gravio
prefers the current cadence; if so, drop this item.

**Memory hygiene cycle.**
Periodic prune of stale tarball-version-specific memory entries as work
completes.  Facts that belong in `STANDARDIZATION.md` shouldn't also live as
memory entries (duplication risk: STANDARDIZATION says one thing, memory
says another, they drift).  Process item rather than code item.


---

## Done

(Recent completions, kept for reference.  Items here move to
git history / `CHANGELOG.md` after roughly a quarter.)

<details>
<summary>Completed items</summary>

### ✅ ThreadSanitizer build and run *(2026-12-01)*

`-DNS_TSAN=ON` and `scripts/tsan/run-ctest.sh` (BUILD.md §7): the whole ctest
suite runs under ThreadSanitizer, with Klusters' hand-offs through Qt stated in
`jobs/threadhandoff.h` (CONCURRENCY.md §10). Fixed what the runs found: a
getter that wrote a member (`Waveforms::nbOfSpikes`), the GPU backend detection
(`activeBackend`), the realign worker reading the shown layer, the dimension
extrema read without their lock, `process_pca`'s progress bar advanced from
every OpenMP thread, and two self-test steps that raced a job (`timeSort`, the
views' jobs; `cancelJob` on a realign, the worker's start). ns-0223 → ns-0233.
Linux, Clang 18 and Qt 6.4.2
only; not run with a GPU backend, nor on the reference sessions (the tests' own
synthetic sessions only).

### ✅ Databank layout: a directory per spike group *(2026-11-28)*

New sessions keep each spike group's files in
`units/probe_<id+1>/spk_group_<g>/`, named by `databank: {layout: units,
version: 1}` in the session YAML; sessions without the key are `flat` and
read as before. The layout is an abstraction of its own (`databank.hpp`,
mirrored in `ndm_resolve_io.py`, `ndm_custody` and fiber-kit's `neuro_io`,
held together by `databank_vectors.tsv`). A new structure is one `Layout`
class. Klusters, NeuroScope, ndmanager, KiloKlustaKwik, every `ndm_*` step
and fiber-kit 0.74.1 follow it; `ndm_databank migrate` moves a session
between layouts. ns-0154 → ns-0172, fk-0046 → fk-0050. Reference:
`doc/ndmanager-plugins/formats/databank.md`. Not yet run on a real
recording in the units layout. ndmanager's move-the-directories dialog is
not tested (no GUI harness).

### ✅ Klusters: Recluster Against References *(2026-11-23)*

A cluster that is a mixture of known cells is sorted pooled with the clean
clusters of those cells; only the mixed cluster is replaced, by the pieces
of it the sorter's clusters hold.  A dialog asks which selected cluster is
the mixed one; the summary names the reference each piece was sorted with.
Reference: `doc/klusters/README.md` "Recluster Against References".  What
the first version leaves is under Soon.

### ✅ November 2026, by theme *(2026-11-02 → 11-22)*

Ninety-odd `CHANGELOG.md` entries; the entries are the reference.

- **Super-sampled waveform spaces** (11-11 → 11-20): the `_U<factor>` token,
  one tick `.res` per factor, `ndm_pca` and the extraction engines on
  super-sampled waveforms, realign and nudge in the shown space with the
  `.clu`'s own space following, spaces read when first shown.
- **Recluster engines and plugins** (11-07 → 11-10, 11-19): Recluster with
  fiber-kit on a sub-session, typed plugin descriptors and Preferences →
  Plugins, the active engine, the Refine mode, the Time chunks preference.
- **Curation tools** (11-18 → 11-22): Strip Residual Outliers (per time
  chunk, on children, from a seed cluster), Split Burst Followers, Split
  Off Spurious Spikes (the core cut, on the GPU), the quality dot, the
  spike under the cursor, Preferences pages that scroll.
- **Hierarchy** (11-07 → 11-21): child-level delete, watershed and sorts,
  where the selection lands after an edit, the curation matrices at the
  atom level, child ids disjoint from parent ids, the curation log's
  hierarchy commands.
- **ndm** (11-02 → 11-09): one `ndm` command for the plugins, man pages and
  tab completion, `--group`, `ndm_estimategeometry` (wire-bundle layout from
  coherence, the estimate in the probe file).
- **KiloKlustaKwik** (11-19 → 11-20): the time column is always the time
  axis; a heap overflow in the split trial; binary `.fet`/`.clu` no longer
  misread as text.

### ✅ fiber-kit reads the committed template model *(by 2026-11-20)*

`neuro_io.read_mti` / `read_mtf` exist and are checked by fiber-kit's
`test_golden_formats.py` against the shared reference files; the planned
"`.mti`/`.mtf` reader mirror" is done.

### ✅ Collision rows: `.eap` + sparse `.spkc` *(2026-11-23)*

A spike row that holds two units is shown, featurized and realigned as its
own unit's spike.  The `.eap` says which rows and which partner; the
partner's template is fitted (jointly with the own one) and subtracted into
a sparse `.spkc`, held in memory; the `.spk` and `.fet` stay raw.  Rebuilt
after every realign, nudge, edit, save and space switch; offsets follow the
moves and are written back at Save; carried through Sort Spikes by Time,
Save As and fiber-kit's dedup.  The fit exists in `core/decollide_fit.hpp`
and in fiber-kit's `fiber_spkc.py`, held together by shared cases in
`test/golden/`.  Reference: `doc/klusters/README.md` "Collision rows",
`doc/ndmanager-plugins/formats/spkc.md`, the 2026-11-23 `CHANGELOG.md`
entries.  What is open is under Now and Soon.

### ✅ `pickInputPath` deployment in KiloKlustaKwik

`pickInputPath` now resolves every input through `custody::resolve` by the
`Method` parameter (`KlustaKwik.cpp`), and the `.spk` / `.pca` / `.clu` read
sites use it or the shared-artifact resolver.  The D-suffix files it once
fell back to are retired.

### ✅ neuroscope and ndmanager audits *(2026-10)*

NeuroScope: [`doc/design/neuroscope-audit.md`](../design/neuroscope-audit.md).
ndManager: audit fixes of 2026-10-15 and 2026-10-16 in `CHANGELOG.md`.

### ✅ `ZenOptimizations.cmake` global flags

The global block now uses `add_compile_options` (so `-funroll-loops` and
`-march=native` really apply), with `-march=native` behind its own
`NS_NATIVE_ARCH` option (default `ON`, `OFF` for portable builds).

### ✅ Action-icon standard *(2026-10-18)*

An action's icon is a row in one table keyed by the action's stable id,
applied in one pass: generic actions from the desktop theme by freedesktop
name with the bundled copy as fallback, Klusters' own icons by hyphenated
`.qrc` alias, painted icons from the palette (they follow light / dark).
Fixed on the way: *Renumber and Save* had never shown its icon.  Klusters
follows it (`actionicons.h`, `klusters_test_actionicons`); NeuroScope and
ndManager still set icons at their creation sites.  Reference:
`STANDARDIZATION.md` §2.11, recipe `RECIPES.md` §2.6.  Open: artwork for the
actions that have none (the Recluster family, the sorts, Hierarchy).

### ✅ Klusters radial context menu *(2026-10-17 → 10-18)*

Right-click in a view opens a hierarchical ring menu (flick or click, Esc
backs out a ring) over the menu-bar actions; the lasso undo-vertex and the
lineage overlay keep their right-click.  Sort holds the sort actions under
short labels; X / Y wedges step the feature dimensions with the mouse wheel.
The layout is data (`radiallayout.h`, settings key `radialMenu/layout`) and
is edited in Preferences ▸ Radial menu (catalog, drag-and-drop tree, live
preview).  Fixed on the way: the views' right-click filter swallowed every
registry-bound right press, and a right-click on a panel title bar opened two
menus.  Reference: `doc/klusters/README.md`, "Radial context menu".  Open:
the live pass above.

### ✅ Collision decomposition in Klusters *(2026-10-02 → 10-09)*

`process_decomposecollisions` runs from Klusters' Plugins menu: its
descriptor (`plugins/descriptions/process_decomposecollisions.yaml`,
integration `decollide-apply`) prefills the open group, and Klusters applies
the accepted records of the `.col` sidecar it writes through the same
grow-and-stage path as the targeted decollide (a lasso against a pinned
two-cluster oblique basis, key D in the pending-lasso mode).  Reference:
`doc/workflows/collision-decomposition.md`.

### ✅ PCA-basis reader accepts more than 64 channels

The fixed `nCh > 64` rejection in the Klusters `.pca` reader is gone: the
bound is now the group's own channel count (`klustersdoc_realign.cpp`), so
Neuropixels-class probes load their PCA bases.  See `STANDARDIZATION.md` §6.6.

### ✅ `klustakwikExp` → `klustakwik` merge

Resolved by making the Exp tree the trunk: it was renamed to KiloKlustaKwik
(`src/kiloklustakwik/`) and the old canonical `klustakwik` was retired. With a
single engine tree the cross-tree declaration pollution that caused
false-positive dead code is also gone.

### ✅ NeuroScope input system on the shared engine *(2026-10-09 → 10-10)*

The `input::` engine moved from Klusters into `libklustersshared` and now
drives NeuroScope too: every menu shortcut is mirrored into the registry
with a startup conflict audit, the TraceView mouse monolith is decomposed
into per-tool-mode commands, the Position/Spectral zoom goes through the
registry, and NeuroScope gets the shared Preferences ▸ Input page, keymap
layouts, cheat-sheet and an active-tool indicator.  The audit's first
catch: two silently dead shortcuts (Ctrl+Shift+A, Ctrl+Shift+S), now
resolved.  Palette navigation stays inline by design.  Reference:
`src/neuroscope/docs/INPUT_SYSTEM.md`.

### ✅ Klusters input-binding architecture + Overview redesign *(2026-10-06 → 10-08)*

Every key, mouse button and wheel binding on the registry and rebindable in
a generated Preferences ▸ Input page (key / button / wheel editors, conflict
tint, reset-all), with keymap layouts and a registry-driven cheat-sheet.
The Overview Display now navigates uniformly (Ctrl+wheel zoom, Ctrl-drag
pan), defaults to a plain pointer, has the four curation tools as Ctrl+1–4
toggles, and picks on a normal click.  Decided along the way: full
command/scope/resolver from the start; modifier gestures rebindable via
`ModMatch::AtLeast`; modal keys are `Locked` (read-only in Preferences);
matrices share navigation by composition, not a base class; TraceView's
press split per mode.  The four structural inline key handlers are the
documented ceiling, not unfinished work.  Reference:
`src/klusters/docs/INPUT_SYSTEM.md`.

### ✅ Klusters paint-structure refactor *(2026-10-06)*

Monotonic `invalidate()` across all five classic views (150 sites); a
`BufferedView` base owning the double buffer (Waveform / Cluster /
Correlation migrated; ErrorMatrix and Trace bespoke by design); WaveformView
channel-geometry helpers.  Kills the "coalesced paint dropped my redraw"
bug class.  Reference: `src/klusters/docs/VIEW_SYSTEM.md`.

### ✅ Template curation in the feature space *(2026-10-05 → 10-06)*

Hand-built template lineages (drift roots + adapt/collision leaves) edited on
the feature scatter (Shift+E), nodes as running mean/std/count summaries,
`.wtl` v2 + separate `.mti`/`.mtf` model files, native generation in
neurosuite-core, a Template palette, a mean±std band over the waveforms,
and cluster×template strips on all four curation matrices.  Follow-ups
(drop the Template Library tab, fiber-kit `.wtl` v2 mirror, open UX
questions) are under Soon.

### ✅ Project docs: standardization, formats, tests, CI

`STANDARDIZATION.md` and a thin `CLAUDE.md` landed (the former now in
`doc/dev/`), ending cold-start drift.  Per-format references exist in
`doc/ndmanager-plugins/formats/` (including `.col`) and
`src/libneurosuite-core/docs/FILE_FORMATS.md`.  A ctest suite (format I/O
for `.spk` / `.wti` / `.wtl`, custody conformance, the input registry,
template lineage, …) and CI builds (`.github/workflows/ci-*.yml`) are in
place.  Golden-file tests for the template-library formats
(`core_test_golden_formats`) and `.res` / `.fet` / `.col` robustness and
round-trip checks (`core_test_neurofileio_robust`) have since been added.

### ✅ libklustersshared 5-phase audit + dead-code triage *(this session)*

29 in-scope files audited.  Phase 1 (5 typo fixes), Phase 3 (m_-prefix
strip from parameteryaml + progressbar, ~45 substitutions, constructor
param renames to avoid `-Wshadow`), one dead-code deletion (`safeGet3`).
Phases 2/4/5 found nothing actionable — the codebase was already in
markedly better shape than klusters had been.  Shipped:
`libshared-audit.tar.gz` (12 files including AUDIT.md).

### ✅ progressbar modernization *(this session)*

Six iterations from 80-char hard-width Unicode block bar to minimalist
horizontal-line bar with `/dev/tty` output channel, eraseline-prefixed
redraws, green ✓ / red ✗ completion markers, group-numbered labels
(`[PCA-7]`), and parallel-execution friendly behavior.  Bash helper
`print_group_failed STEP GROUP` in `ndm_functions` plus wrapper-script
integration in `ndm_pca` and `ndm_pca_stderiv`.  Suppressed noisy
`process_pca_stderiv: transformed N spikes` stderr line.  Shipped:
`klusters-progressbar-modern-v6.tar.gz` (12 files).

### ✅ Klusters dipsplit post-commit confirm UX *(this session)*

Three-iteration tarball series.  Bug fixes:
1. Pre-mutation of `clusterInfoMap` before `prepareUndo` polluting the
   undo snapshot (segfault on undo) → rewrote following
   `integrateBasinLabeling` discipline.
2. Multiple single-cluster signals for multi-cluster commit causing view
   inconsistency → rewrote as recluster-shape clone using
   `prepareReclusteringUndo` + `addNewClustersToView` recluster variant +
   `emit newClustersAdded(emptiedClusters)`.
3. Focus didn't return to palette after Esc → `clusterPalette->setFocusToList()`
   instead of `view->focusClusterView()`.

Shipped: `klusters-dipsplit-postcommit-v3.tar.gz` (8 files).

### ✅ Klusters 5-phase audit *(prior sessions)*

13 files +1062/-591 net.  Established the audit pipeline (5 phases +
dead-code triage) that's now reused for libklustersshared and queued for
KiloKlustaKwik.

</details>

---

## Dropped

(Considered and rejected, with rationale.  Kept indefinitely so we don't
relitigate.)

<details>
<summary>Dropped items and why</summary>

### ❌ Multi-line cursor-positioning ProgressBar for parallel groups

Considered during progressbar modernization: each parallel group gets its own
row, ANSI cursor-position escapes coordinate writes.  **Dropped** in favor
of single-line shared `/dev/tty` with `\x1b[2K` erase-line prefix.
Rationale: the simpler approach matches what apt and brew do; it works
reliably across terminal emulators; the visual cost (occasional flicker
between groups) is acceptable.  Multi-line would have added ~50 LOC of
fragile coordination code with marginal gain.

### ❌ Reserving 2 cells in barWidth for the completion ✓ marker

Considered: shrink the bar by 2 cells throughout the run so the completed
state with " ✓" exactly fits 80 columns.  **Dropped** when Gravio relaxed
the hard-80 constraint to "anything under 100 is fine."  Rationale:
unnecessary complication for a non-binding constraint.

### ❌ Adding `m_` prefix to legacy code

Considered briefly mid-session as direction of "Phase 3 m_-prefix
homogenisation" before Gravio corrected.  **Dropped** because the project
convention is bare names (no prefix) — klusters has zero `m_` on members.  The audit direction is **strip**, not add.  Re-recorded
in `STANDARDIZATION.md` §6.1 as a known Claude failure mode.

</details>

---

## Cross-cutting concerns

These don't fit the time-horizon structure but are worth tracking.

### Documentation debt

- Klusters has internals references (`src/klusters/docs/`: input, view,
  document model, concurrency, plugin API) and NeuroScope an input-system
  reference; KiloKlustaKwik and ndmanager have no equivalents yet
- No format reference yet for the `.mti` / `.mtf` model files (they reuse
  the `.wti` / `.spk` schema; a short note in `doc/ndmanager-plugins/formats/`
  would do)

### Test debt

- `ParameterYamlReader` has no golden-file test of its own (the writer,
  modifier and template round-trips are covered by the `klustersshared_`
  tests)
- The GUI work is untestable in the cloud build; behavior depends on the
  workstation live pass (see Next) against `jg05-20120316` group 7 or
  `eb05-20251118` group 25
- CI builds four Ubuntu releases (Qt 6.4, 6.9, 6.10, 6.11; CPU) plus a
  Windows/MSVC job, with non-fatal warnings; no -Wshadow gate yet (see Next)

### Schema debt

- `parameters.version` is written but not yet checked on read; no migrator
  chain (planned, see Soon)
- Probe migration partially landed, polluting analyzer signal (decision
  needed, see Considered)

### Algorithmic debt (KiloKlustaKwik)

- `_RunChunkedCEMFromPoints` body duplicated
- Multiple sweep regimes not yet baselined

All listed under Soon as "KiloKlustaKwik 5-phase audit" + "experimental sweeps."

### Performance / optimization

Profiling comes first — none of the items below should be actioned before the
measurement that identifies the actual bottleneck.

- **Decisive profiling pass (do first):** time a single full read-pass of the
  131 GB session vs a single processing-pass, and run Nsight Systems on one
  clustering run, to classify the pipeline as IO- / bandwidth- / compute- /
  GPU-bound before writing any code. Storage is ext4 on fast NVMe and the
  plugins already do large-block / mmap reads, so IO is not expected to be the
  bottleneck; bandwidth and the GPU feed path are the suspects.
- **Memory-bandwidth reduction (streaming kernels):** compute in `float`
  instead of `double` where precision allows (halves traffic, doubles SIMD
  width) — NOT for PCA/drift; and fuse pipeline stages so each data chunk is
  streamed once (filter → detect → featurize) instead of one full pass per
  stage. Bandwidth, not ALU, is why `-march=native` measured ~5% on the
  streaming kernels.
- **V-cache blocking (reuse-heavy kernels):** cache-block the covariance /
  pairwise-distance math in `process_drifttracker` and PCA so working sets fit
  the 9800X3D's 96 MB L3 — the one place the X3D premium is actually earned.
  Pure sequential filters won't benefit.
- **GPU feed path:** pinned host memory + H2D/D2H overlap via streams; move the
  KKE stderiv path off CPU (see KiloKlustaKwik items). Likely a bigger win than
  device-kernel tuning if the GPU is starved rather than saturated.
- **OpenMP scaling:** verify the threaded plugins actually scale past ~4
  threads (plateau ⇒ bandwidth-bound, confirming the above). `process_refeaturize_stderiv`
  is still single-threaded — parallelize if it is hot.
- **PGO:** the one untapped compile-time lever (~10–20% on branchy CPU compute:
  KK CPU path, detection plugins), using the reference sessions as the training
  workload. Cost: two-phase build + profile refresh.
- **Build system:** done — `cmake/ZenOptimizations.cmake` applies
  `-funroll-loops` and `-march=native` with `add_compile_options` (the latter
  behind `NS_NATIVE_ARCH`, default `ON`), `-ffast-math` per target through
  `ns_fast_math`, and LTO via `CMAKE_INTERPROCEDURAL_OPTIMIZATION`
  ([BUILD.md §3](../BUILD.md#3-build-options)).

### Algorithmic debt (Klusters data model)

- **Cluster reassignment is O(total spikes), not O(moved spikes).** Each edit
  (`createNewCluster` / `deleteSpikesFromClusters` / `groupClusters` /
  `moveSpikeSubset`) rebuilds the entire `spikesByCluster` table (`moveClusters`
  memcpys every cluster) and pushes a full table copy onto the undo stack. With
  high spike counts this dominates interactive latency. Two independent costs:
  (1) the region-test scan that identifies movers — O(spikes in the edited
  clusters); (2) the commit + undo snapshot — O(total spikes).
- **Proposed direction (large refactor, validate before adopting):** replace the
  contiguous cluster-grouped table with a label model — `clusterOf[spike]`
  (file-order, maps directly to `.clu`) plus a per-cluster *sparse set*
  (packed `members` vector + `posInCluster` index) for O(1) add/remove and
  cache-friendly per-cluster iteration. Makes the commit O(moved). Pair with
  **delta-based undo** (store changed `(spike, from, to)` triples, O(moved)
  memory) instead of full snapshots. Optionally add a **uniform 2D grid** over
  the currently displayed projection (rebuilt O(N) on dim-pair change) to cut
  the selection scan to points near the polygon. Touches every data-model
  consumer (views, all worker threads, save, undo) — must be validated against
  the current rebuild path for bit-identical `.clu` output on a reference
  session. See design notes from the session this item was added.

---

*Last updated: 2026-11-23.  Update this date whenever items shift between
sections, complete, or are added.*
