<h1><picture>
  <source media="(max-width: 600px)" srcset="banner-narrow.png">
  <img src="banner.png" width="100%" alt="ndmanager — Session Manager">
</picture></h1>

ndmanager is a Qt6 GUI for managing electrophysiology recording sessions. It opens a `.yaml`
session parameter file and shows its acquisition and processing parameters as pages in a
parameter tree on the left of the window (the **Parameters** dock). It edits the session and
the pipeline graph that the `ndmanager-plugins` preprocessing steps follow; it does not run
them. The steps run in a terminal — see
[Running the preprocessing pipeline](#running-the-preprocessing-pipeline).

> **ndmanager reads and writes YAML only.** A legacy `.xml` parameter file no longer opens;
> convert it first with [`ndm_xml2yaml`](../ndmanager-plugins/commands/ndm_xml2yaml.md)
> (`ndm_xml2yaml session.xml` writes `session.yaml`).

**Contents:** [Dependencies](#dependencies) · [Launching](#launching) · [Menus](#menus) · [What ndmanager manages](#what-ndmanager-manages) · [The Probes page](#the-probes-page) · [Running the preprocessing pipeline](#running-the-preprocessing-pipeline) · [Pipeline page — editable node graph](#pipeline-tab--editable-node-graph) · [Built-in session templates](#built-in-session-templates) · [Parameter file format](#parameter-file-format) · [Installation](#installation)

---

## Dependencies

As declared in `src/ndmanager/CMakeLists.txt` and `src/ndmanager/src/CMakeLists.txt`:

| Dependency | Purpose | Required |
|---|---|---|
| Qt6 ≥ 6.4 (Core, Gui, Widgets) | UI framework | Yes |
| Qt6 Svg | SVG icons (`ND_HAVE_QT_SVG`) | Optional |
| libklustersshared ≥ 2.1.0 | Shared YAML layer and widget library | Yes |
| yaml-cpp | YAML parameter file reading/writing | Yes |

`libklustersshared` is part of this repository and is not a distro package. The top-level
build compiles it together with ndmanager, so there is nothing to build first; see
[INSTALL.md](../INSTALL.md). Only a standalone build of `src/ndmanager` needs an installed
LibKlustersShared 2.1.0.

---

## Launching

```bash
# Open an existing session
ndmanager session.yaml
ndmanager /data/session/          # a directory opens <dir>/<dir>.yaml
ndmanager                         # no argument: <cwd>/<cwd>.yaml if it exists
ndmanager --new                   # an empty Untitled document (what File ▸ New starts
                                  # when a session is already open in this window)
ndmanager --model template.yaml   # a template as the model for a new session; Save asks
                                  # for a name (File ▸ Use Template… with a session open)

# Start a new session from the project template: File ▸ New from Project Template… (Ctrl+Shift+N)
```

Two options print and exit, without a window: `ndmanager --focus-audit [session.yaml]` lists what the
Tab key does on every page and in the dialogs ([Keyboard](#keyboard)), and
`ndmanager --sdiff-pattern FILE.probe [MIN MAX NEAREST]` prints each shank's difference pattern, with
the probe file's default rule or the one given in µm (`--sdiff-pattern list` names the ready-made
rules; [Difference patterns](#difference-patterns)).

On Ubuntu 24.04 systems where Vulkan is present but incomplete, ndmanager can crash in
MESA/Zink at start-up. `scripts/ndmanager-safe session.yaml` (in the source tree; it is not
installed) forces software OpenGL and then starts `/usr/bin/ndmanager`. That path is fixed in
the script, so with any other install prefix (`~/.local` or `/usr/local`, as in
[INSTALL.md](../INSTALL.md)) the wrapper fails; copy it and change its last line to your
`ndmanager`.

Installing ndmanager registers the MIME type `application/nphys-yaml` (a `.yaml`/`.yml` file
with an `acquisitionSystem:` key near its top — any other YAML stays plain `application/yaml`)
and the desktop entry opens it, so file managers offer ndmanager for session files.

---

## Menus

**File**

| Entry | Shortcut | What it does |
|---|---|---|
| New… | Ctrl+N | A new session from `ndManagerDefault.yaml` (see [Built-in session templates](#built-in-session-templates)) |
| New from Project Template… | Ctrl+Shift+N | A new session file from the project template |
| Open… | Ctrl+O | Open a session `.yaml` |
| Open Recent | | Recently opened sessions |
| Use Template… | | Open any parameter file as the model for a new session; Save asks for a name |
| Save… / Save As… | Ctrl+S / Ctrl+Shift+S¹ | Write the session file |
| Save as Default | | Make the open session the starting point of **New…** |
| Export Session as Template… | | [Save chosen sections as a template](#your-own-templates-export-a-session-apply-it-to-others) |
| Apply Template to Session… | | Replace chosen sections with a template's |
| Save Pipeline | Ctrl+Alt+P | Write the Pipeline graph to `<session>.ndm.default.pipeline` |
| Save Pipeline As… | Ctrl+Alt+Shift+P | Write it under another name |
| Load Pipeline… | | Load a `*.pipeline` file into the Pipeline graph |
| Reload | F5 | Read the session file again (unsaved changes are offered for saving first) |
| Close / Quit | Ctrl+W / Ctrl+Q¹ | |

¹ The platform's standard keys; shown here as on Linux. Windows has no standard Save As or
Quit key.

**Actions**

| Entry | What it does |
|---|---|
| Query… | [Look up a value in every YAML file under a directory](#query) |
| Discover Plugins | [Add the installed plugins that describe themselves](#plugin-discovery) |
| Record Curated Units… | [Fill the Units page from Klusters' cluster information](#record-curated-units) |

**Settings**

| Entry | What it does |
|---|---|
| Expert Mode | Shows the Files, Probes, Anatomical Groups and Spike Groups pages, the NeuroScope Channel Colors and Channel Offsets tabs, and lets you add, remove and reorder plugin parameters. On by default; the choice is kept between runs. Switching it reopens the document (unsaved changes are offered for saving first). |
| Theme | System, Light, Dark or ns3-cold (the Pipeline tab's blue-grey colors for the whole program), shared by all NeuroSuite programs |
| Show Main Toolbar / Show StatusBar | Show or hide them |

**Help** — **Handbook** (F1) opens this manual; **About** shows the program's credits.

---

## Keyboard

Tab goes through a page from the top down and from left to right; Shift+Tab goes back the same way.
From the list of pages, Tab enters the page that is shown.

- **Tables.** Tab moves from cell to cell and, after the last cell, on to the buttons under or
  beside the table. A cell with a menu in it (the *Status* column of a plugin's parameters) is a
  cell like the others.
- **Text boxes** (Description and Notes; a node's rows and a loop's table in the Pipeline tab): Tab
  moves on and does not type a tab. The plugin script editor keeps Tab for indenting.
- **Pipeline tab.** After the tool bar come the palette, the graph and the inspector: *Enabled*,
  then each section's header followed by its fields.
- **The calendar.** The arrow keys move by day and week, Page Up and Page Down by month.

`ndmanager --focus-audit [session.yaml]` prints the stops of every page and dialog in the order Tab
reaches them, pressed key by key, and a line starting with `!` for each problem: a stop above or
left of the one before it (`ORDER`), a widget Tab does not leave (`TRAP`, `LOOP`), a stop Tab never
reaches (`SKIPPED`), a control with no keyboard access (`NOFOCUS`), Shift+Tab not mirroring Tab
(`BACK`), a doubled Alt+letter (`MNEMONIC`). It exits 2 when there are problems.

---

## What ndmanager manages

The `.yaml` parameter file is the central manifest for an entire session. ndmanager provides a
page in the parameter tree for every section of that file. The Files, Probes, Anatomical
Groups and Spike Groups pages, and the Channel Colors and Channel Offsets tabs of the
NeuroScope page, are shown only in **Settings ▸ Expert Mode** (on by default). Outside expert
mode their content is still read and saved.

**Acquisition system** — channel count, bit depth (nBits), sampling rate, voltage range,
amplification factor, and ADC offset.

**Electrode groups** — which channels belong to each anatomical and spike-detection group.
Each group carries its waveform window length (`nSamples`), peak sample index, and the number
of PCA features per channel (`nFeatures`). Channels can be color-coded; those colors
propagate to neuroscope's trace display.

#### Difference patterns

The **Diff pairs** column of the Spike Groups page is the group's `sdiffPairs`: one expression per
channel over the group's positions `c0`, `c1`, …, which the `stderiv` methods apply
([spike detection](../ndmanager-plugins/commands/spike-detection.md)). A pattern is each site minus
the mean of its reference sites, and a rule picks the references by their distance from the site in
µm, from the probe's site positions:

| Rule | References of a site |
|---|---|
| Sites 40 µm or more away | every site of its group at least 40 µm from it |
| All other sites | every other site of its group (needs no positions) |
| The two nearest sites 30 µm or more away | the immediate neighbors passed over |
| The two nearest sites | its two nearest neighbors |

Going by distance, a rule gives each group the pattern for the sites it has: shanks with different
numbers of sites each get their own, and so does a group that has lost a channel.

- **Per probe.** *Diff pattern* on the [Probes page](#the-probes-page) sets a probe's default rule,
  kept in its probe file ([`sdiff`](../ndmanager-plugins/formats/probe.md#default-difference-pattern-sdiff);
  a rule written by hand there shows as *From the file*). The spike groups made for that probe from
  then on get its pattern; groups that exist keep theirs.
- **The Diff pattern button** on the Spike Groups page fills the column for the selected groups, or
  for every group when none is selected (asked first when that replaces patterns): *The probe's
  default* gives each group its own probe's rule (40 µm or more for a probe that has none), the
  other entries one rule for all, **No pattern** empties the cells.
- A group is left as it is, and named, when its channels are not all on one probe with site
  positions, or when a site of it has no reference under the rule.

On the one ground-truth group compared so far, the wider the references the better the units
separated (the first two rules; project note of 2026-12-11).

**Probes** — which physical probes are connected, what `.probe` configuration file each uses,
its first recording channel (`channelOffset`), and a user label, plus a geometry editor for each
probe. The Probes page is the GUI entry point for the `probes:` YAML section; it fills the
anatomical and spike groups itself (one per shank), or `ndm_setupgroups` does it from the
command line.

**Field potentials** — LFP sampling rate.

**Video** — frame rate, position-tracking sampling rate, and LED detection threshold. Video
dimensions (width/height) are stored in the top-level `video` YAML section and are separate
from the neuroscope-specific rotation and flip settings.

**Plugin parameters** — one page per plugin, listed under **Plugins** in collapsible branches
by purpose (Conversion, Preparation, Detection, Sorting, …; see
[Plugins by purpose](#plugins-by-purpose)). The pages are the session file's `programs:`
entries, plus any you add: on the Plugins page **Load…** reads a plugin description (`.yaml`),
and in expert mode **Add** creates an empty entry and **Discover** (also **Actions ▸ Discover
Plugins**) adds the plugins on the search path that describe themselves, such as
`ndm_fiber-kit` (see [Plugin discovery](#plugin-discovery)); the steps this repository ships do
not, their pages come from the session file and the template; **Apply
Pipeline** adds the plugins of the Pipeline graph. Each page exposes the
parameters that script reads from the parameter file, with Mandatory/Optional/Dynamic status
indicators. Parameters set here land in the `programs[name=...].parameters` section of the
YAML (tier-2 of the three-tier resolution: per-group override → global session override → bash
default). For KiloKlustaKwik specifically, each `spikeDetection.channelGroups[g]` entry may also
carry an embedded `klustakwik:` sub-block with per-group calibrated values (tier-1, highest
priority) — these are typically written by `ndm_aom2dat` from probe topology. See
[ndmanager-plugins](../ndmanager-plugins/README.md) for the complete parameter reference per
script.

### Plugin discovery

**Discover Plugins** looks for executables named `ndm_*` in the directories of
`$NDM_PLUGIN_PATH` and then of `$PATH` (a name found earlier hides the same name later). Each
one is first run with `--ndm-version`; only a program whose first output line is
`ndm-plugin-protocol <N>` counts as a plugin, and one with a protocol newer than this
ndmanager understands is skipped. A plugin is then run with `--ndm-describe`, and the
description it prints is added as a page unless a plugin of that name is already listed. The
status bar reports how many were added; a plugin that declares file-format versions this build
does not match is still added, with the details on the console. The `ndm_*` steps shipped with
neurosuite-3 decline `--ndm-version` (they exit with an error and run nothing), so Discover
does not list them; NDManager describes them from its own files.

**Protocol 2** (this build) adds what [`ndm_start`](../ndmanager-plugins/commands/ndm_start.md#the-pipeline-file)
gives a plugin when it runs a pipeline file node by node. A protocol-1 plugin still runs; it
reads its `programs:` entry as before.

| | |
|---|---|
| `NDM_NODE_PARAMS` | a file: `program: <name>`, then `<parameter><TAB><value>` per line — the node's own parameters, to be read before the plugin's `programs:` entry (an empty value does not count); only when the name matches the plugin |
| `NDM_UPSTREAM_PARAMS` | a file of the same form, one `program: <name>` section per plugin: the parameters of the nearest node of each plugin before this step. `read_script_parameter -s <plugin>` reads it before that plugin's `programs:` entry; a plugin that reads no other plugin's parameters can ignore it |
| `NDM_NODE` | the step's key, `<node>[@r<round>][#<rows>]` |
| `NDM_ROUND` | the loop round, empty outside a loop |
| `NDM_BASE` | the [signal base](../ndmanager-plugins/commands/ndm_lineage.md) it runs on; the plugin is called with `<base>.yaml`, a link to the session's parameter file |
| exit 12 | paused: `ndm_start` stops the run and resumes it at this step later (exit 10 = outputs exist and 11 = inputs missing as before; any other non-zero exit stops the steps that depend on it) |
| exit 13 | partly done: part of the work made, part failed (fiber-kit: some spike groups). The steps after it run on what it made, and the step is not recorded as done, so the next run runs it again and it redoes what failed. `ndm_start` sets `NDM_PARTLY_DONE=13` for the steps it runs; a step should exit 13 only when that is set (an older `ndm_start` takes 13 for a failure) |

### Editing a plugin's parameters

The parameter table edits like a spreadsheet: double-click a cell, press F2, or just start
typing over the selected one. Tab and Shift+Tab move from cell to cell and leave the table
after the last one (or before the first one), so the keyboard never gets stuck in it.
Hovering over a parameter's name shows its part of the plugin's help.

In expert mode, **Add** lists the parameters the plugin reads that the page does not show
yet, with the template's value and a description; filter by typing, pick one or several
(Ctrl/Shift-click) and press **Add** or double-click. A parameter the template sets comes
with the template's value; one the template only mentions in a comment comes empty, which
means the plugin's default, so adding it changes nothing until a value is typed. **Other
Name…** adds an empty row to type a name into, which is also what **Add** does for a plugin
the template does not describe (one found by Discover or made by hand). **Remove** deletes
the selected rows, and **Move Up** / **Move Down** change the order the description lists
the parameters in. Outside expert mode only the Value column can be edited.

A program description (its `.yaml`, or what the plugin prints for `--ndm-describe`) may give each
parameter three optional keys after `name`, `value` and `status`:

| Key | Meaning |
| --- | --- |
| `type` | `bool`, `int`, `float` or `choice:a\|b\|c` (also `boolean`, `integer`, `double`, `number`, `enum:…`); anything else, or none, is free text |
| `default` | the value the plugin uses when the field is left empty; shown in the Value cell's tooltip |
| `hidden` | `true` hides the row outside expert mode (it is still saved) |

The Value cell's editor follows the type: a list for `bool` (true/false, or 1/0, yes/no, on/off —
whichever spelling the value already uses) and for `choice`, a field that only takes a number for
`int` and `float` (C-locale, `1e-3` included), a plain field otherwise. A value the type does
not take — typed, pasted or set any other way — is put back to its last good value, with the
reason next to the cell. An empty value is always accepted: it means "not set". The three keys
are kept when the table is edited and written back when the description is saved.

A value changed here also reaches the nodes of that plugin in the [Pipeline page](#pipeline-tab--editable-node-graph),
replacing any inspector edit of the same parameter not yet applied.

### Plugins by purpose

The Plugins entry of the left-hand tree and the Pipeline page's palette both group plugins into
collapsible branches by purpose. A plugin's branch is, in order of precedence:

1. the `category` its description gives (`program.category` in its `.yaml`, or in what it
   prints for `--ndm-describe`), kept in the session file's `programs:` entry;
2. its category in the built-in table of the plugins this repository ships
   (`src/ndmanager/tools/pipeline_script_defs.py`);
3. **Other**.

Branches follow the built-in table's order (Orchestrator, Conversion, Preparation, Grouping,
Detection, Alignment, Features, Sorting, Post-sort, Analysis, LFP, Output), then any other
category a description names, alphabetically, then Other. Within a branch, plugins keep the
run order. A branch that empties is removed; one you collapse stays collapsed while the list
changes. Clicking a branch shows the Plugins overview page.

```yaml
program:
  name: ndm_myqc
  help: Unit quality metrics.
  category: quality          # shown as "Quality"
  parameters:
    - {name: minRate, value: 0.1, status: Optional, type: float, default: 0.05}
```

---

## The Data management page

Where the session's files are kept, and what is done with them as a whole. The page is made of
sections; the first one is the session's **directory structure**, its databank layout
([databank.md](../ndmanager-plugins/formats/databank.md)):

| Layout | Where the files are |
|---|---|
| `flat` | every file in the session directory |
| `units` | each spike group's files in `units/probe_<PPPP>/spk_group_<GGGG>/`; the recording (`.dat`, `.fil`, `.lfp`) and the session file stay in the session directory |

The layout is one line of the session file (`databank: {layout: units, version: 1}`; a file
without it is flat). Every step of a pipeline, Klusters and NeuroScope read it there, each time
they look for a file, which is why it is a setting of the session and not a step of the
pipeline: set it before the first run and the files are written in the right place.

The page shows the layout and, for each spike group, its directory and how many files it has.

- **Preview** lists the files that would be moved to the layout chosen. Nothing is changed.
- **Move the files** moves them, after showing the preview and asking, then writes the layout
  into the session file. A session with no spike files yet only gets the line.
- **Follow the probes** (units): moves each group's files into the probe directory the session
  file names for it now, after a group's probe was set or changed.
- **Refresh** reads the layout and counts the files again.

The page does none of this itself: it runs [`ndm databank`](../ndmanager-plugins/commands/ndm.md)
(`show`, `migrate`, `sync`), so the page and the command line cannot disagree, and what that
command refuses is shown as it says it: a destination file that exists already, a session open
in Klusters, a spike group without a probe in a session with several. It works on the session
file as saved, so the page asks you to save first when there are unsaved changes. Close the
session in Klusters and let no pipeline run while files are moved.

`ndmanager --data-management FILE [ACTION ...]` is the page without a window: the layout and the
groups, then each action (`show`, `preview:<layout>`, `migrate:<layout>`, `preview-sync`, `sync`)
with the command's answer; it exits 2 when the last action did not succeed.

## The Probes page

The Probes page exposes the `probes:` section of the session YAML and is the starting point for
any silicon probe session. It has three panes: the probe list (with **+**, **−** and
**Replace…**), an inspector under it, and the probe's geometry editor on the right.

### Fields

| Inspector field | YAML key | Description |
|---|---|---|
| (list entry) | `probes[].probeId` | Assigned when the probe is added (one more than the highest id). Used by `ndm_setupgroups`, `ndm_estimatedrift`, `ndm_localise` and the groups' `probeId`. Legacy sessions may use `probes[].id`; both are read, only `probeId` is written |
| Label | `probes[].label` | Free text; defaults to the probe file's `model` |
| Probe file | `probes[].probeFile` | Read-only here; set by **+** and **Replace…** (see below) |
| Channel offset | `probes[].channelOffset` | The probe's first recording channel, absolute and 0-based. Follows the previous probe (its offset + its channel count) unless you type a value, which is then kept; typing the automatic value makes it follow again |
| Diff pattern | `sdiff` in the probe file | The probe's default difference pattern: which sites of a group are a site's references, by distance ([Difference patterns](#difference-patterns)). Written to the session's copy of the probe file, like a geometry edit |
| Anatomical groups / Spike groups | `probes[].anatomicalGroups` | Read-only: the groups generated for the probe's shanks |

There is no library field on the page: `probeLibraryPath` is a top-level key of the session YAML
(edit it in the file). ndmanager writes it back only when the session names one.

### Probe files

`probeFile` is a path. An absolute path is used as is; a relative one is looked up, first match
wins:

```
<session directory>/                  (ndmanager's own copies, below)
<session directory>/probes/
probeLibraryPath                      (top-level key of the session YAML)
$NEUROSUITE_PROBE_PATH                (colon-separated, in order)
$NS3_PROBE_LIBRARY_PATH               (legacy name, colon-separated)
neurosuite/probes/ under each generic data directory:
    $XDG_DATA_HOME (~/.local/share), then $XDG_DATA_DIRS (/usr/local/share, /usr/share)
```

`ndm_setupgroups` searches the same directories in the same order (with its `probeLibrary`
parameter after `<session>/probes/`).

Adding a probe (**+**: the empty template, or *From library…* / *From file…* in its drop-down)
copies the file into the session directory as `<session>.probe.<id>.probe`, where `<session>`
is the session file's name without `.yaml`, and points the entry at that copy. **Replace…** does
the same for the selected probe. Existing files are only overwritten after asking. The session
must have been saved once (so it has a directory). A probe whose file is a library file
(`neuronexus/Buzsaki64.probe`, e.g. from `ndm_setupgroups`) gets its session copy the first time
its geometry is edited.

**−** removes the entry; its session copy is deleted when the session is next saved without it
(not before — closing without saving keeps it). Library files are never deleted. After
**Save As** into another directory the session's own probe files are copied there.

### Probe library

The probe library is a directory tree of `.probe` YAML files installed at
`<prefix>/share/neurosuite/probes/` (`<prefix>` is the install prefix, e.g. `~/.local` or
`/usr/local`): 43 NeuroNexus models in `neuronexus/` and three general
files in `general/` (`empty.probe`, the template **+** copies, `tetrode.probe` and
`tetrode-array-8.probe`). The format is described in
[`.probe`](../ndmanager-plugins/formats/probe.md).

### Geometry editor

The editor shows the selected probe's connector, shanks and sites as a logical graph and as a
physical layout (µm). Every edit — inspector fields, adding or deleting shanks and sites, undo
and redo, dragging a site or a shank — is written to the probe's session copy at once; **Save**
writes it again, **Save As…** writes the geometry to another `.probe` file (e.g. into a
library) without changing which file the session uses. A site's channel ("Hw channel") is
relative to the probe's channel offset; the file lists each shank's sites top first and
`channelMap.map` is rebuilt from the sites' channels on every save (`null` when they ascend
with depth). "Above tip" is the site's height above its shank's tip, the `y` the file stores;
changing a shank's length keeps every site at its height above the tip. Two sites on one
channel cannot be saved (the status line says why). The file has one `shanks.length_mm`: the
longest shank's length is written.

### Channel groups

Whenever the probes, their offsets or their geometry change the channel layout, the page rebuilds
the **Anatomical Groups** and **Spike Groups** pages: one group per shank, channels in file
order, plus one anatomical group holding every channel no probe uses. A group whose channels
were already a group keeps its channel order, skip flags and spike parameters (`nSamples`,
`peakSampleIndex`, `nFeatures`, `sdiffPairs`); new groups get 52 / 26 / 3 and, when the probe has a
default difference pattern, that pattern for their sites. Edits that leave the
layout unchanged (moving a site, a label) leave both pages alone. If a probe's file cannot be
read, the other probes keep their channels and the pages are not touched; the status line says
which file is missing.

On save each group gets the `probeId` of the probe its channels are on and the `shankIndex` of
their shank (removed if they span shanks), and an existing `sitePositions_um` is refreshed
from the probe file; a group on no probe loses a stale `probeId`.

### Moving a group's files with its probe

A session in the `units` [databank layout](../ndmanager-plugins/formats/databank.md) keeps each
spike group's files in a directory named after its probe:
`units/probe_<probeId+1>/spk_group_<group>/`. When a save would put a group that has such a
directory on another probe, the files would be left behind. This happens when you add, remove
or reorder probes, or change their offsets, so that a group's channels, or its number, end up
on a different probe. ndmanager stops before writing and lists the moves:

```
group 2: units/probe_0002/spk_group_0002/ → units/probe_0001/spk_group_0002/
```

- **Yes** moves each directory, then saves the file. If the save fails, the directories are put
  back.
- **No** saves nothing; the session stays as it was on disk.

A move that is not possible stops the save, with the reason:

- the destination directory holds files already;
- the group has directories under two probes;
- the group is open in Klusters: its directory holds working copies (`.pending`, `.saving`).
  Close it in Klusters and save again.

A flat session (no `databank:` key, or `layout: flat`) has nothing to move.

### Workflow

1. Open or create the session YAML and set the channel count; save it once.
2. On the **Probes** page add one probe per physical probe, in channel order; check each
   channel offset and edit the geometry if needed.
3. Check the **Anatomical Groups** and **Spike Groups** pages, then save.

Alternatively list the probes in `probes:` and run `ndm_setupgroups` in a terminal (or as a
pipeline step), which writes the groups, `probeId`, `shankIndex` and `sitePositions_um` into
the YAML. It refuses to replace existing groups unless its `overwrite` parameter is true. In a
`units` session it also refuses groups that would put a group's files under another probe; it
does not move them (see [`ndm_setupgroups`](../ndmanager-plugins/commands/ndm_setupgroups.md#overwriting)).

---

## Running the preprocessing pipeline

ndmanager does not run plugins. Save the session (and the pipeline, if you changed the graph)
and run the steps in a terminal:

```sh
cd /data/Rat/Rat-20200101 && ndm_hipass Rat-20200101.yaml  # one step, in a session directory
cd /data/Rat && ndm_start Rat.yaml   # the whole pipeline, in the order of the Pipeline graph
```

`ndm_start` follows the saved pipeline graph (see
[Runtime behavior](#runtime-behavior-ndm_start-runs-the-pipeline-file) below); each step
reads its parameters from its `programs:` entry in the session file. The parameters of every
step are in the [ndmanager-plugins reference](../ndmanager-plugins/README.md).

On Windows the `ndm_*` steps are bash scripts started through `.bat` launchers installed
beside them, so the same commands work in cmd and PowerShell; see
[INSTALL.md → Windows → Run](../INSTALL.md#4-run).

---

## Pipeline tab — editable node graph

The **Pipeline** entry in the parameter tree (peer to *Plugins*) shows the session's pipeline
as an editable directed graph. The root is **`ndm_start`** — always present, gold-accented
with a "★ ROOT" badge so the entry point is unmistakable. Every other node is a freely
editable `ndm_*` plugin: drag from the palette to add, drag node bodies to position, drag
from a node's output port to another's input port to connect, click edges to select,
**Delete** to remove the selected node or edge. An edge that would close a cycle, or that
ends on the root, is refused; the reason appears in a notice bar under the toolbar.

When you open a session for the first time, the graph contains **only the `ndm_start` root**.
You build the pipeline from scratch by dragging plugins from the palette. The result is saved
to a separate `<session>.ndm.<name>.pipeline` YAML file (see [Saving the graph](#saving-the-graph)
below); the next time you open the session, the saved pipeline is auto-loaded. When there is
none beside the parameter file but one in the directory named like the session
(`rat01/rat01.ndm.default.pipeline` beside `rat01.yaml`), that one is loaded, and **Save** writes
back to it; `ndm_start` looks in the same two places.

A session without a pipeline file starts with `ndm_start` alone. The plugins the session file
lists are their parameters, not steps: they are not put on the canvas (a session made from the
template lists every plugin).

The palette lists every `ndm_*` plugin that reads parameters from the session (except
`ndm_xml2yaml` and `ndm_recolorchannels`, which edit the parameter file rather than process
data) as a tree with a collapsible branch per purpose (see [Plugins by purpose](#plugins-by-purpose));
every category in the built-in table gets a branch. Drag an entry onto the canvas, or
double-click it or press Enter on it to add it to the right of the graph (Enter on a branch
opens or closes it). A node dropped onto the canvas starts with the parameters of that
plugin's block in `templates/template.yaml`, with the template's values; a node loaded from a
pipeline file keeps the file's values. *Extract Spikes (SDiff / StDeriv)* and *PCA (StDeriv)* are
aliases that run Detect / Extract Spikes or PCA with that method; they have no parameters of
their own — set them on *Detect Spikes*, *Extract Spikes* and *PCA*.

The list is generated: `src/ndmanager/tools/pipeline_script_defs.py` writes
`src/ndmanager/src/pipelinescriptdefs.inc` from the template plus a table of palette labels,
tooltips and categories, and `src/ndmanager/src/parametercatalog.inc`, every template
parameter with its help, which the Plugins pages' **Add** offers. To add a plugin, give it a block in `templates/template.yaml`, add
its row to that table, and rerun the script; `test_template_parameters.py` and
`test_pipeline_designer_defs.py` (in `src/ndmanager-plugins/test/`) fail until the script,
the template and the designer agree.

**The run.** Once the pipeline has been run with `ndm_start`, the tab shows where the run is,
from [`ndm status`](../ndmanager-plugins/commands/ndm.md#ndm-status):

- A **stage line** under the toolbar: the stage (*paused at gate n11@r1 (gate, round 1 of 2) on
  rat01-e …*, *running …*, *stopped: … failed*, *finished*), the progress (*9 of 24 steps done*)
  and, in the second line, the command that goes on. While the run waits at a gate the line
  carries **Release gate**; ⟳ asks again.
- A **mark per round** at the bottom right of each node: `1 ✓  2 ·` reads "round 1 done, round 2
  pending". The glyphs: ✓ done, ▶ running, ‖ waiting at a gate, › gate released, · pending,
  ✕ failed, ? inputs missing, ⊘ blocked, ~ stale, Δ changed, ! interrupted, ◐ partly done (the
  steps after it ran on what it made; the next run retries what failed). A node whose steps
  in a round differ (two rows) shows the one that needs attention. The node the run is in, or
  waits at, has a colored frame. The tooltip of a node lists its steps with status, signal
  base and time.
- The display follows the run's files (`.state`, `.gates`): it updates while `ndm_start` runs
  in a terminal. After an edit it is withdrawn until the pipeline is saved, because the marks
  belong to the plan of the saved file.

It needs `ndm_pipeline.py` on `PATH` (as the save check does); without it there is no stage line.
`ndmanager --pipeline-status FILE [PNG]` prints the stage line and the marks without a window.

**Light and dark.** The tab follows **Settings → Theme** (*Match system*, *Light*, *Dark*; the
choice is shared by Klusters, NeuroScope and ndmanager), like every other page, and changes with
it while it is open. The tab's colors are defined once, for the dark theme; the light ones are
derived from them (same hue, mirrored lightness), so a node's category color is the same hue in
both. Under **ns3-cold** the tab looks as under *Dark*, and the rest of the programs take its
colors: the panel, field and button grounds, the thin borders and the blue accent on focus.

**The view.** A pipeline file opens with the whole graph on the canvas (zoomed out as far as
needed, never in beyond 100 %), and stays fitted when the window is resized until you move the
view yourself. Drag the background (or right-/middle-drag anywhere) to pan; the wheel pans
vertically, **Shift+wheel** horizontally; **Ctrl+wheel** zooms about the cursor, **+** / **-**
about the center. **Fit** in the toolbar (key **F**) shows the whole graph again; the button
beside it shows the zoom and sets 100 % when clicked (key **0**).

**Top-down.** A node has its input on the left and its output on the right, for a graph that
runs sideways. **Top-down** in the toolbar puts them on the top and the bottom instead, for a tree
that runs downwards, and turns the layout with them: every node goes from (x, y) to
(2.5 y, x / 2.5), so a chain that ran left to right runs top to bottom, and switching back puts
every node where it was. The outputs of a multi-node's rows are then at the right end of its
bottom edge, numbered as the rows are. The file keeps the choice (`connectors: vertical`; a
graph that runs sideways has no such line), and a new graph starts the way the switch was last
set. `ndm_start` does not read it.

**Snap.** With **Snap** on in the toolbar, a node that is dragged, dropped from the palette or
added lands on the grid: on a multiple of 20 each way, half a grid square. Nodes that are not
moved stay where they are. The choice is kept between sessions; it is not part of the file.

The toolbar carries a preset combo (Pipeline A / C / D / Full), **Top-down**, **Snap**, **Fit** and the zoom, **Save** / **Save As**
buttons, **Run Pipeline** and **To Plugins list** (see
[below](#run-pipeline-save-to-plugins-list)), and a **Clear** button, which empties the graph back to a fresh `ndm_start` root
and counts as an unsaved edit.

```
   ┌─────────────┐    ┌────────────┐    ┌───────────────────┐    ┌─────────┐    ┌────────────────┐
   │ ndm_start ★ │ ─→ │ ndm_hipass │ ─→ │ ndm_extractspikes │ ─→ │ ndm_pca │ ─→ │ ndm_klustakwik │
   └─────────────┘    └────────────┘    └───────────────────┘    └─────────┘    └────────────────┘
        ROOT
```

### Run flow: multi-nodes, loops, gates

The inspector has three sections, **Parameters**, **Run flow** and **Loop**. A click on a
section's header folds it away or opens it again (▸ / ▾); what is folded stays so for every
node and the next time ndmanager starts. *Release gate* stays visible whatever is folded.

**Parameters** lists every parameter the node's plugin reads. A new node starts with the values
`templates/template.yaml` sets; a parameter the template only mentions (commented out) starts empty,
which is the plugin's default. A node of a pipeline file saved before its plugin had a parameter is
offered that parameter too, empty; loading and saving such a file does not change it.

**Hover help.** Resting the pointer on a parameter's name or field shows what it is: whether it
is mandatory, what a new node starts with, and its section of the plugin's help (the text the
Plugins page shows). Under it: the condition it is read under, what the loop table sets for it,
and the step it follows, where these apply.

**A node's hover help.** Resting the pointer on a node of the canvas shows what the plugin does
(the opening paragraph of its help), then what its parameters as set make it do: for every
parameter whose values are described (`describe` in `tools/parameter_choices.yaml`; the list is
in [parameter-choices.md](parameter-choices.md)) and that applies with the node's other values,
the value and what it does -- an empty field shows the plugin's default, marked "(default)" (an
`ndm_stripdat` with `subtractionMode: knn` shows knn and `knnBy`; with `model`, no `knnBy`).
Under it, where the run is: each step of the node with its state.

#### Profiles

Some parameters belong together: the detection method, its threshold and the options of its
engine. A node of such a plugin has a **Profile** drop-down above its parameters. Choosing a
profile fills in its values; the other parameters of the node are not touched. The drop-down
shows the profile whose values the node has, and **custom** when they are those of none (after
you change one by hand). *Detect Spikes* has three:

| Profile | What it is |
|---|---|
| `standard` | threshold on the filtered signal of each channel (`thresholdFactor` 1.5) |
| `cmstd` | threshold on the spatial and temporal derivative, spikes re-centred on the raw trough (1.3) |
| `cmstd-hybrid` | `cmstd` with a second pass on the group-referenced raw signal; what a new node starts with |

Every value of every profile: [parameter-profiles.md](parameter-profiles.md). The profiles are
listed in `src/ndmanager/tools/parameter_profiles.yaml`; a profile is a set of values, not a
parameter, and nothing of it is saved but the values.

#### Parameters with a list of values

A parameter that takes one of a few values has a list button at the end of its field, and typing
in the field completes those values. Another value can still be typed: the fiber-kit node's
**profile** lists fiber-kit's profiles (`klusters`, `best`, `cluster`, `rounds`, ...), and a
path to a profile file of your own is taken as it is. That list is asked from the installed
fiber-kit (`fk list profiles --names`), once per ndmanager, in the background when a node with
the field is first shown, so a profile a newer fiber-kit ships appears without a new ndmanager.
Until it answers (it starts a Python: seconds on a cold disk), and without `fk` on `PATH`, the
list of the file stands; the window never waits for it.
Choosing an entry is an edit like typing it: refused while the pipeline runs, undone by Undo.

The lists are in `src/ndmanager/tools/parameter_choices.yaml`; every one:
[parameter-choices.md](parameter-choices.md).

#### Parameters that depend on others

Some parameters are read only under a setting of another one: the Butterworth corners when
`filter` is `butterworth`, the re-centring options when the detection `method` is a stderiv one,
`pairMaxLag` when `pairFit` is `yes` in model mode. The inspector shows such a parameter only while
its condition holds and follows the deciding parameter as you type; a line under the parameters
says how many are not shown, and **Show all** lists them dimmed (**Hide them** goes back; the choice
is kept). A field's tooltip names its condition. Values of parameters that are not shown are
kept as they are: the plugin does not read them. An empty deciding parameter counts as the plugin's
default; the session file's own entry for the plugin is not looked at. The conditions, plugin by
plugin: [parameter-conditions.md](parameter-conditions.md).

#### Parameters that follow the steps before

Some parameters name what an earlier step wrote: the `method` of *PCA* is the one the
*Extract Spikes* before it wrote its `.spk` under, *KiloKlustaKwik* reads the `.fet` of that method,
*Strip DAT*'s `cluStage` is *AutoKlusta*'s `outCluExt`. The tab keeps them in step:

- A change of such a value goes to the nodes behind it that had the same value, along the chain
  (set `method` to `stderiv_C5` on *Extract Spikes* and the *PCA* and *KiloKlustaKwik* behind it get
  it). A line above the graph names what was set.
- A node placed or connected behind another takes that step's value, if its own was never chosen
  (it is empty or the template's).
- A node with another value is left alone. Its field is marked **≠** and has an arrow that takes
  the value of the step before; a field that follows is marked **←**. The tooltip names the step.
- Where the nearest steps before a node do not give one value (two extractions feeding one node),
  nothing is followed, and the tooltip says so.

*Extract Spikes* follows nothing for `method`: it may differ from the detection, and several
extractions may hang on one *Detect Spikes*. A super-sampled extraction (`supersample` 2 or more)
is followed as `<method>_U<factor>`. The method is not followed through *fiber-kit*. Loading a file
changes nothing. The rows of a multi-node are read (an edge from a row follows that row) but
never changed; what the loop table sets per round is not looked at. The links: [parameter-links.md](parameter-links.md).

`ndmanager --pipeline-links FILE [EDIT ...]` prints where each such parameter of a pipeline file
stands (`follows`, `differs`, `unclear`, `open`) after the edits given, made as the tab makes them
(`set:<node>.<param>=<value>`, `connect:<node>><node>`, `follow:<node>.<param>`, `save:<file>`).
These are commands of the tab without a window: `--pipeline-links` runs each as the tab would for
a person and prints what it shows. `ndmanager --pipeline-commands` lists them all (edits, the
layout, undo and redo, the run, the edit guard, what the inspector shows); the tab's tests are
written in them.

The inspector's **Run flow** and **Loop** sections, under a node's parameters, say how `ndm_start` runs the
node ([`ndm_start`](../ndmanager-plugins/commands/ndm_start.md#the-pipeline-file)). Each node's own parameters
reach its plugin, so two nodes of one plugin can differ (two *PCA* nodes, `stderiv` and
`stderivex`). Under its name a node shows what tells it apart: its `method`, or its `profile` and
`profileOverrides` (the template's three *fiber-kit* nodes read `klusters`, `rounds · FK_ROUNDS_DO=assign; …`
and `rounds · FK_ROUNDS_DO=merge; …`), a gate its `waitFor`. Right of the name are the node's id
(`n14`, as the loop table and `ndm status` call it) and the rounds it runs in (`· r2`).

| Field | Meaning |
|---|---|
| **Rows** | One parameter set per line, `name=value; name=value`. The node becomes a multi-node: it runs once per row, and each row gets an output port. An edge dragged from a row's port hangs its child on that row; from the main port, the child runs once per row. Removing a row moves the edges from its port to the main port, with a notice. A child takes the row's values as its context: a value `${method}` takes the row's `method`; an empty one stays the plugin's default. |
| **Rounds** | In a loop: the rounds the node runs in (`2`, `1,3`); empty = every round. Anything else (and a loop's rounds below 1) is marked red and not taken. |
| **Base** | The [signal base](../ndmanager-plugins/commands/ndm_lineage.md) it runs on: `root`, `current` or a lineage (`e`, `es1`); empty = the step's default. |
| **Loop** | The id of the loop the node is in. Nodes with the same id form one loop, drawn as a dashed frame; its **rounds** and its per-round values (`n4.thresholdFactor = 4.5 \| 3.5`, one per line) are edited from any of its nodes. |

A parameter the loop's table sets for the selected node is marked **⟳** in its parameter list,
with the per-round values in its tooltip. One the node does not list itself (the template's
`n12.cluStage`) is shown there too, read-only, with its values per round (`'' | r1`); it is edited
in the loop table.

**Round badges.** The head of a loop's frame carries a badge per round, `all · r1 · r2 …`.
`all` (the default) shows the nodes' own values. A round's badge shows that round in the
inspector: a title line *ROUND 2 OF 2 · loop L1*, and each field the value that round runs
with, the loop table's where it has one, else the node's. A value entered there is that
round's own: the loop table gets an entry with the node's value in the other rounds, and the
node keeps its value; entering the node's value again in every round removes the entry. It is
one edit, undone by Undo. The rounds without a value of their own follow the node: a new value
entered under `all` goes into every round of the entry that still had the old one. A loop too
narrow for all its badges shows `all ‹ r5/8 ›` (the arrows step through the rounds); a loop cut
below the round shown goes back to `all`. Linked parameters of the nodes behind do not follow a round's value,
and a profile is chosen under `all`. A click on the shown badge goes back to `all`. Headless:
`round:<loop>=<round|all>`, and `field:<node>.<param>` prints what a field shows.

A **Gate** node (*Control* in the palette, [`ndm_gate`](../ndmanager-plugins/commands/ndm_gate.md))
pauses the run until curation is done; its **Release gate** button releases every key of that
gate that is waiting, in the gates of the pipeline on screen (`<session>.ndm.<name>.gates`, `<name>` from the file last loaded or saved; `default` before).

Each node's own parameters reach its plugin when `ndm_start` runs a pipeline file. The
Plugins tab (and **To Plugins list**) still shows one entry per plugin, with the first node's values.
A conversion node (`ndm_ncs2dat`, …) runs once per raw piece of the session with its own
parameters, and takes `overwrite` ([`ndm_start`](../ndmanager-plugins/commands/ndm_start.md),
*Conversion steps*).

A save keeps the comment lines a pipeline file starts with (a template's explanation, your own
notes) at its top. Comments further down are not kept: the body is written from the graph.

`ndmanager --pipeline-check IN OUT [PNG]` reads a pipeline file, draws it (the whole graph, to PNG) and writes it
to OUT, without a window (`QT_QPA_PLATFORM=offscreen`); the load warnings go to stderr. It exits 2
when `ndm_pipeline.py check` refuses OUT, as a save in the tab shows it.

### Sticky-root semantics

`ndm_start` is the orchestrator entry point. The Pipeline page enforces these invariants:

| Invariant | How |
|---|---|
| Always present | Clear rebuilds the root; loading a pipeline file without one adds one (and says so) |
| Exactly one | The palette doesn't offer `ndm_start` and drops of a second are rejected; loading a file keeps its first `ndm_start` and drops any other (with its edges), with a warning |
| Never deletable | Backspace/Delete are ignored when the root is selected |
| Indegree 0 | Edge-completion refuses any drag that ends on the root (its input port is hidden); loading drops edges into it, with a warning |
| First in the exported list | **To Plugins list** puts `ndm_start` first, and the session file's `programs:` list is written in the Plugins list's order, so after Apply + save `programs[0]` is `ndm_start` |

The graph must also be acyclic: the canvas refuses an edge that closes a cycle, and loading a
hand-edited file drops, in file order, each edge that would (`ndm_start` would otherwise skip
every node on or after the cycle).

The root has no parameters: `ndm_start` runs the pipeline and nothing else. A pipeline file
whose `ndm_start` node still has some (`suffixes`, `log`, the step flags of earlier versions)
loses them when it is loaded, and the load says so. The raw files of a session are found by
the `suffixes` of the conversion nodes, and removing intermediate files is the node *Clean*.

### Saving the graph

The graph is saved to a separate `<session>.ndm.<name>.pipeline` YAML file alongside the
session — **not** inside the session YAML's `programs:` block. This keeps pipeline editing
independent of the session schema and lets you keep multiple named variants per session.

| Action | Where | Shortcut | Writes |
|---|---|---|---|
| **Save Pipeline** | File menu, Pipeline toolbar | Ctrl+Alt+P | `<session>.ndm.default.pipeline` |
| **Save Pipeline As…** | File menu, Pipeline toolbar | Ctrl+Alt+Shift+P | `<session>.ndm.<name>.pipeline` (prompts for name; asks before overwriting) |
| **Load Pipeline…** | File menu | — | replaces graph from selected `*.pipeline` file |

A save takes the field being typed in (a parameter, a Run flow field), so Ctrl+Alt+P while typing
saves what is typed. After a save the tab runs `ndm_pipeline.py check` on the file, when it is on
`PATH`, and shows in the notice bar anything `ndm_start` would refuse (a loop table one value short,
a loop a path leaves and comes back to, a row edge to a missing row).

`<session>` is the session file's path without its `.yaml` / `.yml` extension, so
both saves need a session file of their own: on a document made with **New** or from a
template that has not been saved yet, they refuse with "Save the session file first".

Pipeline files are minimal YAML — `nodes` (id, type, pos, enabled, params, and when set rows,
rounds, base), `edges` (from, to, row) and `loops` (id, rounds, nodes, table). Parameter values are written so they read back exactly (quotes, spaces, tabs and
newlines included); in a hand-edited file a non-string value such as `0.50` or `yes` is read
as its YAML text. Names are sanitised to `[a-z0-9_-]` (lowercased, whitespace → underscore,
other characters dropped). The `.ndm.` infix namespaces our pipeline files so they don't
collide with `.pipeline` files produced by other tools (Klusters, snakemake, nextflow, …)
in the same session directory. Reading a pipeline file needs `python3` with PyYAML on `PATH`.

When you open a session, ndmanager auto-loads `<session>.ndm.default.pipeline` if it
exists. If no such file exists, the Pipeline page shows just the `ndm_start` root node —
you build the graph from scratch via the palette. If the file exists but cannot be loaded
(YAML error, `python3` or PyYAML missing), a red notice in the Pipeline page says why and that
the graph shown is *not* that pipeline, and **Save Pipeline** asks before overwriting the
file. Repairs made while loading (unknown plugin types, duplicate ids, a second root, edges
into the root or closing a cycle) are listed in the notice too.

Graph edits not yet written to the default pipeline (Save Pipeline, or Save As named
`default`) count as unsaved changes when you close the document or quit, and the close prompt
offers to save them; a Save As copy under another name leaves them unsaved, since the default
file is still the old graph. Saving the session file (Ctrl+S) does **not** write the pipeline
file.

### Run Pipeline, Save, To Plugins list

- **Run Pipeline** — runs the saved pipeline: `ndm_start` on the session, from where it would be
  typed. It does not save by itself. With edits that are not saved it asks:
  - **Save and run** — saves the graph (as **Save** does), then runs it;
  - **Run as last saved** — runs the file without the edits; they stay in the tab, not saved;
  - **Cancel** — runs nothing and saves nothing.

  A pipeline that has no file yet can only be saved and run. Nodes that were only moved are not
  asked about, and their positions are not saved.

  What it prints is shown in the **console** under the canvas and
  kept in `<session>.ndm.<name>.log` beside the pipeline file (`<name>` is `default` for the
  session's pipeline); every run is added to that file, between a line with the time it began
  and one with the time, the exit status and what it means (`ended: exit 12 (paused at a gate,
  not a failure)`; `(done)`, `(stopped)`, `(failed)`). While it runs:
  - the node whose step is running has a bright outline, and the stage line and the marks on
    the nodes follow the run;
  - the button reads **Stop the run**. Stopping ends the step that is running (what it was
    writing is incomplete) and releases the run's lock; the steps done stay done, and the next
    Run Pipeline goes on from there.

  The run has the environment ndmanager was started in (`PATH`, and with it `python3`): a
  conda environment that holds NumPy is in it only when ndmanager was started from a shell with
  that environment active ([INSTALL.md](../INSTALL.md#the-python-packages-the-steps-need)).

  When the session file has unsaved changes (channel groups, the sampling rate, a plugin's
  page), it asks as well: the run reads that file as it was last saved, and does not save it.

  A step's progress lines (`<name> [FILTER] 45%`, one per 5 %) made up most of a log. The log
  keeps the last of each stretch (`... [FILTER] 100%`, or where a stopped step had got to); the
  line a running step is at is shown under the console's text, replaced as it counts.

  The run is a process of its own: it goes on when ndmanager is closed, and the console of a
  session opened later shows the log as far as it has got. The button reads **Stop the run**
  there too, and for a run started in a terminal or by another ndmanager on this machine: Stop
  ends that run's `ndm_start` the same way. A run on another machine is shown, not stopped. A
  run started in a terminal is shown by the marks and the outline too, but only a run started
  from ndmanager writes the log the console shows.

  A run locks the session it runs on: when the window goes on to another session while it
  runs, that one can be edited and run. A run that pauses at a gate ends (the line above the
  canvas says so): do what the gate waits for, **Release gate**, and Run Pipeline again.

- **Run this step again** (right click on a node) — runs that step again although it is
  done, its outputs replaced as for a changed step (a sort kept as `<file>.prev`); the steps
  after it become stale, not run. On a node in a loop or with rows: one entry per step
  (`n9@r1`, `n9@r2`) and one for all of them. Disabled, with the reason, while a run is
  going, on a gate, before the pipeline is saved, and when a step it is made from is not
  done. It asks first; it is `NDM_RERUN_STEPS=<key> ndm_start` (see
  [ndm_start](../ndmanager-plugins/commands/ndm_start.md#running-one-step-again)). A right
  click elsewhere pans the canvas as before.

- **Save** — writes the graph itself (positions, edges, each node's parameters) to the
  `.pipeline` file. A run reads the steps, their order and their parameters from that file.

- **To Plugins list** — orders the Plugins list as the graph runs and writes the parameters
  edited in the inspector onto the plugins' pages; the next document save (Ctrl+S) writes that
  to the session file's `programs:` block. A run of the pipeline does not need it: it is for
  the plugins' own entries, which a plugin run by hand reads. It does not throw away what the
  Plugins list holds:
  - a plugin already in the Plugins list keeps its page; only parameters you edited in the node
    inspector since the last time are written onto it;
  - a plugin new to the Plugins list gets a page with its node's values;
  - several nodes of one plugin type give one entry, at the first one's place;
  - plugins that are not in the graph, or only on disabled nodes, stay in the list after the
    graph's plugins.

`ndmanager --pipeline-links FILE run | run:nowait | marks | stop | wait | console` does the same
without a window: start the run (and wait for its end), the nodes with a running step, stop it,
what the console shows.

### Undo and Redo

**Undo** and **Redo** in the toolbar (Ctrl+Z; Ctrl+Shift+Z or Ctrl+Y) take back and make again the edits
of the graph, one step per edit: a value, a connection, a node added or deleted, a move, the
Top-down switch. An edit that changes several values at once is one step: a profile, a value
that the nodes behind followed, a preset, **Clear** (Undo brings the graph and the file's leading
comment back). The buttons' tooltips name the step (`Undo: n4 thresholdFactor`).

- In a field of the inspector, Ctrl+Z is the field's own undo of what is being typed; click the
  canvas (or use the button) for the graph's.
- Taking back a step that changed the pipeline is an edit of the pipeline: refused while it runs,
  asked about on a pipeline that has run in part. A moved node can be taken back at any time.
- The steps are kept until another pipeline is loaded (200 at most); saving keeps them.
- Saved or not is the graph compared with its file. Going back to what was saved, by Undo or by
  typing the old value, is saved again: nothing to save, and the marks of the run are shown again
  (an edit of the pipeline hides them, since they are of the plan that ran).

### Editing while the pipeline runs, or after part of it ran

While the pipeline is running, it is **locked**: parameters, the Enabled
switch, the run-flow fields, profiles, connections, adding and deleting nodes,
presets and Clear are refused, the inspector and the palette are greyed, and
the notice line says so. This holds for a run started with **Run Pipeline**
and for one started in a terminal (as `ndm status` reports it). The lock ends
when the run ends, fails, is stopped, or pauses at a gate: a run waiting at a
manual gate is not running, so the pipeline can be edited there.

Two more things hold while it runs. A value set on a plugin's own page is not carried onto the
nodes of that plugin. And edits made *before* the run began (it was started in a terminal while
the tab had unsaved changes) cannot be saved over the file the run reads: Save says so; save
them when the run ends, or under another name with Save As.

When steps of the pipeline have run already (the run paused at a gate, failed,
was stopped, or finished), the first edit asks **Edit the pipeline?** first. A
changed step, and every step after it, is run again by the next run and
replaces what it made. Answered yes, the question is not asked again until
the pipeline is saved or loaded; answered no, the edit is not made and a typed
value goes back to what it was.

**Moving nodes is never locked and never asked about**, and neither is the
Top-down switch: they change the drawing, not the pipeline. The marks of the
run stay on the nodes after a move.


### Runtime behavior: `ndm_start` runs the pipeline file

```sh
cd /data/Rat               # the directory holding Rat.yaml and the session directories
ndm_start Rat.yaml         # or: ndm_start Rat  — or plain ndm_start when the directory is named Rat
ndm_start Rat.yaml Rat-20200101 Rat-20200102   # only these directories
```

`ndm_start [parameter_file] [directory ...]` runs in the current directory. The parameter
file argument is reduced to its stem (directory part and `.yaml` / `.yml` dropped)
and `<stem>.yaml` or `.yml` must exist **in the current directory** (a legacy `<stem>.xml` is
refused, naming `ndm xml2yaml`) — `ndm_start
/elsewhere/Rat.yaml` does not read `/elsewhere`. Without arguments the stem is the current
directory's name. Without directory arguments, the directories are discovered as `*-<suffix>`
entries (the first suffix of the pipeline's conversion nodes) with that suffix stripped; each is
created if needed and gets a copy of the parameter file as `<directory>.yaml`.

It runs one thing, the session's pipeline file:
`<stem>.ndm.${NDM_PIPELINE:-default}.pipeline` in the current directory, the file ndmanager's
Save Pipeline writes beside the same parameter file. The `NDM_PIPELINE` env var selects a named
variant:

```sh
NDM_PIPELINE=best ndm_start Rat.yaml           # uses Rat.ndm.best.pipeline
NDM_PIPELINE=experimental ndm_start Rat.yaml   # uses Rat.ndm.experimental.pipeline
ndm_start Rat.yaml                             # uses Rat.ndm.default.pipeline
```

Without that file `ndm_start` stops and names it (exit 11). It does not run the session
file's `programs:` list, which holds the plugins' parameters, and it has no parameters of its
own: no flags, no `suffixes`. A pipeline with `ndm_start` alone runs nothing.

Plugins are classified per-session or per-directory inside the bash: a per-session
(conversion) node runs once per raw piece, every other node once per directory. A step that
fails stops the steps that depend on it; the others still run.

### Notes

- The graph order **is** the runtime order: the designer and `ndm_start` run the same
  topological sort (Kahn's algorithm, ties broken in node order — file order for a loaded
  pipeline), so Apply and the saved file agree with what `ndm_start` dispatches.
- Disabling a node in the inspector skips it at runtime — the topo-sort still emits the
  node (so positions are preserved), but the dispatcher checks `enabled` and skips it.
  (`ndm_start` itself is never disable-able.)
- The toolbar's **Preset** combo loads canonical chains (Pipeline A / C / D / Full; each gets
  `ndm_start` in front) and, below a line, the shipped pipeline files whole, with their loops,
  rows and values: *A new fiber-kit sort of the spikes already detected* (one fiber-kit node with the
  cluster-gates profile and a stage prefix, then a gate: `fk run --prefix` for every group), *Two
  cleaning rounds* and *Two cleaning rounds with the cluster-morpho sort*
  (`templates/pipelines/*.pipeline`, installed as `share/ndmanager/templates/pipelines/`; another
  folder with `$NEUROSUITE_PIPELINE_TEMPLATES`, so a `.pipeline` of yours put there is a preset
  too). The tooltip is the file's comment. A preset is one edit: Undo brings the graph before it
  back. Save Pipeline afterwards writes it to the session's own file, never to the template.
- For the full design, see [`../design/ndm-start-root.md`](../design/ndm-start-root.md).

---

## Record Curated Units

The session's `units` table (Units page) is the record of **finished**
curation. Klusters never writes it: it saves each clustering's cluster
information (structure, type, isolation distance, quality, notes) beside the
clustering, as `<session>.cli.<method>.<group>[.<tag>]`
([format](../ndmanager-plugins/formats/cli.md)).

When a group's curation is done, **Actions ▸ Record Curated Units…** lists
those files next to the session — group, number of units, when saved — with
the newest file of each group ticked. Each ticked file replaces its group's
rows in the Units table; other groups are kept, and one file per group may be
chosen. The table is then modified like any edit: **File ▸ Save** writes it
to the session YAML. The session must have been saved once (the files are
found next to it).

---

## Query

**Actions ▸ Query…** searches every `*.yaml` / `*.yml` file under a chosen directory
(subdirectories included) for a value and reports a File | Path | Value table. The query is a
path of keys separated by `/`; a segment can also be a list index or `*` for any key or item,
e.g. `acquisitionSystem/samplingRate` or `spikeDetection/channelGroups/*/nSamples`. Files
that are not valid YAML are named in the report. XPath is not supported.

---

## Built-in session templates

**File ▸ New from Project Template…** (Ctrl+Shift+N) creates a session parameter file from the
project template, `templates/template.yaml`: it asks where to save the new file (normally
`SESSION/SESSION.yaml`), writes the template there with today's date in `generalInfo.date`,
and opens it. The template lists every plugin with every parameter it reads, and its comments
— what each section is for, which script reads each key, the optional parameters left
commented out — stay in the new file and survive later saves. Fill in the fields left empty
(`nChannels`, `samplingRate`, the probes and groups).

The template is installed as `<datadir>/ndmanager/templates/session-template.yaml`
(`<prefix>/share/ndmanager/templates/`). If it is not found there or beside the
executable (`../share/ndmanager/templates/`), ndmanager asks for the file;
`NEUROSUITE_SESSION_TEMPLATE=/path/to/template.yaml` points it at another one.

**File ▸ New** starts from `ndManagerDefault.yaml` instead (a short document, or your own
default saved with **Save as Default** as `ndmanager/ndManagerDefault.yaml` in the writable
applications directory, `~/.local/share/applications/ndmanager/ndManagerDefault.yaml` on
Linux), and **File ▸ Use Template…** opens any parameter file
as the model for a new one. The `Template-*.yaml` files in `src/ndmanager/src/` (installed
beside the project template) cover common tetrode and octrode configurations.

### Your own templates: export a session, apply it to others

**File ▸ Export Session as Template…** saves how the open session is set up so other
sessions can reuse it. The dialog asks for a name, an optional description and the
sections to include, one checkbox each; the session's unsaved edits are included. By
default the template holds everything except what belongs to this session alone:
general information, `sourceRecording` and the units are left unchecked.
Templates go to your template folder, `<AppDataLocation>/templates` (on Linux
`~/.local/share/neurosuite-3/ndmanager/templates`; templates saved before 2026-10-29
under `~/.local/share/sourceforge/ndmanager/` are copied there on the first start), as
`<name>.template.yaml`. Browse… writes the file anywhere else.

**File ▸ Apply Template to Session…** lists the templates in that folder by name
(Other File… takes any file, including an ordinary session file), and the sections the
chosen one holds. Each checked section **replaces** the session's own; the rest of the
session is kept. By default the processing sections are checked: field potentials,
anatomical and spike groups, NeuroScope display and plugins. The session's recording setup
(acquisition system, extra files, video, probes), its units, and general information
and `sourceRecording` (when a template holds them) are unchecked. If the
template was made for a different channel count and you apply groups, display or probes
without its acquisition system, the dialog warns you. Applying rebuilds the pages from the
merged content. Unsaved plugin scripts, descriptions and pipeline edits are offered for
saving first; unsaved session parameters are kept. The applied sections take the
template's comments. Nothing is written until you save, and the saved session does not
carry the template's `template:` block.

A template is an ordinary parameter file plus a `template:` block, so it also opens with
**Use Template…**:

```yaml
template:
  name: CA1 4-shank
  description: Buzsaki64, 20 kHz
  createdFrom: rat01-20260901.yaml
  created: 2026-10-16
  sections: [acquisitionSystem, probes, anatomicalDescription, spikeDetection, neuroscope, programs]
parameters: {version: '1.0', creator: ndManager}
acquisitionSystem: ...
```

A section is a top-level key; `probes` carries `probeLibraryPath` with it. A top-level
block ndmanager does not know about is a section too, exported by default and applied only
when checked. The section rules live in `libklustersshared` (`sessiontemplate.h`) and are
covered by `klustersshared_sessiontemplate_test`.

---

## Parameter file format

Session parameter files are YAML. An old XML parameter file does not open in ndmanager;
`ndm_xml2yaml` converts it.

A new session file names its [databank layout](../ndmanager-plugins/formats/databank.md):
`databank: {layout: units, version: 1}`, so each spike group's files go to
`units/probe_<id+1>/spk_group_<g>/`. When the file is saved into a directory that already
holds the session's group files in the flat layout, it says `flat` instead. A file that is
opened and saved keeps the key it has, or keeps having none (flat). `ndm_databank` shows a
session's layout and moves a session between layouts.

Saving writes ndmanager's fields over the file the session was opened from and keeps
everything else in it: keys and blocks ndmanager has no page for (`sourceRecording`,
extra `acquisitionSystem` keys, a group's `probeId` / `shankIndex` / `sitePositions_um` /
`klustakwik:` block, ...) survive a save, including Save As. A group deleted in ndmanager
is removed with its keys. **Save as Default** is the exception: the default template is
written from ndmanager's fields alone, so one session's blocks do not reach every new file.

The file's layout survives too: comments (including commented-out parameters), inline lists
such as `channels: [0, 1, 2, 3]`, quoting (`value: 'false'` stays a string) and the spacing
around values are kept, and saving an unchanged session rewrites the same text. Comments
belong to the key or list item below them, so a program's comments follow the program when
the list is reordered and leave with it when it is removed. Lists ndmanager creates are written
inline when they hold plain values. NeuroScope and Klusters save the same way.

### YAML schema (abbreviated)

```yaml
parameters:
  version: "1.0"
  creator: "ndManager"
generalInfo:
  date: "2024-01-15"
  experimenters: "gravio"
  description: "CA1 silicon probe"
acquisitionSystem:
  nBits: 16
  nChannels: 64
  samplingRate: 32552
  voltageRange: 20
  amplification: 1000
  offset: 0
fieldPotentials:
  lfpSamplingRate: 1250
video:
  samplingRate: 25
  width: 640
  height: 480
files:
  - extension: lfp
    samplingRate: 1250
probeLibraryPath: /opt/probes        # optional; searched before the installed libraries
probes:
  - probeId: 0
    probeFile: neuronexus/Buzsaki64.probe    # or session.probe.0.probe (a session copy)
    label: "left CA1"
    channelOffset: 0                         # absolute first channel
    anatomicalGroups: [1, 2, 3, 4, 5, 6, 7, 8]
anatomicalDescription:
  channelGroups:
    - channels:
        - {id: 0, skip: 0}
        - {id: 1, skip: 0}
      probeId: 0
      shankIndex: 0
spikeDetection:
  channelGroups:
    - channels: [0, 1, 2, 3, 4, 5, 6, 7]
      nSamples: 52
      peakSampleIndex: 26
      nFeatures: 3
      probeId: 0
      shankIndex: 0
      sitePositions_um: [[0, 0], [22, 0], [0, 20], [22, 20],
                          [0, 40], [22, 40], [0, 60], [22, 60]]
      klustakwik:
        MergeThresh: 39.13      # χ²(12, 0.9999) for a tetrode
        MaxClusters: 20
        GlobalMergeIter: 50
programs:
  - name: ndm_setupgroups
    parameters:
      - name: nSamples
        value: 52
        status: Optional
```

For the full YAML schema see [libklustersshared](../libklustersshared/README.md#yaml-schema-reference).

---

## Installation

ndmanager is built and installed with the rest of NeuroSuite: see [INSTALL.md](../INSTALL.md)
(Linux, Windows, macOS) and [BUILD.md](../BUILD.md) for build options.
