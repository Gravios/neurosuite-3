// neurofileio_robust_test.cpp — regression tests for the neurofileio readers'
// behaviour on files that are valid-but-unusual or corrupt: format detection,
// truncated and crafted headers, empty groups, malformed registries.  Every case
// here once returned garbage with ok=true or threw out of a reader.
// Self-contained (own main, check-based); built when NS_BUILD_TESTS=ON.
//
// Usage: neurofileio_robust_test   (no args; writes scratch files in CWD)

#include "neurosuite/core/neurofileio.h"
#include "neurosuite/core/template_generate.hpp"   // templategen::readResAny
#include "neurosuite/core/addedrows.hpp"
#include "neurosuite/core/noise_stats.hpp"
#include "neurosuite/core/pca_projection.hpp"
#include "neurosuite/core/pcatree.hpp"

#include <cmath>
#include <cstdint>
#include <iterator>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <fstream>
#include <string>
#include <tuple>
#include <vector>

static int g_fail = 0;
static int g_ran  = 0;
static void check(bool ok, const std::string& what) {
    ++g_ran;
    if (!ok) { std::printf("FAIL: %s\n", what.c_str()); ++g_fail; }
}

static void writeBytes(const std::string& path, const std::string& bytes) {
    std::ofstream os(path, std::ios::binary);
    os.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// ── 1. .res text/binary detection ───────────────────────────────────────────
static void testResDetection()
{
    using namespace neurofileio;
    // Binary .res whose first timestamp is 50: low byte 0x32 == '2'.  The old
    // "first byte is not an ASCII digit" rule read it as text.
    {
        const std::string rp = "nfio_rob_res50.tmp.res", cp = "nfio_rob_res50.tmp.clu";
        const std::vector<int64_t> t = {50, 130, 1000, 32552, 7000000};
        check(writeResBinary(rp, t), "res50: writeResBinary");
        check(writeCluBinary(cp, 3, {2, 2, 3, 1, 2}), "res50: writeCluBinary");
        check(isBinaryClusterRes(rp), "res50: detected as binary");

        bool ok = false, bin = false;
        const std::vector<int64_t> a = readResAuto(rp, &ok, &bin);
        check(ok && bin && a == t, "res50: readResAuto returns the binary timestamps");

        ok = false;
        const std::vector<int64_t> b = neurosuite::templategen::readResAny(rp, &ok);
        check(ok && b == t, "res50: templategen::readResAny returns the binary timestamps");

        const ClusterResData cr = readClusterRes(cp, rp);
        check(cr.ok && cr.binary && cr.times == t && cr.nClusters == 3 && cr.ids.size() == 5,
              "res50: readClusterRes reads the pair as binary");
        std::remove(rp.c_str()); std::remove(cp.c_str());
    }
    // Every first-byte value 0x30..0x39 ('0'..'9') as the first timestamp.
    {
        const std::string rp = "nfio_rob_resdigit.tmp.res";
        bool allOk = true;
        for (int64_t first = 0x30; first <= 0x39; ++first) {
            const std::vector<int64_t> t = {first, first + 256};
            writeResBinary(rp, t);
            bool ok = false;
            const std::vector<int64_t> a = readResAuto(rp, &ok);
            if (!isBinaryClusterRes(rp) || !ok || a != t) allOk = false;
        }
        check(allOk, "first timestamp low byte '0'..'9': all detected binary and read exactly");
        std::remove(rp.c_str());
    }
    // A single tiny binary timestamp (8 bytes; 7 zero bytes) is binary.
    {
        const std::string rp = "nfio_rob_restiny.tmp.res";
        writeResBinary(rp, {7});
        bool ok = false;
        const std::vector<int64_t> a = readResAuto(rp, &ok);
        check(isBinaryClusterRes(rp) && ok && a == std::vector<int64_t>{7},
              "single tiny binary timestamp read as binary");
        std::remove(rp.c_str());
    }
    // Text .res whose size is a multiple of 8 (and one with a leading space,
    // which the old first-byte rule called binary) stays text.
    {
        const std::string rp = "nfio_rob_restext.tmp.res";
        writeBytes(rp, "1\n2\n3\n4\n");                 // 8 bytes
        bool ok = false, bin = true;
        std::vector<int64_t> a = readResAuto(rp, &ok, &bin);
        check(ok && !bin && a == std::vector<int64_t>{1, 2, 3, 4}, "8-byte text .res read as text");

        writeBytes(rp, " 10\r\n 200\r\n-3\r\n");        // 16 bytes, leading space, CRLF
        ok = false; bin = true;
        a = readResAuto(rp, &ok, &bin);
        check(ok && !bin && a == std::vector<int64_t>{10, 200, -3},
              "16-byte text .res with leading space + CRLF read as text");
        std::remove(rp.c_str());
    }
    // Inconsistent files fail (ok=false, empty) instead of returning garbage.
    {
        const std::string rp = "nfio_rob_resbad.tmp.res";
        // Text-looking prefix, but a non-integer line later: strict text parse fails.
        std::string txt;
        for (int i = 0; i < 2000; ++i) txt += std::to_string(i) + "\n";
        txt += "12x\n";
        writeBytes(rp, txt);
        bool ok = true;
        std::vector<int64_t> a = readResAuto(rp, &ok);
        check(!ok && a.empty(), "text .res with a malformed line -> ok=false, empty");
        ok = true;
        a = neurosuite::templategen::readResAny(rp, &ok);
        check(!ok && a.empty(), "readResAny: malformed text -> ok=false");

        // Text with a stray non-text byte (size % 8 == 0) looks binary, but its
        // decoded values put ASCII in the high byte: rejected, not garbage.
        writeBytes(rp, "100\n200\n300\n40e\n");          // 16 bytes, 'e' outside the alphabet
        ok = true;
        a = readResAuto(rp, &ok);
        check(isBinaryClusterRes(rp) && !ok && a.empty(),
              "text with a stray byte looks binary but fails the plausibility check");

        // Binary-sized garbage that is not a multiple of 8 falls to text and fails.
        writeBytes(rp, std::string("\x32\x00\x00\x00\x00\x00\x00", 7));
        ok = true;
        a = readResAuto(rp, &ok);
        check(!ok && a.empty(), "7-byte binary-ish file -> ok=false");
        std::remove(rp.c_str());
    }
    // Empty file: zero spikes, ok.
    {
        const std::string rp = "nfio_rob_resempty.tmp.res";
        writeBytes(rp, "");
        bool ok = false;
        const std::vector<int64_t> a = readResAuto(rp, &ok);
        check(ok && a.empty(), "empty .res -> ok, zero spikes");
        std::remove(rp.c_str());
    }
}

// ── 2. .evt precision ───────────────────────────────────────────────────────
static void testEvtPrecision()
{
    using namespace neurofileio;
    const std::string ep = "nfio_rob_evt.tmp.evt";
    // 3 h into a session: the stream default (6 significant digits) wrote
    // 10800123.456789 ms as "1.08001e+07" -- 1 s resolution, scientific.
    const std::vector<EvtEntry> ev = {{10800123.456789, "stim on"}, {0.5, "start"}, {-2.25, "pre"}};
    check(writeEvt(ep, ev), "evt: writeEvt ok");
    std::ifstream in(ep); std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    check(all == "10800123.456789\tstim on\n0.500000\tstart\n-2.250000\tpre\n",
          "evt: %.6f ms (process_plxconvert convention), no scientific notation");
    bool ok = false;
    const std::vector<EvtEntry> r = readEvt(ep, &ok);
    check(ok && r.size() == 3 && std::fabs(r[0].timeMs - ev[0].timeMs) < 1e-6 && r[0].label == "stim on",
          "evt: re-read keeps sub-microsecond time + label");
    std::remove(ep.c_str());
}

// ── 4. .col: a truncated file is rejected, not returned as a prefix ─────────
static std::string colFile(uint32_t nRecords, uint32_t nTemplates, int recordsWritten)
{
    std::string b = "COL";
    b += '\x01';
    auto u32 = [&](uint32_t v) { b.append(reinterpret_cast<const char*>(&v), 4); };
    auto i32 = [&](int32_t v)  { b.append(reinterpret_cast<const char*>(&v), 4); };
    auto f32 = [&](float v)    { b.append(reinterpret_cast<const char*>(&v), 4); };
    u32(100); u32(nRecords); u32(nTemplates); u32(0); u32(0);
    b.append(8, '\0');                       // header pad -> 32 B
    b.append(32, '\0');                      // ColParams
    if (nTemplates < 1000)                    // (crafted huge counts: header only)
        b.append(static_cast<std::size_t>(nTemplates) * 24, '\0');
    for (int r = 0; r < recordsWritten; ++r) {
        const int64_t ts = 1000 + r; b.append(reinterpret_cast<const char*>(&ts), 8);
        i32(10 + r); i32(2); f32(0.5f); u32(1u /*accepted*/); f32(0.1f);
        i32(2); i32(-1); f32(0.f); f32(1.0f);
        i32(3); i32(4);  f32(0.f); f32(0.9f);
    }
    return b;
}
static void testColTruncation()
{
    using namespace neurofileio;
    const std::string cp = "nfio_rob.tmp.col";
    writeBytes(cp, colFile(3, 2, 3));
    bool ok = false;
    std::vector<ColDecomp> v = readColAccepted(cp, &ok);
    check(ok && v.size() == 3 && v[2].spikeIndex == 12, "col: complete file -> 3 accepted records, ok");

    std::string cut = colFile(3, 2, 3); cut.resize(cut.size() - 30);   // last record half-written
    writeBytes(cp, cut);
    ok = true;
    v = readColAccepted(cp, &ok);
    check(!ok && v.empty(), "col: truncated last record -> empty, ok=false (no 2-record prefix)");

    writeBytes(cp, colFile(3, 2, 1));        // header says 3 records, 1 present
    ok = true;
    v = readColAccepted(cp, &ok);
    check(!ok && v.empty(), "col: header declares more records than present -> empty, ok=false");

    writeBytes(cp, colFile(0, 0, 0));
    ok = false;
    v = readColAccepted(cp, &ok);
    check(ok && v.empty(), "col: valid zero-record file -> empty, ok=true");

    ok = true;
    v = readColAccepted("nfio_rob_missing.tmp.col", &ok);
    check(!ok && v.empty(), "col: missing file -> ok=false");
    std::remove(cp.c_str());
}

// ── 5. Crafted header counts: fail cleanly, never throw or over-allocate ─────
template <class F> static bool noThrow(F f) { try { f(); return true; } catch (...) { return false; } }

static void testCraftedHeaders()
{
    using namespace neurofileio;
    // .fet text: "-1" made reserve(size_t(-1)) throw length_error.
    {
        const std::string fp = "nfio_rob.tmp.fet";
        writeBytes(fp, "-1\n1 2 3\n");
        FetFile f;
        check(noThrow([&]{ f = readFet(fp); }) && !f.ok, "fet: header -1 -> ok=false, no throw");
        writeBytes(fp, "2000000000\n1 2 3\n4 5 6\n");     // would reserve 8 GB per row
        check(noThrow([&]{ f = readFet(fp); }) && f.ok && f.rows.size() == 2 && f.rows[1].size() == 3,
              "fet: absurd header count does not drive allocation");
        writeBytes(fp, "3\n1 2 3\n");
        f = readFet(fp);
        check(f.ok && f.nFeatures == 3 && f.rows.size() == 1, "fet: normal file unchanged");
        std::remove(fp.c_str());
    }
    // .wtl: "mean 4000000000000" used to reserve 16 TB of floats.
    {
        const std::string wp = "nfio_rob.tmp.wtl";
        writeBytes(wp, "wtl 2\nnode 0 1 drift-root -1 0 10 3\nmean 4000000000000 1 2\nstd 2 0.5 0.5\n");
        WtlForest w;
        check(noThrow([&]{ w = readWtl(wp); }) && w.ok && w.nodes.size() == 1 &&
              w.nodes[0].mean.empty() && w.nodes[0].std.size() == 2,
              "wtl: absurd mean count -> that line dropped, no throw");
        std::remove(wp.c_str());
    }
    // .eap: header nSpikes*nClasses far beyond the file -> fail before allocating.
    {
        const std::string ep = "nfio_rob.tmp.eap";
        auto eapHdr = [](uint32_t ns, uint32_t nc) {
            std::string b = "EAP"; b += '\x01';
            for (uint32_t v : {ns, nc, 0u, 0u}) b.append(reinterpret_cast<const char*>(&v), 4);
            b.append(12, '\0');
            return b;
        };
        writeBytes(ep, eapHdr(0xFFFFFFFFu, 0xFFFFFFFFu) + std::string(16, '\0'));
        EapFile e;
        check(noThrow([&]{ e = readEap(ep); }) && !e.ok, "eap: 2^64 cells declared, 16 present -> ok=false, no throw");
        writeBytes(ep, eapHdr(3, 2) + std::string(5, '\0'));   // one cell short
        check(!readEap(ep).ok, "eap: one cell short -> ok=false");
        writeBytes(ep, eapHdr(3, 2) + std::string(6, '\x7f'));
        e = readEap(ep);
        check(e.ok && e.nSpikes == 3 && e.nClasses == 2 && e.cells.size() == 6, "eap: exact body ok");
        writeBytes(ep, eapHdr(0, 0x90000000u));                  // 0 spikes, nClasses > INT_MAX
        check(!readEap(ep).ok, "eap: nClasses beyond int -> ok=false");
        writeBytes(ep, std::string("EAP\x01\x01\x00", 6));      // header cut short
        check(noThrow([&]{ e = readEap(ep); }) && !e.ok, "eap: truncated header -> ok=false");
        std::remove(ep.c_str());
    }
    // .col: n_records = 2^32-1 with a tiny file -> fail before reserving.
    {
        const std::string cp = "nfio_rob_big.tmp.col";
        writeBytes(cp, colFile(0xFFFFFFFFu, 0xFFFFFFFFu, 0));
        bool ok = true;
        std::vector<ColDecomp> v;
        check(noThrow([&]{ v = readColAccepted(cp, &ok); }) && !ok && v.empty(),
              "col: 2^32-1 records + templates declared -> ok=false, no throw");
        std::remove(cp.c_str());
    }
}

// ── 6. Zero-spike binary .fet round-trips ───────────────────────────────────
static void testEmptyFetBinary()
{
    using namespace neurofileio;
    const std::string fp = "nfio_rob_empty.tmp.fet";
    check(writeFetBinary(fp, 5, {}), "fet empty: writeFetBinary(0 spikes) ok");
    const FetBinaryFile f = readFetBinary(fp);
    check(f.ok && f.nFeatures == 5 && f.nSpikes == 0 && f.values.empty(),
          "fet empty: header-only file reads as an empty group");
    writeBytes(fp, std::string("\x05\x00\x00\x00\x01\x02", 6));   // 2 stray bytes
    check(!readFetBinary(fp).ok, "fet: partial row still rejected");
    std::remove(fp.c_str());
}

// ── 8. .tcl: entries indexed by column; malformed registries rejected ───────
static void testTcl()
{
    using namespace neurofileio;
    const std::string tp = "nfio_rob.tmp.tcl";
    const std::string H = "tcl 1\nnClasses 3\n# col\tstatus\tlabel\tprovenance_clu\tprovenance_stage\tcreated\n";

    // Rows out of order -> entries sorted so entries[i].col == i.
    writeBytes(tp, H + "2\tactive\tC\t7\tgt\t-\n0\tfree\t-\t-\t-\t-\n1\tmerged:2\tB\t-\t-\t-\n");
    TclRegistry r = readTcl(tp);
    check(r.ok && r.nClasses == 3 && r.entries.size() == 3 &&
          r.entries[0].col == 0 && r.entries[1].col == 1 && r.entries[2].col == 2 &&
          r.entries[2].status == TclStatus::Active && r.entries[2].provenanceClu == 7 &&
          r.entries[1].status == TclStatus::Merged && r.entries[1].mergedInto == 2,
          "tcl: out-of-order rows -> entries indexed by col");

    // writeTcl -> readTcl round-trip of a sorted registry is the identity.
    check(writeTcl(tp, r), "tcl: writeTcl ok");
    const TclRegistry r2 = readTcl(tp);
    check(r2.ok && r2.entries.size() == 3 && r2.entries[2].label == "C" && r2.entries[1].label == "B",
          "tcl: round-trip");

    auto bad = [&](const std::string& body, const char* what) {
        writeBytes(tp, body);
        check(!readTcl(tp).ok, what);
    };
    bad(H + "0\tfree\n1\tfree\n1\tactive\n",           "tcl: duplicate col -> ok=false");
    bad(H + "0\tfree\n2\tfree\n",                        "tcl: missing col (2 rows, nClasses 3) -> ok=false");
    bad(H + "0\tfree\n1\tfree\n3\tfree\n",             "tcl: col out of range -> ok=false");
    bad(H + "0\tfree\nbogus\tfree\n2\tfree\n",         "tcl: non-integer col (was skipped, shifting cols) -> ok=false");
    bad(H + "0\tfree\n1 free\n2\tfree\n",               "tcl: row without TAB fields -> ok=false");
    bad(H + "0\tfree\n1\tactiv\n2\tfree\n",            "tcl: unknown status -> ok=false");
    bad(H + "0\tfree\n1\tmerged:x\n2\tfree\n",         "tcl: merged: bad target -> ok=false");
    bad(H + "0\tfree\n1\tmerged:9\n2\tfree\n",         "tcl: merged: target out of range -> ok=false");
    bad(H + "0\tfree\n1\tactive\tL\t3x\n2\tfree\n",  "tcl: non-integer provenance_clu -> ok=false");
    bad("tcl 1\nnClasses 2000000000\n0\tfree\n",          "tcl: nClasses far beyond the rows -> ok=false");
    bad("tcl 1\nnClasses -4\n",                             "tcl: negative nClasses -> ok=false");

    // No nClasses line: the rows define it (still must be 0..n-1).
    writeBytes(tp, "tcl 1\n1\ttomb\n0\tactive\n");
    r = readTcl(tp);
    check(r.ok && r.nClasses == 2 && r.entries[0].status == TclStatus::Active &&
          r.entries[1].status == TclStatus::Tomb, "tcl: implicit nClasses from rows, sorted");
    writeBytes(tp, "tcl 1\nnClasses 0\n");
    r = readTcl(tp);
    check(r.ok && r.nClasses == 0 && r.entries.empty(), "tcl: empty registry ok");
    std::remove(tp.c_str());
}

// ── 7. text/binary detection of a file that starts with an int32 count ───────
static void testCountHeaderDetection()
{
    using namespace neurofileio;
    const std::string p = "robust_count_header.bin";
    const auto binaryHeader = [&p](int32_t count, int bodyBytes) {
        std::string bytes(reinterpret_cast<const char*>(&count), 4);   // the header as stored
        bytes.append(static_cast<std::size_t>(bodyBytes), '\0');
        writeBytes(p, bytes);
        return isBinaryCountHeader(p);
    };
    // The counts the first-byte rule read as text: low byte '0'..'9'.
    bool all = true;
    for (int32_t count : {48, 49, 53, 57, 304, 313, 560, 12592})
        if (!binaryHeader(count, 64)) { all = false; std::printf("  count %d read as text\n", count); }
    check(all, "count header: 48-57, 304-313, ... columns or clusters are binary");
    all = true;
    for (int32_t count : {0, 1, 2, 25, 47, 58, 255, 256, 65536, 16777136})
        if (!binaryHeader(count, 64)) { all = false; std::printf("  count %d read as text\n", count); }
    check(all, "count header: other plausible counts are binary");
    check(binaryHeader(49, 0), "count header: a header with no rows is binary");

    for (const char* text : {"49\n1\n2\n", "5\n0.25 1e3 -2\n", "3\n-1 2 3\n", "  12\n7\n", "1590\n2\n"}) {
        writeBytes(p, text);
        check(!isBinaryCountHeader(p), std::string("count header: text form is text: ") + std::to_string(std::strlen(text)) + " bytes");
    }
    writeBytes(p, "7\n");
    check(!isBinaryCountHeader(p), "count header: a file shorter than 4 bytes is not binary");
    check(!isBinaryCountHeader("robust_no_such_file.bin"), "count header: a missing file is not binary");
    std::remove(p.c_str());
}

// ── .eap / .tcl / .spkc are written whole or not at all, and to their own name only ──
static std::string slurp(const std::string& path) {
    std::ifstream is(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(is)), std::istreambuf_iterator<char>());
}

static void testReplacingWrites()
{
    using namespace neurofileio;
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path() / ("nfio_replace_" + std::to_string(std::rand()));
    fs::create_directories(dir, ec);
    const std::string eap = (dir / "s.eap.1.st").string(), twin = (dir / "s.eap.1.st_h").string();
    const std::string tcl = (dir / "s.tcl.1").string(), spkc = (dir / "s.spkc.standard.1.st").string();

    const std::vector<int8_t> first = {0, EAP_ABSENT, EAP_ABSENT, 0}, second = {0, 5, EAP_ABSENT, 0};
    check(writeEap(eap, 2, 2, 1, 0u, first), "replace: the first .eap is written");
    const std::string before = slurp(eap);
    // A second name of the same file (what fiber-unmix-children made until 0.71.21).
    fs::create_hard_link(eap, twin, ec);
    const bool linked = !ec;
    check(writeEap(eap, 2, 2, 1, 0u, second), "replace: the .eap is written again");
    const EapFile now = readEap(eap);
    check(now.ok && now.cells == second, "replace: the name written holds the new table");
    if (linked)
        check(slurp(twin) == before, "replace: another hard link of the old file keeps the old table");
    // A symbolic link is followed: its target is replaced, the link stays a link.
    const std::string via = (dir / "link.eap.1").string();
    fs::create_symlink(fs::path(eap), fs::path(via), ec);
    if (!ec) {
        check(writeEap(via, 2, 2, 1, 0u, first), "replace: written through a symbolic link");
        check(fs::is_symlink(fs::path(via)) && readEap(eap).cells == first,
              "replace: the link is still a link, and the file it names holds the new table");
    }
    // A write that cannot be made leaves what was there (cells of the wrong size: refused
    // before anything is opened), and nothing is left beside it.
    check(!writeEap(eap, 3, 2, 1, 0u, first) && readEap(eap).ok, "replace: a refused write leaves the table");

    TclRegistry reg = initTcl(2);
    reg.entries[0].status = TclStatus::Active; reg.entries[0].provenanceClu = 7;
    check(writeTcl(tcl, reg), "replace: the .tcl is written");
    const std::string tclTwin = (dir / "other.tcl.1").string();
    fs::create_hard_link(tcl, tclTwin, ec);
    const bool tclLinked = !ec;
    const std::string tclBefore = slurp(tcl);
    reg.entries[1].status = TclStatus::Active; reg.entries[1].provenanceClu = 9;
    check(writeTcl(tcl, reg) && readTcl(tcl).ok && readTcl(tcl).entries[1].provenanceClu == 9,
          "replace: the .tcl is written again and read back");
    if (tclLinked) check(slurp(tclTwin) == tclBefore, "replace: another hard link of the old .tcl keeps the old text");

    SpkcFile f;
    f.nSpikes = 4; f.nSamples = 2; f.nChannels = 1; f.group = 1;
    f.rows = {1}; f.waveforms = {3, 4};
    check(writeSpkc(spkc, f), "replace: the .spkc is written");
    const std::string spkcTwin = (dir / "s.spkc.standard.1.st_h").string();
    fs::create_hard_link(spkc, spkcTwin, ec);
    const bool spkcLinked = !ec;
    const std::string spkcBefore = slurp(spkc);
    f.rows.clear(); f.waveforms.clear();
    check(writeSpkc(spkc, f) && readSpkc(spkc).ok && readSpkc(spkc).rows.empty(), "replace: an empty .spkc is written over it");
    if (spkcLinked) check(slurp(spkcTwin) == spkcBefore, "replace: another hard link of the old .spkc keeps its rows");

    int stray = 0;
    for (const fs::directory_entry& e : fs::directory_iterator(dir, ec))
        if (e.path().filename().string().find(".tmp") != std::string::npos) ++stray;
    check(stray == 0, "replace: no temporary file is left behind");
    fs::remove_all(dir, ec);
}

// ── every writer replaces its file whole ──
// The .clu, .res, .fet, .spk, .wti, .wtl and .evt writers opened std::ofstream(path), which
// truncates the file first: a full disk or a crash left half a file, and another hard link of the
// file (a stage made by linking) was rewritten with it.  Each now writes beside the target and
// moves the result on.  For each: a second hard link keeps the first contents; the name written
// holds the second; a symbolic link stays a link; nothing is left beside the file.
// NEGATIVE CONTROL: a writer that refuses its input (not whole records) leaves the file as it was.
static void testEveryWriterReplaces()
{
    using namespace neurofileio;
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("nfio_writers_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    std::error_code ec;

    WtiIndex wti1; wti1.nSamples = 2; wti1.nChannels = 1; wti1.rows = {{0, 3, "drift", 0, 0.0, 10.0, 5, -1}};
    WtiIndex wti2 = wti1; wti2.rows[0].nSpikes = 9;
    WtlForest wtl1; wtl1.nSamples = 2; wtl1.nChannels = 1;
    wtl1.nodes = {{0, 3, "drift-root", -1, 0.0, 10.0, 2, {1.f, 2.f}, {0.5f, 0.5f}}};
    WtlForest wtl2 = wtl1; wtl2.nodes[0].count = 7;

    struct W { const char* name; std::function<bool(const std::string&, int)> write; };
    const std::vector<W> writers = {
        {"s.clu.1",     [](const std::string& p, int v) { return writeClu(p, 3, {1, v, 2}); }},
        {"s.club.1",    [](const std::string& p, int v) { return writeCluBinary(p, 3, {1, v, 2}); }},
        {"s.res.1",     [](const std::string& p, int v) { return writeRes(p, {10, 20 + v}); }},
        {"s.resb.1",    [](const std::string& p, int v) { return writeResBinary(p, {10, 20 + v}); }},
        {"s.fet.1",     [](const std::string& p, int v) { return writeFetBinary(p, 2, {1, v, 3, 4}); }},
        {"s.spk.1",     [](const std::string& p, int v) { return writeSpk(p, 2, 1, {1, static_cast<int16_t>(v)}); }},
        {"s.wti.1",     [&](const std::string& p, int v) { return writeWti(p, v == 1 ? wti1 : wti2); }},
        {"s.wtl.1",     [&](const std::string& p, int v) { return writeWtl(p, v == 1 ? wtl1 : wtl2); }},
        {"s.evt",       [](const std::string& p, int v) { return writeEvt(p, {{1.5, "a"}, {2.0 + v, "b"}}); }},
    };
    for (const W& w : writers) {
        const std::string path = (dir / w.name).string(), twin = path + ".twin", via = path + ".via";
        check(w.write(path, 1), std::string("writers: ") + w.name + " written");
        const std::string first = slurp(path);
        fs::create_hard_link(path, twin, ec);
        const bool linked = !ec;
        check(w.write(path, 2), std::string("writers: ") + w.name + " written again");
        const std::string second = slurp(path);
        check(!second.empty() && second != first, std::string("writers: ") + w.name + " holds the second contents");
        if (linked)
            check(slurp(twin) == first, std::string("writers: ") + w.name + ": another hard link keeps the first contents");
        fs::create_symlink(fs::path(path), fs::path(via), ec);
        if (!ec)
            check(w.write(via, 1) && fs::is_symlink(fs::path(via)) && slurp(path) == first,
                  std::string("writers: ") + w.name + ": written through a symbolic link, which stays a link");
    }
    // NEGATIVE CONTROL: refused before anything is opened, so the file stays.
    const std::string spk = (dir / "s.spk.1").string(), before = slurp(spk);
    check(!writeSpk(spk, 2, 1, {1, 2, 3}) && slurp(spk) == before, "writers: NEGATIVE CONTROL: a refused .spk leaves the file");
    const std::string fet = (dir / "s.fet.1").string(), fetBefore = slurp(fet);
    check(!writeFetBinary(fet, 2, {1, 2, 3}) && slurp(fet) == fetBefore, "writers: NEGATIVE CONTROL: a refused .fet leaves the file");
    // A directory that does not exist: false, and nothing made.
    check(!writeClu((dir / "none" / "s.clu.1").string(), 1, {1}) && !fs::exists(dir / "none"),
          "writers: a missing directory is refused");

    int stray = 0;
    for (const fs::directory_entry& e : fs::directory_iterator(dir, ec))
        if (e.path().filename().string().find(".tmp") != std::string::npos) ++stray;
    check(stray == 0, "writers: no temporary file is left behind");
    fs::remove_all(dir, ec);
}

// ── .spkx: extended records of rows the recording does not hold ──
static void testSpkx()
{
    using namespace neurofileio;
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("nfio_spkx_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    const std::string path = (dir / "s.spkx.standard.1").string();

    SpkxFile f;
    f.nSpikes = 10; f.nSamples = 3; f.nChannels = 2; f.margin = 2; f.group = 1;
    f.rows = {2, 7}; f.times = {1000, 5000}; f.sources = {1, -1};
    // 7 samples x 2 channels a record: sample s, channel c = 100 r + 10 s + c
    for (int r = 0; r < 2; ++r)
        for (int sm = 0; sm < 7; ++sm)
            for (int ch = 0; ch < 2; ++ch) f.records.push_back(static_cast<int16_t>(100 * r + 10 * sm + ch));
    check(writeSpkx(path, f), "spkx: written");
    const SpkxFile g = readSpkx(path);
    check(g.ok && g.nSpikes == 10 && g.nSamples == 3 && g.nChannels == 2 && g.margin == 2 && g.group == 1, "spkx: the header reads back");
    check(g.rows == f.rows && g.times == f.times && g.sources == f.sources && g.records == f.records, "spkx: rows, times, sources, records read back");
    check(fs::file_size(fs::path(path)) == 32u + 2u * (8u + 8u + 8u + 7u * 2u * 2u), "spkx: 32-byte header, then 52 bytes a row here");
    check(spkxFind(g, 7) == 1 && spkxFind(g, 3) == -1, "spkx: a row is found by its index, another is not");
    int16_t out[6] = {};
    check(spkxCut(g, 1, 5000, out) && out[0] == 120 && out[1] == 121 && out[5] == 141, "spkx: at its own time a row is the middle of its record");
    check(spkxCut(g, 1, 4998, out) && out[0] == 100 && spkxCut(g, 1, 5002, out) && out[4] == 160 && out[5] == 161,
          "spkx: moved by up to the margin it is the record that many samples earlier or later");
    check(!spkxCut(g, 1, 5003, out) && !spkxCut(g, 1, 4997, out), "spkx: beyond the margin there is no record");
    check(!readSpkr(path).ok && !readSpkc(path).ok && !readFetr(path).ok, "spkx: not read as a .spkr, .spkc or .fetr");

    SpkxFile bad = f; bad.times.pop_back();
    check(!writeSpkx(path, bad) && readSpkx(path).ok, "spkx: a table of the wrong length is refused, the file kept");
    bad = f; bad.records.pop_back();
    check(!writeSpkx(path, bad), "spkx: records of the wrong length are refused");
    bad = f; bad.rows = {7, 2};
    check(!writeSpkx(path, bad), "spkx: an index that is not ascending is refused");
    bad = f; bad.sources = {1, 10};
    check(!writeSpkx(path, bad), "spkx: a source beyond the .spk is refused");
    {
        std::fstream io(path, std::ios::in | std::ios::out | std::ios::binary);
        const uint32_t many = 1000000;
        io.seekp(4);
        io.write(reinterpret_cast<const char*>(&many), 4);
    }
    check(!readSpkx(path).ok, "spkx: a header naming more rows than the file holds is rejected");
    SpkxFile none;
    none.nSpikes = 10; none.nSamples = 3; none.nChannels = 2; none.margin = 2;
    check(writeSpkx(path, none) && readSpkx(path).ok && readSpkx(path).rows.empty(), "spkx: an empty one is valid");
    fs::remove_all(dir);
}

// ── .fetr: the residual spikes' features ──
static void testFetr()
{
    using namespace neurofileio;
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("nfio_fetr_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    const std::string path = (dir / "s.fetr.standard.1").string();

    FetrFile f;
    f.nSpikes = 10; f.nFeatures = 3; f.group = 1;
    f.rows = {2, 7};
    f.values = {11, -12, 1000, 21, 22, 2000};
    check(writeFetr(path, f), "fetr: written");
    const FetrFile g = readFetr(path);
    check(g.ok && g.nSpikes == 10 && g.nFeatures == 3 && g.group == 1, "fetr: the header reads back");
    check(g.rows == f.rows && g.values == f.values, "fetr: rows and feature rows read back");
    check(fetrFind(g, 7) == 1 && fetrFind(g, 3) == -1, "fetr: a row is found by its index, another is not");
    check(fs::file_size(fs::path(path)) == 32u + 2u * (8u + 3u * 8u), "fetr: 32-byte header, then 32 bytes a row here");
    check(!readSpkr(path).ok && !readSpkc(path).ok, "fetr: not read as a .spkr or a .spkc (the magics differ)");

    FetrFile bad = f; bad.values.pop_back();
    check(!writeFetr(path, bad) && readFetr(path).ok, "fetr: a table of the wrong length is refused, the file kept");
    bad = f; bad.rows = {7, 2};
    check(!writeFetr(path, bad), "fetr: an index that is not ascending is refused");
    bad = f; bad.rows = {2, 10};
    check(!writeFetr(path, bad), "fetr: a row beyond the .fet is refused");
    bad = f; bad.nFeatures = 1; bad.values = {1, 2};
    check(!writeFetr(path, bad), "fetr: a row needs a feature besides its time");
    {
        std::fstream io(path, std::ios::in | std::ios::out | std::ios::binary);
        const uint32_t many = 1000000;
        io.seekp(4);
        io.write(reinterpret_cast<const char*>(&many), 4);
    }
    check(!readFetr(path).ok, "fetr: a header naming more rows than the file holds is rejected");
    FetrFile none;
    none.nSpikes = 10; none.nFeatures = 3;
    check(writeFetr(path, none) && readFetr(path).ok && readFetr(path).rows.empty(), "fetr: an empty one is valid");
    fs::remove_all(dir);
}

// ── .spkr: the residual spikes of collision rows ──
static void testSpkr()
{
    using namespace neurofileio;
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path() / ("nfio_spkr_" + std::to_string(std::rand()));
    fs::create_directories(dir, ec);
    const std::string path = (dir / "s.spkr.standard.1").string();

    SpkrFile f;
    f.nSpikes = 10; f.nSamples = 3; f.nChannels = 2; f.group = 1;
    f.rows = {2, 7}; f.offsets = {-9, 14}; f.classes = {4, -1};
    f.kinds = {static_cast<int32_t>(SpkrKind::Detected), static_cast<int32_t>(SpkrKind::Recovered)};
    f.twins = {5, -1};
    f.waveforms = {1, 2, 3, 4, 5, 6,  -1, -2, -3, -4, -5, -6};
    check(writeSpkr(path, f), "spkr: written");
    const SpkrFile g = readSpkr(path);
    check(g.ok && g.nSpikes == 10 && g.nSamples == 3 && g.nChannels == 2 && g.group == 1, "spkr: the header reads back");
    check(g.rows == f.rows && g.offsets == f.offsets && g.classes == f.classes && g.waveforms == f.waveforms,
          "spkr: rows, offsets, classes and records read back");
    check(g.kinds == f.kinds && g.twins == f.twins, "spkr: kinds and twins read back");
    check(spkrFind(g, 7) == 1 && spkrFind(g, 3) == -1, "spkr: a row is found by its index, another is not");
    check(fs::file_size(fs::path(path)) == 32u + 2u * (8u + 4u + 4u + 4u + 8u + 3u * 2u * 2u), "spkr: 32-byte header, then 40 bytes a row here");
    check(!readSpkc(path).ok, "spkr: not read as a .spkc (the magics differ)");

    SpkcFile c;
    c.nSpikes = 10; c.nSamples = 3; c.nChannels = 2; c.group = 1; c.rows = {2}; c.waveforms = {1, 2, 3, 4, 5, 6};
    const std::string cPath = (dir / "s.spkc.standard.1").string();
    check(writeSpkc(cPath, c) && !readSpkr(cPath).ok, "spkr: a .spkc is not read as a .spkr");

    SpkrFile bad = f; bad.offsets.pop_back();
    check(!writeSpkr(path, bad) && readSpkr(path).ok, "spkr: an offsets table of the wrong length is refused, the file kept");
    bad = f; bad.twins = {-1, -1};
    check(!writeSpkr(path, bad), "spkr: a detected spike without its twin is refused");
    bad = f; bad.twins = {5, 3};
    check(!writeSpkr(path, bad), "spkr: a recovered spike with a twin is refused");
    bad = f; bad.twins = {2, -1};
    check(!writeSpkr(path, bad), "spkr: a row cannot be its own twin");
    bad = f; bad.twins = {10, -1};
    check(!writeSpkr(path, bad), "spkr: a twin beyond the .spk is refused");
    bad = f; bad.kinds[0] = 9;
    check(!writeSpkr(path, bad), "spkr: an unknown kind is refused");
    bad = f; bad.rows = {7, 2};
    check(!writeSpkr(path, bad), "spkr: an index that is not ascending is refused");
    bad = f; bad.rows = {2, 10};
    check(!writeSpkr(path, bad), "spkr: a row beyond the .spk is refused");
    {   // a header that promises more rows than the file holds
        std::string bytes = slurp(path);
        const uint32_t many = 1000;
        std::memcpy(&bytes[4], &many, 4);
        writeBytes(path, bytes);
        check(!readSpkr(path).ok, "spkr: a header naming more rows than the file holds is rejected");
    }
    SpkrFile none;
    none.nSpikes = 10; none.nSamples = 3; none.nChannels = 2; none.group = 1;
    check(writeSpkr(path, none) && readSpkr(path).ok && readSpkr(path).rows.empty(), "spkr: an empty one is valid");
    fs::remove_all(dir, ec);
}

// ── header counts the file cannot hold ──────────────────────────────────────
// The .pct, .pca, .nst and added-rows readers sized their arrays from the header before they knew
// the file held them: a few damaged bytes asked for gigabytes, and Klusters (which reads the .pct,
// the .pca and the index at open) ended in std::bad_alloc / std::length_error.  Each is refused
// now, without an exception; a whole file of each still reads (NEGATIVE CONTROL).
template <class T> static void put(std::string& b, T v) { b.append(reinterpret_cast<const char*>(&v), sizeof v); }

static void testHeaderCountsBeyondFile()
{
    namespace pt = neurosuite::pcatree;
    namespace core = neurosuite::core;
    namespace ar = neurosuite::addedrows;
    auto noThrow = [](auto&& fn, const std::string& what) {
        try { fn(); } catch (const std::exception& e) { check(false, what + ": threw " + e.what()); }
    };
    // .pct: a node count of 2^24 in a 32-byte file, and one node whose basis would be 16 GB
    {
        std::string b = "PCTR"; put<uint32_t>(b, 1); put<uint32_t>(b, 3); b += "raw";
        put<int32_t>(b, 1); put<int32_t>(b, 4); put<int32_t>(b, 24);
        std::string many = b; put<uint64_t>(many, 1u << 24);
        writeBytes("rob_many.pct", many);
        noThrow([] { check(!pt::read("rob_many.pct").ok, ".pct: a node count the file cannot hold is refused"); }, ".pct node count");
        std::string big = b; put<uint64_t>(big, 1);
        put<int64_t>(big, 0); put<uint32_t>(big, 0);
        for (const char* t : {"klusters", "x", "ROOT"}) { put<uint32_t>(big, static_cast<uint32_t>(std::strlen(t))); big += t; }
        put<int64_t>(big, -1); put<int32_t>(big, -1); put<uint8_t>(big, 0); put<uint8_t>(big, 0); put<uint16_t>(big, 0);
        put<int64_t>(big, 10); put<uint64_t>(big, 0); put<int32_t>(big, 10); put<int64_t>(big, 0); put<int64_t>(big, 0);
        put<int32_t>(big, 0); put<float>(big, 0.f);
        for (int32_t v : {1, 65536, 0, 65536, 0, 0}) put<int32_t>(big, v);
        writeBytes("rob_big.pct", big);
        noThrow([] { check(!pt::read("rob_big.pct").ok, ".pct: a basis the file cannot hold is refused"); }, ".pct basis");
        pt::Tree t; t.method = "raw"; t.nChannels = 1; t.nSamples = 4;
        pt::Node n; n.id = 0; n.action = "ROOT"; n.nFit = 2; n.basis.nCh = 1; n.basis.data2use = 2; n.basis.nComp = 1;
        n.basis.means = {{0.0, 0.0}}; n.basis.evec = {{1.0, 0.0}}; n.evalAligned = {{1.f, 0.f}}; n.evalStored = {{1.f, 0.f}};
        t.nodes.push_back(n);
        check(pt::write("rob_ok.pct", t) && pt::read("rob_ok.pct").ok, "NEGATIVE CONTROL: a whole .pct still reads");
        std::remove("rob_many.pct"); std::remove("rob_big.pct"); std::remove("rob_ok.pct");
    }
    // .pca: 4 channels of 60000 x 60000 in a 36-byte file
    {
        std::string b; put<int32_t>(b, core::kPcaeMagic); put<int32_t>(b, 2);
        for (int32_t v : {4, 60000, 60000, 0, 0, 0, 4}) put<int32_t>(b, v);
        writeBytes("rob_big.pca", b);
        noThrow([] { core::PcaBasis p; check(!core::loadPca("rob_big.pca", p), ".pca: a basis the file cannot hold is refused"); }, ".pca");
        core::PcaBasis ok; ok.nCh = 2; ok.data2use = 3; ok.nComp = 2;
        ok.means.assign(2, std::vector<double>(3, 0.5)); ok.evec.assign(2, std::vector<double>(6, 0.25));
        core::PcaBasis back;
        check(core::writePca("rob_ok.pca", ok) && core::loadPca("rob_ok.pca", back) && back.evec == ok.evec,
              "NEGATIVE CONTROL: a whole .pca still reads");
        std::remove("rob_big.pca"); std::remove("rob_ok.pca");
    }
    // .nst: nSamp x nChan beyond an int, and a covariance beyond the file
    {
        for (const auto& [ns, nc, name] : {std::tuple<int32_t, int32_t, const char*>{38402, 66048, "an int-overflowing"},
                                            {2000, 64, "a"}}) {
            std::string b; put<int32_t>(b, core::kNsteMagic); put<int32_t>(b, core::kNsteVersion);
            for (int32_t v : {ns, nc, 0, 0, 0, 0}) put<int32_t>(b, v);
            for (int k = 0; k < 5; ++k) put<int64_t>(b, 0);
            put<double>(b, 0.0); put<double>(b, 0.0);
            writeBytes("rob_big.nst", b);
            noThrow([&] { core::NoiseStats st; check(!core::loadNoiseStats("rob_big.nst", st), std::string(".nst: ") + name + " geometry the file cannot hold is refused"); }, ".nst");
        }
        core::NoiseStats n; n.nSamp = 2; n.nChan = 2; n.sigma = {1, 2}; n.mean.assign(4, 0.1); n.cov.assign(16, 0.01);
        core::NoiseStats back;
        check(core::writeNoiseStats("rob_ok.nst", n) && core::loadNoiseStats("rob_ok.nst", back) && back.cov == n.cov,
              "NEGATIVE CONTROL: a whole .nst still reads");
        std::remove("rob_big.nst"); std::remove("rob_ok.nst");
    }
    // added-rows index: 2^61 rows, whose 8 * count wraps to 0 and matched a 24-byte file
    {
        std::string b = "NSAR"; put<uint32_t>(b, 1); put<int64_t>(b, 10); put<int64_t>(b, int64_t{1} << 61);
        writeBytes("rob_wrap.rows", b);
        noThrow([] { check(!ar::readIndex("rob_wrap.rows").ok, "added rows: a count whose byte size wraps is refused"); }, "added rows");
        ar::Index ix; ix.nShared = 5; ix.positions = {2, 6};
        check(ar::writeIndex("rob_ok.rows", ix) && ar::readIndex("rob_ok.rows").ok, "NEGATIVE CONTROL: a whole index still reads");
        std::remove("rob_wrap.rows"); std::remove("rob_ok.rows");
    }
}

int main()
{
    testResDetection();
    testCountHeaderDetection();
    testEvtPrecision();
    testColTruncation();
    testCraftedHeaders();
    testEmptyFetBinary();
    testTcl();
    testReplacingWrites();
    testEveryWriterReplaces();
    testSpkr();
    testFetr();
    testSpkx();
    testHeaderCountsBeyondFile();

    if (g_fail == 0) std::printf("OK: %d checks, 0 failed\n", g_ran);
    else             std::printf("FAILED: %d of %d checks\n", g_fail, g_ran);
    return g_fail == 0 ? 0 : 1;
}
