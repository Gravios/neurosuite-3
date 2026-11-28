// databank_conformance_test.cpp — runs databank_vectors.tsv against databank.hpp.
// The same table runs against the Python, bash and fiber-kit mirrors.
//
// Usage: databank_conformance_test <path-to-databank_vectors.tsv>

#include "neurosuite/core/databank.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace neurosuite::databank;

static int g_fail = 0;
static int g_ran  = 0;

static void check(bool ok, const std::string& what)
{
    ++g_ran;
    if (!ok) { std::printf("FAIL: %s\n", what.c_str()); ++g_fail; }
}

static std::vector<std::string> split(const std::string& s, char sep)
{
    std::vector<std::string> out;
    std::string::size_type start = 0, at;
    while ((at = s.find(sep, start)) != std::string::npos) {
        out.push_back(s.substr(start, at - start));
        start = at + 1;
    }
    out.push_back(s.substr(start));
    return out;
}

static std::vector<std::string> csv(const std::string& s)
{
    return s.empty() ? std::vector<std::string>() : split(s, ',');
}

static std::string unescape(const std::string& s)
{
    std::string out;
    for (std::string::size_type i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == 'n') { out += '\n'; ++i; }
        else out += s[i];
    }
    return out;
}

static void touch(const fs::path& p, const std::string& text = "x")
{
    fs::create_directories(p.parent_path());
    std::ofstream(p) << text;
}

static std::string rel(const fs::path& c, const std::string& p)
{
    std::string r = fs::path(p).lexically_relative(c).generic_string();
    if (r == ".") r.clear();
    return r;
}

int main(int argc, char** argv)
{
    const std::string vpath = (argc > 1) ? argv[1] : "databank_vectors.tsv";
    std::ifstream in(vpath);
    if (!in) { std::printf("FAIL: cannot open vectors %s\n", vpath.c_str()); return 2; }

    fs::path root;
    {
        std::error_code ec;
        const fs::path tmp = fs::temp_directory_path(ec);
        std::random_device rd;
        for (int attempt = 0; attempt < 100 && root.empty() && !ec; ++attempt) {
            const fs::path p = tmp / ("databankvec" + std::to_string(rd()));
            if (fs::create_directory(p, ec)) root = p;
        }
    }
    if (root.empty()) { std::printf("FAIL: cannot create a temporary directory\n"); return 2; }

    std::string line;
    int row = 0;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        const std::vector<std::string> f = split(line, '\t');
        const std::string& kind = f[0];
        const fs::path c = root / ("r" + std::to_string(++row));
        fs::create_directories(c);

        if (kind == "databank") {
            const Databank d = readDatabankText(unescape(f[1]));
            const bool known = d.ok && makeLayout(d.layout, d.version) != nullptr;
            check(d.present == (f[2] == "1") && d.ok == (f[3] == "1") && d.layout == f[4]
                      && std::to_string(d.version) == f[5] && known == (f[6] == "1"),
                  "databank [" + f[1] + "] -> present " + f[2] + " ok " + f[3] + " " + f[4] + " " + f[5]
                      + " known " + f[6] + " (got present " + std::to_string(d.present) + " ok "
                      + std::to_string(d.ok) + " " + d.layout + " " + std::to_string(d.version) + ")");
        } else if (kind == "group_dir") {
            const auto l = makeLayout(f[1], std::atoi(f[2].c_str()));
            const std::string got = l ? l->groupDir(std::atoi(f[3].c_str()), std::atoi(f[4].c_str())) : "?";
            check(got == f[5], "group_dir " + f[1] + " " + f[3] + "/" + f[4] + " -> '" + f[5] + "' (got '" + got + "')");
        } else if (kind == "session_dir_of") {
            const auto l = makeLayout(f[1], 1);
            std::string sd;
            const bool is = l && l->sessionDirOf(f[2], sd);
            const std::string got = is ? sd : "-";
            check(got == f[3], "session_dir_of " + f[1] + " " + f[2] + " -> " + f[3] + " (got " + got + ")");
        } else if (kind == "locate") {
            if (f[1] != "-") touch(c / f[1], unescape(f[2]));
            touch(c / f[3]);
            const Session s = locateSession((c / f[3]).generic_string());
            const std::string sd = rel(c, s.dir);
            check(sd == f[4] && s.name == f[5] && s.layout->name() == f[6] && s.ok == (f[7] == "1"),
                  "locate " + f[3] + " -> '" + f[4] + "' " + f[5] + " " + f[6] + " ok " + f[7] + " (got '" + sd
                      + "' " + s.name + " " + s.layout->name() + " ok " + std::to_string(s.ok) + ")");
        } else if (kind == "group_base") {
            touch(c / "s.yaml", unescape(f[1]));
            for (const std::string& d : csv(f[2])) fs::create_directories(c / d);
            Session s = sessionOfBase((c / "s").generic_string());
            std::map<int, int> probes;
            for (const std::string& gp : csv(f[4])) {
                const auto parts = split(gp, ':');
                probes[std::atoi(parts[0].c_str())] = std::atoi(parts[1].c_str());
            }
            s.setProbeOfGroup(probes);
            const std::string got = rel(c, s.groupBase(std::atoi(f[3].c_str())));
            check(got == f[5], "group_base [" + f[1] + "] [" + f[2] + "] " + f[3] + " {" + f[4] + "} -> " + f[5]
                                   + " (got " + got + ")");
        } else if (kind == "group_files") {
            touch(c / "s.yaml", unescape(f[1]));
            for (const std::string& p : csv(f[2])) touch(c / p);
            const Session s = sessionOfBase((c / "s").generic_string());
            std::string got;
            for (const std::string& p : groupFiles(s, std::atoi(f[3].c_str())))
                got += (got.empty() ? "" : ",") + fs::path(p).filename().generic_string();
            check(got == f[4], "group_files [" + f[2] + "] " + f[3] + " -> " + f[4] + " (got " + got + ")");
        } else if (kind == "group_of_file") {
            const int g = groupOfFile(f[1], f[2]);
            const std::string got = g < 0 ? "-" : std::to_string(g);
            check(got == f[3], "group_of_file " + f[1] + " (" + f[2] + ") -> " + f[3] + " (got " + got + ")");
        } else if (kind == "flat_files") {
            for (const std::string& p : csv(f[1])) touch(c / p);
            const bool got = flatGroupFilesExist(c.generic_string(), f[2]);
            check(got == (f[3] == "1"), "flat_files [" + f[1] + "] " + f[2] + " -> " + f[3]);
        } else {
            std::printf("FAIL: unknown vector kind '%s'\n", kind.c_str());
            ++g_fail;
        }
    }
    std::error_code ec;
    fs::remove_all(root, ec);
    std::printf("databank conformance: %d checks, %d failed\n", g_ran, g_fail);
    if (g_fail == 0) std::printf("ALL DATABANK CONFORMANCE TESTS PASS\n");
    return g_fail == 0 ? 0 : 1;
}
