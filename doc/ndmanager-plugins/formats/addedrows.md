# `.addrows.N.<stage>` and `<type>add` deltas: a stage that keeps only the rows it added (binary)

Most stages are another labeling of the group's rows: their `.clu` carries the
stage tag, and they read the group's `.res`, `.spk` and `.fet`. A stage made by
Klusters' **Add Residual Spikes as Clusters** also *adds* rows. Until 2026-11-30
such a stage held a full copy of every `.res`, `.spk` and `.fet`: the group's
rows again, with the added rows among them. Each save of the stage wrote those
copies again, and each stage made from it copied them once more.

Such a stage now keeps **only the rows it added**. The group's rows stay in the
group's files, and two kinds of file describe the added rows:

| File | Holds |
|---|---|
| `<base>.addrows.<group>.<stage>` | the index: how many group rows there are, and where each added row sits among the stage's rows |
| `<base>.<type>add[.<method>].<group>.<stage>` | per group `.res` / `.spk` / `.fet`, the delta: the added rows of that file, in stage order |

For example, stage `rs` of group 1 of `rat01`, with the `standard` and `stderiv` spaces:

```
rat01.addrows.1.rs
rat01.resadd.standard.1.rs        rat01.res.standard.1        (the group's)
rat01.spkadd.standard.1.rs        rat01.spk.standard.1
rat01.fetadd.standard.1.rs        rat01.fet.standard.1
rat01.fetadd.stderiv.1.rs         rat01.fet.stderiv.1
rat01.clu.standard.1.rs           (the stage's own, as before)
rat01.spkx.standard.1.rs          (the stage's own, as before)
```

The `.clu` / `.clc` / `.clp`, the [`.spkx`](spkx.md) and the [`.eap`](eap.md)
stay the stage's own full files: they label or describe *every* row of the
stage, not the group's rows.

## The stage's rows

The stage has `nShared + nAdded` rows. Row `positions[k]` is the `k`-th added
row: record `k` of each delta. Every other row is the next group row in order:
the group's rows keep their order, and the added rows sit among them.

```
stage row:     0    1    2    3    4    5    6
               S0   A0   S1   S2   A1   A2   S3        positions = {1, 4, 5}
```

A reader **merges**: it reads the group file and the delta together, in stage
order. A writer **splits** the stage's rows back: the added rows go to the delta
and the other rows to the group file. Each half is written only when one of its
rows changed.

## Layout

**Index** (`.addrows`), little-endian:

| Bytes | Type | Field |
|---|---|---|
| 0–3 | char[4] | magic `NSAR` |
| 4–7 | uint32 | version, `1` |
| 8–15 | int64 | `nShared`: the group's row count |
| 16–23 | int64 | `nAdded` |
| 24– | int64 × `nAdded` | `positions`: the stage rows of the added rows, strictly ascending, each `< nShared + nAdded` |

**Delta** (`resadd`, `spkadd`, `fetadd`): the group file's header, then `nAdded`
records of the group file's record size. A `.fet` header is its 4-byte `int32`
feature count; a `.res` or `.spk` has no header. The record size is
`(size of the group file − header) / nShared`. A delta is only valid beside a
group file of exactly `nShared` records with the same header.

The merged file Klusters builds while the stage is open is
`<group file>.<stage>.merged`. It is removed when Klusters closes the stage.

## Klusters

- **Open.** Klusters builds the merged `.res`, the `.fet` of each space and the
  `.spk` it shows. The `.spk` of another space is built when that space is first
  shown. When the index's `nShared` is not the group's row count, the index is
  not used, and the stage does not open (its `.clu` has more rows than the
  group's files).
- **Save.** Each changed file is split. A realign or nudge of an *added* row
  rewrites the delta only. A change to a *group* row is written to the group's
  file, as a save of any stage that shares it would be. Every stage that shares
  the group's files then sees it. A save that moves no row (a cluster edit)
  rewrites neither.
- **Another name for such a stage:** File > Save As Stage copies the index and the deltas to
  the new stage name with the stage's other files, saves, and lets the two stages exchange
  names, so the new stage has the rows and the old one is as it was.
- **Refused in such a stage:** Save As File (the new name would have no added rows),
  Sort Spikes by Time (a reorder would move the group's rows under every other
  stage; the added rows are put in time order when they are added), and building
  a super-sampled space.
- **Template Pursuit** (Klusters) adds its rows in such a working stage too, but its Save
  *merges* every delta into the group file it adds to: the group's `.res`, `.spk` and `.fet` then
  hold the added rows, the open stage's `.clu` is the working stage's, every other stage's `.clu`
  and `.clc` get the rows as `1` and its `.eap` as no class, and no index or delta is left. The
  group's files are copied to `klusters-backup/` first.
- **Add Residual Spikes** writes a stage that keeps only its added rows when the
  open stage does too, when it has no rows of its own, or when it is a full copy
  whose group rows are the group's files' rows. It finds the added rows from the
  open stage's `.spkx`, or else by time (a tie resolved by the `.spk` record).
  Otherwise it writes a full copy, and its summary says why.

## Full-copy stages

A stage written before 2026-11-30 (or one Add Residual Spikes could not keep
beside the group's files) still holds `<group file>.<stage>` full copies.
Klusters reads them as before. [`process_compactstage`](../commands/process_compactstage.md)
converts one:

```bash
process_compactstage --session rat01 --group 1 --stage rs
```

When both are present, the index wins: a stage with an index reads the
deltas and ignores any full copy beside them.

## Writers / readers

`neurosuite::addedrows` in `libneurosuite-core`
(`neurosuite/core/addedrows.hpp`): `readIndex` / `writeIndex`, `merge`, `split`,
`alignByTimes`, `resolveTies`, `sharedRowsDiffering`, `extractDelta`. The
`addrows`, `resadd`, `spkadd` and `fetadd` names are not custody types: the
custody type list is closed and shared with fiber-kit's conformance vectors. The
files are resolved beside the group's files, never by `custody::resolve`.

fiber-kit's `fiber-pursue` (0.162.0: the spikes the detector missed, added to a sort by
each cluster's median waveform) and `fiber-partner-rows` (0.200.0: the second spikes of the
collision rows that stand apart from their row) write such a stage. Since 0.200.0 `fiber-partner-rows`,
`fiber-cells`, `fiber-divide`, `fiber-sift` and `fiber-collide` read one and pass its rows on to the stage
they write; the other fiber-kit stages read the group's own rows only. Its
dedup, which drops rows of the group, sets aside a stage's `.clu` whose row count no longer matches (as it did a full
copy). The index and deltas are left behind. Their `nShared` is no longer the
group's row count, so nothing reads them.

[`ndm_stripdat`](../commands/ndm_stripdat.md) does not read such a stage: it
subtracts the group's rows, and the stage's `.clu` labels more rows than the
group has. Given one, it stops and names the stage and its index. Strip with the
stage it was made from.

## Reference file

`golden.addrows.1.rs` (an index of three added rows among six), written by the C++ writer and read back field by field in
`core_test_golden_formats`; neurobox reads it too, and `contract.yaml` records its
hash (fiber-kit carries a copy, and its `test_pursue.py` writes the same bytes).
