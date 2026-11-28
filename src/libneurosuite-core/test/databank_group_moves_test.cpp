// databank::groupMoves / applyGroupMoves / revertGroupMoves -- a units group given another probe.
//
// A units session with group 1 in probe_0001 and group 2 in probe_0002:
//   * the YAML's probes as on disk: no moves; a flat session: no moves;
//   * group 2 given probe 0, group 1 probe 2: two moves, applied, each directory where the YAML
//     puts it, the emptied probe directories removed;
//   * a move whose rename fails half-way (the new probe directory's place is a file) puts the
//     moves already made back: every directory where it was;
//   * blocked: the destination holds files; the group has directories under two probes; a
//     Klusters working copy in the directory -- applyGroupMoves refuses and moves nothing;
//   * an empty destination is replaced.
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

static void touch(const fs::path& p)
{
    fs::create_directories(p.parent_path());
    std::ofstream(p) << p.filename().generic_string();
}

static db::Session next(const fs::path& d, std::map<int, int> probes, const char* layout = "units")
{
    db::Session s;
    s.dir = d.generic_string();
    s.name = "s";
    s.layout = db::makeLayout(layout, 1);
    s.setProbeOfGroup(probes);
    return s;
}

static fs::path fresh(const fs::path& root, const char* name)
{
    const fs::path d = root / name;
    touch(d / "units/probe_0001/spk_group_0001/s.clu.standard.1");
    touch(d / "units/probe_0002/spk_group_0002/s.clu.standard.2");
    return d;
}

int main()
{
    const fs::path root = fs::temp_directory_path()
                          / ("databank_moves_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::remove_all(root);

    fs::path d = fresh(root, "same");
    check(db::groupMoves(next(d, {{1, 0}, {2, 1}})).empty(), "the probes as on disk: no moves");
    check(db::groupMoves(next(d, {{1, 3}, {2, 3}}, "flat")).empty(), "a flat layout: no moves");

    d = fresh(root, "swap");
    db::Session s = next(d, {{1, 1}, {2, 0}});
    auto moves = db::groupMoves(s);
    check(moves.size() == 2 && !moves[0].blocked && !moves[1].blocked
              && moves[0].fromRel == "units/probe_0001/spk_group_0001" && moves[0].toRel == "units/probe_0002/spk_group_0001"
              && moves[1].fromRel == "units/probe_0002/spk_group_0002" && moves[1].toRel == "units/probe_0001/spk_group_0002",
          "group 1 to probe 1, group 2 to probe 0: two moves");
    std::string err;
    check(db::applyGroupMoves(s, moves, &err) && fs::exists(d / "units/probe_0002/spk_group_0001/s.clu.standard.1")
              && fs::exists(d / "units/probe_0001/spk_group_0002/s.clu.standard.2")
              && !fs::exists(d / "units/probe_0001/spk_group_0001") && !fs::exists(d / "units/probe_0002/spk_group_0002"),
          "applied: each directory where the YAML puts it", err);
    check(db::groupMoves(s).empty(), "applied: nothing left to move");

    d = fresh(root, "halfway");
    touch(d / "units/probe_0003");                          // a FILE where group 2's new probe directory goes
    s = next(d, {{1, 3}, {2, 2}});                          // group 1 -> probe_0004 (fine), group 2 -> probe_0003 (fails)
    moves = db::groupMoves(s);
    err.clear();
    const bool applied = db::applyGroupMoves(s, moves, &err);
    check(moves.size() == 2 && !applied && !err.empty() && fs::exists(d / "units/probe_0001/spk_group_0001/s.clu.standard.1")
              && fs::exists(d / "units/probe_0002/spk_group_0002/s.clu.standard.2") && !fs::exists(d / "units/probe_0004/spk_group_0001"),
          "a rename that fails half-way: the moves made are put back", err);

    d = fresh(root, "full");
    touch(d / "units/probe_0001/spk_group_0002/s.res.standard.2");
    s = next(d, {{1, 0}, {2, 0}});
    moves = db::groupMoves(s);
    check(moves.size() == 1 && moves[0].blocked && moves[0].why.find("holds files already") != std::string::npos,
          "blocked: the destination holds files");
    check(!db::applyGroupMoves(s, moves, &err) && fs::exists(d / "units/probe_0002/spk_group_0002/s.clu.standard.2"),
          "a blocked move: nothing moved");

    d = fresh(root, "twice");
    touch(d / "units/probe_0003/spk_group_0002/s.res.standard.2");
    moves = db::groupMoves(next(d, {{1, 0}, {2, 0}}));
    check(moves.size() == 2 && moves[0].blocked && moves[1].blocked
              && moves[0].why.find("more than one probe") != std::string::npos,
          "blocked: the group has directories under two probes");

    d = fresh(root, "open");
    touch(d / "units/probe_0002/spk_group_0002/s.clu.standard.2.pending");
    moves = db::groupMoves(next(d, {{1, 0}, {2, 0}}));
    check(moves.size() == 1 && moves[0].blocked && moves[0].why.find("working copies") != std::string::npos,
          "blocked: a Klusters working copy in the directory");

    d = fresh(root, "empty");
    fs::create_directories(d / "units/probe_0001/spk_group_0002");
    s = next(d, {{1, 0}, {2, 0}});
    moves = db::groupMoves(s);
    check(moves.size() == 1 && !moves[0].blocked && db::applyGroupMoves(s, moves, &err)
              && fs::exists(d / "units/probe_0001/spk_group_0002/s.clu.standard.2"),
          "an empty destination is replaced", err);

    fs::remove_all(root);
    std::printf("%s\n", fails ? "FAILED" : "PASSED");
    return fails ? 1 : 0;
}
