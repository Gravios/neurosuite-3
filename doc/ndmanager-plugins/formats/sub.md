# `.sub.N` — what a strip subtracted from a recording (binary)

A strip takes spikes out of a recording:
[`ndm_stripdat`](../commands/ndm_stripdat.md)'s engine,
`process_subtractspikes`, changes the samples inside spike windows. The `.sub`
file of a spike group is the record of that change. For every sample the
group's subtractions changed, it holds the value before less the value after,
on the group's channels:

```
after  =  before − record        sample for sample, as integers
```

So the stripped recording can be made again from the one before it and the
records, and the one before it from the stripped recording and the records.
Nothing else of the strip is needed for that: not the sort, not the waveforms,
not the fits.

It is written on request, by `process_subtractspikes --sub-record`.
`ndm_stripdat` has no parameter for it yet.

**Contents:** [Naming](#naming) · [Layout](#layout) ·
[What a run holds](#what-a-run-holds) ·
[What is exact](#what-is-exact) ·
[While it is written](#while-it-is-written) · [Size](#size) ·
[Reading and checking](#reading-and-checking)

## Naming

One file per spike group and per strip, named for the recording the strip
wrote:

```
<base>.sub.<group>          rat01-es1.sub.6
```

`<base>` is the output's name without `.dat` / `.fil`: `rat01-es1.sub.6` is
what the strip that wrote `rat01-es1.dat` took out on group 6's channels. There
is no method and no stage in the name. A strip is one step of the
[lineage](../commands/ndm_lineage.md), whatever sort its spikes came from.

It is a file of the group, so it is in the group's directory
([databank layout](databank.md)): the engine writes it beside the group's
`.res`.

**Writers / readers.** `ndm_subrecord.py`, installed beside the `ndm_*`
scripts: `Writer`, `SubRecord`, `check_files`, `record_path`.
`process_subtractspikes --sub-record` writes with it.

## Layout

Little-endian:

```
Header (64 B)
  magic        4 B    'S' 'U' 'B' 0x01
  headerBytes  u32    64 + 4 × nChannels: where the body starts
  group        u32    1-based spike group
  nChannels    u32    channels of the group: values per sample
  recChannels  u32    channels of the recording
  flags        u32    reserved (0)
  recSamples   i64    samples of the recording
  nRuns        i64    runs; -1 while the writer has not closed the file
  nSamples     i64    samples held: the sum of the runs' counts
  reserved     16 B   0
Channels
  nChannels × u32     the recording's channel (0-based) of each column;
                      each channel once
Body
  nSamples × nChannels int16: the runs' values, one run after another;
  within a run sample-major, channel-fastest (the .spk record layout)
Index
  nRuns × int64       start: the first sample of each run (0-based, like a
                      .res time)
  nRuns × int64       count: the samples of each run, 1 or more
```

The file is `headerBytes + 2 × nSamples × nChannels + 16 × nRuns` bytes. The
values come before the index because the writer does not know the runs until
it has gone through the recording.

## What a run holds

A run is `count` samples in a row from sample `start`, with one value per
sample and channel of the group. The correction at a sample is the **sum** of
the values of every run that holds it. A sample in no run was not changed.

- Runs are in order of their start.
- The writer makes runs that share no sample, each as long as it can be.
  Samples that follow one another and differ on some channel of the group are
  one run. A sample with no difference on any channel of the group is in none.
  So the record does not depend on the size of the pieces the writer was given
  the recording in: a strip's chunk length does not show in it.
- One exception: a difference an `int16` does not hold. Both recordings are
  `int16`, so a difference can be as large as 65,535. The run holds the part
  that fits (−32,768 to 32,767) and a further run over the same samples holds
  the rest. This happens when a fit subtracts more than the rail, for example
  on a flat-topped artifact that the sort put into a unit.

Several records apply to one recording the same way: they add up. When two
groups list one channel, both records hold that channel. Each holds its own
group's part, in the order the engine took the groups, and the parts add up to
what left the channel.

## What is exact

`after = before − record` holds for the two files the record was made from.
The engine checks it for every chunk before it writes the chunk, and stops if
it does not hold. What it writes to the recording is the same with and without
the record.

The record is the difference of two `int16` files, not the fitted waveform.
Where the fit's value was rounded, or the result was clipped at the rail, the
record holds what the file lost.

On another signal the record is a correction, not an identity. Subtracted
there, a value can leave the `int16` range: a reader that does this works in a
wider type and clips.

## While it is written

A record is `<name>.partial` while its writer is open, with `nRuns` −1 in its
header. The values are written as the writer gets them. When the writer is
closed, the index is written, the header gets its counts and the file gets its
name. A writer that gives up removes the unfinished file.

In a strip, the values of a chunk are written before the chunk of the
recording is. When the strip has ended, the records get their names, and only
then does the recording get its own (`--in-place`): a recording under its name
has its records. A strip that fails removes its unfinished records, and when
one record cannot be finished, none of that strip's records is left. A strip
that is killed leaves the `.partial` files; the next strip that writes those
records writes over them.

The engine refuses `--sub-record` before it reads anything when the samples
are not 16-bit, when a group lists a channel twice, or when two groups would
write one file.

## Size

2 × `nChannels` bytes per sample held, and 16 bytes per run: about the size of
the [`.spk`](spk.md) rows that were taken out. Windows that overlap are held
once.

For a strip of every spike of a group with 1,354,419 spikes, 48-sample windows
and 8 channels (session 0312, group 6), the windows cover 64.3 million samples
in 1.28 million runs: 1.05 GB, where the `.spk` of those rows is 1.04 GB. This
is computed from the spike times; no strip of that session has written a
record yet.

## Reading and checking

```bash
ndm_subrecord.py info  rat01-es1.sub.6
ndm_subrecord.py check -n 96 rat01-e.dat rat01-es1.dat rat01-es1.sub.*
```

`info` prints each record's group, channels, runs and samples. `check` exits 0
when the first recording less the records is the second in every value, and 1
when it is not; it then names the first value that differs. It needs both
recordings, so it cannot be run after a strip in place.

In Python:

```python
import ndm_subrecord

rec = ndm_subrecord.SubRecord("rat01-es1.sub.6")
rec.subtract_from(buf, first_sample)    # buf: (n, recChannels), changed in place
rec.add_to(buf, first_sample)           # the other way
rec.dense(a, b)                         # (b - a, nChannels) int32
```

In C++, `neurosuite/core/subrecord.hpp` reads the same files (`open`,
`subtractFrom`). [`openSignal`](dat.md#without-a-fil) uses it to filter a recording
less its records while it is read.

Both `SubRecord`s refuse a file with another magic or version, a size that is not
what its header says, `nRuns` −1, runs that are not in order of start, an empty
run, a run beyond `recSamples`, counts that do not add up to `nSamples`, and a
channel at or beyond `recChannels` or listed twice.

## See also

- [`.dat` / `.fil`](dat.md) — the recordings a strip reads and writes.
- [`ndm_stripdat`](../commands/ndm_stripdat.md) — the step, and what its
  subtraction modes take out.
- [`ndm_lineage`](../commands/ndm_lineage.md) — the signal bases.

---

*Part of the [ndmanager-plugins](../README.md) file-format reference.*
