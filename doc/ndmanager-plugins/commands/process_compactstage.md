# `process_compactstage` — make a full-copy stage keep only the rows it added

## Synopsis

```bash
process_compactstage --session S --group G --stage T [--push-shared 0|1] [--dry-run 0|1]
```

**Input:** the stage's full copies `S.res.<method>.G.T`, `S.spk.<method>.G.T`,
`S.fet.<method>.G.T`, the group's files beside them, and the stage's `.spkx`
when there is one

**Output:** the index `S.addrows.G.T` and a delta `S.<type>add.<method>.G.T`
per full copy ([added rows](../formats/addedrows.md)); the full copies are
removed

## Description

A stage made by Klusters' *Add Residual Spikes as Clusters* before 2026-11-30
holds a full copy of each `.res`, `.spk` and `.fet`: the group's rows again,
with the rows it added among them. This program converts such a stage to the
current layout, where only the added rows are kept.

**The added rows.** These are the rows the stage's [`.spkx`](../formats/spkx.md)
names, since Add Residual Spikes records every row it adds there. Without a
`.spkx`, they are the rows the stage's `.res` holds beyond the group's, matched
by time. Where an added row has the same time as a group row (a residual at its
collision row's time), the `.spk` record decides which of the two is the
group's row.

**The group's rows must be the group's.** For each full copy, the stage's
other rows are compared with the group file. If any differs (a realign or
nudge made in the stage alone), nothing is written and the program exits 2. With
`--push-shared 1`, the stage's rows are written into the group's files instead.
This is what Klusters does when it saves a change to a group row from a stage
that keeps only its added rows, and every stage that shares those files then
sees the change.

A full copy with no group file of its rows beside it (a feature space only the
stage has) is kept as it is. Klusters reads it as before.

**Order of writing.** Every new file is written beside its target first, then
moved into place: the group files (with `--push-shared 1`), then the deltas,
then the index. The full copies are removed last. Klusters reads the full copies
while there is no index, so an interrupted run leaves a stage that still opens
as it did.

The `.clu`, `.clc`, `.clp`, `.spkx` and `.eap` of the stage are not touched.

Exit status: 0 when compacted, or when there is nothing to do (no full copy, or
already compact); 1 on an error, with nothing written; 2 when refused (group rows
differ without `--push-shared 1`, or the added rows cannot be found).

## Options

| Option | Default | Meaning |
|---|---|---|
| `--session S` | required | Session base, with its directory |
| `--group G` | required | 1-based spike group |
| `--stage T` | required | The stage tag (`rs`, `rs_rs`, …) |
| `--push-shared 0\|1` | `0` | Write group rows that differ in the stage into the group's files |
| `--dry-run 0\|1` | `0` | Report the added rows, the files and the bytes saved; write nothing |

Example, for every stage Add Residual Spikes made in group 3:

```bash
for t in $(ls rat01.clu.*.3.* | sed 's/.*\.3\.//' | sort -u); do
    process_compactstage --session rat01 --group 3 --stage "$t" --dry-run 1
done
```
