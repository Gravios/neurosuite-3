// addedrows.hpp — a stage that ADDS rows keeps only the rows it added.
//
// Most stages are another labelling of a group's rows: they have their own .clu and share
// the group's .res, .spk and .fet.  A stage that inserts rows (Klusters' Add Residual Spikes)
// used to write its own full copy of every row-indexed file -- every waveform method's .spk,
// every feature space's .fet -- each the shared file plus a handful of rows.  Instead it keeps
// the rows it added and where they go (formats/addedrows.md):
//
//   <base>.addrows.<g>.<stage>              the index: the shared row count and the stage row
//                                           of every added row (0-based, ascending)
//   <base>.<type>add[.<method>].<g>.<stage> the added rows of one shared file, in stage order:
//                                           resadd (of a .res), spkadd (.spk), fetadd (.fet)
//
// The stage's rows are the shared file's rows with the added ones inserted at their positions.
// A program that reads the stage builds that file (merge) -- Klusters as the "<shared>.<stage>
// .merged" file it opens -- and a program that writes it splits it back (split): the added rows
// into the delta, the others into the shared file, which changes only when they did (a realign
// of a spike every stage has).  A stage without an index is read as before: its own full files
// when it has them, else the shared ones.
//
// Every file here is binary with a fixed-size record after an optional header: .res (int64,
// no header), .spk (int16 records, no header), binary .fet (an int32 column count, then int64
// rows).  The record size is read from the shared file (its size over the shared row count), so
// no geometry is needed; a text .res or .fet cannot be overlaid.
//
// Header-only and Qt-free.
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef NEUROSUITE_CORE_ADDEDROWS_HPP
#define NEUROSUITE_CORE_ADDEDROWS_HPP

#include <neurosuite/core/custody.hpp>
#include <neurosuite/core/fileio64.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace neurosuite {
namespace addedrows {

/** The row-indexed types whose rows a stage can add without copying the rest. */
inline bool overlayType(const std::string& type) { return type == "res" || type == "spk" || type == "fet"; }
/** Bytes before the first record: the .fet's column count. */
inline std::int64_t headerBytes(const std::string& type) { return type == "fet" ? 4 : 0; }
/** The type token of the file that holds a stage's added rows of @p type ("spk" -> "spkadd"). */
inline std::string deltaType(const std::string& type) { return type + "add"; }

constexpr const char* kIndexType = "addrows";
constexpr char kMagic[4] = {'N', 'S', 'A', 'R'};
constexpr std::uint32_t kVersion = 1;

/** The index of a stage's added rows. */
struct Index {
    std::int64_t nShared = 0;              ///< rows of the shared files it applies to
    std::vector<std::int64_t> positions;   ///< the stage row of each added row, ascending
    bool ok = false;
    std::string error;
    std::int64_t total() const { return nShared + static_cast<std::int64_t>(positions.size()); }
};

/** "" when @p idx is consistent: ascending, distinct, every position below the total. */
inline std::string validate(const Index& idx)
{
    if (idx.nShared < 0) return "a negative shared row count";
    const std::int64_t total = idx.total();
    for (std::size_t k = 0; k < idx.positions.size(); ++k) {
        const std::int64_t p = idx.positions[k];
        if (p < 0 || p >= total) return "an added row outside the stage (" + std::to_string(p) + " of " + std::to_string(total) + ")";
        if (k > 0 && p <= idx.positions[k - 1]) return "added rows not in ascending order";
    }
    return {};
}

namespace detail {
struct FileCloser { void operator()(std::FILE* f) const { if (f) std::fclose(f); } };
using File = std::unique_ptr<std::FILE, FileCloser>;
inline File open(const std::string& path, const char* mode) { return File(std::fopen(path.c_str(), mode)); }
inline bool readAll(std::FILE* f, void* p, std::size_t n) { return n == 0 || std::fread(p, 1, n, f) == n; }
inline bool writeAll(std::FILE* f, const void* p, std::size_t n) { return n == 0 || std::fwrite(p, 1, n, f) == n; }
/** Copies @p n bytes from @p in to @p out through @p buf. */
inline bool copyBytes(std::FILE* in, std::FILE* out, std::int64_t n, std::vector<char>& buf)
{
    while (n > 0) {
        const std::size_t chunk = static_cast<std::size_t>(std::min<std::int64_t>(n, static_cast<std::int64_t>(buf.size())));
        if (!readAll(in, buf.data(), chunk) || !writeAll(out, buf.data(), chunk)) return false;
        n -= static_cast<std::int64_t>(chunk);
    }
    return true;
}
inline std::int64_t fileSize(const std::string& path)
{
    std::error_code ec;
    const auto s = std::filesystem::file_size(path, ec);
    return ec ? -1 : static_cast<std::int64_t>(s);
}
inline bool flushClose(File& f)
{
    std::FILE* raw = f.release();
    const bool ok = std::fflush(raw) == 0;
    return (std::fclose(raw) == 0) && ok;
}
} // namespace detail

inline Index readIndex(const std::string& path)
{
    Index idx;
    detail::File f = detail::open(path, "rb");
    if (!f) { idx.error = "cannot open " + path; return idx; }
    char magic[4];
    std::uint32_t version = 0;
    std::int64_t nAdded = 0;
    if (!detail::readAll(f.get(), magic, 4) || std::memcmp(magic, kMagic, 4) != 0) { idx.error = path + " is not an added-rows index"; return idx; }
    if (!detail::readAll(f.get(), &version, 4) || version != kVersion) {
        idx.error = path + ": added-rows index version " + std::to_string(version) + " is not known to this program";
        return idx;
    }
    if (!detail::readAll(f.get(), &idx.nShared, 8) || !detail::readAll(f.get(), &nAdded, 8) || nAdded < 0) {
        idx.error = path + ": truncated header";
        return idx;
    }
    // The size check divides: a damaged count cannot overflow 8 * nAdded into a match.
    const std::int64_t size = detail::fileSize(path);
    if (size < 24 || (size - 24) % 8 != 0 || (size - 24) / 8 != nAdded) { idx.error = path + ": holds " + std::to_string(size) + " bytes, its header says " + std::to_string(nAdded) + " added rows"; return idx; }
    idx.positions.resize(static_cast<std::size_t>(nAdded));
    if (!detail::readAll(f.get(), idx.positions.data(), static_cast<std::size_t>(nAdded) * 8)) { idx.error = path + ": truncated"; return idx; }
    idx.error = validate(idx);
    if (!idx.error.empty()) { idx.error = path + ": " + idx.error; return idx; }
    idx.ok = true;
    return idx;
}

inline bool writeIndex(const std::string& path, const Index& idx, std::string* error = nullptr)
{
    const std::string why = validate(idx);
    if (!why.empty()) { if (error) *error = why; return false; }
    detail::File f = detail::open(path, "wb");
    if (!f) { if (error) *error = "cannot write " + path; return false; }
    const std::int64_t nAdded = static_cast<std::int64_t>(idx.positions.size());
    const bool ok = detail::writeAll(f.get(), kMagic, 4) && detail::writeAll(f.get(), &kVersion, 4)
                    && detail::writeAll(f.get(), &idx.nShared, 8) && detail::writeAll(f.get(), &nAdded, 8)
                    && detail::writeAll(f.get(), idx.positions.data(), idx.positions.size() * 8)
                    && detail::flushClose(f);
    if (!ok && error) *error = "cannot write " + path;
    return ok;
}

// ── names ──────────────────────────────────────────────────────────────────

/** <base>.addrows.<g>.<stage>, @p base with its directory. */
inline std::string indexPath(const std::string& base, int group, const std::string& stage)
{
    return base + "." + kIndexType + "." + std::to_string(group) + "." + stage;
}

/** The delta of the shared file @p sharedPath ("<dir>/<base>.<type>[.<method>].<g>") for
 *  @p stage: "<dir>/<base>.<type>add[.<method>].<g>.<stage>"; "" when the name is not one. */
inline std::string deltaPathFor(const std::string& sharedPath, const std::string& stage)
{
    const std::filesystem::path p(sharedPath);
    const custody::Anchor a = custody::parseAnchor(p.filename().string());
    if (!a.ok || !a.suffix.empty() || !overlayType(a.type)) return {};
    const std::string dir = p.has_parent_path() ? p.parent_path().string() + "/" : std::string();
    std::string name = a.base + "." + deltaType(a.type);
    if (!a.method.empty()) name += "." + a.method;
    return dir + name + "." + std::to_string(a.group) + "." + stage;
}

/** The file a program builds to read the stage's rows of @p sharedPath: "<shared>.<stage>.merged". */
inline std::string mergedPathFor(const std::string& sharedPath, const std::string& stage)
{
    return sharedPath + "." + stage + ".merged";
}

/** The type token of a shared path ("" when it is not a name custody reads). */
inline std::string typeOf(const std::string& sharedPath)
{
    const custody::Anchor a = custody::parseAnchor(std::filesystem::path(sharedPath).filename().string());
    return a.ok ? a.type : std::string();
}

// ── geometry ───────────────────────────────────────────────────────────────

/** The record size of @p sharedPath, which holds @p nShared records after @p header bytes;
 *  -1 when the size is not a whole number of records (or there are none to tell from). */
inline std::int64_t recordBytes(const std::string& sharedPath, std::int64_t header, std::int64_t nShared)
{
    const std::int64_t size = detail::fileSize(sharedPath);
    if (size < header || nShared <= 0) return -1;
    const std::int64_t body = size - header;
    return body % nShared == 0 ? body / nShared : -1;
}

/** Merges the shared file and the stage's delta into @p outPath: the stage's rows.
 *  The shared file holds idx.nShared records, the delta idx.positions.size(), both after the
 *  same @p header bytes (the delta's header is not trusted: the shared one is written). */
inline bool merge(const std::string& sharedPath, const std::string& deltaPath, std::int64_t header,
                  const Index& idx, const std::string& outPath, std::string* error = nullptr)
{
    auto fail = [&](const std::string& why) { if (error) *error = why; std::error_code ec; std::filesystem::remove(outPath, ec); return false; };
    if (!idx.ok) return fail("the added-rows index is not valid");
    const std::int64_t rec = recordBytes(sharedPath, header, idx.nShared);
    if (rec <= 0) return fail(sharedPath + " does not hold " + std::to_string(idx.nShared) + " records (the index's shared row count)");
    const std::int64_t nAdded = static_cast<std::int64_t>(idx.positions.size());
    if (detail::fileSize(deltaPath) != header + nAdded * rec)
        return fail(deltaPath + " does not hold the " + std::to_string(nAdded) + " added rows of " + sharedPath);
    detail::File sh = detail::open(sharedPath, "rb"), de = detail::open(deltaPath, "rb"), out = detail::open(outPath, "wb");
    if (!sh || !de || !out) return fail("cannot open " + (!sh ? sharedPath : !de ? deltaPath : outPath));
    std::vector<char> buf(static_cast<std::size_t>(std::max<std::int64_t>(rec, 8 << 20)));
    if (!detail::copyBytes(sh.get(), out.get(), header, buf)) return fail("cannot read " + sharedPath);
    if (core::fseek64(de.get(), header, SEEK_SET) != 0) return fail("cannot read " + deltaPath);
    std::int64_t row = 0;                              // stage row written next
    for (const std::int64_t p : idx.positions) {
        if (!detail::copyBytes(sh.get(), out.get(), (p - row) * rec, buf)) return fail("cannot read " + sharedPath);
        if (!detail::copyBytes(de.get(), out.get(), rec, buf)) return fail("cannot read " + deltaPath);
        row = p + 1;
    }
    if (!detail::copyBytes(sh.get(), out.get(), (idx.total() - row) * rec, buf)) return fail("cannot read " + sharedPath);
    if (!detail::flushClose(out)) return fail("cannot write " + outPath);
    return true;
}

/** What split() wrote. */
struct SplitResult {
    bool ok = false;
    bool deltaChanged = false;         ///< an added row differs from @p deltaPath: @p deltaOut was written
    bool sharedChanged = false;        ///< a shared row differs: @p sharedOut was written
    std::int64_t addedChanged = 0;     ///< how many added rows differ (all of them when @p deltaPath is unreadable)
    std::int64_t rowsChanged = 0;      ///< how many shared rows differ
    std::string error;
};

/** Splits @p mergedPath (the stage's rows, idx.total() records after @p header bytes) back into
 *  the added rows and the shared ones, writing each half only where it changed: @p deltaOut when
 *  an added row differs from the current delta @p deltaPath (or that is missing or not of the
 *  index's added rows), @p sharedOut when a shared row differs from @p sharedPath.  A file not
 *  written is not created.  A save that moved only the group's rows thus leaves the delta as it
 *  is, and one that moved only the added rows leaves the group's files. */
inline SplitResult split(const std::string& mergedPath, const std::string& sharedPath, const std::string& deltaPath,
                         std::int64_t header, const Index& idx, const std::string& deltaOut, const std::string& sharedOut)
{
    SplitResult r;
    std::error_code ec;
    auto fail = [&](const std::string& why) {
        r = SplitResult();
        r.error = why;
        std::filesystem::remove(deltaOut, ec); std::filesystem::remove(sharedOut, ec);
        return r;
    };
    if (!idx.ok) return fail("the added-rows index is not valid");
    const std::int64_t rec = recordBytes(sharedPath, header, idx.nShared);
    if (rec <= 0) return fail(sharedPath + " does not hold " + std::to_string(idx.nShared) + " records (the index's shared row count)");
    if (detail::fileSize(mergedPath) != header + idx.total() * rec)
        return fail(mergedPath + " does not hold the stage's " + std::to_string(idx.total()) + " rows");
    const std::int64_t nAdded = static_cast<std::int64_t>(idx.positions.size());
    // pass 1: which rows changed (nothing is written)
    {
        detail::File me = detail::open(mergedPath, "rb"), sh = detail::open(sharedPath, "rb");
        if (!me || !sh) return fail("cannot open " + (!me ? mergedPath : sharedPath));
        detail::File de;
        if (!deltaPath.empty() && detail::fileSize(deltaPath) == header + nAdded * rec) de = detail::open(deltaPath, "rb");
        std::vector<char> a(static_cast<std::size_t>(rec)), b(static_cast<std::size_t>(rec));
        std::vector<char> hm(static_cast<std::size_t>(header)), hs(static_cast<std::size_t>(header));
        if (!detail::readAll(me.get(), hm.data(), hm.size()) || !detail::readAll(sh.get(), hs.data(), hs.size()))
            return fail("cannot read the headers");
        if (hm != hs) return fail(mergedPath + " and " + sharedPath + " have different headers");
        if (de) {
            std::vector<char> hd(static_cast<std::size_t>(header));
            if (!detail::readAll(de.get(), hd.data(), hd.size()) || hd != hm) de.reset();
        }
        std::size_t k = 0;
        for (std::int64_t row = 0; row < idx.total(); ++row) {
            if (!detail::readAll(me.get(), a.data(), a.size())) return fail("cannot read " + mergedPath);
            if (k < idx.positions.size() && idx.positions[k] == row) {
                ++k;
                if (!de) { ++r.addedChanged; continue; }
                if (!detail::readAll(de.get(), b.data(), b.size())) { de.reset(); ++r.addedChanged; continue; }
                if (std::memcmp(a.data(), b.data(), a.size()) != 0) ++r.addedChanged;
            } else {
                if (!detail::readAll(sh.get(), b.data(), b.size())) return fail("cannot read " + sharedPath);
                if (std::memcmp(a.data(), b.data(), a.size()) != 0) ++r.rowsChanged;
            }
        }
    }
    // pass 2: the delta, when an added row changed (only those rows are read)
    if (r.addedChanged > 0 || (nAdded == 0 && detail::fileSize(deltaPath) != header)) {
        detail::File me = detail::open(mergedPath, "rb"), de = detail::open(deltaOut, "wb");
        if (!me || !de) return fail("cannot open " + (!me ? mergedPath : deltaOut));
        std::vector<char> a(static_cast<std::size_t>(std::max<std::int64_t>(rec, header)));
        if (!detail::readAll(me.get(), a.data(), static_cast<std::size_t>(header))
            || !detail::writeAll(de.get(), a.data(), static_cast<std::size_t>(header)))
            return fail("cannot write " + deltaOut);
        for (const std::int64_t p : idx.positions) {
            if (core::fseek64(me.get(), header + p * rec, SEEK_SET) != 0 || !detail::readAll(me.get(), a.data(), static_cast<std::size_t>(rec)))
                return fail("cannot read " + mergedPath);
            if (!detail::writeAll(de.get(), a.data(), static_cast<std::size_t>(rec))) return fail("cannot write " + deltaOut);
        }
        if (!detail::flushClose(de)) return fail("cannot write " + deltaOut);
        r.deltaChanged = true;
    }
    // pass 3: the shared rows, when one changed
    if (r.rowsChanged > 0) {
        detail::File me = detail::open(mergedPath, "rb"), out = detail::open(sharedOut, "wb");
        if (!me || !out) return fail("cannot open " + (!me ? mergedPath : sharedOut));
        std::vector<char> buf(static_cast<std::size_t>(std::max<std::int64_t>(rec, 8 << 20)));
        if (!detail::copyBytes(me.get(), out.get(), header, buf)) return fail("cannot read " + mergedPath);
        std::int64_t row = 0;
        for (const std::int64_t p : idx.positions) {
            if (!detail::copyBytes(me.get(), out.get(), (p - row) * rec, buf)) return fail("cannot read " + mergedPath);
            if (core::fseek64(me.get(), rec, SEEK_CUR) != 0) return fail("cannot read " + mergedPath);
            row = p + 1;
        }
        if (!detail::copyBytes(me.get(), out.get(), (idx.total() - row) * rec, buf)) return fail("cannot read " + mergedPath);
        if (!detail::flushClose(out)) return fail("cannot write " + sharedOut);
        r.sharedChanged = true;
    }
    r.ok = true;
    return r;
}

/** Writes the delta of @p rows (the stage's rows, idx.total() records of @p rec bytes,
 *  in memory) to @p deltaOut: @p header, then the added rows in stage order. */
inline bool writeDelta(const std::string& deltaOut, const std::vector<char>& headerBytesOf, const char* rows,
                       std::int64_t rec, const Index& idx, std::string* error = nullptr)
{
    detail::File f = detail::open(deltaOut, "wb");
    if (!f) { if (error) *error = "cannot write " + deltaOut; return false; }
    bool ok = detail::writeAll(f.get(), headerBytesOf.data(), headerBytesOf.size());
    for (std::size_t k = 0; ok && k < idx.positions.size(); ++k)
        ok = detail::writeAll(f.get(), rows + idx.positions[k] * rec, static_cast<std::size_t>(rec));
    ok = ok && detail::flushClose(f);
    if (!ok && error) *error = "cannot write " + deltaOut;
    return ok;
}

// ── a stage with its own full files: which of its rows did it add? ──────────

/** Rows of a stage that holds its own full .res (@p ownTimes) against the shared .res
 *  (@p sharedTimes): both in time order, every shared row in the stage once, at the same time.
 *  ok when the stage's rows are the shared ones with rows inserted; `added` then holds the
 *  stage row of each inserted row.  Not ok when a shared row is missing from the stage or has
 *  moved (a realign in the stage alone): the stage cannot be an overlay as it is. */
struct Alignment {
    bool ok = false;
    std::vector<std::int64_t> added;
    std::string error;
};

inline Alignment alignByTimes(const std::vector<std::int64_t>& sharedTimes, const std::vector<std::int64_t>& ownTimes)
{
    Alignment a;
    std::size_t j = 0;
    for (std::size_t i = 0; i < ownTimes.size(); ++i) {
        if (j < sharedTimes.size() && ownTimes[i] == sharedTimes[j]) { ++j; continue; }
        if (j < sharedTimes.size() && ownTimes[i] > sharedTimes[j]) {
            a.error = "shared row " + std::to_string(j) + " (time " + std::to_string(sharedTimes[j])
                      + ") is not in the stage at its time: it was moved or removed there";
            return a;
        }
        a.added.push_back(static_cast<std::int64_t>(i));
    }
    if (j != sharedTimes.size()) {
        a.error = std::to_string(sharedTimes.size() - j) + " shared row(s) from time " + std::to_string(sharedTimes[j])
                  + " on are not in the stage";
        return a;
    }
    a.ok = true;
    return a;
}

/** alignByTimes matches each shared row to the FIRST stage row at its time.  Where the stage holds
 *  more rows at a time than the group does -- an added row at a shared row's time, as a residual
 *  at its collision row's time is -- that can be the added row.  Within each such tie this picks,
 *  for each shared row in order, the first stage row left at that time that @p same(stageRow,
 *  sharedRow) says IS it (its record), keeping the rows' order; where none does, the first left.
 *  @p a must be alignByTimes(@p sharedTimes, @p ownTimes) and ok; returned unchanged otherwise. */
inline Alignment resolveTies(const std::vector<std::int64_t>& sharedTimes, const std::vector<std::int64_t>& ownTimes,
                             const Alignment& a, const std::function<bool(std::int64_t, std::int64_t)>& same)
{
    if (!a.ok || ownTimes.size() != sharedTimes.size() + a.added.size()) return a;
    Alignment out;
    out.ok = true;
    std::size_t i = 0, j = 0;
    while (i < ownTimes.size()) {
        const std::int64_t t = ownTimes[i];
        std::size_t i1 = i, j1 = j;
        while (i1 < ownTimes.size() && ownTimes[i1] == t) ++i1;
        while (j1 < sharedTimes.size() && sharedTimes[j1] == t) ++j1;
        const std::size_t k = i1 - i, m = j1 - j;
        if (m > k) return a;                                   // not an alignment of these times
        std::vector<bool> isShared(k, false);
        std::size_t from = i;
        for (std::size_t jj = j; jj < j1; ++jj) {
            const std::size_t last = i1 - (j1 - jj);           // leave a row for each shared row after
            std::size_t pick = from;
            if (k > m)
                for (std::size_t p = from; p <= last; ++p)
                    if (same(static_cast<std::int64_t>(p), static_cast<std::int64_t>(jj))) { pick = p; break; }
            isShared[pick - i] = true;
            from = pick + 1;
        }
        for (std::size_t p = i; p < i1; ++p)
            if (!isShared[p - i]) out.added.push_back(static_cast<std::int64_t>(p));
        i = i1; j = j1;
    }
    if (j != sharedTimes.size()) return a;
    return out;
}

/** How many of the shared rows of @p ownPath (a stage's own full file: idx.total() records after
 *  @p header bytes) differ from @p sharedPath's; -1 when the files cannot be read as such. */
inline std::int64_t sharedRowsDiffering(const std::string& ownPath, const std::string& sharedPath,
                                        std::int64_t header, const Index& idx)
{
    const std::int64_t rec = recordBytes(sharedPath, header, idx.nShared);
    if (rec <= 0 || detail::fileSize(ownPath) != header + idx.total() * rec) return -1;
    detail::File o = detail::open(ownPath, "rb"), s = detail::open(sharedPath, "rb");
    if (!o || !s) return -1;
    std::vector<char> a(static_cast<std::size_t>(std::max<std::int64_t>(rec, header))), b(a.size());
    if (!detail::readAll(o.get(), a.data(), static_cast<std::size_t>(header))
        || !detail::readAll(s.get(), b.data(), static_cast<std::size_t>(header))) return -1;
    if (std::memcmp(a.data(), b.data(), static_cast<std::size_t>(header)) != 0) return idx.nShared;   // another geometry
    std::int64_t differ = 0;
    std::size_t k = 0;
    for (std::int64_t row = 0; row < idx.total(); ++row) {
        if (!detail::readAll(o.get(), a.data(), static_cast<std::size_t>(rec))) return -1;
        if (k < idx.positions.size() && idx.positions[k] == row) { ++k; continue; }
        if (!detail::readAll(s.get(), b.data(), static_cast<std::size_t>(rec))) return -1;
        if (std::memcmp(a.data(), b.data(), static_cast<std::size_t>(rec)) != 0) ++differ;
    }
    return differ;
}

/** Extracts the added rows of @p ownPath (a stage's own full file) into @p deltaOut. */
inline bool extractDelta(const std::string& ownPath, std::int64_t header, std::int64_t rec, const Index& idx,
                         const std::string& deltaOut, std::string* error = nullptr)
{
    auto fail = [&](const std::string& why) { if (error) *error = why; std::error_code ec; std::filesystem::remove(deltaOut, ec); return false; };
    if (detail::fileSize(ownPath) != header + idx.total() * rec) return fail(ownPath + " does not hold the stage's rows");
    detail::File o = detail::open(ownPath, "rb"), d = detail::open(deltaOut, "wb");
    if (!o || !d) return fail("cannot open " + (!o ? ownPath : deltaOut));
    std::vector<char> buf(static_cast<std::size_t>(std::max<std::int64_t>(rec, header)));
    if (!detail::readAll(o.get(), buf.data(), static_cast<std::size_t>(header))
        || !detail::writeAll(d.get(), buf.data(), static_cast<std::size_t>(header))) return fail("cannot copy the header");
    for (const std::int64_t p : idx.positions) {
        if (core::fseek64(o.get(), header + p * rec, SEEK_SET) != 0
            || !detail::readAll(o.get(), buf.data(), static_cast<std::size_t>(rec))
            || !detail::writeAll(d.get(), buf.data(), static_cast<std::size_t>(rec))) return fail("cannot copy row " + std::to_string(p));
    }
    if (!detail::flushClose(d)) return fail("cannot write " + deltaOut);
    return true;
}

} // namespace addedrows
} // namespace neurosuite

#endif // NEUROSUITE_CORE_ADDEDROWS_HPP
