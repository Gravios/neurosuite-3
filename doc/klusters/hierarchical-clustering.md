# Hierarchical clustering (fibers and atoms)

Klusters can open a **two-level** clustering in which the units you curate
(*fibers*) are assembled from a finer, over-split layer (*atoms*). This
mirrors the upstream fiber-kit workflow: the pipeline deliberately
over-splits each putative unit into many small, drift-stable atoms, then
links atoms into fibers. The hierarchical session lets you inspect and
re-cut that assembly by hand without losing the atom layer.

| Term | Layer | File | Meaning |
|---|---|---|---|
| **Fiber** | parent | [`.clu.N`](../ndmanager-plugins/formats/clu.md) | The assembled unit you curate. One fiber ID per spike. |
| **Atom** | child | [`.clc.N`](../ndmanager-plugins/formats/clc.md) | A finest-grain micro-cluster. One atom ID per spike. |
| **Map** | linkage | [`.clp.N`](../ndmanager-plugins/formats/clp.md) | Which fiber each atom belongs to (indexed by atom ID). |

All three share one anchor (`<base>.<type>[.<method>].<group>[.<suffix>]`)
and are read on open and rewritten together on save.

## The nesting invariant

Every atom belongs to **exactly one** fiber. Equivalently, all spikes
that carry a given `.clc` atom ID carry the same `.clu` fiber ID. The
per-spike `.clu` and `.clc` are the source of truth: Klusters builds the
atom→fiber map by scanning them (first-seen owner wins, with a warning on
any violation). The `.clp.N` records the same function and is a cache of
it: it is compared with the scan on open, reported if stale, and rewritten
on save; only when the per-spike files cannot be read is the map taken from
the `.clp` alone. Every hierarchy edit below preserves the invariant.

## How atoms are numbered

Atom ids and fiber ids are **disjoint**, so a number names one thing in
whichever palette, view or log line it appears:

| Ids | What |
|---|---|
| `0`, `1` | The artifact and noise bins. Each bin's one atom carries the bin's id. |
| `2` … `9999` | Fibers only. |
| `10002` … `19999` | **Self children.** Fiber *p*'s self child is *p* + 10000 (fiber 153 → atom 10153). It is the atom a fiber has when it has only one, and the atom that takes the fiber's spikes no other atom covers. |
| `20000` … | Every other atom, numbered upwards as it is made. |

- **Klusters keeps the names true.** When a fiber is renumbered, sorted or
  moved to the end, its self child follows. When fibers are merged, the
  absorbed fiber's self child gets an id of the 20000 block. When a fiber's
  atoms are merged back into one, that atom becomes the self child. These
  renames change no spike's atom and take no undo step.
- **Older files are read and converted.** Before 2026-11-21 an atom carried its
  fiber's own number when it was the only one, and atom 7 and fiber 7 could be
  unrelated. Such a `.clc` is renumbered when its atom layer is loaded: an atom
  numbered like the fiber it sits under becomes that fiber's self child, a
  fiber's only atom likewise, and the others take 20000, 20001, … in ascending
  order of their old id. The session is marked changed, and **Save writes the
  `.clc` and `.clp` in the new numbering over the old pair** (the previous
  files are kept with a `.bak` suffix). The terminal shows how many atoms were
  renumbered.
- **A fiber id of 10000 or more** (other than a reserved chunk cluster) has no
  room in this numbering: the atom layer is not loaded and Klusters says to
  renumber the clusters first.
- A reserved chunk cluster (`R0` … `R99`) keeps the old rule: its one atom
  carries its own id.

## Opening a hierarchical session

Open the fiber file (`<base>.clu.N`) as usual. If the `.clc.N` and
`.clp.N` siblings are both present, the session opens hierarchical and the
child palette is shown; **Displays → Hierarchical Session (.clc + .clp)**
is checked as an indicator (the mode is fixed when the file is opened, not
toggled). **View → Show Child Cluster Palette** hides and shows the child
palette within the session; hidden, the selection, the displays and the
matrices work on the fibers, and the Hierarchy menu's edits are disabled. A plain `.clu.N`, or one with a `.clc` but no `.clp`, opens as an
ordinary flat clustering. To make a flat clustering hierarchical, use
[Promote to Hierarchical Session](#promoting-a-flat-clustering).

## Promoting a flat clustering

**Hierarchy → Promote to Hierarchical Session (.clc + .clp)…** turns the
open flat clustering into a hierarchical one, for a `.clu` that did not come
from fiber-kit:

- With no `.clc` yet, Klusters writes one in which **every unit is one atom,
  its self child** (unit 7 gets atom 10007; the bins keep 0 and 1 — see
  [How atoms are numbered](#how-atoms-are-numbered)), and the `.clp` that
  maps each atom to its unit. Nothing about the clustering changes; the
  child palette then shows each unit as a single atom, ready to be split
  (`Ctrl+Up` makes a new fiber from selected atoms, as usual). This is the
  same state **Flatten Hierarchy** leaves.
- A `.clc` that is already there (one without its `.clp` is ignored on
  open) is **kept** when it nests in the `.clu`, and only its `.clp` is
  written. A `.clc` that does not nest, or has the wrong number of entries,
  is refused with the reason; move it aside to promote from the `.clu`
  alone. An existing `.clp` is replaced, its previous content kept with a
  `.bak` suffix.
- Promotion reads the `.clu` on disk, so unsaved edits are **saved first**
  (Klusters asks). The session is then **reopened** as a hierarchical
  session, which clears the undo history.
- It needs a cluster file named `<base>.clu.<group>[…]` — the new files are
  named after it by replacing `.clu.` — and the session's YAML parameter
  file.

The command id is `hierarchy.promoteToHierarchical`.

When the hierarchical view is on:

- The **main (left) cluster palette** lists the **fibers**.
- A second **Child clusters (.clc)** dock lists the **atoms of the
  currently selected fiber**, scope-bound to that fiber's children.
- Selecting a fiber repopulates the child dock with its atoms; selecting
  atoms drives the scatter/waveform/correlogram views to the union of the
  selected atoms (with no atom selected the views fall back to the parent
  fiber).

Only **one** child palette is shown; selecting a different fiber replaces
its contents, and so does an operation that lands on other fibers (a split,
recluster, watershed or merge): the child palette then lists the atoms of
the first fiber the selection landed on. Keyboard focus cycles **parent → child → toolbar fields**
with `Tab` (`Shift+Tab` reverses) while the hierarchical view is open. Moving the
focus from the child palette back to the main palette (`Shift+Tab`, or `Tab`
wrapping round) deselects the atoms, so the views show the fiber whole again,
and takes the curation matrices back to the parent level (as `V` does); the
fiber keeps its selection. The template palette is not in the `Tab` ring
(click it to focus it).

### Sorting at the atom level

With the curation matrices at the child level (`V`), every sort -- **Sort
Clusters** by spike count, starting time, contamination, SNR, amplitude,
amplitude by channel, error p-value, residual (count-gated), waveform
nearest-neighbour and waveform spectral, and **Reorder by Similarity**
(`Shift+S`, from the error or the template matrix, whichever was last used),
all of them also in the right-click wheel's *Sort* ring -- sorts the **fiber's
atoms**. The atoms **exchange their ids**, so that the ids read in the sorted
order: the first atom takes the lowest of their ids, and so on. No id is made
or lost, no spike changes its atom's fiber, and the atoms of other fibers keep
their ids. The child palette and the error, template, residual and drift
matrices list atoms by id, so all of them show the order, also after the child
view is left (`V`), and *Save* writes it to the `.clc` and `.clp`. (Before
2026-12-26 a sort only rearranged the display, until the child view was left.)

- An atom keeps its color, and the atoms that were shown stay shown. The open
  matrices are updated.
- The sort is one undo step.
- The curation log gets one `SORT_ALL` entry with `"layer": "child"`, the
  fibers, and the old → new id of every sorted atom.
- With several fibers selected the atoms of all of them are sorted together. A
  self child's id (*p* + 10000) stays with its fiber: the fiber's first atom in
  the order takes it. The ids alone can then not read in the whole order, so
  the matrices and the palette hold it as a display order until the child view
  is left.
- *Reorder matrix display only* in the preferences concerns the fibers; the
  atoms exchange ids with it on or off.

At the fiber level the same sorts renumber the fibers, as before.

**Moving atoms to the end.** `T` in the child view gives each selected atom an
id above the highest atom id, so that it is listed last; the atoms keep their
colors, their fiber and the selection. A display order held after a sort (above)
keeps them at their place in it. This too is one undo step and one entry of the
curation log (`RENUMBER_PARTIAL`, `"layer": "child"`, the old → new ids). Atoms
that are the last ones already stay as they are.

**One matrix refresh per gesture.** A hierarchy gesture (drop an atom to noise,
merge or promote atoms, dissolve or break up a fiber, atom undo / redo) reaches
the curation matrices once, after the child scope has settled: the gesture
runs under a *matrix hold* with the busy cursor, and the three refreshes it
used to trigger (the parent-layer move, the hierarchy rebuild, the deferred
renumber) collapse into one launch at the release -- so the matrices no longer
flash from the child view to the fiber view and back.

**Where a delete lands.** Dropping atoms to noise lands on the next surviving
sibling after the lowest dropped one *in the order the child palette lists
them* -- id order, or the display order a sort over several fibers holds -- and, when the dropped atom was the last row, on the row before it,
which is now the last; the landing is scrolled into view. When the fiber's
last atom goes, the landing is the fiber's neighbor (the next fiber above,
else the nearest below) in the fiber palette.

**Realigning an atom.** *Realign* with the child view showing realigns the
first shown atom (its spikes only, against their own template). When it
finishes the landing stays in the child view: the atom is selected in the
child palette with the keyboard focus, its fiber is selected in the fiber
palette (silently), and the extrema pass and the matrices are told about the
fiber as well as the atom. It used to select the atom's *number* in the fiber
palette, which picked whichever fiber carried it and moved the views and the
focus up to the fiber layer.

**Realigning the atoms of the selected fibers.** *Clusters → Realign*
(`Shift+P`) with the child view showing realigns every atom of the fibers
selected in the fiber palette, each against its own template, and no atom of
another fiber. Its question names the fibers and the number of atoms. With no
fiber selected in the palette it takes the fibers of the atoms shown. The
noise and artifact clusters are taken only when they are among the selected
fibers and the preference that aligns them is on. The view stays on the atoms
it showed. Before 2026-12-26 it took every atom of every fiber of the session.
With the fiber view showing it takes every fiber, as before.

**Leaving the children by clicking a fiber.** With atoms selected in the child
palette, clicking a fiber in the fiber palette -- the same fiber or another --
is the user leaving the atoms: the child view exits (the curation matrices
return to the fiber scope), the atom selection is dropped rather than restored
by the rebuild, and the clicked fiber holds the selection. With no atom
selected, clicking the *same* fiber keeps the child view as before, and
clicking another fiber drops it (`V` re-enters).

**Leaving the children by clicking a fiber matrix.** The same holds for the
curation matrices while they show fibers (not scoped to the atoms with `V`):
a click on a cell, with atoms selected in the child palette, drops the atom
selection, returns the views to the fibers and shows the cell's fibers,
selected in the fiber palette; a Ctrl-click adds the cell's fibers to those
selected. A click in a matrix scoped to the atoms selects atoms, as before.

## Hierarchy operations

### Keys (while a palette holds focus)

| Key | Operation |
|---|---|
| `G` | **Adaptive merge.** Merges 2+ selected atoms (same fiber); or, with atoms unselected, collapses one selected fiber's atoms; or folds 2+ selected fibers into one. |
| `Ctrl+Up` | **New fiber** from the selected atoms (or from all atoms of 2+ selected fibers). |
| `Ctrl+Down` | **Group** the selected fibers into one. |
| `Ctrl+Shift+Down` | **Dissolve** the selected fiber into its atoms. |
| `Delete` / `Shift+Delete` | With the **child palette** focused: the selected atoms go to noise / artifact (their spikes leave the fiber; the atoms keep their ids). The selection lands on the next atom of the fiber, or, when the last atom went, on the next fiber. With the main palette focused: the selected fibers go to noise / artifact, as in a flat session. |

These keys can be rebound in **Preferences → Input**.

### Hierarchy menu

The **Hierarchy** menu holds the same edits and a few more. Apart from
*Promote to Hierarchical Session*, its entries are enabled only while the
child palette is shown.

| Menu entry | Shortcut | What it does |
|---|---|---|
| Merge Selected Parents | — | Merges the fibers selected in the main palette; their atoms all move under the kept fiber. |
| Promote Child to New Parent | — | Makes each selected atom a fiber of its own (an atom that is already its fiber's only atom is left as is). |
| Group Selected Children into New Parent | — | Takes the selected atoms out of their fiber(s) and makes one new fiber of them. |
| Dissolve Parent into Children | — | Each atom of the selected fiber becomes its own fiber (one keeps the fiber's id). |
| Break Up Parent by Template… | — | Each atom of the selected fiber(s) moves, whole and keeping its id, to the fiber whose template it matches best among those with more than a given number of spikes (default 100); the atoms matching none become fibers of their own. See [Break Up Parent by Template](#break-up-parent-by-template) below. |
| Drop Child to Noise | — | Moves the selected atoms' spikes to the noise cluster (1), all in one step. The same as `Delete` in the child palette (`dropChildrenToBin`); the selection lands on the next atom, or on the next fiber when the fiber emptied. |
| Compact Cluster IDs (parents and children) | — | Renumbers both layers into the low integers without gaps (0 and 1 stay). The undo history is kept. |
| Merge Orphan Children (by median waveform)… | `Shift+B` | Gathers the selected fiber's tiny leftover atoms (below a spike count): those that match the median waveform of the fiber's other atoms, the ones not being merged, are merged into one atom; the rest stay as they are. Nothing is deleted; *Undo Child-Layer Edit* (`Ctrl+Shift+Z`) takes the merge back. |
| Merge Orphan Parents (by template)… | `Ctrl+Shift+B` | Gathers the tiny fibers: each is matched to the template (mean waveform) of the fiber it resembles most among those not being merged; those matching the same fiber are merged into one new fiber beside it, those matching none stay as they are. See [Merge Orphan Parents](#merge-orphan-parents) below. |
| Repair Nesting (re-cut atoms onto parents) | `Shift+N` | See [Repair Nesting](#repair-nesting) below. |
| Merge Selected Children (atom) | — | Merges the selected atoms of one fiber into one atom. |
| *Recluster → Recluster with fiber-kit* | `Shift+Q` | With atoms selected, runs the fiber-kit plan on those atoms' spikes and replaces them with the atoms it finds (see the README, "Recluster with fiber-kit"). |
| Flatten Hierarchy to Flat Clustering | — | Merges every fiber's atoms into one atom with the fiber's id, so the atom layer becomes a copy of the fiber layer. |
| Undo Child-Layer Edit / Redo Child-Layer Edit | `Ctrl+Shift+Z` / `Ctrl+Shift+Y` | Undo or redo the most recent edit when it is an atom edit (see Atom-level undo/redo). |

The corresponding document methods are `mergeParents`, `promoteChildren`,
`dissolveParent`, `dropChildToNoise` / `dropChildrenToBin`, `mergeChildren`,
`mergeOrphanChildren`, `planOrphanParents` / `mergeOrphanParents`,
`planBreakUpParents` / `breakUpParents`, `flattenHierarchyToClu` and
`repairNesting`;
`childrenOf(fiber)` / `parentOfChild(atom)` query the maps.

### Merge Orphan Parents

The fiber-layer counterpart of *Merge Orphan Children*, for the tiny fibers
that splitting, reclustering and promotions leave in the main palette.

1. It asks for a spike count and a correlation (defaults 25 and 0.90). A
   fiber below the spike count is an **orphan**, one of the fibers being
   merged. Every other fiber is a **template**, whatever its size and whether
   it is selected: its mean waveform (the template the merge recommendations
   use).
2. Each orphan is matched to the template its own mean waveform correlates
   with best (Pearson, so a smaller copy of a unit still matches it). Orphans
   are compared with the fibers that are not being merged, never with each
   other. Orphans whose best correlation reaches the threshold are grouped by
   that template; an orphan below it matches nothing and **stays as it is**.
3. A box shows the plan; **Show Details…** lists every group with its
   correlations and every orphan left alone with its best match. Nothing
   changes until it is accepted. When nothing would be merged, a box says
   why instead: no orphan below the spike count, or no two orphans matching
   the same fiber. It gives the orphans' best correlations and the strictest
   threshold at which two of them would match the same fiber.
4. Each group of two or more orphans is merged into one new fiber, beside the
   fiber whose template they matched: that fiber is not changed, and folding
   the new fiber into it is left to you. A group of one is left as it is. The
   orphans' atoms stay apart under the new fiber, and the selection lands on
   the new fibers.

It works on the fibers selected in the main palette, or on all of them when
fewer than two are selected. With a selection, the selected fibers below the
spike count are the orphans and every other fiber, selected or not, is a
template; with none, every fiber below the spike count is an orphan and every
fiber at or above it a template. A high threshold merges little. A fiber
with few spikes has a noisy mean waveform, so its correlation with a template
stays well below 1 even when it is the same unit: at 0.99 often no orphan
matches at all. The noise and artifact clusters and the reserved chunk clusters
take no part. **Edit → Undo** takes the whole command back in one step. Only a
plan with more new fibers than ten times the undo depth (**Preferences → General
→ Session**; 200 at the default of 20) is partly undone, and the box says so.

### Break Up Parent by Template

For a fiber that holds atoms of several units: each atom goes back to the unit
it belongs to.

1. Select the fiber(s) to break up in the main palette. It asks for a spike
   count and a correlation (defaults 100 and 0.90).
2. The **targets** are every other fiber with *more than* that many spikes,
   whose template is its mean waveform. The fibers being broken up are never
   targets, nor are the noise, artifact and reserved chunk clusters.
3. Each atom is matched to the target its own mean waveform correlates with
   best (Pearson, as for the orphan commands). An atom whose best correlation
   reaches the threshold moves there whole. The other atoms become fibers of
   their own, as *Dissolve Parent* makes them, and the largest of them keeps
   the fiber's id.
4. A box shows the plan; **Show Details…** lists every atom with its best match
   and correlation. Nothing changes until it is accepted.

Every atom keeps its id. **Edit → Undo** takes the whole command back in one
step. Only a plan of more changes (one per target and one per new fiber) than
ten times the undo depth (**Preferences → General → Session**) is partly
undone, and the box says so.
The selection lands on every fiber that received an atom or now holds one. A
fiber whose only atom matches nothing is left as it is.

A fiber that is a reserved chunk cluster (a chunk a fiber-kit chunk run left
unsorted) is left out of *Merge Selected Parents*, *Group*, *Dissolve*, and
the promotions and drops of its atoms; its atoms can still be merged or re-cut
among themselves. Compact Cluster IDs keeps its id. See
[Reserved chunk clusters](README.md#reserved-chunk-clusters).

> **Note.** Earlier builds carried a second child palette and a
> `Ctrl+Left`/`Ctrl+Right` "custody transfer" that moved atoms between two
> side-by-side fibers. The single-palette view retires that gesture; move
> an atom to another fiber via the merge/new-fiber operations instead.

## Atom-level undo/redo

There is **one** undo history for both layers (since 2026-11-24; there were
two, and **Edit → Undo** took from whichever layer was shown). **Edit →
Undo/Redo** takes the most recent edit, whether it was made on the fibers or
on the atoms, and whichever layer is shown.

- Undoing a fiber edit puts the atoms back as they were before it. A fiber
  split that cut across atoms no longer leaves the fragments behind as extra
  atoms, and an atom edit made before a fiber edit can still be undone after
  it (a fiber split, delete, watershed or recluster used to drop the atom
  history).
- A hierarchy command (Promote, Drop to Noise, Dissolve, Break Up, Merge
  Orphans) is one step, however many atoms it moved. So are a merge and the
  renumbering Klusters runs after it.
- **Edit → Undo / Redo Child-Layer Edit** (`Ctrl+Shift+Z` /
  `Ctrl+Shift+Y`) undoes the most recent edit only when it is an atom edit. It
  does not step over a newer fiber edit: undo that first.
- The depth is **Preferences → General → Session** (20 by default; it was 2).
  It counts steps: a command that makes many changes is one, and is kept whole
  up to ten times the depth in changes.
  A 2 saved while that was the default is raised to 20 once; any other saved
  value is kept.
- A change of a cluster's information (the palette's dialog: structure, type,
  quality, notes) is a step too. It does not count against the depth.
- A realign is a step (Clusters → Realign one step; the automatic realign after a merge a part of
  the merge's step), in the child view as in the parent view. See the manual's notes on
  saving for its limits.
- Not undoable: nudge (which also ends the undo of earlier realigns), Sort Spikes by Time.

## Repair Nesting

**Hierarchy → Repair Nesting** (`Shift+N`, `repairNesting()`) resyncs the
atom layer to the fiber layer: it re-cuts every atom whose spikes now lie in
more than one fiber so that each atom belongs to one fiber again, re-derives
the atom→fiber maps from the current data. The undo history is kept, and a
repair that changed something is one step of it. The next save writes the
regenerated `.clp`. Fiber edits do not do this on their own: run it after
reassigning or consolidating fibers in a way that leaves atoms straddling
fibers.

## Saving

Saving a hierarchical session regenerates the **whole triple together** so
the layers never drift apart:

- `.clu.N` — the edited fiber layer (as for a flat session).
- `.clc.N` — the per-spike atom layer.
- `.clp.N` — the atom→fiber map the two per-spike layers imply.

All three are taken from one snapshot on the GUI thread when the save
starts (editing is locked until it finishes) and are replaced together with
every other file the save changes, all or nothing (see
[Saving: all or nothing](README.md#saving-all-or-nothing)); a file that
already holds what would be written is left alone. The `.clc.N` and `.clp.N`
keep their previous version as `.bak`. If a sibling cannot be written, the
save fails, names the file, and nothing is replaced.

Autosave protects both layers: the rescue copies of the unit ids and of the
atom ids are written together and restored together.

When the atom layer is not loaded (its load failed) and an edit has left an
atom under two fibers, nothing has re-cut it: the `.clp` is left as it was
and Klusters says so after the save ("Saved, with a note"). Load the
hierarchical view, use **Repair Nesting**, and save again.

**Save As** writes the new `.clu` together with a `.clc` and `.clp` named
after it (the `.clu.` in the new name becomes `.clc.` / `.clp.`), and the
session continues on the new triple. The new name must therefore contain
`.clu.`; Klusters refuses one that does not before writing anything.

## Internals

Under the hood the child layer is a second `Data` (`childData`) built over
the **same** `.fet`/`.spk`/parameters as the parent but with the `.clc` as
its cluster file (following the parent's active `.spk`, including a
realigned pending file). It has its own color list (same HSV scheme) and
its own scope set. `activeData` switches between the parent
(`clusteringData`) and the child (`childData`) as focus moves, so the
existing single-layer editing/undo code works against "the active layer"
unchanged.

---

*Part of the [klusters](README.md) documentation.*
