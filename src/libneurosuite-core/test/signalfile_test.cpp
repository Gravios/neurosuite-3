/***************************************************************************
 * signalfile_test.cpp — neurosuite/core/signalfile.hpp: a filtered recording
 * read with and without its .fil.
 *
 * The reference is the whole recording filtered here with bwFilterBlock, block
 * by block, as process_butterworth does on the CPU (test_signal_fallback.py
 * compares with that program's file).
 *
 *   - with a .fil the stream is the file, whatever is beside it;
 *   - without one: read whole, in odd pieces, by seeks back and forth over
 *     block borders and to the ends, it is the reference, value for value; size,
 *     end of file and position are those of a file; two streams do not disturb
 *     each other; band-pass, another input extension; single precision within
 *     one count;
 *   - a link to a .fil that is gone is read from the target's recording;
 *   - refused, with a reason: no settings, no recording, settings without the
 *     recording's shape, the median filter, an unknown setting, a corner that is
 *     not a number, a recording shorter than the filter's settling length.
 *   CONTROL: other settings give another signal.
 * Exits 0 on success, 1 if any check fails.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include <neurosuite/core/butterworth.hpp>
#include <neurosuite/core/fileio64.hpp>
#include <neurosuite/core/signalfile.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace core = neurosuite::core;

static int failures = 0;
static void check(bool ok, const std::string& what)
{
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++failures;
}

static const int nCh = 3;
static const long long nRows = 200001;             // three whole blocks and a short one
static const double rate = 20000.0;

static void writeAll(const fs::path& p, const std::vector<short>& x)
{
    std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(x.data()),
                                             static_cast<std::streamsize>(x.size() * sizeof(short)));
}

static void settings(const fs::path& p, const std::string& body, bool shape = true)
{
    std::ofstream f(p);
    f << "program: ndm_hipass\n" << body;
    if (shape) f << "nChannels\t" << nCh << "\nsamplingRate\t" << rate << "\n";
}

template <typename T>
static std::vector<short> reference(const std::vector<short>& x, double low, double high, int order)
{
    std::vector<BwSection> sos = bwDesign(order, low, rate, true);
    if (high > 0) { auto l = bwDesign(order, high, rate, false); sos.insert(sos.end(), l.begin(), l.end()); }
    const int M = bwMargin(sos);
    const long long B = bwCpuBlock(M);
    const BwCoefs<T> c = bwToCoefs<T>(sos);
    std::vector<T> scratch(static_cast<std::size_t>(B + 2LL * M));
    std::vector<short> out(x.size());
    for (long long s = 0; s < nRows; s += B)
        for (int ch = 0; ch < nCh; ++ch)
            bwFilterBlock<T>(x.data(), 0, nRows, nCh, ch, s, std::min(s + B, nRows), M, c, scratch.data(), 1, out.data(), 0);
    return out;
}

/** The stream in pieces of @p piece values. */
static std::vector<short> readAll(const std::string& path, std::size_t piece)
{
    std::vector<short> out;
    std::FILE* f = core::openSignal(path);
    if (!f) return out;
    std::vector<short> buf(piece);
    for (std::size_t n; (n = std::fread(buf.data(), sizeof(short), piece, f)) > 0;) out.insert(out.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(n));
    if (!std::feof(f)) out.clear();
    std::fclose(f);
    return out;
}

static bool refused(const std::string& path, const std::string& because)
{
    std::string why;
    std::FILE* f = core::openSignal(path, &why);
    if (f) { std::fclose(f); return false; }
    if (why.find(because) == std::string::npos) { std::printf("        said: %s\n", why.c_str()); return false; }
    return true;
}

int main()
{
#if !defined(__linux__) && !defined(__APPLE__)
    std::printf("SKIPPED: no stream on this system\n");
    return 0;
#endif
    const fs::path dir = fs::temp_directory_path() / "ns_signalfile_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);

    std::mt19937 rng(7);
    std::normal_distribution<double> step(0.0, 60.0), noise(0.0, 25.0);
    std::vector<short> x(static_cast<std::size_t>(nRows * nCh));
    for (int ch = 0; ch < nCh; ++ch) {
        double w = 0.0;
        for (long long r = 0; r < nRows; ++r) {
            w = 0.999 * w + step(rng);
            x[static_cast<std::size_t>(r * nCh + ch)] = static_cast<short>(std::clamp(w + noise(rng) - (r % 977 == 500 ? 900 : 0), -32000.0, 32000.0));
        }
    }
    writeAll(dir / "s.dat", x);
    const std::string fil = (dir / "s.fil").string();
    settings(dir / "s.fil.params", "filter\tbutterworth\ninputExtension\tdat\nhighPassHz\t420\nlowPassHz\t0\norder\t3\nprecision\tauto\n");
    const std::vector<short> want = reference<double>(x, 420, 0, 3);

    check(readAll(fil, 1u << 20) == want, "no .fil: read whole, it is the filtered recording");
    check(readAll(fil, 4097) == want, "... and in pieces of 4097 values");
    check(!fs::exists(fil), "... and no .fil is written");

    std::FILE* f = core::openSignal(fil);
    std::FILE* g = core::openSignal(fil);
    bool same = f && g;
    std::uniform_int_distribution<long long> at(0, nRows - 1);
    std::vector<short> buf(static_cast<std::size_t>(64 * nCh));
    for (int i = 0; same && i < 60; ++i) {
        long long r = i < 8 ? 65536 * (1 + i % 3) - 30 + 7 * i : at(rng);      // over the borders, then anywhere
        std::FILE* h = i % 2 ? f : g;
        const std::size_t n = static_cast<std::size_t>(std::min<long long>(64, nRows - r) * nCh);
        same = core::fseek64(h, r * nCh * 2, SEEK_SET) == 0 && std::fread(buf.data(), 2, n, h) == n
            && std::equal(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(n), want.begin() + static_cast<std::ptrdiff_t>(r * nCh))
            && core::ftell64(h) == static_cast<std::int64_t>((r * nCh + static_cast<long long>(n)) * 2);
    }
    check(same, "windows at any place, over block borders, from two streams in turn");
    if (f) {
        check(core::fseek64(f, 0, SEEK_END) == 0 && core::ftell64(f) == nRows * nCh * 2, "its size is the recording's");
        check(std::fread(buf.data(), 2, 1, f) == 0 && std::feof(f) && !std::ferror(f), "a read at the end is the end of the file");
        check(core::fseek64(f, -2, SEEK_CUR) == 0 && std::fread(buf.data(), 2, 4, f) == 1 && buf[0] == want.back(), "... and back from there, its last value");
        std::fclose(f);
    }
    if (g) std::fclose(g);

    fs::create_symlink("s.fil", dir / "s-detect-tmp.fil", ec);
    check(!ec && readAll((dir / "s-detect-tmp.fil").string(), 1u << 20) == want, "a link to the .fil that is gone is read the same way");

    writeAll(dir / "p.car", x);
    settings(dir / "p.fil.params", "inputExtension\tcar\nhighPassHz\t800\nlowPassHz\t6000\norder\t4\nprecision\tsingle\n");
    {   // single precision: the last bits depend on how each compile contracts a * b + c
        const std::vector<short> got = readAll((dir / "p.fil").string(), 1u << 20), ref = reference<float>(x, 800, 6000, 4);
        long long differ = 0, most = 0;
        for (std::size_t i = 0; i < got.size() && i < ref.size(); ++i) {
            const long long d = std::abs(got[i] - ref[i]);
            differ += d > 0; most = std::max(most, d);
        }
        check(got.size() == ref.size() && most <= 1 && differ * 1000 < static_cast<long long>(ref.size()),
              "band-pass, single precision, another input: within one count, " + std::to_string(differ) + " of "
              + std::to_string(ref.size()) + " values differ");
    }
    settings(dir / "p.fil.params", "inputExtension\tcar\nhighPassHz\t800\nlowPassHz\t6000\norder\t4\nprecision\tdouble\n");
    check(readAll((dir / "p.fil").string(), 1u << 20) == reference<double>(x, 800, 6000, 4), "... in double precision, value for value");
    settings(dir / "p.fil.params", "inputExtension\tcar\nhighPassHz\t800\norder\t3\n");
    check(readAll((dir / "p.fil").string(), 1u << 20) != want, "CONTROL: 800 Hz is not the signal of 420 Hz");

    writeAll(dir / "s.fil", std::vector<short>{1, 2, 3});
    check(readAll(fil, 100) == std::vector<short>({1, 2, 3}), "with a .fil, the file is read, not the recording");
    fs::remove(dir / "s.fil");

    check(refused((dir / "none.fil").string(), "none.fil.params"), "refused: no settings");
    settings(dir / "gone.fil.params", "highPassHz\t420\n");
    check(refused((dir / "gone.fil").string(), "gone.dat"), "refused: no recording");
    settings(dir / "s.fil.params", "highPassHz\t420\n", false);
    check(refused(fil, "--settings-only adds them"), "refused: settings without the recording's shape");
    settings(dir / "s.fil.params", "filter\tmedian\nwindowHalfLength\t16\n");
    check(refused(fil, "median"), "refused: the median filter");
    settings(dir / "s.fil.params", "highPassHz\t420\nwhiten\tyes\n");
    check(refused(fil, "unknown setting 'whiten'"), "refused: a setting it does not know");
    settings(dir / "s.fil.params", "highPassHz\t4x0\n");
    check(refused(fil, "not a number"), "refused: a corner that is not a number");
    settings(dir / "s.fil.params", "highPassHz\t420\n");
    writeAll(dir / "s.dat", std::vector<short>(static_cast<std::size_t>(30 * nCh)));
    check(refused(fil, "settling length"), "refused: a recording shorter than the filter settles in");
    check(refused((dir / "s.other").string(), "no "), "refused: a missing file that is no .fil");

    fs::remove_all(dir, ec);
    std::printf(failures ? "signalfile: %d FAILED\n" : "signalfile: all passed\n", failures);
    return failures ? 1 : 0;
}
