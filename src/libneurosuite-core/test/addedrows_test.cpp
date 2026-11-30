// addedrows_test.cpp -- a stage that adds rows keeps only those rows (addedrows.hpp).
//
//   * the index round-trips; a bad magic, version, size or order is refused;
//   * the names: <base>.<type>add[.<method>].<g>.<stage>, <shared>.<stage>.merged, the index;
//   * merge = the shared rows with the added ones inserted, for a .res (8-byte records), a .spk
//     (records of 2*samples*channels bytes) and a binary .fet (a 4-byte header) -- compared with
//     the stage's rows built here independently; an added row first, last and side by side;
//     NEGATIVE CONTROLS: a delta of the wrong size, a shared file of another row count: refused,
//     nothing written;
//   * split of an unchanged merged file: the delta byte for byte, the shared file NOT rewritten;
//     a shared row changed in the merged file (a realign): the shared file written with it and
//     the count of changed rows; merge(split) == the merged file;
//   * alignByTimes: inserted rows found; a moved or missing shared row refused;
//   * sharedRowsDiffering and extractDelta on a stage's own full file (the compactor's checks).
// Own main; writes scratch files in the working directory.
#include <neurosuite/core/addedrows.hpp>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace ar = neurosuite::addedrows;
namespace fs = std::filesystem;

static int g_fail = 0, g_ran = 0;
static void check(bool ok, const std::string& what)
{
    ++g_ran;
    std::printf("%s %s\n", ok ? "  ok:" : "FAIL:", what.c_str());
    if (!ok) ++g_fail;
}
static std::vector<char> slurp(const std::string& p)
{
    std::ifstream in(p, std::ios::binary);
    return std::vector<char>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
static void spit(const std::string& p, const std::vector<char>& b)
{
    std::ofstream o(p, std::ios::binary); o.write(b.data(), static_cast<std::streamsize>(b.size()));
}
/** A file of @p n records of @p rec bytes after @p header, record r filled with (seed + r). */
static std::vector<char> records(std::int64_t n, std::int64_t rec, std::int64_t header, int seed)
{
    std::vector<char> b(static_cast<std::size_t>(header + n * rec));
    for (std::int64_t h = 0; h < header; ++h) b[static_cast<std::size_t>(h)] = static_cast<char>(0x40 + h);
    for (std::int64_t r = 0; r < n; ++r)
        for (std::int64_t k = 0; k < rec; ++k)
            b[static_cast<std::size_t>(header + r * rec + k)] = static_cast<char>((seed + r * 7 + k) & 0x7f);
    return b;
}
/** The stage's rows built by hand: shared rows with delta rows at @p pos. */
static std::vector<char> stageOf(const std::vector<char>& shared, const std::vector<char>& delta, std::int64_t rec,
                                 std::int64_t header, const std::vector<std::int64_t>& pos)
{
    std::vector<char> out(shared.begin(), shared.begin() + header);
    const std::int64_t nShared = (static_cast<std::int64_t>(shared.size()) - header) / rec;
    std::int64_t s = 0; std::size_t k = 0;
    for (std::int64_t row = 0; row < nShared + static_cast<std::int64_t>(pos.size()); ++row) {
        const char* src = (k < pos.size() && pos[k] == row) ? &delta[static_cast<std::size_t>(header + rec * static_cast<std::int64_t>(k++))]
                                                          : &shared[static_cast<std::size_t>(header + rec * s++)];
        out.insert(out.end(), src, src + rec);
    }
    return out;
}

int main()
{
    const fs::path dir = fs::temp_directory_path()
        / ("addedrows_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    const std::string d = dir.string() + "/";

    // ── index ──
    ar::Index idx; idx.nShared = 10; idx.positions = {0, 4, 5, 11}; idx.ok = true;
    std::string err;
    check(ar::writeIndex(d + "s.addrows.8.rs", idx, &err), "index written");
    const ar::Index back = ar::readIndex(d + "s.addrows.8.rs");
    check(back.ok && back.nShared == 10 && back.positions == idx.positions && back.total() == 14, "index read back");
    {
        ar::Index bad = idx; bad.positions = {3, 2};
        bool wrote = ar::writeIndex(d + "bad", bad, &err);
        check(!wrote && err.find("ascending") != std::string::npos, "NEGATIVE CONTROL: rows out of order are refused: " + err);
        bad.positions = {14}; err.clear();
        wrote = ar::writeIndex(d + "bad", bad, &err);
        check(!wrote && err.find("outside") != std::string::npos, "NEGATIVE CONTROL: a row past the stage's last is refused: " + err);
        std::vector<char> b = slurp(d + "s.addrows.8.rs");
        b[0] = 'X'; spit(d + "m", b);
        check(!ar::readIndex(d + "m").ok, "NEGATIVE CONTROL: a bad magic is refused");
        b = slurp(d + "s.addrows.8.rs"); b[4] = 2; spit(d + "v", b);
        const ar::Index v = ar::readIndex(d + "v");
        check(!v.ok && v.error.find("version 2") != std::string::npos, "NEGATIVE CONTROL: a version this program does not know is refused: " + v.error);
        b = slurp(d + "s.addrows.8.rs"); b.pop_back(); spit(d + "t", b);
        check(!ar::readIndex(d + "t").ok, "NEGATIVE CONTROL: a truncated index is refused");
    }

    // ── names ──
    check(ar::deltaPathFor("/x/rat.spk.stderiv_C5.8", "rs") == "/x/rat.spkadd.stderiv_C5.8.rs"
          && ar::deltaPathFor("rat.res.stderiv_S3.8", "cur_rw") == "rat.resadd.stderiv_S3.8.cur_rw"
          && ar::deltaPathFor("rat.fet.8", "rs") == "rat.fetadd.8.rs"
          && ar::deltaPathFor("rat.clu.standard.8", "rs").empty() && ar::deltaPathFor("rat.spk.standard.8.cur", "rs").empty(),
          "delta names: <base>.<type>add[.<method>].<g>.<stage>; none for a .clu or a tagged file");
    check(ar::mergedPathFor("/x/rat.spk.standard.8", "rs") == "/x/rat.spk.standard.8.rs.merged"
          && ar::indexPath("/x/rat", 8, "rs") == "/x/rat.addrows.8.rs", "merged and index names");
    check(neurosuite::custody::parseAnchor("rat.spk.stderiv_C5.8.rs.merged").method == "stderiv_C5",
          "a merged file's method is read from its name (methodOfLive's rule)");

    // ── merge / split, for three layouts ──
    struct Layout { const char* type; std::int64_t rec, header; };
    for (const Layout L : {Layout{"res", 8, 0}, Layout{"spk", 2 * 32 * 4, 0}, Layout{"fet", 8 * 5, 4}}) {
        const std::string t = L.type;
        const std::string shared = d + "rat." + t + ".standard.8";
        const std::vector<char> sh = records(10, L.rec, L.header, 3);
        spit(shared, sh);
        // the delta: header + 4 added rows (stage rows 0, 4, 5 and 13 = last)
        ar::Index ix; ix.nShared = 10; ix.positions = {0, 4, 5, 13}; ix.ok = true;
        std::vector<char> de = records(4, L.rec, L.header, 90);
        std::copy(sh.begin(), sh.begin() + L.header, de.begin());
        const std::string delta = ar::deltaPathFor(shared, "rs");
        spit(delta, de);
        const std::string merged = ar::mergedPathFor(shared, "rs");
        for (const char* f : {"delta.out", "shared.out", "delta2.out", "shared2.out", "out"}) fs::remove(d + f);
        bool ok = ar::merge(shared, delta, L.header, ix, merged, &err);
        const std::vector<char> stage = stageOf(sh, de, L.rec, L.header, ix.positions);
        check(ok && slurp(merged) == stage, t + ": merge = the shared rows with the added ones at 0, 4, 5 and the last row");
        // split unchanged
        const ar::SplitResult s0 = ar::split(merged, shared, delta, L.header, ix, d + "delta.out", d + "shared.out");
        check(s0.ok && !s0.sharedChanged && !s0.deltaChanged && !fs::exists(d + "delta.out") && !fs::exists(d + "shared.out"),
              t + ": split of the unchanged stage: neither the delta nor the shared file is rewritten");
        // NEGATIVE CONTROL: without the current delta every added row counts as changed
        const ar::SplitResult sn = ar::split(merged, shared, "", L.header, ix, d + "delta.out", d + "shared.out");
        check(sn.ok && sn.deltaChanged && sn.addedChanged == 4 && slurp(d + "delta.out") == de && !fs::exists(d + "shared.out"),
              t + ": NEGATIVE CONTROL: with no current delta, the delta is written (byte for byte), the shared file not");
        fs::remove(d + "delta.out");
        // a shared row changed in the stage (a realign): stage row 6 is shared row 3
        std::vector<char> m = stage;
        m[static_cast<std::size_t>(L.header + 6 * L.rec)] ^= 0x55;
        spit(merged, m);
        const ar::SplitResult s1 = ar::split(merged, shared, delta, L.header, ix, d + "delta.out", d + "shared.out");
        std::vector<char> want = sh; want[static_cast<std::size_t>(L.header + 3 * L.rec)] ^= 0x55;
        check(s1.ok && s1.sharedChanged && s1.rowsChanged == 1 && slurp(d + "shared.out") == want
              && !s1.deltaChanged && !fs::exists(d + "delta.out"),
              t + ": a shared row changed in the stage: the shared file written with it (1 row), the delta not rewritten");
        ok = ar::merge(d + "shared.out", delta, L.header, ix, d + "again", &err);
        check(ok && slurp(d + "again") == m, t + ": merge(split(stage)) == the stage");
        // an added row changed (the last): only the delta
        m = stage; m[static_cast<std::size_t>(L.header + 13 * L.rec)] ^= 0x11; spit(merged, m);
        const ar::SplitResult s2 = ar::split(merged, shared, delta, L.header, ix, d + "delta2.out", d + "shared2.out");
        std::vector<char> wantDelta = de; wantDelta[static_cast<std::size_t>(L.header + 3 * L.rec)] ^= 0x11;
        check(s2.ok && !s2.sharedChanged && s2.deltaChanged && s2.addedChanged == 1 && slurp(d + "delta2.out") == wantDelta
              && !fs::exists(d + "shared2.out"),
              t + ": an added row changed: the delta holds it (1 row), the shared file is not rewritten");
        // negative controls
        std::vector<char> shortDelta = de; shortDelta.resize(shortDelta.size() - 1); spit(d + "short", shortDelta);
        err.clear(); ok = ar::merge(shared, d + "short", L.header, ix, d + "out", &err);
        check(!ok && !fs::exists(d + "out"), t + ": NEGATIVE CONTROL: a delta of the wrong size is refused, nothing written: " + err);
        ar::Index other = ix; other.nShared = 9;
        err.clear(); ok = ar::merge(shared, delta, L.header, other, d + "out", &err);
        check(!ok && !fs::exists(d + "out"), t + ": NEGATIVE CONTROL: an index for another shared row count is refused: " + err);
    }

    // ── a stage with its own full files ──
    {
        const std::vector<std::int64_t> shared = {10, 20, 30, 40, 50};
        const ar::Alignment a = ar::alignByTimes(shared, {5, 10, 20, 25, 25, 30, 40, 50, 60});
        check(a.ok && a.added == std::vector<std::int64_t>({0, 3, 4, 8}), "alignByTimes: the inserted rows (first, two together, last)");
        const ar::Alignment moved = ar::alignByTimes(shared, {10, 21, 30, 40, 50});
        check(!moved.ok && moved.error.find("time 20") != std::string::npos, "NEGATIVE CONTROL: a shared row moved in the stage: refused: " + moved.error);
        // a tie: an added row at a shared row's time, BEFORE it (a residual at its collision's time)
        {
            const std::vector<std::int64_t> st = {10, 20, 30}, ot = {10, 20, 20, 30};
            const ar::Alignment byTime = ar::alignByTimes(st, ot);
            check(byTime.ok && byTime.added == std::vector<std::int64_t>({2}),
                  "NEGATIVE CONTROL: by time alone, the second row at time 20 is taken for the added one");
            // stage row 1 is the added one: only stage row 2's record is shared row 1's
            const ar::Alignment tied = ar::resolveTies(st, ot, byTime, [](std::int64_t p, std::int64_t j) { return !(j == 1 && p == 1); });
            check(tied.ok && tied.added == std::vector<std::int64_t>({1}), "resolveTies: the row whose record is not the shared row's is the added one");
            const ar::Alignment none = ar::resolveTies(st, ot, byTime, [](std::int64_t, std::int64_t) { return false; });
            check(none.ok && none.added == byTime.added, "resolveTies: no record matches -- the order by time is kept");
            const std::vector<std::int64_t> st2 = {5, 5}, ot2 = {5, 5, 5};
            const ar::Alignment t2 = ar::resolveTies(st2, ot2, ar::alignByTimes(st2, ot2),
                                                     [](std::int64_t p, std::int64_t j) { return (j == 0 && p == 1) || (j == 1 && p == 2); });
            check(t2.ok && t2.added == std::vector<std::int64_t>({0}), "resolveTies: two shared rows in a tie of three, the first stage row added");
        }
        const ar::Alignment missing = ar::alignByTimes(shared, {10, 20, 30, 40});
        check(!missing.ok, "NEGATIVE CONTROL: a shared row missing from the stage: refused: " + missing.error);

        const std::int64_t rec = 16;
        const std::vector<char> sh = records(5, rec, 4, 1), add = records(2, rec, 4, 50);
        ar::Index ix; ix.nShared = 5; ix.positions = {1, 6}; ix.ok = true;
        std::vector<char> own = stageOf(sh, add, rec, 4, ix.positions);
        spit(d + "sh.fet.standard.1", sh); spit(d + "own", own);
        check(ar::sharedRowsDiffering(d + "own", d + "sh.fet.standard.1", 4, ix) == 0, "sharedRowsDiffering: 0 when the stage's shared rows are the shared file's");
        check(ar::extractDelta(d + "own", 4, rec, ix, d + "ext", &err) && slurp(d + "ext") == add,
              "extractDelta: the stage's added rows, with the header");
        own[static_cast<std::size_t>(4 + 3 * rec)] ^= 1; spit(d + "own", own);
        check(ar::sharedRowsDiffering(d + "own", d + "sh.fet.standard.1", 4, ix) == 1, "NEGATIVE CONTROL: one shared row realigned in the stage: 1");
    }

    fs::remove_all(dir);
    std::printf("%s (%d checks, %d failed)\n", g_fail ? "FAILED" : "OK", g_ran, g_fail);
    return g_fail ? 1 : 0;
}
