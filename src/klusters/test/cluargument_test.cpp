// cluargument_test.cpp -- which .clu "klusters <group> [stage] [method]" opens.
//
// A session directory is made for each case (flat, then the units databank
// layout).  Checked: the group alone opens the .clu without a stage; a stage
// opens the one file of that stage; two methods with the stage open nothing
// and both are named; the method then picks one; a word that is no stage is
// taken as a method without a stage; working copies and other groups' files
// are not candidates; a group with no .clu, a stage no file has, and three
// words give an error that lists what there is; in a units session the files
// are found in the group's directory from the session directory, and from the
// group's directory itself; two sessions in one directory are told apart only
// by naming the file.  Qt-free, own main, run via ctest.

#include "cluargument.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static int g_fail = 0, g_ran = 0;
static void check(bool ok, const std::string& what, const std::string& detail = std::string())
{
    ++g_ran;
    if (!ok) { std::printf("FAIL: %s\n%s", what.c_str(), detail.c_str()); ++g_fail; }
}

static void touch(const fs::path& p, const std::string& text = std::string())
{
    fs::create_directories(p.parent_path());
    std::ofstream(p) << text;
}

static bool endsWith(const std::string& s, const std::string& tail)
{
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

int main()
{
    using cluargument::resolve;
    const fs::path root = fs::temp_directory_path() / ("cluargument_test_" + std::to_string(std::rand()));
    fs::remove_all(root);

    check(cluargument::isGroupNumber("8") && cluargument::isGroupNumber("12") && !cluargument::isGroupNumber("")
              && !cluargument::isGroupNumber("8a") && !cluargument::isGroupNumber("s.clu.8")
              && !cluargument::isGroupNumber("12345678901"),
          "a group number is digits only, at most nine");

    // ── a flat session ──
    {
        const fs::path d = root / "flat";
        touch(d / "s.yaml", "acquisitionSystem: {nChannels: 8}\n");
        for (const char* n : { "s.clu.stderiv_C5.8", "s.clu.stderiv_C5.8.fc_session", "s.clu.stderiv_C5.8.fc_unmix",
                               "s.clu.stderiv_C5_D34.8.fc_unmix", "s.clu.standard.8.fc_unmix.pending",
                               "s.clu.stderiv_C5.8.fc_session.saving", "s.clu.stderiv_C5.6.fc_session",
                               "s.clu.standard.7", "s.clu.stderiv_C5.7", "s.fet.stderiv_C5.8", "s.clu.9",
                               "s.res.stderiv_C5.8.fc_session" })
            touch(d / n);
        const std::string dir = d.generic_string();
        check(cluargument::cluFiles(dir, 8).size() == 4, "group 8 has four .clu files: no working copy, no other group, no other type",
              cluargument::describe(cluargument::cluFiles(dir, 8)));
        check(endsWith(resolve(dir, 8, {}).path, "/s.clu.stderiv_C5.8"), "the group alone: the .clu without a stage");
        check(endsWith(resolve(dir, 8, { "fc_session" }).path, "/s.clu.stderiv_C5.8.fc_session"),
              "a stage one method has: that file", resolve(dir, 8, { "fc_session" }).error);
        {
            const cluargument::Resolution r = resolve(dir, 8, { "fc_unmix" });
            check(r.path.empty() && r.error.find("2 .clu files") != std::string::npos
                      && r.error.find("stderiv_C5.8.fc_unmix") != std::string::npos
                      && r.error.find("stderiv_C5_D34.8.fc_unmix") != std::string::npos
                      && r.error.find("klusters 8 fc_unmix <method>") != std::string::npos,
                  "a stage two methods have: none opened, both named, and how to choose", r.error);
        }
        check(endsWith(resolve(dir, 8, { "fc_unmix", "stderiv_C5_D34" }).path, "/s.clu.stderiv_C5_D34.8.fc_unmix"),
              "stage and method: that file");
        check(endsWith(resolve(dir, 8, { "fc_unmix", "stderiv_C5" }).path, "/s.clu.stderiv_C5.8.fc_unmix"),
              "stage and the other method: the other file");
        check(endsWith(resolve(dir, 8, { "stderiv_C5" }).path, "/s.clu.stderiv_C5.8"),
              "a word that is no stage: a method, without a stage");
        check(endsWith(resolve(dir, 8, { "", "stderiv_C5" }).path, "/s.clu.stderiv_C5.8"),
              "an empty stage and a method: the file without a stage");
        {
            const cluargument::Resolution r = resolve(dir, 7, {});
            check(r.path.empty() && r.error.find("2 .clu files without a stage") != std::string::npos
                      && r.error.find("klusters 7 \"\" <method>") != std::string::npos,
                  "the group alone with two methods: none opened, both named", r.error);
            check(endsWith(resolve(dir, 7, { "standard" }).path, "/s.clu.standard.7"), "... and the method picks one");
        }
        check(endsWith(resolve(dir, 9, {}).path, "/s.clu.9"), "an untagged name is the group's .clu too");
        {
            const cluargument::Resolution r = resolve(dir, 8, { "nostage" });
            check(r.path.empty() && r.error.find("no .clu of stage nostage") != std::string::npos
                      && r.error.find("s.clu.stderiv_C5.8.fc_session") != std::string::npos,
                  "a stage no file has: an error with the files there are", r.error);
            check(resolve(dir, 8, { "fc_session", "standard" }).path.empty(), "a method the stage does not have: none");
            check(resolve(dir, 5, {}).path.empty() && resolve(dir, 5, {}).error.find("no .clu file of group 5") != std::string::npos,
                  "a group with no .clu: an error");
            check(resolve(dir, 8, { "a", "b", "c" }).path.empty(), "three words after the group: an error");
            // NEGATIVE CONTROL: the working copy is not what makes fc_session unique.
            fs::remove(d / "s.clu.stderiv_C5.8.fc_session.saving");
            check(endsWith(resolve(dir, 8, { "fc_session" }).path, "/s.clu.stderiv_C5.8.fc_session"),
                  "without the working copy the answer is the same");
            touch(d / "s.clu.standard.8.fc_session");
            check(resolve(dir, 8, { "fc_session" }).path.empty(),
                  "NEGATIVE CONTROL: a second method's file of the stage makes it ambiguous");
        }
    }

    // ── a units session: the group's files are in its directory ──
    {
        const fs::path d = root / "units";
        touch(d / "s.yaml", "acquisitionSystem: {nChannels: 8}\ndatabank: {layout: units, version: 1}\n");
        touch(d / "s.emg.meta.yaml", "method: bands\n");
        const fs::path g8 = d / "units/probe_0001/spk_group_0008";
        touch(g8 / "s.clu.stderiv_C5.8.fc_session");
        touch(g8 / "s.clu.stderiv_C5.8");
        touch(d / "units/probe_0002/spk_group_0009/s.clu.standard.9.fc_session");
        const std::string dir = d.generic_string();
        check(endsWith(resolve(dir, 8, { "fc_session" }).path, "/units/probe_0001/spk_group_0008/s.clu.stderiv_C5.8.fc_session"),
              "units, from the session directory: the file in the group's directory", resolve(dir, 8, { "fc_session" }).error);
        check(endsWith(resolve(dir, 9, { "fc_session" }).path, "/units/probe_0002/spk_group_0009/s.clu.standard.9.fc_session"),
              "units: a group on another probe");
        check(endsWith(resolve(g8.generic_string(), 8, { "fc_session" }).path, "/spk_group_0008/s.clu.stderiv_C5.8.fc_session"),
              "units, from the group's own directory");
        check(resolve(dir, 7, {}).path.empty(), "units: a group with no directory has no .clu");
    }

    // ── two sessions in one directory ──
    {
        const fs::path d = root / "two";
        touch(d / "a.yaml"); touch(d / "b.yaml");
        touch(d / "a.clu.standard.3"); touch(d / "b.clu.standard.3"); touch(d / "b.clu.standard.4");
        const std::string dir = d.generic_string();
        const cluargument::Resolution r = resolve(dir, 3, {});
        check(r.path.empty() && r.error.find("a.clu.standard.3") != std::string::npos
                  && r.error.find("b.clu.standard.3") != std::string::npos,
              "two sessions with the group: none opened, both named", r.error);
        check(endsWith(resolve(dir, 4, {}).path, "/b.clu.standard.4"), "the group only one of them has: that file");
    }

    fs::remove_all(root);
    std::printf("%d checks, %d failed\n", g_ran, g_fail);
    return g_fail ? 1 : 0;
}
