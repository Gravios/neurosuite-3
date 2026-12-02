// rsf_test.cpp — the .rsf (sub-sample part of each spike time): round trip, what readRsf
// and writeRsf refuse, the name beside a .res, and rsfOffsetsFor's fallback to zeros.
#include <neurosuite/core/neurofileio.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <string>
#include <vector>

namespace nf = neurofileio;
namespace fs = std::filesystem;

static int g_fail = 0;
static void check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_fail;
}

static void writeRaw(const fs::path& p, const unsigned char magic[4], uint64_t n, const std::vector<float>& body,
                     std::size_t padTo = 32) {
    std::ofstream out(p, std::ios::binary);
    out.write(reinterpret_cast<const char*>(magic), 4);                 // reinterpret_cast: raw header bytes
    out.write(reinterpret_cast<const char*>(&n), 8);
    const uint32_t g = 8, fl = 0;
    out.write(reinterpret_cast<const char*>(&g), 4);
    out.write(reinterpret_cast<const char*>(&fl), 4);
    const std::vector<char> pad(padTo - 20, 0);
    out.write(pad.data(), static_cast<std::streamsize>(pad.size()));
    out.write(reinterpret_cast<const char*>(body.data()), static_cast<std::streamsize>(body.size() * 4));
}

int main() {
    const fs::path d = fs::temp_directory_path() / ("rsf_test_" + std::to_string(std::random_device{}()));
    fs::create_directories(d);

    nf::RsfFile f;
    f.group = 8;
    f.offsets = {0.0f, 0.25f, -0.5f, 0.5f, -0.125f, 0.0f};
    const std::string p = (d / "x.rsf.stderiv.8").string();
    check(nf::writeRsf(p, f), "write");
    check(fs::file_size(p) == 32 + 6 * 4, "32-byte header + one float32 per row");
    const nf::RsfFile g = nf::readRsf(p);
    check(g.ok && g.group == 8 && g.flags == 0 && g.offsets == f.offsets, "read back: group and every offset");

    nf::RsfFile bad = f;
    bad.offsets[2] = 0.51f;
    check(!nf::writeRsf((d / "bad1").string(), bad) && !fs::exists(d / "bad1"), "writeRsf refuses an offset beyond 0.5");
    bad.offsets[2] = std::numeric_limits<float>::quiet_NaN();
    check(!nf::writeRsf((d / "bad2").string(), bad), "writeRsf refuses a NaN");

    const unsigned char good[4] = {'R', 'S', 'F', 1}, v2[4] = {'R', 'S', 'F', 2}, wrong[4] = {'R', 'S', 'X', 1};
    writeRaw(d / "v2", v2, 2, {0.f, 0.f});
    check(!nf::readRsf((d / "v2").string()).ok, "readRsf refuses the version after the one it reads");
    writeRaw(d / "magic", wrong, 2, {0.f, 0.f});
    check(!nf::readRsf((d / "magic").string()).ok, "readRsf refuses another magic");
    writeRaw(d / "short", good, 3, {0.f, 0.f});
    check(!nf::readRsf((d / "short").string()).ok, "readRsf refuses a body shorter than nSpikes");
    writeRaw(d / "long", good, 1, {0.f, 0.f});
    check(!nf::readRsf((d / "long").string()).ok, "readRsf refuses a body longer than nSpikes");
    writeRaw(d / "huge", good, std::numeric_limits<uint64_t>::max(), {0.f});
    check(!nf::readRsf((d / "huge").string()).ok, "readRsf refuses a count the file cannot hold (no allocation)");
    writeRaw(d / "range", good, 2, {0.f, -0.75f});
    check(!nf::readRsf((d / "range").string()).ok, "readRsf refuses an offset beyond 0.5");
    writeRaw(d / "inf", good, 1, {std::numeric_limits<float>::infinity()});
    check(!nf::readRsf((d / "inf").string()).ok, "readRsf refuses infinity");
    writeRaw(d / "empty", good, 0, {});
    check(nf::readRsf((d / "empty").string()).ok, "an empty .rsf reads (0 rows)");

    check(nf::rsfPathForRes("/a/x.res.stderiv.8") == "/a/x.rsf.stderiv.8", "name: x.res.stderiv.8 -> x.rsf.stderiv.8");
    check(nf::rsfPathForRes("/a/x.res.stderiv.8.U_h") == "/a/x.rsf.stderiv.8.U_h", "name: a stage keeps its tag");
    check(nf::rsfPathForRes("x.res.3") == "x.rsf.3", "name: untagged x.res.3");
    check(nf::rsfPathForRes("/a/x.res") == "/a/x.rsf", "name: a trailing .res");
    check(nf::rsfPathForRes("/a.res.d/x.clu.3").empty(), "name: a directory called .res does not count");

    // rsfOffsetsFor: the .rsf beside the .res when it fits, zeros otherwise
    const std::string res = (d / "x.res.stderiv.8").string();
    bool found = false;
    std::vector<float> o = nf::rsfOffsetsFor(res, 6, &found);
    check(found && o == f.offsets, "rsfOffsetsFor: the .rsf beside the .res");
    o = nf::rsfOffsetsFor(res, 7, &found);
    check(!found && o == std::vector<float>(7, 0.0f), "rsfOffsetsFor: a .rsf of another length is not used (zeros)");
    o = nf::rsfOffsetsFor((d / "y.res.stderiv.8").string(), 3, &found);
    check(!found && o == std::vector<float>(3, 0.0f), "rsfOffsetsFor: no .rsf = zeros");

    fs::remove_all(d);
    std::printf("%s\n", g_fail ? "FAILED" : "PASSED");
    return g_fail ? 1 : 0;
}
