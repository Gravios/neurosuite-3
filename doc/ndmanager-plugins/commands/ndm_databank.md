# `ndm_databank` — show a session's databank layout, or move it to another

## Synopsis

```bash
ndm_databank show SESSION
ndm_databank migrate SESSION [--to LAYOUT] [--dry-run]
ndm_databank sync SESSION [--dry-run]
```

`SESSION` is the session base (`<dir>/<session>`) or its `.yaml`.

**Input:** the session YAML and the session's files

**Output:**

- `show` prints the layout.
- `migrate` moves the files of every spike group and writes the `databank:`
  key into the YAML.
- `sync` moves the files of each spike group into the probe directory the YAML
  names for it now.

## Description

The session YAML names the directory structure of the session's files: its
[databank layout](../formats/databank.md).

```yaml
databank: {layout: units, version: 1}
```

| Layout | A spike group's files |
|---|---|
| `flat` (a session without the key) | in the session directory |
| `units` | in `units/probe_<PPPP>/spk_group_<GGGG>/`. `PPPP` is the group's `probeId` + 1 and `GGGG` is the spike group |

**`show`** prints the layout and version. For each spike group it prints the
group's directory and how many files are in it. The groups are the ones the
YAML lists, plus any group that has files.

**`migrate`** moves the files of every spike group into the directories of
`LAYOUT` (default `units`). Working copies and stages (`.clu.standard.2.fc_unmix`)
move with their group. Session-wide files (`.dat`, `.fil`, `.lfp`, `.yaml`,
`.nrs`, …) and other sessions' files stay where they are. Each group goes
under the probe its `spikeDetection.channelGroups` entry gives it (`probeId`),
or probe 0 when it has none.

**`sync`** (`units` only) moves each spike group's files into the directory the
YAML names for it now: run it after a group's `probeId` was added or changed.
A group directory it empties is removed. The same refusals as `migrate` apply,
and `--dry-run` lists the moves.

**While the pipeline runs.** `migrate` and `sync` refuse, and move nothing, when a run of
`ndm_start` holds the session (its lock `<session>.ndm.lock`, with an owner that is alive or on
another host): a step is reading or writing the files where they are. `--dry-run` says so and
still lists the moves. A lock left by a run that is gone does not refuse; a run paused at a gate
holds no lock. The Data management page of ndmanager shows the refusal.

**Probes.** `migrate` to `units` and `sync` refuse, and move nothing, when the
YAML does not read, or when the session has more than one probe (the YAML's
`probes:`, or `<session>.probe.<id>.probe` files beside it) and a spike group has
no `probeId`: such a group would be put under probe 0. The message
names each such group and, when the anatomical group with the same channels has
a `probeId`, that value. Add it to the spike group (`ndm_setupgroups` writes it)
and run the command again. A session with one probe needs no `probeId`.

Nothing moves in two cases:

- **A group has Klusters working copies** (`.pending`, `.saving`), which means
  the session is open in Klusters. Close it first.
- **A destination file exists already.**

In both cases the command lists every file in the way and exits 1.

If a move fails half-way, the files already moved are put back. The YAML is
written last, so the session is always in one layout or the other. A group
directory left empty by a move to `flat` is removed. `--dry-run` lists the
moves and changes nothing.

The key replaces the one the YAML has, whether written in flow or block form.
A YAML without a key gets it on one line after the `parameters` block. The
rest of the text is kept as it is.

A tool, not a pipeline step: it reads no `programs:` parameters. It exits 0 on
success, 1 on a refusal or failure, and 2 on a usage error.

## Parameters

None.

## See also

- [Databank layout](../formats/databank.md)
- [File naming](../formats/naming.md)
- [`ndm_xml2yaml`](ndm_xml2yaml.md): a converted session is `flat` when it
  already has group files, and `units` otherwise

---

*Part of the [ndmanager-plugins](../README.md) reference.*
