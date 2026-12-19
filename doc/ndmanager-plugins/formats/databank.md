# Databank layout — where a session's files are

[File naming](naming.md) says what a file is called
(`<session>.<type>.<method>.<group>[.<stage>]`) and which copy a program reads.
The **databank layout** says which directory the file is in. The two are kept
apart: a new directory structure is one layout class, and a program asks the
session for its paths rather than building them.

The layout code is in **`databank.hpp`**
(`src/libneurosuite-core/src/neurosuite/core/databank.hpp`). It has four
mirrors: **`ndm_resolve_io.py`** (`Session`, `locate_session`, `group_files`),
**`ndm_custody`** (`ndm_group_base` and friends, through `ndm_resolve_io.py`),
fiber-kit's **`neuro_io`** and neurobox's **`neurobox.io.databank`**. All of
them are tested against one table,
`src/libneurosuite-core/test/databank_vectors.tsv`, which fiber-kit and
neurobox also have (each `contract.yaml` records its hash).

## The key in the session YAML

```yaml
databank: {layout: units, version: 1}
```

A session YAML without the key is **flat, version 1**. That is the layout of
every session made before the key existed. Writers put the key on one line in
this flow form. Readers also accept the block form:

```yaml
databank:
  layout: units
  version: 1
```

Only the top-level key counts. Both `layout` and `version` must be there. If
either is missing, or the value is not a mapping, the key is not understood.

## Layouts

| Layout | Version | A spike group's files |
|---|---|---|
| `flat` | 1 | `<session dir>/<session>.<type>.<method>.<group>` |
| `units` | 1 | `<session dir>/units/probe_<PPPP>/spk_group_<GGGG>/<session>.<type>.<method>.<group>` |

In `units`:

- `PPPP` is the group's probe id **+ 1**, so probe id 0 is `probe_0001`. The
  probe of group *g* is `spikeDetection.channelGroups[g-1].probeId`, or 0 when
  the group has none, which is how the session reader treats a missing id.
- `GGGG` is the spike group number, the same number as in the file name.
  Group 9 is in `spk_group_0009` whatever its probe, because group numbers are
  unique in a session.
- Both numbers have at least 4 digits, with no upper limit (`spk_group_12345`).

For example, group 9 on probe id 1:

```
<session dir>/
  <session>.yaml  <session>.dat  <session>.fil  <session>.nrs …
  units/probe_0002/spk_group_0009/
    <session>.spk.standard.9  <session>.res.standard.9  <session>.clu.standard.9
    <session>.fet.stderiv_C5.9  <session>.clu.standard.9.pending  …
```

Session-wide files stay in the session directory in every layout: `.dat`,
`.fil`, `.lfp`/`.eeg`, `.yaml`/`.xml`, `.nrs` and `.par`. So does any other
file that does not belong to one spike group.

## Which files are a group's

A layout moves every file of a spike group, not only the types custody
resolves. The writers' own types count too: `.shadowmark`, `.strip`, `.wti`,
`.eap`, `.tcl`, `.loc`, `.fibers`, `.chunks` and others.

A file of session `<name>` belongs to group *g* when it is named
`<name>.<type>[.<method>…].<g>[.<stage>…]`. Two conditions apply:

- The type starts with a letter. So `jg.05.res.1` belongs to session `jg.05`,
  not to `jg`.
- The first all-digit token after the type is the group.

Working-copy suffixes (`.pending`, `.saving`) are ignored.

The session's own files stay in the session directory, even when their names
contain a number:

- the session-wide types (`.fil .dat .lfp .eeg .yaml .yml .xml .nrs .par`) and
  what is named after them (`.dat.drift.<probe>`);
- the probes' geometry (`.probe.<id>.probe`);
- NeuroScope's events (`.evt.<id>`);
- `ndm_extractemg`'s files, which are named by probe, not by spike group:
  `.emg.<id>`, and any type with the method `emg` (`.res.emg.<id>`,
  `.spk.emg.<id>`).

The check is `groupOfFile` (`group_of_file`; `ndm_resolve_io.py databank
group-of-file`). `groupFiles` and `flatGroupFilesExist` use it.

## Using it

**C++:**

1. Make a `databank::Session` with `sessionOfBase(base)`, or with
   `locateSession(path)` for a file the user opened.
2. Pass `session.groupBase(g)` wherever a `custody::` function wants a base for
   a group's files, and `session.base()` for session-wide files.
   `session.baseFor(type, g)` picks between the two. `databank::methodPath`,
   `stagePath`, `resolve`, `resolveAny` and `supersampledRes` do this for you.
3. Before a writer creates a group's first file, it calls
   `session.ensureGroupDir(g)`.

`databank.hpp` reads no YAML apart from the `databank` key, so it does not know
each group's probe by itself. A program that reads the session YAML gives it
the probes with `setProbeOfGroup`. Without that, a group's directory is found
by its number, `units/probe_*/spk_group_<GGGG>`. A group that has no directory
yet goes under probe 0.

**Python:** `ndm_resolve_io.session_of_base(base)` and `locate_session(path)`
read the probes from the YAML themselves. Use `Session.group_base(g)`,
`Session.resolve(...)`, `Session.method_path(...)` and the other methods.

fiber-kit's `neuro_io` works the other way round. Its path functions
(`session_path`, `resolve`, `resolve_any`, `resolve_input`, ...) take the
session base and ask `layout_base(base, type, group)` for the group's base. A
group's base, or a base with no YAML beside it, passes through unchanged.

**bash:** a step's session is read once. `ndm_resolve_session` calls
`ndm_layout_init`, which reads the layout and every group's base with one
call. A layout or version the step does not know stops the step before it
reads or writes anything. Then:

- `ndm_gbase "$session" "$group"`: the base of the group's files, from the
  cache. Pass it wherever an `ndm_*` path function wants a base:
  `ndm_method_path "$(ndm_gbase "$session" "$g")" spk "$g" "$method"`.
  Session-wide files keep `"$session"`.
- `ndm_gbase_mk "$session" "$group"`: the same, with the group's directory
  made first, for a step that writes.
- `ndm_all_gbases "$session"`: one base per line, to glob every group's
  files.

These also work outside a step:

- `ndm_group_base "$session" "$group"`
- `ndm_base_for "$session" "$type" "$group"`
- `ndm_group_dir_ensure "$session" "$group"`
- `ndm_group_files "$session" "$group"`
- `ndm_locate_session "$file"`, which sets `NDM_S_DIR`, `NDM_S_NAME`,
  `NDM_S_LAYOUT` and `NDM_S_OK`.

`ndm_resolve_io.py databank …` is the command line underneath these.

**A file a document names, after the session moved:**
`findSessionFile(session, fileName)` (C++) looks in the session directory, then
in each directory of the file's group. It is for a document that keeps absolute
paths, such as NeuroScope's `.nrs`.

**Finding the session of a file:** `locateSession` /
`locate_session` / `ndm_locate_session`.

1. It takes the session name from the file name, ignoring a working-copy suffix
   (`.pending`, `.saving`).
2. If the session YAML is beside the file (`<dir>/<session>.yaml`), that
   directory is the session's. No layout keeps the YAML in a group directory,
   so a file there is in a session of its own, such as Klusters' recluster
   sub-session or a copy.
3. Otherwise it tries each layout on the file's directory. A directory that looks like
   `units/probe_<PPPP>/spk_group_<GGGG>` is a `units` group directory, and its
   session directory is three levels up. Any other directory is the session
   directory of a `flat` session.
4. The session YAML has the last word when it has the key.

## Which programs follow it

A program that does not follow the layout yet reads and writes a `units`
session as if it were flat. Run it only on flat sessions.

| Program | In a `units` session |
|---|---|
| Klusters | opens a group's `.clu`; reads the session's `.yaml`, `.dat`, `.fil`, `.drift`; runs plugins and drift jobs in the session directory |
| `ndm_detectspikes`, `ndm_extractspikes` (`--all-methods` too), `ndm_pca`, `ndm_klustakwik` | yes |
| `ndm_alignspikes`, `ndm_spikecleaner`, `ndm_denoiseuniform`, `ndm_refeaturize` | yes (their binaries, given the session's base, find the group's directory themselves) |
| `ndm_reextractspikes`, `ndm_subcluster_unmatched` | yes (the sub-cluster's sandbox gets a flat copy of the YAML) |
| `ndm_stripdat`, `ndm_redetectspikes` | yes (the group's files from its directory; the cleaned recording, `-es1.dat` or `-spkclean.dat`, and the `.lineage` at the session) |
| `ndm_decomposecollisions`, `ndm_localise` | yes (the `.col`, `.eap`, `.tcl` and `.loc` in the group's directory; the `.loc.yaml` summary at the session) |
| `ndm_estimatedrift`, `ndm_driftcorrect`, `ndm_applydrift`, `ndm_drifttracker` | yes (the group's files and `.chunks` in its directory; the `.dat.drift.<n>` and `.drift` at the session) |
| `ndm_autoklusta`, `ndm_pca_multichannel` | yes (each group's `.clu.<g>.<label>`, features, `.split_candidates` and `.fetM` in its directory) |
| `ndm_lfp` | yes (it looks for spikes in every group's directory before it strips them from the `.dat`) |
| `ndm_clean`, `ndm_estimategeometry`, the converters and the other recording steps | yes: they read and write only session-wide files |
| KiloKlustaKwik | given a session's base or a group's: finds the group's directory and the session's `.yaml` and `.fil` |
| `ndm_databank`, `ndm_xml2yaml` | yes |
| `ndm_extractemg` | yes: its `.emg.<id>`, `.res.emg.<id>` and `.spk.emg.<id>` are named by probe and stay at the session |
| `process_aomconvert` (`ndm_aom2dat`) | writes the key in the YAML it creates |
| `ndm_setupgroups`, `ndm_plx2dat`, `ndm_edf2lfp` | keep the key of the YAML they rewrite; `ndm_setupgroups` refuses groups that would strand a group's files (see below) |
| ndmanager | writes the key in a new session; a save that gives a group another probe moves its directory, after asking (see below) |
| NeuroScope | opens a group's `.clu` with the `.res` beside it. A `.nrs` keeps absolute paths; when one no longer exists, it looks in the session directory, then in the group's directories (`findSessionFile`) |
| fiber-kit (0.74.1 and later) | yes: `neuro_io`'s path functions take the session base and find the group's directory (`layout_base`); `fiber-pipeline` names the group's files there; a sub-session or a `fiber-tune` workspace is flat, with a flat YAML copy |

## A new session

A session YAML written from scratch gets `units`, version 1, which is the
default for new sessions. The one exception is a directory that already holds
a group's files in the flat layout, such as an XML session saved as YAML, or
files from before the layouts existed. That session is flat, and its key says
so. ParameterYamlWriter (ndmanager), `ndm_xml2yaml` and `process_aomconvert`
(`ndm_aom2dat`) follow this rule. The check is `flatGroupFilesExist(dir, name)` (`flat_group_files_exist`,
`ndm_flat_group_files`). A YAML that is edited or saved over keeps the key it
has, so a session without one stays flat. This includes the steps that rewrite it:
`ndm_setupgroups`, and `ndm_plx2dat` and `ndm_edf2lfp` (`process_sourceyaml.py`).

## Changing a group's probe

In `units` a group's directory names its probe. New spike groups that give a
group another probe, or give its number to a group on another probe, would leave
the group's files in the old directory. `ndm_setupgroups`
(`process_setupgroups.py`) checks for this. When a group's files are in a
directory the new groups do not name, it writes nothing and names the group.
To regroup such a session:

1. Move it to flat with `ndm_databank migrate SESSION --to flat`.
2. Set up the groups.
3. Move it back with `ndm_databank migrate SESSION`.

ndmanager moves the directories instead. When a save would give a group with a
directory on disk another probe (the Probes tab's layout changed), it lists the
moves (`group 2: units/probe_0002/spk_group_0002/ → units/probe_0001/spk_group_0002/`)
and asks first. On yes it moves each directory, then writes the YAML, and puts
the directories back if the write fails. On no, nothing is saved. A move is
refused, and nothing is saved, in three cases:

- the destination holds files already;
- the group has directories under two probes;
- the directory holds Klusters working copies (`.pending`, `.saving`), because the
  group is open in Klusters.

The rule is in `databank.hpp` (`groupMoves`, `applyGroupMoves`,
`revertGroupMoves`). Any program that writes the session YAML through
ParameterYamlWriter gets it: `writeTofile` refuses a file that strands a group,
unless `setMoveGroupDirs(true)` lets it move the directory.

## A layout or version not known

If the session names a layout or version that this program does not have, the
`Session` is not `ok`, and its `problem` names the layout and version. A
program must not write into such a session: guessing the paths would scatter
the session's files. `ndm_group_dir_ensure` fails for it.

## Adding a layout

1. Write a `Layout` subclass in `databank.hpp` with `groupDir`,
   `existingGroupDirs` and `sessionDirOf`. Add it to `makeLayout`, and to
   `knownLayouts` if its group directories can be recognised.
2. Write the same class in `ndm_resolve_io.py` (`_LAYOUTS`, `known_layouts`),
   in fiber-kit's `neuro_io` and in neurobox's `neurobox.io.databank`.
3. Add rows to `databank_vectors.tsv` (`group_dir`, `session_dir_of`, `locate`,
   `group_base`) and copy the table to fiber-kit and neurobox. Update the three
   `contract.yaml` hashes.

Programs do not change. Moving a session to another layout lists each group's
files in the old layout (`groupFiles`), asks the new layout where each one
goes, and moves it. [`ndm_databank migrate`](../commands/ndm_databank.md) does
this for any two layouts it knows.
