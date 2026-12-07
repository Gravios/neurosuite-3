#!/usr/bin/env python3
"""
process_applydrift.py
=====================
Convert a SESSION.drift file into per-group adaptive chunk boundary files
(SESSION.chunks.N) for KlustaKwik.

Workflow
--------
1.  Read the drift timeseries for the *source* spike group from SESSION.drift.
2.  Walk the timeseries and split it into chunks such that the cumulative probe
    displacement within each chunk does not exceed ``--thresh-um`` µm.
    Windows where drift is slow → large chunks; windows with fast drift → small
    chunks.  Chunk boundaries always align to drift-window edges.
3.  Write SESSION.chunks.G (one file per target group) containing the boundary
    times in seconds.  KlustaKwik reads this via ``-ChunkFile SESSION.chunks.G``
    and uses the boundaries in place of its uniform ``-ChunkMinutes`` grid.

Adaptive boundary algorithm
-----------------------------
The drift file has W windows of width ``window_sec``.  Let d[w] be the
cumulative drift in µm relative to the reference window.

We scan forward and cut a new chunk boundary whenever the range of d[] values
seen since the last cut exceeds ``thresh_um``.  This produces tight chunks
during fast-drift episodes and large chunks during stable periods, keeping
intra-chunk positional variance below the threshold.

    boundary at t=0 always.
    for w = 1..W:
        if max(d[last_cut..w]) - min(d[last_cut..w]) >= thresh_um:
            emit boundary at t_start[w]
            last_cut = w
    boundary at t=end always.

Output format  (SESSION.chunks.G)
----------------------------------
Lines starting with ``#`` are comments and ignored by KlustaKwik.
All other lines are boundary times in seconds (float), one per line,
in ascending order.  The first boundary is always 0.0 and the last is
the end of the recording.

Usage
-----
    python3 process_applydrift.py \\
        --session          session_base \\
        --drift-file       session.drift \\
        --source-group     2 \\
        --target-groups    1 3 4 \\
        --sampling-rate    32552.0 \\
        --thresh-um        5.0 \\
        --min-chunk-sec    30.0

Dependencies:  python3 >= 3.10,  pyyaml
Copyright (C) 2025 neurosuite-3 contributors
SPDX-License-Identifier: GPL-3.0-or-later
"""

from __future__ import annotations
import argparse
import os
import sys
import yaml

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ndm_resolve_io  # noqa: E402  (the databank layout: which directory a group's files are in)
from pathlib import Path
from typing import Optional


# ─────────────────────────────────────────────────────────────────────────────
# CLI
# ─────────────────────────────────────────────────────────────────────────────

def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(
        description="Compute adaptive KlustaKwik chunk boundaries from a drift file."
    )
    p.add_argument("--session",        required=True,
                   help="Session base name (used to construct output filenames).")
    p.add_argument("--drift-file",     required=True,
                   help="Path to SESSION.drift YAML produced by ndm_estimatedrift.")
    p.add_argument("--source-group",   type=int, required=True,
                   help="1-based spike group whose drift timeseries to use.")
    p.add_argument("--target-groups",  type=int, nargs="+", default=[],
                   help="1-based spike groups to write .chunks files for. "
                        "When empty, writes for the source group only.")
    p.add_argument("--thresh-um",      type=float, default=5.0,
                   help="Max cumulative drift (µm) allowed within one chunk. "
                        "Smaller values give tighter, more chunks. (default: 5.0)")
    p.add_argument("--min-chunk-sec",  type=float, default=30.0,
                   help="Minimum chunk duration in seconds regardless of drift. "
                        "Prevents pathologically tiny chunks. (default: 30.0)")
    p.add_argument("--sampling-rate",  type=float, default=0.0,
                   help="Acquisition sampling rate (Hz). Used only for the "
                        "header comment in the output file.")
    p.add_argument("--shank-specific", action="store_true",
                   help="Force use of the requested source group's per-shank "
                        "drift trace, ignoring any probe-level averaged trace "
                        "(probes[i].drift) that may be present in the .drift "
                        "file.  Default is to prefer the probe-level average "
                        "when available — it pools across shanks for a less "
                        "noisy estimate.  Pass this flag for diagnostics or "
                        "when you specifically need the per-shank result.")
    return p.parse_args()


# ─────────────────────────────────────────────────────────────────────────────
# Drift file reader
# ─────────────────────────────────────────────────────────────────────────────

def load_drift(drift_path: str) -> dict:
    with open(drift_path) as f:
        return yaml.safe_load(f)


def find_shank_for_group(doc: dict, source_group: int) -> Optional[dict]:
    """Return the shank sub-dict that contains data for *source_group*."""
    for probe in doc.get("drift", {}).get("probes", []):
        for shank in probe.get("shanks", []):
            if shank.get("spikeGroup") == source_group:
                return shank
    return None


def is_tombstoned(shank: dict) -> bool:
    """A shank is tombstoned when ndm_estimatedrift recorded an explicit
    skipReason for it — usually because the .clu had only noise / artefact
    clusters or too few qualified units to estimate drift.  Tombstoned
    shanks have empty `windows`, so chunking against them produces a
    degenerate single-chunk file.  Treated as "not usable as a source".
    """
    return bool(shank.get("skipReason"))


def find_probe_for_group(doc: dict, source_group: int) -> Optional[dict]:
    """Return the probe sub-dict that hosts *source_group*."""
    for probe in doc.get("drift", {}).get("probes", []):
        for shank in probe.get("shanks", []):
            if shank.get("spikeGroup") == source_group:
                return probe
    return None


def choose_fallback_source(doc: dict, requested: int) -> Optional[dict]:
    """Pick the best replacement when *requested* is missing or tombstoned.

    Priority order:
      1. Sibling shank on the same probe with non-tombstoned windows,
         preferring the closest shankIndex to the requested group.  This
         is the typical multi-shank-probe case: shank 1 was triaged to
         noise, but shank 2 has 80 good units and represents the same
         probe motion.
      2. Any non-tombstoned shank anywhere in the file (cross-probe
         fallback).  Less reliable — a different probe may have moved
         differently — but better than failing outright.

    Returns the shank dict (with windows) or None if no usable shank
    exists in the entire .drift file (the user's whole session was
    triaged to noise; no recovery possible).
    """
    requested_probe = find_probe_for_group(doc, requested)

    def _shank_score(shank: dict, probe: dict) -> tuple:
        # Lower is better.  Same-probe wins first; within-probe, closeness
        # to the requested shankIndex breaks ties.
        same_probe = (probe is requested_probe)
        # When the requested shank exists in the file (tombstoned), we
        # know its shankIndex.  When it's truly absent, fall back to
        # group-1's index = 0 as the ordering anchor.
        req_shk = 0
        for s in (requested_probe or {}).get("shanks", []):
            if s.get("spikeGroup") == requested:
                req_shk = int(s.get("shankIndex", 0))
                break
        return (
            0 if same_probe else 1,
            abs(int(shank.get("shankIndex", 0)) - req_shk),
            int(shank.get("spikeGroup", 1 << 30)),  # tie-break by group id
        )

    candidates: list[tuple[tuple, dict]] = []
    for probe in doc.get("drift", {}).get("probes", []):
        for shank in probe.get("shanks", []):
            if is_tombstoned(shank):
                continue
            if not shank.get("windows"):
                continue  # empty windows — same effective state as tombstoned
            candidates.append((_shank_score(shank, probe), shank))

    if not candidates:
        return None
    candidates.sort(key=lambda x: x[0])
    return candidates[0][1]


def extract_windows(shank: dict) -> list[dict]:
    """Return the list of window dicts from a shank entry."""
    return shank.get("windows", [])


# ─────────────────────────────────────────────────────────────────────────────
# Adaptive boundary computation
# ─────────────────────────────────────────────────────────────────────────────

def compute_chunk_boundaries(
    windows: list[dict],
    thresh_um: float,
    min_chunk_sec: float,
) -> list[float]:
    """Return a sorted list of chunk boundary times in seconds.

    Always starts at 0.0.  Always ends at the last window's t_end.
    Cuts a new boundary whenever the cumulative drift range since the
    previous cut reaches *thresh_um* — but never sooner than *min_chunk_sec*
    after the previous boundary.

    If the drift file has no usable windows (e.g. no units were tracked),
    falls back to a single chunk covering the full session.
    """
    if not windows:
        return [0.0]

    # Extract drift values; use None for windows with missing estimates.
    drift_vals: list[Optional[float]] = [w.get("drift_um") for w in windows]
    t_starts:   list[float]           = [float(w.get("t_start", 0.0)) for w in windows]
    t_ends:     list[float]           = [float(w.get("t_end",   0.0)) for w in windows]
    session_end = t_ends[-1]

    boundaries: list[float] = [0.0]
    last_cut_sec = 0.0
    # Track the running range of drift values since the last cut.
    window_drift_min: float =  1e9
    window_drift_max: float = -1e9

    for w, (d, t0, t1) in enumerate(zip(drift_vals, t_starts, t_ends)):
        if d is None:
            # Gap in drift estimate — treat as zero displacement for this window.
            d = 0.0

        window_drift_min = min(window_drift_min, d)
        window_drift_max = max(window_drift_max, d)
        range_um = window_drift_max - window_drift_min

        chunk_dur_so_far = t1 - last_cut_sec

        # Cut if: drift range >= threshold AND we have met the minimum duration.
        if range_um >= thresh_um and chunk_dur_so_far >= min_chunk_sec:
            boundaries.append(t0)
            last_cut_sec      = t0
            window_drift_min  = d
            window_drift_max  = d

    # Always close at the session end.
    if boundaries[-1] < session_end:
        boundaries.append(session_end)

    return boundaries


# ─────────────────────────────────────────────────────────────────────────────
# Output writer
# ─────────────────────────────────────────────────────────────────────────────

def write_chunks_file(
    path: str,
    boundaries: list[float],
    session: str,
    group: int,
    source_group: int,
    drift_file: str,
    thresh_um: float,
    sampling_rate: float,
) -> None:
    n_chunks = max(1, len(boundaries) - 1)
    with open(path, "w") as f:
        f.write(f"# KlustaKwik adaptive chunk boundaries\n")
        f.write(f"# session:      {session}\n")
        f.write(f"# group:        {group}\n")
        f.write(f"# source_group: {source_group}  (drift reference shank)\n")
        f.write(f"# drift_file:   {drift_file}\n")
        f.write(f"# thresh_um:    {thresh_um}\n")
        f.write(f"# n_chunks:     {n_chunks}\n")
        if sampling_rate > 0:
            f.write(f"# sampling_rate: {sampling_rate}\n")
        f.write(f"#\n")
        f.write(f"# Pass to KlustaKwik via:  -ChunkFile {path}\n")
        f.write(f"# (overrides -ChunkMinutes for this group)\n")
        f.write(f"#\n")
        for t in boundaries:
            f.write(f"{t:.6f}\n")


# ─────────────────────────────────────────────────────────────────────────────
# Main
# ─────────────────────────────────────────────────────────────────────────────

def main() -> int:
    args = parse_args()

    # Load drift file.
    if not Path(args.drift_file).exists():
        print(f"[error] drift file not found: {args.drift_file}", file=sys.stderr)
        return 1

    doc = load_drift(args.drift_file)
    shank = find_shank_for_group(doc, args.source_group)

    # Fallback path: the requested source group is either entirely absent
    # from the drift file (ndm_estimatedrift never processed it — old .drift
    # files predating the tombstone convention) or is tombstoned (skipReason
    # set — usually because the .clu had only noise / artefact clusters,
    # which happens routinely on probes where a few shanks were triaged
    # down).  In either case we look for a usable sibling shank on the same
    # probe before giving up.  This matches operator intent: "I want chunks
    # for group N; find me drift data from somewhere reasonable on the same
    # probe."
    fallback_used: Optional[int] = None
    requested_tombstoned = (shank is None or is_tombstoned(shank))
    if requested_tombstoned:
        why = ("not present in .drift" if shank is None
               else f"skipped by ndm_estimatedrift "
                    f"({shank.get('skipReason', 'unknown reason')})")
        skip_detail = (shank.get("skipDetail")
                       if shank is not None else None)

        # Look for the probe-level averaged trace before falling back to
        # a sibling shank — when present, it's the better source for
        # exactly this case (the requested shank had nothing usable, but
        # other shanks on the same probe did, and ndm_estimatedrift
        # already pooled them).  Probe-average lookup happens later in
        # the main flow; here we only need to know whether to emit
        # the sibling-fallback message vs. defer to probe-average.
        probe_obj = find_probe_for_group(doc, args.source_group)
        probe_has_average = bool(
            (probe_obj or {}).get("drift", {}).get("windows"))

        if probe_has_average and not args.shank_specific:
            # Probe-average path will pick this up in the main flow;
            # don't print a sibling-fallback message that wouldn't reflect
            # what's actually used.  Set 'shank' to any non-tombstoned
            # sibling so the windows attribute lookup later doesn't
            # NPE — but the per-shank windows themselves get overridden
            # by the probe average.
            replacement = choose_fallback_source(doc, args.source_group)
            if replacement is not None:
                fallback_used = int(replacement.get("spikeGroup", -1))
                shank = replacement
            print(
                f"[info] source group {args.source_group}: {why}; "
                f"using probe-level averaged drift "
                f"(see 'Source:' line below for sources)",
                file=sys.stderr,
            )
            if skip_detail:
                print(f"[info]   detail: {skip_detail}", file=sys.stderr)
        else:
            print(
                f"[info] source group {args.source_group}: {why}; "
                f"looking for a sibling shank on the same probe to use instead",
                file=sys.stderr,
            )
            if skip_detail:
                print(f"[info]   detail: {skip_detail}", file=sys.stderr)

            replacement = choose_fallback_source(doc, args.source_group)
            if replacement is None:
                print(
                    f"[error] no usable source shank in {args.drift_file}.\n"
                    f"        Every shank is either absent or tombstoned.\n"
                    f"        Re-run ndm_estimatedrift after curating at least\n"
                    f"        one shank's .clu beyond noise/artefact clusters.",
                    file=sys.stderr,
                )
                return 1
            fallback_used = int(replacement.get("spikeGroup", -1))
            same_probe = (find_probe_for_group(doc, args.source_group)
                          is find_probe_for_group(doc, fallback_used))
            probe_note = ('same probe' if same_probe
                          else 'different probe — less reliable, but better than nothing')
            print(
                f"[info]   falling back to group {fallback_used} "
                f"({probe_note}); "
                f"output files will still be named "
                f"{args.session}.chunks.{args.source_group} etc.",
                file=sys.stderr,
            )
            shank = replacement

    # ── Source selection: probe-level average vs per-shank ─────────────────
    #
    # When ndm_estimatedrift writes a probe-level averaged drift trace
    # (probes[i].drift), prefer it: it pools per-shank estimates across
    # all healthy shanks on the probe and is therefore less noisy than
    # any single shank's trace.  The user can opt out with --shank-specific
    # to force the requested source group's per-shank windows (useful for
    # diagnostics or when individual shank drift differs from probe-mean
    # in a way the operator cares about).  Old .drift files without the
    # probe-level field fall through unchanged.
    probe_avg_used = False
    probe = find_probe_for_group(doc, args.source_group)
    if probe is None and fallback_used is not None:
        # When the requested group was missing entirely, find_probe_for_group
        # against the requested id won't resolve.  Anchor on the fallback
        # group instead so we still pick up its probe's average.
        probe = find_probe_for_group(doc, fallback_used)

    probe_avg = (probe or {}).get("drift") if not args.shank_specific else None
    if probe_avg and probe_avg.get("windows"):
        windows = probe_avg["windows"]
        probe_avg_used = True
    else:
        windows = extract_windows(shank)

    if not windows:
        print(
            f"[warn] no drift windows found for group {args.source_group} "
            f"in {args.drift_file} — writing single-chunk boundary file.",
            file=sys.stderr,
        )

    # Pull window_sec from the file header if available.
    window_sec = float(doc.get("drift", {}).get("windowSec", 60.0))
    if probe_avg_used:
        src_groups = probe_avg.get("sourceGroups", [])
        weights    = probe_avg.get("sourceWeights", [])
        src_label  = (f"probe-level averaged drift "
                      f"(across groups {src_groups}, weights {weights})")
    elif fallback_used is not None:
        src_label = f"group {args.source_group} (via fallback to group {fallback_used})"
    else:
        src_label = f"group {args.source_group}"
    print(
        f"  Source: {src_label}: {len(windows)} drift windows "
        f"({window_sec}s each)",
        file=sys.stderr,
    )

    # Compute boundaries once — they are probe-level, same for all siblings.
    boundaries = compute_chunk_boundaries(
        windows,
        thresh_um     = args.thresh_um,
        min_chunk_sec = args.min_chunk_sec,
    )
    n_chunks = max(1, len(boundaries) - 1)
    print(
        f"  Adaptive boundaries: {len(boundaries)} cuts → {n_chunks} chunks "
        f"(thresh={args.thresh_um} µm, min={args.min_chunk_sec}s)",
        file=sys.stderr,
    )

    # Ergonomic interpretation: when adaptive chunking produces a single
    # chunk, the probe didn't drift enough to warrant chunked CEM at the
    # given threshold.  Surface this clearly so the operator isn't left
    # wondering why their .chunks.<g> files all have just two lines.
    if n_chunks <= 1 and windows:
        valid_drifts = [w["drift_um"] for w in windows
                        if w.get("drift_um") is not None]
        if valid_drifts:
            drange = max(valid_drifts) - min(valid_drifts)
            print(
                f"  [info] drift below threshold "
                f"(range {drange:.2f} µm < thresh {args.thresh_um} µm) "
                f"→ single-chunk output; chunked CEM is effectively "
                f"disabled for these groups.\n"
                f"  [info] this is the correct outcome when the probe was "
                f"stable; to force smaller chunks for stress-testing, "
                f"re-run with --thresh-um <smaller value>.",
                file=sys.stderr,
            )

    # Determine which groups to write files for.
    target_groups = list(args.target_groups)
    if not target_groups:
        target_groups = [args.source_group]
    if args.source_group not in target_groups:
        target_groups = [args.source_group] + target_groups

    for g in target_groups:
        # a group's file: under the group's base (its directory in a units session)
        out_path = f"{ndm_resolve_io.session_of_base(args.session).group_base(g)}.chunks.{g}"
        write_chunks_file(
            path          = out_path,
            boundaries    = boundaries,
            session       = args.session,
            group         = g,
            source_group  = args.source_group,
            drift_file    = args.drift_file,
            thresh_um     = args.thresh_um,
            sampling_rate = args.sampling_rate,
        )
        print(f"  Wrote {out_path}  ({n_chunks} chunks)", file=sys.stderr)

    return 0


if __name__ == "__main__":
    sys.exit(main())
