#!/usr/bin/env python3
"""
ndm_subrecord.py -- the record of what a strip subtracted from a recording:
<base>.sub.<group> (doc/ndmanager-plugins/formats/sub.md).

A strip (process_subtractspikes, the engine of ndm_stripdat) changes the samples
inside spike windows.  With --sub-record it also writes, per spike group, the
difference it made: for every sample it changed, the value before less the value
after, on the group's channels.  Then

    after  =  before - record            sample for sample, as integers

so the stripped recording can be made again from the one before it and the
record, and the one before it from the stripped recording and the record.

The file (little-endian; the layout and its rules are in formats/sub.md):

    header   64 B      'S' 'U' 'B' 0x01, headerBytes, group, nChannels,
                       recChannels, flags, recSamples, nRuns, nSamples
    channels nChannels x uint32   the recording's channel of each column
    body     nSamples x nChannels int16   the runs' values, one run after another
    index    nRuns x int64 start, then nRuns x int64 count

A run is `count` samples in a row from sample `start`.  The correction at a
sample is the SUM of the values of every run that holds it; runs are in order
of their start.  A writer makes runs that share no sample, except where a
difference does not fit in an int16: the rest goes into a further run over the
same samples.

As a module:

    w = Writer(path, group, channels, rec_channels, rec_samples)
    w.add_sparse(samples, before - after)      # stretch by stretch, in order
    w.close()                                  # the index, the header, the name

    rec = SubRecord(path)
    rec.subtract_from(buf, first_sample)       # buf: (n, rec_channels), in place
    rec.add_to(buf, first_sample)              # the other way
    rec.dense(a, b)                            # (b - a, nChannels) int32

As a program:

    ndm_subrecord.py info FILE [FILE ...]
    ndm_subrecord.py check -n nChannels BEFORE AFTER FILE [FILE ...]

`check` exits 0 when BEFORE less the records is AFTER in every value, 1 when it
is not or a file cannot be used.
"""
from __future__ import annotations

import argparse
import os
import struct
import sys

import numpy as np

__all__ = ["MAGIC", "VERSION", "HEADER_BYTES", "SubRecordError", "Writer", "SubRecord",
           "record_path", "check_files"]

MAGIC = b"SUB"
VERSION = 1
# magic, version, headerBytes, group, nChannels, recChannels, flags, recSamples, nRuns, nSamples, 16 B reserved
_HEADER = struct.Struct("<3sBIIIIIqqq16x")
HEADER_BYTES = _HEADER.size                      # 64
UNFINISHED = -1                                  # nRuns of a file whose writer has not closed it
VALUE_MIN, VALUE_MAX = -32768, 32767             # what an int16 holds
SIGNAL_EXTENSIONS = (".dat", ".fil")             # taken off a recording's name to name its records


class SubRecordError(ValueError):
    """A .sub file that cannot be used.  The message names the file and the reason."""


def record_path(output: str, resfile: str, group: int) -> str:
    """Where the record of `group` goes for a strip that writes the recording `output`:
    <output's name without .dat / .fil>.sub.<group>, in the directory of the group's .res
    (a group's files are in the group's directory: formats/databank.md)."""
    stem = os.path.basename(output)
    for ext in SIGNAL_EXTENSIONS:
        if stem.endswith(ext) and len(stem) > len(ext):
            stem = stem[:-len(ext)]
            break
    return os.path.join(os.path.dirname(resfile), f"{stem}.sub.{int(group)}")


def _runs_of(samples: np.ndarray):
    """(starts, counts) of the stretches of samples that follow one another; `samples` ascends strictly."""
    brk = np.flatnonzero(np.diff(samples) != 1) + 1
    first = np.concatenate(([0], brk))
    last = np.concatenate((brk, [samples.size]))
    return samples[first], (last - first).astype(np.int64)


def _check_channels(channels, rec_channels: int, what: str) -> np.ndarray:
    ch = np.asarray(channels, np.int64).ravel()
    if ch.size == 0:
        raise ValueError(f"{what}: no channels")
    if ch.min() < 0 or ch.max() >= rec_channels:
        raise ValueError(f"{what}: channel {int(ch.max() if ch.max() >= rec_channels else ch.min())} is outside "
                         f"the recording's {rec_channels} channels")
    if np.unique(ch).size != ch.size:
        seen = sorted({int(c) for c in ch if (ch == c).sum() > 1})
        raise ValueError(f"{what}: channel {seen[0]} is listed twice")
    return ch


class Writer:
    """
    One group's record, written as the strip goes.

    add_sparse() takes one stretch of the recording at a time, in order of time, and writes its values
    at once; the index is kept in memory.  close() writes the index, puts the counts into the header and
    gives the file its name.  Until then it is <path>.partial with nRuns -1, which no reader takes.
    """

    def __init__(self, path: str, group: int, channels, rec_channels: int, rec_samples: int):
        if rec_channels < 1 or rec_samples < 0:
            raise ValueError(f"{path}: a recording of {rec_channels} channels and {rec_samples} samples")
        if not 0 <= int(group) < 2 ** 32:
            raise ValueError(f"{path}: group {group}")
        self.path = path
        self.partial = path + ".partial"
        self.group = int(group)
        self.channels = _check_channels(channels, rec_channels, path)
        self.rec_channels = int(rec_channels)
        self.rec_samples = int(rec_samples)
        self.n_samples = 0          # samples held (the sum of the runs' counts)
        self.n_extra = 0            # runs added for differences an int16 does not hold
        self.max_abs = 0            # the largest difference, in size
        self._starts: list[np.ndarray] = []
        self._counts: list[np.ndarray] = []
        self._last: list[int] | None = None   # [start, count] of the newest run: the next stretch may go on
        self._fh = open(self.partial, "wb", buffering=0)   # noqa: SIM115 -- open until close() or abort()
        self._fh.write(self._header(UNFINISHED, 0))
        self._fh.write(self.channels.astype("<u4").tobytes())

    def _header(self, n_runs: int, n_samples: int) -> bytes:
        return _HEADER.pack(MAGIC, VERSION, HEADER_BYTES + 4 * self.channels.size, self.group,
                            self.channels.size, self.rec_channels, 0, self.rec_samples, n_runs, n_samples)

    def add_block(self, first_sample: int, delta) -> None:
        """delta[k] is the difference at sample first_sample + k (see add_sparse)."""
        delta = np.asarray(delta)
        self.add_sparse(int(first_sample) + np.arange(delta.shape[0], dtype=np.int64), delta)

    def add_sparse(self, samples, delta) -> None:
        """
        delta[k] is what was subtracted at sample samples[k] on the group's channels: the value before less
        the value after, as integers, one column per channel.  `samples` ascends strictly, and a call starts
        no earlier than the newest run does.  Samples with no difference on any channel are left out; samples
        that follow one another make one run, also across two calls.
        """
        samples = np.asarray(samples, np.int64).ravel()
        delta = np.asarray(delta)
        if delta.shape != (samples.size, self.channels.size):
            raise ValueError(f"{self.path}: {delta.shape} differences for {samples.size} samples of "
                             f"{self.channels.size} channels")
        if not np.issubdtype(delta.dtype, np.integer):
            raise TypeError(f"{self.path}: the differences are {delta.dtype}, not integers")
        if samples.size == 0:
            return
        if samples.size > 1 and np.diff(samples).min() < 1:
            raise ValueError(f"{self.path}: the samples do not ascend")
        if samples[0] < 0 or samples[-1] >= self.rec_samples:
            raise ValueError(f"{self.path}: sample {int(samples[-1] if samples[0] >= 0 else samples[0])} is outside "
                             f"the recording's {self.rec_samples} samples")
        keep = delta.any(axis=1)
        if not keep.any():
            return
        s = samples[keep]
        d = delta[keep].astype(np.int64)
        self.max_abs = max(self.max_abs, int(np.abs(d).max()))
        first = np.clip(d, VALUE_MIN, VALUE_MAX)
        starts, counts = _runs_of(s)
        if (first == d).all():
            self._append(starts, counts, first)
            return
        # A difference an int16 does not hold: what is left of it goes into further runs over the same
        # samples (a reader adds up every run that holds a sample).
        pieces = [(s, first)]
        rest = d - first
        while rest.any():
            k = rest.any(axis=1)
            layer = np.clip(rest[k], VALUE_MIN, VALUE_MAX)
            pieces.append((s[k], layer))
            rest[k] -= layer
        runs = []
        for order, (sp, vp) in enumerate(pieces):
            st, ct = _runs_of(sp)
            o = 0
            for a, c in zip(st.tolist(), ct.tolist()):
                runs.append((a, order, vp[o:o + c]))
                o += c
        runs.sort(key=lambda r: (r[0], r[1]))
        self.n_extra += len(runs) - starts.size
        self._append(np.array([r[0] for r in runs], np.int64), np.array([len(r[2]) for r in runs], np.int64),
                     np.concatenate([r[2] for r in runs]))

    def _append(self, starts: np.ndarray, counts: np.ndarray, values: np.ndarray) -> None:
        """Runs in order of start, with their values one run after another."""
        if self._last is not None and int(starts[0]) < self._last[0]:
            raise ValueError(f"{self.path}: a run from sample {int(starts[0])} after one from sample "
                             f"{self._last[0]}: the stretches are not in order of time")
        self._fh.write(np.ascontiguousarray(values, dtype="<i2").tobytes())
        self.n_samples += int(counts.sum())
        if self._last is not None and int(starts[0]) == self._last[0] + self._last[1]:
            self._last[1] += int(counts[0])          # the newest run goes on
            starts, counts = starts[1:], counts[1:]
        if starts.size:
            if self._last is not None:
                self._starts.append(np.array([self._last[0]], np.int64))
                self._counts.append(np.array([self._last[1]], np.int64))
            self._starts.append(starts[:-1].astype(np.int64))
            self._counts.append(counts[:-1].astype(np.int64))
            self._last = [int(starts[-1]), int(counts[-1])]

    def close(self) -> dict:
        """Write the index and the counts, and give the file its name.  Returns what it holds."""
        if self._last is not None:
            self._starts.append(np.array([self._last[0]], np.int64))
            self._counts.append(np.array([self._last[1]], np.int64))
            self._last = None
        starts = np.concatenate(self._starts) if self._starts else np.zeros(0, np.int64)
        counts = np.concatenate(self._counts) if self._counts else np.zeros(0, np.int64)
        self._fh.write(starts.astype("<i8").tobytes())
        self._fh.write(counts.astype("<i8").tobytes())
        self._fh.seek(0)
        self._fh.write(self._header(starts.size, self.n_samples))
        self._fh.flush()
        os.fsync(self._fh.fileno())
        self._fh.close()
        os.replace(self.partial, self.path)
        return dict(path=self.path, group=self.group, runs=int(starts.size), samples=self.n_samples,
                    extra_runs=self.n_extra, max_abs=self.max_abs, bytes=os.path.getsize(self.path))

    def abort(self) -> None:
        """Give the record up: the unfinished file is removed."""
        if not self._fh.closed:
            self._fh.close()
        if os.path.exists(self.partial):
            os.remove(self.partial)


class SubRecord:
    """One group's record, read: the index in memory, the values mapped from the file."""

    def __init__(self, path: str):
        self.path = path
        size = os.path.getsize(path)
        with open(path, "rb") as fh:
            head = fh.read(HEADER_BYTES)
            if len(head) < HEADER_BYTES:
                raise SubRecordError(f"{path}: {size} bytes, shorter than the {HEADER_BYTES}-byte header")
            (magic, version, header_bytes, self.group, n_ch, self.rec_channels, self.flags, self.rec_samples,
             n_runs, n_samples) = _HEADER.unpack(head)
            if magic != MAGIC:
                raise SubRecordError(f"{path}: not a .sub file (it starts with {head[:4]!r})")
            if version != VERSION:
                raise SubRecordError(f"{path}: version {version} of the .sub layout; this reader takes version "
                                     f"{VERSION}")
            if n_runs == UNFINISHED:
                raise SubRecordError(f"{path}: not finished (the strip that was writing it did not end)")
            if n_ch < 1 or header_bytes != HEADER_BYTES + 4 * n_ch or self.rec_channels < 1 \
                    or self.rec_samples < 0 or n_runs < 0 or n_samples < 0:
                raise SubRecordError(f"{path}: a header that cannot be ({n_ch} channels of {self.rec_channels}, "
                                     f"{n_runs} runs, {n_samples} samples, body at {header_bytes})")
            want = header_bytes + 2 * n_samples * n_ch + 16 * n_runs
            if size != want:
                raise SubRecordError(f"{path}: {size} bytes; its header says {want} "
                                     f"({n_runs} runs, {n_samples} samples of {n_ch} channels)")
            channels = np.frombuffer(fh.read(4 * n_ch), "<u4").astype(np.int64)
            fh.seek(header_bytes + 2 * n_samples * n_ch)
            index = np.frombuffer(fh.read(16 * n_runs), "<i8")
        try:
            self.channels = _check_channels(channels, self.rec_channels, path)
        except ValueError as exc:
            raise SubRecordError(str(exc)) from exc
        self.n_runs, self.n_samples = int(n_runs), int(n_samples)
        self.starts = index[:n_runs].astype(np.int64)
        self.counts = index[n_runs:].astype(np.int64)
        if n_runs:
            if self.counts.min() < 1:
                raise SubRecordError(f"{path}: a run of {int(self.counts.min())} samples")
            if n_runs > 1 and np.diff(self.starts).min() < 0:
                raise SubRecordError(f"{path}: the runs are not in order of their start")
            if self.starts[0] < 0 or (self.starts + self.counts).max() > self.rec_samples:
                raise SubRecordError(f"{path}: a run outside the recording's {self.rec_samples} samples")
        if int(self.counts.sum()) != n_samples:
            raise SubRecordError(f"{path}: the runs hold {int(self.counts.sum())} samples, the header says "
                                 f"{n_samples}")
        self.offsets = np.concatenate(([0], np.cumsum(self.counts)))    # the body row each run starts at
        self._endmax = np.maximum.accumulate(self.starts + self.counts) if n_runs else np.zeros(0, np.int64)
        self.values = (np.memmap(path, "<i2", "r", offset=header_bytes, shape=(self.n_samples, int(n_ch)))
                       if n_samples else np.zeros((0, int(n_ch)), "<i2"))

    def summary(self) -> str:
        ch = ",".join(str(int(c)) for c in self.channels)
        share = 100.0 * self.n_samples / self.rec_samples if self.rec_samples else 0.0
        return (f"group {self.group}, channels {ch}, {self.n_runs:,} runs, {self.n_samples:,} samples "
                f"({share:.2f} % of {self.rec_samples:,}), {os.path.getsize(self.path) / 1e6:.1f} MB")

    def _apply(self, buf: np.ndarray, first_sample: int, sign: int, columns: np.ndarray) -> int:
        """buf[t - first_sample, columns] += sign x the record, for the samples t that buf holds.  Returns
        how many samples of runs it took."""
        a, b = int(first_sample), int(first_sample) + buf.shape[0]
        i1 = int(np.searchsorted(self.starts, b, "left"))          # the runs that start before b ...
        i0 = int(np.searchsorted(self._endmax, a, "right"))        # ... from the first that ends after a
        if i0 >= i1:
            return 0
        s, c = self.starts[i0:i1], self.counts[i0:i1]
        lo, hi = np.maximum(s, a), np.minimum(s + c, b)
        keep = hi > lo
        if not keep.any():
            return 0
        s, lo, hi, off = s[keep], lo[keep], hi[keep], self.offsets[i0:i1][keep]
        n = hi - lo
        within = np.arange(int(n.sum())) - np.repeat(np.cumsum(n) - n, n)
        src = np.repeat(off + (lo - s), n) + within                # rows of the body
        dst = np.repeat(lo - a, n) + within                        # rows of buf
        vals = self.values[src]
        where = (dst[:, None], columns[None, :])
        if lo.size == 1 or (lo[1:] >= hi[:-1]).all():              # no two runs share a sample: plain indexing
            if sign > 0:
                buf[where] += vals
            else:
                buf[where] -= vals
        else:
            (np.add if sign > 0 else np.subtract).at(buf, where, vals)
        return int(n.sum())

    def _check_buf(self, buf: np.ndarray) -> None:
        if buf.ndim != 2 or buf.shape[1] != self.rec_channels:
            raise ValueError(f"{self.path}: made for {self.rec_channels} channels, not for an array of shape "
                             f"{buf.shape}")

    def subtract_from(self, buf: np.ndarray, first_sample: int) -> int:
        """
        Take the record out of `buf`, in place: buf holds the recording's samples from `first_sample`, all
        channels, one row per sample.  On the recording the strip was run on this gives the stripped one,
        value for value.  The arithmetic is buf's own: on another signal, where a result may leave the int16
        range, give it an int32 or a float array and clip afterwards.
        """
        self._check_buf(buf)
        return self._apply(buf, first_sample, -1, self.channels)

    def add_to(self, buf: np.ndarray, first_sample: int) -> int:
        """Put the record back into `buf` (see subtract_from): the stripped recording becomes the one before."""
        self._check_buf(buf)
        return self._apply(buf, first_sample, +1, self.channels)

    def dense(self, a: int, b: int) -> np.ndarray:
        """The correction on samples [a, b): (b - a, nChannels) int32, zero where no run is."""
        z = np.zeros((max(0, int(b) - int(a)), self.channels.size), np.int32)
        if z.shape[0]:
            self._apply(z, a, +1, np.arange(self.channels.size))
        return z


def check_files(before: str, after: str, records, rec_channels: int, chunk: int = 1 << 16):
    """
    Is `before` less the records `after`, in every value?  Returns (n_wrong, first): how many values of
    `after` are not the value of `before` less the records there, and the first of them as (sample, channel,
    expected, found), or None.  The records are SubRecord objects.
    """
    sizes = os.path.getsize(before), os.path.getsize(after)
    if sizes[0] != sizes[1] or sizes[0] % (2 * rec_channels):
        raise SubRecordError(f"{before} ({sizes[0]} bytes) and {after} ({sizes[1]} bytes) are not two recordings "
                             f"of {rec_channels} channels and one length")
    n = sizes[0] // (2 * rec_channels)
    for rec in records:
        if rec.rec_channels != rec_channels or rec.rec_samples != n:
            raise SubRecordError(f"{rec.path}: made for a recording of {rec.rec_channels} channels and "
                                 f"{rec.rec_samples} samples, not {rec_channels} and {n}")
    if n == 0:
        return 0, None
    x = np.memmap(before, "<i2", "r", shape=(n, rec_channels))
    y = np.memmap(after, "<i2", "r", shape=(n, rec_channels))
    wrong, first = 0, None
    for a in range(0, n, chunk):
        want = x[a:a + chunk].astype(np.int32)
        for rec in records:
            rec.subtract_from(want, a)
        diff = want != y[a:a + chunk]
        if diff.any():
            if first is None:
                r, c = np.argwhere(diff)[0]
                first = (a + int(r), int(c), int(want[r, c]), int(y[a + r, c]))
            wrong += int(diff.sum())
    return wrong, first


def main(argv=None) -> int:
    p = argparse.ArgumentParser(prog="ndm_subrecord.py",
                                description="The record of what a strip subtracted from a recording "
                                            "(<base>.sub.<group>; formats/sub.md).")
    sub = p.add_subparsers(dest="cmd", required=True)
    i = sub.add_parser("info", help="what each record holds")
    i.add_argument("files", nargs="+", metavar="FILE")
    c = sub.add_parser("check", help="is BEFORE less the records AFTER, in every value?")
    c.add_argument("-n", type=int, required=True, metavar="nChannels", help="channels of the recordings")
    c.add_argument("before", metavar="BEFORE", help="the recording the strip was run on")
    c.add_argument("after", metavar="AFTER", help="the recording the strip wrote")
    c.add_argument("files", nargs="+", metavar="FILE", help="the strip's records, one per group")
    args = p.parse_args(argv)
    try:
        records = [SubRecord(f) for f in args.files]
        if args.cmd == "info":
            for rec in records:
                print(f"{rec.path}: {rec.summary()}")
            return 0
        wrong, first = check_files(args.before, args.after, records, args.n)
    except (SubRecordError, OSError) as exc:
        print(f"ndm_subrecord.py: {exc}", file=sys.stderr)
        return 1
    runs = sum(r.n_runs for r in records)
    if wrong:
        t, ch, want, found = first
        print(f"ndm_subrecord.py: {wrong:,} value(s) of {args.after} are not {args.before} less the "
              f"{len(records)} record(s); the first is sample {t}, channel {ch}: {found}, not {want}")
        return 1
    print(f"ndm_subrecord.py: {args.after} is {args.before} less the {len(records)} record(s), in every value "
          f"({runs:,} runs)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
