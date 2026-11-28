// databank::findSessionFile -- where a file a document names is, after its session moved.
//
// A units session (databank: {layout: units, version: 1}) with group 2's s.clu.2 in
// units/probe_0002/spk_group_0002/ and s.evt.1 at the top:
//   * s.clu.2 is found in its group's directory (the probe is not known: found by number);
//   * s.evt.1, a session file, is found at the top;
//   * a file that is nowhere, or a group file of another session: empty;
//   * the same session flat (no key): s.clu.2 at the top is found there;
//   * the group file at the top of the units session is preferred over its
//     group's copy (the session directory comes first);
//   * a layout version not known: a group file is not looked for (empty).
#include <neurosuite/core/databank.hpp>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
namespace db = neurosuite::databank;

static int fails = 0;

static void check(bool ok, const std::string& what, const std::string& detail = std::string())
{
    std::printf("%s%s%s%s\n", ok ? "  ok:   " : "  FAIL: ", what.c_str(), ok ? "" : "\n        ", ok ? "" : detail.c_str());
    if (!ok) ++fails;
}

static void touch(const fs::path& p, const std::string& text = std::string())
{
    fs::create_directories(p.parent_path());
    std::ofstream(p) << text;
}

int main()
{
    const fs::path root = fs::temp_directory_path() / ("databank_find_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::remove_all(root);
    const fs::path u = root / "u";
    touch(u / "s.yaml", "databank: {layout: units, version: 1}\n");
    touch(u / "units/probe_0002/spk_group_0002/s.clu.2");
    touch(u / "s.evt.1");
    const db::Session su = db::sessionOfBase((u / "s").generic_string());
    check(su.ok && su.layout->name() == "units", "the session is units");
    const std::string want = (u / "units/probe_0002/spk_group_0002/s.clu.2").generic_string();
    check(db::findSessionFile(su, "s.clu.2") == want, "a group's file in its group's directory", db::findSessionFile(su, "s.clu.2"));
    check(db::findSessionFile(su, "s.evt.1") == (u / "s.evt.1").generic_string(), "a session file at the top");
    check(db::findSessionFile(su, "s.clu.3").empty() && db::findSessionFile(su, "t.clu.2").empty(),
          "a file that is nowhere, or another session's: empty");
    touch(u / "s.clu.2", "top");
    check(db::findSessionFile(su, "s.clu.2") == (u / "s.clu.2").generic_string(),
          "a copy in the session directory comes first");

    const fs::path f = root / "f";
    touch(f / "s.yaml", "acquisitionSystem: {nChannels: 4}\n");
    touch(f / "s.clu.2");
    const db::Session sf = db::sessionOfBase((f / "s").generic_string());
    check(db::findSessionFile(sf, "s.clu.2") == (f / "s.clu.2").generic_string(), "a flat session: at the top");

    const fs::path k = root / "k";
    touch(k / "s.yaml", "databank: {layout: units, version: 9}\n");
    touch(k / "units/probe_0001/spk_group_0001/s.clu.1");
    const db::Session sk = db::sessionOfBase((k / "s").generic_string());
    check(!sk.ok && db::findSessionFile(sk, "s.clu.1").empty(), "a layout version not known: not looked for");

    fs::remove_all(root);
    std::printf("%s\n", fails ? "FAILED" : "PASSED");
    return fails ? 1 : 0;
}
