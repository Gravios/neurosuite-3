// lineage_conformance_test.cpp — runs lineage_vectors.tsv against lineage.hpp, and checks that
// databank::locateSession / sessionOfBase take a signal base's parameters from its root (what
// Klusters and NeuroScope open a cleaned round's files through).  The same table runs against
// ndm_lineage (test_lineage_conformance.py) and fiber-kit's neuro_io.parse_signal_base.
//
// Usage: lineage_conformance_test <path-to-lineage_vectors.tsv>

#include "neurosuite/core/databank.hpp"
#include "neurosuite/core/lineage.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace lin = neurosuite::lineage;
namespace db = neurosuite::databank;

static int g_fail = 0, g_ran = 0;
static void check(bool ok, const std::string& what)
{
    ++g_ran;
    if (!ok) { std::printf("FAIL: %s\n", what.c_str()); ++g_fail; }
}
static std::vector<std::string> split(const std::string& s, char sep)
{
    std::vector<std::string> out;
    std::string::size_type start = 0, at;
    while ((at = s.find(sep, start)) != std::string::npos) { out.push_back(s.substr(start, at - start)); start = at + 1; }
    out.push_back(s.substr(start));
    return out;
}
static std::string join(const std::vector<std::string>& v)
{
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) s += (i ? "," : "") + v[i];
    return s;
}
static fs::path freshDir()
{
    static std::mt19937_64 rng{std::random_device{}()};
    fs::path d = fs::temp_directory_path() / ("lineage_test_" + std::to_string(rng()));
    fs::create_directories(d);
    return d;
}
static void touch(const fs::path& p) { std::ofstream(p) << "generalInfo: {}\n"; }
static void makeFiles(const fs::path& d, const std::string& spec)
{
    if (spec.empty()) return;
    for (const std::string& f : split(spec, ',')) {
        const auto gt = f.find('>');
        if (gt != std::string::npos) {
            fs::create_symlink(f.substr(gt + 1) + ".yaml", d / (f.substr(0, gt) + ".yaml"));
        } else if (f.find('.') != std::string::npos) {
            touch(d / f);
        } else {
            touch(d / (f + ".yaml"));
        }
    }
}

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("usage: %s lineage_vectors.tsv\n", argv[0]); return 2; }
    std::ifstream in(argv[1]);
    if (!in) { std::printf("FAIL: cannot read %s\n", argv[1]); return 1; }
    std::string line;
    int rows = 0;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        const auto f = split(line, '\t');
        if (f.size() != 4) { check(false, "malformed row: " + line); continue; }
        ++rows;
        const fs::path d = freshDir();
        makeFiles(d, f[1]);
        const lin::SignalBase sb = lin::parse((d / f[0]).generic_string());
        const std::string root = fs::path(sb.root).filename().generic_string();
        check(root == f[2] && join(sb.codes) == f[3],
              f[0] + " [" + f[1] + "]: root " + root + " codes " + join(sb.codes) + ", expected " + f[2] + " / " + f[3]);
        fs::remove_all(d);
    }
    check(rows >= 20, "the table has its rows (" + std::to_string(rows) + ")");

    // Klusters opens rat01-es1.clu.stderiv.1.fc_unmix: the session is rat01-es1 (its files), its
    // parameters rat01.yaml -- with no rat01-es1.yaml link beside it.
    {
        const fs::path d = freshDir();
        touch(d / "rat01.yaml");
        std::ofstream(d / "rat01-es1.clu.stderiv.1.fc_unmix") << "1\n";
        const db::Session s = db::locateSession((d / "rat01-es1.clu.stderiv.1.fc_unmix").generic_string());
        check(s.name == "rat01-es1" && fs::path(s.yamlPath()) == d / "rat01.yaml" && s.dir == d.generic_string(),
              "locateSession: a cleaned round's file finds its session's parameters in the root (got " + s.yamlPath() + ")");
        const db::Session t = db::sessionOfBase((d / "rat01-es1").generic_string());
        check(fs::path(t.yamlPath()) == d / "rat01.yaml", "sessionOfBase: the same (got " + t.yamlPath() + ")");
        fs::remove_all(d);
    }
    // NEGATIVE CONTROL: a session named rat01-e (its own real file, no rat01.yaml) is its own root.
    {
        const fs::path d = freshDir();
        touch(d / "rat01-e.yaml");
        const db::Session s = db::locateSession((d / "rat01-e.clu.stderiv.1").generic_string());
        check(fs::path(s.yamlPath()) == d / "rat01-e.yaml", "a session named rat01-e keeps its own parameter file");
        fs::remove_all(d);
    }
    // NEGATIVE CONTROL: a plain session is unchanged.
    {
        const fs::path d = freshDir();
        touch(d / "rat01.yaml");
        const db::Session s = db::locateSession((d / "rat01.clu.stderiv.1").generic_string());
        check(fs::path(s.yamlPath()) == d / "rat01.yaml" && s.paramName.empty(), "a plain session is unchanged");
        fs::remove_all(d);
    }
    std::printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "PASS", g_ran, g_fail);
    return g_fail ? 1 : 0;
}
