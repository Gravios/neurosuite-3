/***************************************************************************
 * neurofileio.h
 *
 * Centralised low-level readers/writers for the NeuroSuite on-disk formats
 * (.clu, .res, .fet, .evt, and the interleaved int16 .dat/.lfp signal files).
 *
 * Historically each application re-implemented these parsers: neuroscope's
 * providers, klusters' Data loader, and KlustaKwik's C-style readers each
 * carried their own copy, which is how format drift between the clusterer and
 * the viewers creeps in.  This module is the single source of truth.
 *
 * It is intentionally dependency-light — standard C++ only, no Qt — so every
 * consumer can use it: Qt callers bridge a QString path with toStdString(),
 * KlustaKwik uses std::string directly.  The functions are pure (a path in, a
 * value out); stateful concerns (time-window queries, display buffers, signals)
 * stay in each application's provider/loader on top of these primitives.
 *
 * Format notes (NeuroSuite conventions):
 *   .clu.N  first line is the cluster count, then one cluster id per spike.
 *   .res.N  one sample-index timestamp per spike, no header.
 *   .fet.N  first line is the feature count, then one row of ints per spike.
 *   .evt    one "<time_ms> <label>" per line; time is a float in milliseconds
 *           (written "%.6f", the process_plxconvert convention).
 *   .dat    interleaved int16, nbChannels values per sample, no header.
 ***************************************************************************/
#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <utility>   // std::pair (eapSpikeClasses)

#include "neurosuite_core_export.h"

namespace neurofileio {

// ── Versions of the version-tagged formats ─────────────────────────────────
// The highest version each reader accepts; a reader takes every version from 1
// up to it.  The writers write this version, except .wti, which writes v1 when
// no row has a lineage parent (writeWti).  contract.yaml at the repository root
// records them, and core_test_contract holds the two together.  A format
// change bumps the constant here and the contract (doc/dev/RECIPES.md §2.5).
inline constexpr int kWtiVersion = 2;   // "wti <v>"; v2 adds the parent column
inline constexpr int kWtlVersion = 2;   // "wtl <v>"; v2 stores node summaries
inline constexpr int kTclVersion = 1;   // "tcl <v>"
inline constexpr int kEapVersion = 1;   // 4th byte of the 'E','A','P' magic
inline constexpr int kSpkcVersion = 1;  // 4th byte of the 'S','P','C' magic
inline constexpr int kRsfVersion = 1;   // 4th byte of the 'R','S','F' magic

// ── .clu.N ────────────────────────────────────────────────────────────────
struct CluFile {
    int              nClusters = 0;  ///< value on the header line
    std::vector<int> ids;            ///< one cluster id per spike (header excluded)
    bool             ok = false;     ///< false on open/parse failure
    int64_t          nInFile = -1;   ///< binary .clu only: ids the file actually holds
                                     ///< ((bytes-4)/4), or -1 if it was never determined.  Set even
                                     ///< when ok is false, so a caller can report "expected N,
                                     ///< file holds M" instead of a bare read failure.
};
NEUROSUITE_CORE_EXPORT CluFile readClu(const std::string& path);
NEUROSUITE_CORE_EXPORT bool    writeClu(const std::string& path, int nClusters,
                 const std::vector<int>& ids);

// Binary .clu: int32_t cluster-count header, then nSpikes × int32_t ids.
// nSpikes must be known up front (from the matching .res — see below).
// The file length is validated: a .clu holding a different number of ids than nSpikes belongs to
// another .res (a different run, group or variant) and is REJECTED (ok = false, nInFile = the count
// found) rather than silently truncated to the first nSpikes.
NEUROSUITE_CORE_EXPORT CluFile readCluBinary(const std::string& path, int64_t nSpikes);

// Write a binary .clu: int32_t cluster-count header, then one int32_t id per
// spike (the inverse of readCluBinary).
NEUROSUITE_CORE_EXPORT bool writeCluBinary(const std::string& path, int nClusters,
                 const std::vector<int>& ids);

// ── .res.N ────────────────────────────────────────────────────────────────
NEUROSUITE_CORE_EXPORT std::vector<int64_t> readRes(const std::string& path, bool* ok = nullptr);
NEUROSUITE_CORE_EXPORT bool                 writeRes(const std::string& path,
                              const std::vector<int64_t>& times);

// Binary .res: nSpikes × int64_t timestamps, no header (nSpikes = size/8).
NEUROSUITE_CORE_EXPORT std::vector<int64_t> readResBinary(const std::string& path, bool* ok = nullptr);

// Write a binary .res: one int64_t timestamp per spike, no header.
NEUROSUITE_CORE_EXPORT bool writeResBinary(const std::string& path, const std::vector<int64_t>& times);

// ── matched .clu + .res pair (auto-detecting binary vs text) ────────────────
// NeuroSuite cluster data is a .clu/.res pair read together. Some tools write a
// binary variant for fast loading of large datasets; this detects which and
// returns the unified result so no consumer re-implements the detection.
//
// Detection: probe the .res file — binary iff its size is a non-zero multiple
// of 8 AND its first min(size, 4 KiB) bytes contain a byte outside the text
// alphabet (ASCII digits, '-', '+', space, TAB, CR, LF, VT, FF); text otherwise.
// The .clu is then read in the same format.  A binary int64 timestamp t with
// |t| < 2^56 always has a 0x00 (0xFF if negative) high byte, so a binary .res of
// plausible timestamps is always detected — whatever its first timestamp's low
// byte (the former "first byte is not an ASCII digit" rule read a binary file
// whose first spike sat at e.g. sample 50, low byte '2', as text).
NEUROSUITE_CORE_EXPORT bool isBinaryClusterRes(const std::string& resPath);

// Text or binary, for a file that starts with an int32 count: a .clu / .clc /
// .clp (number of ids) or a .fet (number of columns).  Binary iff the file
// holds at least 4 bytes and one of the first 4 cannot occur in the text form
// (ASCII digits, a sign, '.', 'e', 'E' and whitespace).  A count below 2^24
// has a zero high byte, so every plausible binary header is detected, whatever
// its low byte.  The former rule in KiloKlustaKwik and process_denoiseuniform
// -- "the first byte is not an ASCII digit" -- read a binary file whose count
// had a low byte of 0x30-0x39 as text: 48 to 57 columns or clusters, 304 to
// 313, and so on.  A file shorter than 4 bytes is not binary.
NEUROSUITE_CORE_EXPORT bool isBinaryCountHeader(const std::string& path);

// Read a .res in whichever format isBinaryClusterRes detects, and verify the
// result is self-consistent before reporting success:
//   text   — every non-blank line must be exactly one integer (strict: a line
//            that is not, anywhere in the file, fails the read);
//   binary — every value must satisfy |t| < 2^56 (a text file that only looked
//            binary decodes ASCII into the high byte, so it fails).
// On failure `ok` is false and the result is empty — never partial or garbage.
// `binary`, when non-null, receives the detected format.  This is the one
// format-agnostic .res reader; readClusterRes and templategen::readResAny use it.
NEUROSUITE_CORE_EXPORT std::vector<int64_t> readResAuto(const std::string& path, bool* ok = nullptr,
                                                        bool* binary = nullptr);

struct ClusterResData {
    int                  nClusters = 0;
    std::vector<int>     ids;     ///< one cluster id per spike (.clu body)
    std::vector<int64_t> times;   ///< one timestamp per spike (.res)
    bool                 binary = false;  ///< detected format
    bool                 ok = false;      ///< false on open/parse/size mismatch
};
NEUROSUITE_CORE_EXPORT ClusterResData readClusterRes(const std::string& cluPath,
                              const std::string& resPath);

// ── .fet.N ────────────────────────────────────────────────────────────────
struct FetFile {
    int                           nFeatures = 0;
    std::vector<std::vector<int>> rows;   ///< nSpikes × nFeatures
    bool                          ok = false;
};
NEUROSUITE_CORE_EXPORT FetFile readFet(const std::string& path);

// Binary .fet: int32_t feature-count header, then nSpikes × nFeatures int64
// values, row-major. This is the layout written by the process_pca plugin and
// read by BOTH klusters (Data::loadFeatures) and KlustaKwik (KK::LoadData), so
// it is genuine cross-app duplication. nSpikes is derived from the file size; a
// header-only file is a valid empty group (nSpikes = 0, ok = true).
struct FetBinaryFile {
    int                  nFeatures = 0;
    int64_t              nSpikes   = 0;
    std::vector<int64_t> values;    ///< row-major, nSpikes × nFeatures
    bool                 ok = false;
};
NEUROSUITE_CORE_EXPORT FetBinaryFile readFetBinary(const std::string& path);

// Write a binary .fet: int32_t feature-count header, then values row-major
// (nSpikes × nFeatures int64) — the inverse of readFetBinary, the layout
// process_pca writes and klusters/KlustaKwik read.  `values.size()` must be a
// whole multiple of nFeatures, else nothing is written and it returns false.
NEUROSUITE_CORE_EXPORT bool writeFetBinary(const std::string& path, int nFeatures,
                 const std::vector<int64_t>& values);

// ── .spk.N — windowed int16 waveforms (NeuroSuite) ──────────────────────────
// A .spk holds nSpikes records back to back, each record nSamples × nChannels
// int16, NO header.  Within a record the order is sample-major with channel
// varying fastest, i.e. value(spike s, sample t, channel c) sits at flat index
//     ((s * nSamples) + t) * nChannels + c
// This is the layout process_extractspikes writes and both klusters' Data and
// fiber-kit read; nSpikes is derived from the file size.  (A .wtf template file
// is byte-identical to a .spk slice, so these also read/write it — one record
// per template-series row; the companion .wti index below names each row.)
struct SpkFile {
    int                  nSamples  = 0;
    int                  nChannels = 0;
    int64_t              nSpikes   = 0;
    std::vector<int16_t> samples;   ///< nSpikes * nSamples * nChannels, see order above
    bool                 ok = false;
};
// nSamples and nChannels must be known up front (the record geometry is not in
// the file).  readSpk rejects a file whose size is not a whole number of records
// (ok = false).
NEUROSUITE_CORE_EXPORT SpkFile readSpk(const std::string& path, int nSamples, int nChannels);
// Read only the records at `indices` (0-based), seeking per record — O(selection)
// IO + memory, for folding a selection into a running summary without loading the
// whole stack.  The result's `samples` holds the requested records back-to-back in
// `indices` order (nSpikes = indices.size()); an out-of-range index makes ok=false.
NEUROSUITE_CORE_EXPORT SpkFile readSpkRecords(const std::string& path, int nSamples,
                                              int nChannels, const std::vector<int64_t>& indices);
// writeSpk requires samples.size() to be a whole number of nSamples*nChannels
// records, else it writes nothing and returns false.
NEUROSUITE_CORE_EXPORT bool    writeSpk(const std::string& path, int nSamples, int nChannels,
                 const std::vector<int16_t>& samples);

// ── .col.N — collision-decomposition sidecar (process_decomposecollisions) ──
// Binary, little-endian; the format is owned by process_decomposecollisions.h:
//   Header 32B: magic {'C','O','L',0x01}, n_spikes(u32), n_records(u32),
//               n_templates(u32), group(u32), flags(u32), pad[8].
//   Params 32B, then n_templates × 24B template rows, then n_records × 60B records
//   (ts i64, spike_idx i32, best_single_unit i32, best_single_corr f32, flags u32,
//    resid_norm f32, u1 i32, sh1 i32, sf1 f32, a1 f32, u2 i32, sh2 i32, sf2 f32, a2 f32).
// A record with REC_FLAG_ACCEPTED (flags bit 0) is an accepted two-component
// decomposition.  readColAccepted returns ONLY those, as (spikeIndex, the two
// components with their integer shift + amplitude) — the input the decollide
// engine applies.  Returns empty with ok=false on a missing file, a bad magic,
// or a short file (smaller than 64 + n_templates*24 + n_records*60 bytes — the
// whole layout is checked before any record is read, so a truncated .col never
// yields a prefix of its records).  A valid file with no accepted records
// returns empty with ok=true.
struct ColDecomp { int64_t spikeIndex = -1; int u1 = 0; int sh1 = 0; double a1 = 0.0;
                                             int u2 = 0; int sh2 = 0; double a2 = 0.0; };
NEUROSUITE_CORE_EXPORT std::vector<ColDecomp> readColAccepted(const std::string& path,
                                                              bool* ok = nullptr);

// ── .wti — waveform-template index (companion to .wtf) ──────────────────────
// The template library stores a marked unit's waveform as a LINKED SERIES: not
// one global mean but a median per drift chunk (link "drift") and a median per
// spike-energy bin (link "adapt").  The waveforms themselves live in a .wtf,
// which is a headerless .spk-layout int16 stack (read with readSpk) — one record
// per series row.  The .wtf carries no structure, so this .wti names each row:
// which unit, which link, which bin, the bin's coordinates, and how many spikes
// its median was built from.  One .wti is SHARED across waveform methods (the
// row layout is identical for every method's .wtf), so it lives at a method-less
// path (<base>.wti.<group>[.<stage>]); each method keeps its own .wtf.
//
// Canonical text format (little friction for a human and for fiber-template to
// emit), version-tagged so a reader rejects anything it does not understand:
//
//     wti 1
//     nSamples 42
//     nChannels 8
//     peakSample 21            # -1 if unknown
//     sr 32552                 # 0 if unknown
//     nRows 6
//     # row unit link bin a b nSpikes
//     row 0 31 drift 0 0.000 120.000 540
//     row 1 31 drift 1 120.000 240.000 613
//     row 2 31 adapt 0 1.00 2.00 410
//     ...
//
// `sr`, `a` and `b` are written as the shortest decimal that reads back to the
// identical double, in fixed notation (never scientific); files written with the
// former 6-significant-digit default still read.
// `link` is drift|adapt|collision (unknown tokens tolerated and kept verbatim);
// `bin` is the 0-based ordinal within that (unit,link) series; a/b are the bin's
// coordinates (drift: chunk start/end seconds; adapt: energy lo/hi); nSpikes is
// the spike count behind that median (0 = an empty placeholder row).  Row i maps
// 1:1 to .wtf record i, so readSpk(wtf).nSpikes must equal rows.size().
//
// Version 2 adds a trailing `parent` column — the .wti row index of this row's
// parent in the manual lineage (-1 = a tree root), so a rendered library carries
// the .wtl tree structure (drift roots with adapt/collision children):
//
//     wti 2
//     # ... row unit link bin a b nSpikes parent
//     row 0 31 drift 0 0.000 120.000 540 -1
//     row 1 31 adapt 0 1.00 2.00 410 0        # child of row 0
//
// The bump is additive: readWti accepts v1 AND v2 (v1 rows get parent = -1), and
// writeWti emits v2 (with the parent column) ONLY when some row sets parent >= 0,
// otherwise v1 — byte-identical to pre-v2 output.  The column is appended, like
// fiber-kit's trailing src_clu_* provenance columns the reader already ignores.
// `collision` needs no schema change: it is just another `link` string.
struct WtiRow {
    int         row    = 0;    ///< 0-based; equals the .wtf record index
    int         unitId = 0;    ///< cluster/unit this template belongs to
    std::string link;          ///< "drift" | "adapt" | "collision" (verbatim; extensible)
    int         bin    = 0;    ///< 0-based ordinal within this (unit,link) series
    double      a      = 0.0;  ///< bin coordinate lo (drift: start s; adapt: energy lo)
    double      b      = 0.0;  ///< bin coordinate hi (drift: end s;   adapt: energy hi)
    int64_t     nSpikes = 0;   ///< spikes behind this median (0 = empty placeholder)
    int         parent  = -1;  ///< v2: .wti row index of the lineage parent (-1 = tree root)
};
struct WtiIndex {
    int                 version    = 1;
    int                 nSamples   = 0;
    int                 nChannels  = 0;
    int                 peakSample = -1;   ///< -1 if unknown
    double              sr         = 0.0;  ///< 0 if unknown
    std::vector<WtiRow> rows;
    bool                ok = false;        ///< false on open / parse / bad version
};
// Parse a .wti.  Rejects a missing file, a bad "wti <version>" line, or a version
// the reader does not implement (ok = false).  `nRows`, when present, is checked
// against the rows actually parsed.
NEUROSUITE_CORE_EXPORT WtiIndex readWti(const std::string& path);
// Write a .wti from `idx` (rows written in order).  The version written is
// decided by CONTENT, not by idx.version: v2 (with the parent column) iff some
// row has parent >= 0, else v1 — byte-identical to pre-v2 output (see above).
// Returns false if the file cannot be opened.
NEUROSUITE_CORE_EXPORT bool     writeWti(const std::string& path, const WtiIndex& idx);

// ── .wti view-model helpers (one template unit's series) ────────────────────
// Trivial filters over WtiIndex.rows, factored out so a viewer and a test share
// one definition.  The row order of the result is the scrub order; each row's
// .row field is the matching .wtf record index.
//
// Distinct unit ids present in `idx`, ascending — the set of units that HAVE a
// template (fiber-template writes a series only for marked units).
NEUROSUITE_CORE_EXPORT std::vector<int> wtiUnits(const WtiIndex& idx);
// Distinct link names for `unitId`, in first-seen order (e.g. "drift", "adapt").
NEUROSUITE_CORE_EXPORT std::vector<std::string> wtiLinks(const WtiIndex& idx, int unitId);
// Rows of `idx` for (unitId, link), ascending by bin — one unit's scrubbable
// series along that link.  Empty if the unit/link is absent.
NEUROSUITE_CORE_EXPORT std::vector<WtiRow> wtiSeries(const WtiIndex& idx, int unitId,
                                                     const std::string& link);

// ── .wtl — manual template-linkage sidecar (see claude/template-curation-plan.md) ─
// Where the .wti/.wtf are the RENDERED template library (one median per row), the
// .wtl is the CURATOR'S manual lineage that the native generator re-medians as the
// refinement.  During curation the curator hand-builds each template class's
// internal structure — select spikes → median them → link medians into a per-class
// TREE — so the .wtl is a FOREST (one tree per class).  Per-group and per-stage,
// like .eap: <base>.wtl.<group>[.<stage>].
//
// One entry per NODE.  A node carries its class, its KIND, its PARENT (another
// node, or -1 for a tree root), the bin WINDOW it covers, and — the source of
// truth — the explicit SET of spike indices medianed to build it (the generator
// re-medians exactly these; the median is always the median of this set):
//   "drift-root"     a top-row median over a time region's higher-amplitude spikes
//                    (a tree root, no parent);
//   "adapt-leaf"     a lower-amplitude (within-burst adaptation) median, child of
//                    its region's drift root;
//   "collision-leaf" a collision-variant median, child of its drift root.
// Kind tokens are kept verbatim and are extensible (as with the .wti `link`).
//
// Canonical text format, version-tagged so a reader rejects anything it does not
// understand:
//
//     wtl 2
//     nSamples 33
//     nChannels 8
//     nNodes 2
//     # node class kind parent a b count
//     node 0 31 drift-root -1 0.000 120.000 540
//     mean 264 103 98 ...        (count>0: nSamples*nChannels running-mean values)
//     std  264 2.1 3.0 ...        (nSamples*nChannels running-std values)
//     node 1 31 adapt-leaf 0 1.0 2.0 0
//     mean 0
//     std 0
//
// `node` is the 0-based node id (its own handle, referenced by children's
// `parent`); `class` is the .eap column / template-class id; `parent` is another
// node's id or -1; a/b are the window coordinates (drift: chunk start/end seconds;
// adapt: energy/amplitude lo/hi); `count` is how many spikes are behind the
// running summary (0 = an empty placeholder).  Each node line is followed by a
// `mean <N> …` and a `std <N> …` line carrying the node's running mean and std
// waveforms (N = nSamples*nChannels, 0 for a placeholder) in .spk element order.
// a/b are written at round-trip precision in fixed notation (older files carry
// 6 significant digits; drift::partitionFromWindows absorbs that rounding), and
// mean/std values as the shortest text that reads back as the same float (files
// written before 2026-10-17 carry 6 significant digits).
//
// v2 stores these SUMMARIES, not the spike indices: a node is updated by folding
// a new selection's (mean,std,count) into its own with the exact parallel-variance
// combine (running_stats.hpp), so the originating spikes are never kept.  v1
// (spike-list) files still read — their nodes map to count=nSpikes with empty
// mean/std (a "legacy stub": the spikes are not kept, so there is no summary to
// recover).  A stub contributes nothing to a combine (stats::combineMeanStd): the
// first selection folded into it, or a summarised node it is re-grained with,
// REPLACES it and its legacy count is dropped (a count always describes the
// spikes behind the mean); a stub never combined with real data renders as a
// 0-filled placeholder record.  `nNodes`, when present, is checked.
struct WtlNode {
    int                node    = 0;    ///< 0-based node id (referenced by children's `parent`)
    int                classId = 0;    ///< .eap column / template-class id this node belongs to
    std::string        kind;           ///< "drift-root" | "adapt-leaf" | "collision-leaf" (verbatim, extensible)
    int                parent  = -1;   ///< parent node id, or -1 for a tree root
    double             a       = 0.0;  ///< window lo (drift: start s; adapt: energy/amp lo)
    double             b       = 0.0;  ///< window hi (drift: end s;   adapt: energy/amp hi)
    int64_t            count   = 0;    ///< spikes behind the running summary (0 = empty placeholder)
    std::vector<float> mean;           ///< running mean waveform (nSamples*nChannels, empty when count==0)
    std::vector<float> std;            ///< running std  waveform (nSamples*nChannels, empty when count==0)
};
struct WtlForest {
    int                  version   = kWtlVersion;
    int                  nSamples  = 0;  ///< waveform geometry stamped in the v2 header (0 = unknown)
    int                  nChannels = 0;
    std::vector<WtlNode> nodes;          ///< file order (a tree root precedes its leaves by convention)
    bool                 ok = false;     ///< false on open / parse / bad version
};
// Parse a .wtl.  Rejects a missing file, a bad "wtl <version>" line, or a version
// the reader does not implement (ok = false).
NEUROSUITE_CORE_EXPORT WtlForest readWtl(const std::string& path);
// Write a .wtl from `f` (nodes written in order).  Always writes the current
// version, `wtl 2` (summaries), whatever f.version says — v1 (spike lists) is
// read-only.  Returns false if the file cannot be opened.
NEUROSUITE_CORE_EXPORT bool       writeWtl(const std::string& path, const WtlForest& f);

// ── .wtl view-model helpers (trivial filters, shared by a viewer and its test) ──
// Distinct class ids present in `f`, ascending.
NEUROSUITE_CORE_EXPORT std::vector<int> wtlClasses(const WtlForest& f);
// Nodes of `classId` in file order (one class's tree: its roots and their leaves).
NEUROSUITE_CORE_EXPORT std::vector<WtlNode> wtlClassNodes(const WtlForest& f, int classId);
// The children of node `nodeId` (parent == nodeId), in file order.
NEUROSUITE_CORE_EXPORT std::vector<WtlNode> wtlChildren(const WtlForest& f, int nodeId);

// ── .eap — EAP membership + offset matrix (see claude/eap-template-class-design) ─
// A multi-label membership layer that augments (never appends to) the .spk: one
// ROW per spike, one COLUMN per template CLASS.  A column index IS the stable
// template-class id (pre-allocated from the spike group's nCells), so identity
// survives cluster-id churn.  Coexists with .clu (which stays the dominant-label
// partition); a collision waveform is one spk row with >= 2 classes set here.
//
// Binary, little-endian:
//   Header 32B: magic {'E','A','P',0x01}, nSpikes u32, nClasses u32 (= T),
//               group u32, flags u32, pad[12]
//   Body:       nSpikes × nClasses int8, ROW-MAJOR (cell[i][j] at i*T + j)
// Cell = the integer-sample temporal offset of class j's EAP within spike i's
// window, relative to spike i's .res; EAP_ABSENT (-128) means class j is NOT in
// spike i, so offset 0 stays valid (the dominant class's own cell is ~0).  Method
// -less + per stage.  Amplitude / fractional shift live in the .col companion,
// not here.
static constexpr int8_t EAP_ABSENT = -128;   // sentinel: class not present in this spike
struct EapFile {
    int64_t              nSpikes  = 0;
    int                  nClasses = 0;   ///< T (columns); a column index is the class id
    int                  group    = 0;
    uint32_t             flags    = 0;
    std::vector<int8_t>  cells;          ///< nSpikes * nClasses, row-major; EAP_ABSENT = none
    bool                 ok = false;
};
inline bool eapPresent(int8_t cell) { return cell != EAP_ABSENT; }
// Read / write the matrix.  writeEap requires cells.size()==nSpikes*nClasses
// (else writes nothing, returns false).  readEap rejects a bad magic / short file.
NEUROSUITE_CORE_EXPORT EapFile readEap(const std::string& path);
NEUROSUITE_CORE_EXPORT bool    writeEap(const std::string& path, int64_t nSpikes,
                 int nClasses, int group, uint32_t flags, const std::vector<int8_t>& cells);
// Pre-construct an all-absent matrix at T=nClasses (session setup), nSpikes rows.
NEUROSUITE_CORE_EXPORT bool    initEap(const std::string& path, int64_t nSpikes,
                 int nClasses, int group);
// Widen to newT columns IN MEMORY (overflow past the pre-allocation); the new
// columns are EAP_ABSENT and existing cells keep their (spike,class).  No-op if
// newT <= nClasses.  Caller writes the result back.
NEUROSUITE_CORE_EXPORT EapFile growEap(const EapFile& in, int newT);
// Query helpers (the "which spikes <-> which classes" matrix views):
//   spike indices where class j is present, ascending;
//   (class, offset) pairs present in spike i, by ascending class.
NEUROSUITE_CORE_EXPORT std::vector<int64_t> eapClassSpikes(const EapFile& e, int classId);
NEUROSUITE_CORE_EXPORT std::vector<std::pair<int,int8_t>> eapSpikeClasses(const EapFile& e,
                                                                          int64_t spike);

// ── .spkc — sparse corrected waveforms (doc/ndmanager-plugins/formats/spkc.md) ──
// The waveforms of the FEW spike rows whose .spk record is not what a reader
// should see: a collision row (two or more classes in its .eap row) with its
// partners' fitted templates subtracted.  The .spk itself stays the raw cut of
// the recording at the .res times -- every tool that re-cuts it keeps working,
// and a row is never subtracted twice -- and a reader that wants the corrected
// waveform of row i takes it from here when the row is listed, else from the
// .spk.  Per method and per stage, like the .spk it overlays:
// <base>.spkc.<method>.<group>[.<stage>].
//
// Binary, little-endian:
//   Header 32B: magic {'S','P','C',0x01}, nRows u32, nSamples u32, nChannels u32,
//               nSpikes u32 (rows of the .spk it overlays), group u32, flags u32,
//               pad[4]
//   Index:      nRows × int64, the 0-based .spk rows, STRICTLY ASCENDING
//   Body:       nRows × nSamples × nChannels int16, the .spk record layout
//               (sample-major, channel-fastest), in index order
// It is derived data: from the .spk, the .eap and the clustering it can be
// rebuilt (core/decollide_fit.hpp), and a writer rebuilds the rows it touches.
struct SpkcFile {
    int64_t              nSpikes   = 0;   ///< rows of the .spk this overlays (a mismatch = stale)
    int                  nSamples  = 0;
    int                  nChannels = 0;
    int                  group     = 0;
    uint32_t             flags     = 0;
    std::vector<int64_t> rows;            ///< strictly ascending 0-based .spk rows
    std::vector<int16_t> waveforms;       ///< rows.size() * nSamples * nChannels
    bool                 ok = false;
};
// readSpkc rejects a bad magic or version, a short file, and an index that is
// not strictly ascending or names a row >= nSpikes.  writeSpkc requires the same
// of what it is given (else writes nothing, returns false).
NEUROSUITE_CORE_EXPORT SpkcFile readSpkc(const std::string& path);
NEUROSUITE_CORE_EXPORT bool     writeSpkc(const std::string& path, const SpkcFile& f);
// Position of @p row in f.rows (its record starts at pos * nSamples * nChannels
// in f.waveforms), or -1 when the row is not listed.
NEUROSUITE_CORE_EXPORT int64_t  spkcFind(const SpkcFile& f, int64_t row);

// ── .rsf — the sub-sample part of each spike time ──────────────────────────
// Beside a .res, with the same name and `res` replaced by `rsf`
// (x.res.stderiv.8.U -> x.rsf.stderiv.8.U): one float32 per .res row, the
// spike's offset in samples from its .res sample (later is positive),
// -0.5 <= offset <= 0.5.  The spike's time is res[i] + offset[i]; every
// waveform space is cut there (spike_extract.hpp, SpikeWindowSpec::offsets).
// No .rsf = every offset 0.
//   Header (32 B): 'R','S','F',kRsfVersion; nSpikes u64; group u32; flags u32
//                  (0); 12 B zero
//   Body:          nSpikes × float32
// readRsf rejects a bad magic or version, a size that is not header + nSpikes
// × 4, and an offset that is not finite or beyond ±0.5; writeRsf refuses the
// same.  doc/ndmanager-plugins/formats/rsf.md.
struct RsfFile {
    int                group = 0;
    uint32_t           flags = 0;
    std::vector<float> offsets;           ///< one per .res row, samples
    bool               ok = false;
};
NEUROSUITE_CORE_EXPORT RsfFile     readRsf(const std::string& path);
NEUROSUITE_CORE_EXPORT bool        writeRsf(const std::string& path, const RsfFile& f);
// The .rsf name of a .res: the last ".res." (or a trailing ".res") becomes
// ".rsf."; "" when the name holds no `res` component.
NEUROSUITE_CORE_EXPORT std::string rsfPathForRes(const std::string& resPath);
// Each spike's offset for @p nSpikes rows: the .rsf beside @p resPath when it
// is there and holds nSpikes rows, else nSpikes zeros.  @p found (optional)
// says which; a .rsf of another length or a bad one is not used (found false).
NEUROSUITE_CORE_EXPORT std::vector<float> rsfOffsetsFor(const std::string& resPath, int64_t nSpikes,
                                                        bool* found = nullptr);

// ── .spkr — sparse RESIDUAL waveforms: the other spike of a collision row ────
// The complement of the .spkc.  A collision row holds its own unit's spike and a
// partner's; the .spkc record is the row less the partner (the own spike), the
// .spkr record is the PARTNER'S spike: a window cut from the recording centred on
// the partner (the row's .res time + offset) less the own unit's waveform as it
// lies in that window.  So a record is laid out like any .spk record of the
// partner's unit, peak at the group's peak sample.
//   Header 32 B: magic 'S','P','R',version(1); nRows, nSamples, nChannels,
//               nSpikes (rows of the .spk it belongs to), group, flags (0): u32 each; pad[4]
//   Index:      nRows × int64, the 0-based .spk rows, STRICTLY ASCENDING
//   Offsets:    nRows × int32, samples from the row's .res time to the record's
//               centre (positive = later): the residual spike is at res + offset
//   Classes:    nRows × int32, the .eap class the record is centred on, -1 if none
//   Kinds:      nRows × int32, whether the residual spike is known elsewhere (SpkrKind)
//   Twins:      nRows × int64, the .spk row that already holds this spike, or -1
//   Body:       nRows × nSamples × nChannels int16, the .spk record layout
// Derived data, like the .spkc: rebuilt from the recording, the .eap and the
// clustering.  One record per row -- the row's first partner.
//
// DUPLICATES.  A residual spike is the partner's spike, and the partner's spike
// may be a row already: detected on its own (in the partner's cluster the two
// rows are one collision seen from both sides; in another cluster the spike is a
// row, but not where the partner named says), or the residual of another
// collision row.  kinds/twins
// say so, so that a tool turning residual spikes into rows adds each spike once:
// only SpkrKind::Recovered records are spikes no row holds.
enum class SpkrKind : int32_t {
    Recovered = 0,   ///< no row holds this spike: twin = -1
    Detected  = 1,   ///< a row already holds it -- the partner's unit's own, else another cluster's: twin = that row
    Repeated  = 2    ///< an earlier row of this file holds the same residual spike: twin = that row
};
struct SpkrFile {
    int64_t              nSpikes   = 0;
    int                  nSamples  = 0;
    int                  nChannels = 0;
    int                  group     = 0;
    uint32_t             flags     = 0;
    std::vector<int64_t> rows;            ///< strictly ascending 0-based .spk rows
    std::vector<int32_t> offsets;         ///< rows.size(): record centre - the row's .res time
    std::vector<int32_t> classes;         ///< rows.size(): the .eap class centred on, or -1
    std::vector<int32_t> kinds;           ///< rows.size(): SpkrKind
    std::vector<int64_t> twins;           ///< rows.size(): the row already holding the spike, or -1
    std::vector<int16_t> waveforms;       ///< rows.size() * nSamples * nChannels
    bool                 ok = false;
};
// readSpkr rejects what readSpkc rejects (magic, version, short file, index not
// strictly ascending or beyond nSpikes), an unknown kind, and a twin that is not
// a row of the .spk (or not -1 where the kind is Recovered); writeSpkr refuses
// the same and tables of the wrong length.  A .spkc is not a .spkr and the reverse: the magics differ.
NEUROSUITE_CORE_EXPORT SpkrFile readSpkr(const std::string& path);
NEUROSUITE_CORE_EXPORT bool     writeSpkr(const std::string& path, const SpkrFile& f);
// Position of @p row in f.rows, or -1.
NEUROSUITE_CORE_EXPORT int64_t  spkrFind(const SpkrFile& f, int64_t row);

// ── .fetr — sparse RESIDUAL features: the .spkr's records in a feature space ──
// The .fet beside a .spk holds each record's features; the .fetr beside a .spkr
// holds each RESIDUAL record's: the partner's spike of a collision row, projected
// through the feature space's own basis (.pca.<method>).  One file per feature
// space, <base>.fetr.<method>.<group>[.<stage>]; a row is laid out like a row of
// that space's .fet -- the same columns, the time LAST -- so it can be put beside
// the partner's cluster in that space.
//   Header 32 B: magic 'F','T','R',version(1); nRows, nFeatures (columns, the time
//               included), nSpikes (rows of the .fet it belongs to), group, flags (0):
//               u32 each; pad[8]
//   Index:      nRows × int64, the 0-based .fet rows, STRICTLY ASCENDING
//   Body:       nRows × nFeatures int64, the .fet row layout.  The last column is the
//               residual spike's time: the row's .res time + the .spkr's offset.
// Derived data, like the .spkr, and indexed like it: the rows are the .spkr's rows
// (offset, class, kind and twin of a row are read there).
struct FetrFile {
    int64_t              nSpikes   = 0;
    int                  nFeatures = 0;   ///< columns of a row, the time included
    int                  group     = 0;
    uint32_t             flags     = 0;
    std::vector<int64_t> rows;            ///< strictly ascending 0-based .fet rows
    std::vector<int64_t> values;          ///< rows.size() * nFeatures
    bool                 ok = false;
};
// readFetr rejects a wrong magic or version, a short file, fewer than 2 columns and an
// index that is not strictly ascending or names a row beyond nSpikes; writeFetr refuses
// the same and a table of the wrong length.
NEUROSUITE_CORE_EXPORT FetrFile readFetr(const std::string& path);
NEUROSUITE_CORE_EXPORT bool     writeFetr(const std::string& path, const FetrFile& f);
// Position of @p row in f.rows, or -1.
NEUROSUITE_CORE_EXPORT int64_t  fetrFind(const FetrFile& f, int64_t row);

// ── .spkx — sparse EXTENDED records: rows the recording does not hold as they are ──
// A row of the .spk is normally the window of the recording at the row's .res
// time, and every tool that moves a spike (realign, nudge, re-extract on save)
// cuts it again from the recording.  A row added by Klusters' Add Residual
// Spikes is not: it is a window LESS another unit's waveform (the residual of a
// collision row).  The .spkx holds such a row's record over a WIDER window -- the
// .spk window and `margin` samples either side, in the .spk's own space -- so it
// can be cut again at any time within +-margin of the time it was made for, the
// way the recording would be.  One file per .spk method and stage.
//   Header 32 B: magic 'S','P','X',version(1); nRows, nSamples (the .spk's
//               window), nChannels, nSpikes (rows of the .spk), group, margin:
//               u32 each; flags (0): u32
//   Index:      nRows × int64, the 0-based .spk rows, STRICTLY ASCENDING
//   Times:      nRows × int64, the time the record is centred on (the row's .res
//               time when it was made)
//   Sources:    nRows × int64, the row it was made from (the collision row), or -1
//   Body:       nRows × (nSamples + 2 margin) × nChannels int16, sample-major,
//               channel-fastest like a .spk record
// For a row at time t, |t - time| <= margin, the .spk record is samples
// [t - time + margin, t - time + margin + nSamples) of the body record.
struct SpkxFile {
    int64_t              nSpikes   = 0;
    int                  nSamples  = 0;   ///< the .spk window
    int                  nChannels = 0;
    int                  margin    = 0;   ///< samples either side of the window
    int                  group     = 0;
    uint32_t             flags     = 0;
    std::vector<int64_t> rows;            ///< strictly ascending 0-based .spk rows
    std::vector<int64_t> times;           ///< rows.size(): the time each record is centred on
    std::vector<int64_t> sources;         ///< rows.size(): the row it was made from, or -1
    std::vector<int16_t> records;         ///< rows.size() * (nSamples + 2 margin) * nChannels
    bool                 ok = false;
    int extendedSamples() const { return nSamples + 2 * margin; }
};
// readSpkx rejects a bad magic or version, a short file, an index that is not
// strictly ascending or names a row beyond nSpikes, and a source beyond nSpikes;
// writeSpkx refuses the same and tables of the wrong length.
NEUROSUITE_CORE_EXPORT SpkxFile readSpkx(const std::string& path);
NEUROSUITE_CORE_EXPORT bool     writeSpkx(const std::string& path, const SpkxFile& f);
// Position of @p row in f.rows, or -1.
NEUROSUITE_CORE_EXPORT int64_t  spkxFind(const SpkxFile& f, int64_t row);
// The .spk record of entry @p k for the row at time @p t (sample-major, nSamples x
// nChannels into @p out); false when t is more than margin from the entry's time.
NEUROSUITE_CORE_EXPORT bool     spkxCut(const SpkxFile& f, int64_t k, int64_t t, int16_t* out);

// ── .tcl — template-class registry (see claude/eap-template-class-design) ────
// Session+group, STAGE-INDEPENDENT (a class id means the same .eap column across
// a session's stages).  One entry per column: its lifecycle status and the
// provenance it was generated from.  Version-tagged text; the col rows are TAB
// -separated so a label may contain spaces; an empty field is written "-".
//   tcl 1
//   nClasses 128
//   # col <TAB> status <TAB> label <TAB> provenance_clu <TAB> provenance_stage <TAB> created
//   0 <TAB> active <TAB> CA1 pyr a <TAB> 23 <TAB> gt <TAB> 2026-10-02
// status: free (available) | active (live class) | tomb (deleted, id never reused)
//       | merged (folded into mergedInto; its spikes moved there).
enum class TclStatus { Free, Active, Tomb, Merged };
struct TclEntry {
    int          col           = 0;
    TclStatus    status        = TclStatus::Free;
    std::string  label;                 ///< "" if none
    int          provenanceClu = -1;    ///< -1 if none
    std::string  provenanceStage;       ///< "" if none
    std::string  created;               ///< "" if none
    int          mergedInto    = -1;    ///< survivor column when status==Merged, else -1
};
struct TclRegistry {
    int                   version  = kTclVersion;
    int                   nClasses = 0;
    std::vector<TclEntry> entries;      ///< size nClasses, indexed by col
    bool                  ok = false;
};
// readTcl returns entries INDEXED BY COLUMN (entries[i].col == i, sorted
// whatever the file's row order) — the templateclass engine indexes them that
// way.  It fails (ok = false) on a missing file, a bad header, a malformed
// row (non-integer col / provenance_clu, unknown status, fewer than two
// fields), a duplicate, missing or out-of-range col (rows must cover exactly
// 0..nClasses-1, nClasses defaulting to the row count), or a merged:<n>
// target outside 0..nClasses-1 or equal to its own col.  A malformed row is
// never skipped: that shifted every later entry off its column.
NEUROSUITE_CORE_EXPORT TclRegistry readTcl(const std::string& path);
NEUROSUITE_CORE_EXPORT bool        writeTcl(const std::string& path, const TclRegistry& reg);
// A fresh registry of nClasses Free slots (col i set, everything else default).
NEUROSUITE_CORE_EXPORT TclRegistry initTcl(int nClasses);

// ── .evt ──────────────────────────────────────────────────────────────────
struct EvtEntry {
    double      timeMs = 0.0;
    std::string label;
};
NEUROSUITE_CORE_EXPORT std::vector<EvtEntry> readEvt(const std::string& path, bool* ok = nullptr);
NEUROSUITE_CORE_EXPORT bool                  writeEvt(const std::string& path,
                               const std::vector<EvtEntry>& events);

// ── .dat / .lfp (interleaved int16) ─────────────────────────────────────────
// Number of samples in the file = fileSize / (nbChannels * 2). Returns -1 if
// the file cannot be opened or nbChannels <= 0.
NEUROSUITE_CORE_EXPORT int64_t datSampleCount(const std::string& path, int nbChannels);

// Read nSamples samples (each nbChannels int16) starting at sample startSample.
// `out` must hold at least nSamples*nbChannels int16. Returns the number of
// SAMPLES actually read (may be short at end-of-file), or -1 on open error.
NEUROSUITE_CORE_EXPORT int64_t readDatWindow(const std::string& path, int nbChannels,
                      int64_t startSample, int64_t nSamples, int16_t* out);

// Result of resolveInputForMethod (below).
struct ResolvedInput {
    std::string path;            ///< the composed method path (also when !found)
    std::string variant;         ///< the method token
    bool        dotted = false;  ///< always true: the method is a dotted token
    bool        found  = false;  ///< the file exists
};

// ── Mandatory-method resolution (chain-of-custody naming) ───────────────────
//
// Under the chain-of-custody scheme every per-group artifact carries its
// extraction method as an explicit token:
//
//     <base>.<type>.<method>.<group>
//
// for type in {res, spk, clu, fet, pca} and method in
// {standard, stderiv, sdiff, ...} (the method set is open — any token is
// valid). There is no untagged, canonical, or legacy-glued form: the method
// is always known (read off the .clu anchor, or supplied by the caller) and
// the path is composed directly. Resolution is therefore deterministic — the
// file exists or it is an error.  (The older preference-list resolver,
// resolveInput()/preferDerived()/preferCanonical(), which also probed the
// untagged and the glued .fetD.N forms, was removed on 2026-10-17; its last
// caller was Klusters' spike-realign dialog.)

// Compose <base>.<type>.<method>.<group>.
NEUROSUITE_CORE_EXPORT std::string methodPath(
    const std::string& base, const std::string& type,
    const std::string& method, int group);

// Compose a stage-tagged path <base>.<type>.<method>.<group>[.<stage>].  `stage`
// is the trailing stage/tag (no leading dot), as written by a "Save As stage"
// and read back by parseAnchor as the suffix; an empty stage == methodPath.
NEUROSUITE_CORE_EXPORT std::string stagePath(
    const std::string& base, const std::string& type,
    const std::string& method, int group, const std::string& stage);

// Resolve a method-pinned input. `found` reflects existence; `path` is always
// the composed method path, so callers can emit a precise missing-input error.
NEUROSUITE_CORE_EXPORT ResolvedInput resolveInputForMethod(
    const std::string& base, const std::string& type, int group,
    const std::string& method);

// Parse the method token out of a per-group filename
// <base>.<type>.<method>.<group>. The base may itself contain dots, so the
// name is parsed from the right: the last field must be an all-digit group,
// and the method is the second-to-last field. Returns "" if the name does not
// match the tagged per-group shape.
NEUROSUITE_CORE_EXPORT std::string methodFromPath(const std::string& path);

}  // namespace neurofileio
