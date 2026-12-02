// cluargument.h -- the .clu a command line names by group, stage and method.
//
//     klusters 8                          the group's .clu without a stage
//     klusters 8 fc_session               the one with that stage
//     klusters 8 fc_session stderiv_C5    ... of that method
//
// run in the session directory (or in the group's own).  The files looked at are
// the group's .clu files of every session there: those in the directory itself
// (the flat layout, and a group directory), and for each session YAML in it the
// ones in the group's directory of the session's databank layout.  Working copies
// (.pending, .saving) are not files to open.
//
// A file is named <session>.clu[.<method>].<group>[.<stage>] (custody.hpp).  With
// no method given the file must be the only one of its stage: when two methods
// have it, the answer names them and none is opened.  One word after the group is
// a stage; when no file has that stage it is taken as a method without a stage
// (klusters 8 stderiv_C5).
//
// Qt-free (std, custody.hpp, databank.hpp), so cluargument_test.cpp tests it alone.

#ifndef KLUSTERS_CLUARGUMENT_H
#define KLUSTERS_CLUARGUMENT_H

#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include <neurosuite/core/custody.hpp>
#include <neurosuite/core/databank.hpp>

namespace cluargument {

struct Candidate {
    std::string path;      // as it is opened
    std::string session;
    std::string method;    // "" for an untagged name
    std::string stage;     // "" for the file without one
};

struct Resolution {
    std::string path;      // the file to open; empty when there is not exactly one
    std::string error;     // why not, with the files there are
};

// A group number: digits only, short enough for an int.
inline bool isGroupNumber(const std::string& word)
{
    return neurosuite::custody::isAllDigits(word) && word.size() <= neurosuite::custody::kMaxOrderDigits;
}

// The .clu files of @p group in @p dir and in the group's directory of every
// session whose YAML is in @p dir, sorted by path.
inline std::vector<Candidate> cluFiles(const std::string& dir, int group)
{
    namespace fs = std::filesystem;
    namespace custody = neurosuite::custody;
    std::vector<Candidate> found;
    auto scan = [&](const std::string& where, const std::string& onlySession) {
        std::error_code ec;
        for (fs::directory_iterator it(where, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const std::string name = it->path().filename().generic_string();
            if (custody::stripWorkingSuffix(name) != name) continue;
            const custody::Anchor a = custody::parseAnchor(name);
            if (!a.ok || a.type != "clu" || a.group != group) continue;
            if (!onlySession.empty() && a.base != onlySession) continue;
            const std::string path = it->path().generic_string();
            if (std::none_of(found.begin(), found.end(), [&](const Candidate& c) { return c.path == path; }))
                found.push_back({ path, a.base, a.method, a.suffix });
        }
    };
    scan(dir, std::string());
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || it->path().extension() != ".yaml") continue;
        const neurosuite::databank::Session s =
            neurosuite::databank::sessionOfBase((fs::path(dir) / it->path().stem()).generic_string());
        if (!s.ok || s.groupDirRel(group).empty()) continue;      // a layout not known, or the flat one
        scan(s.groupDir(group), s.name);
    }
    std::sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) { return a.path < b.path; });
    return found;
}

// One line per file: its path from @p dir, its method and its stage.
inline std::string describe(const std::vector<Candidate>& files, const std::string& dir = std::string())
{
    const std::string prefix = dir.empty() || dir.back() == '/' ? dir : dir + "/";
    std::string text;
    for (const Candidate& c : files) {
        const bool under = !prefix.empty() && c.path.compare(0, prefix.size(), prefix) == 0;
        text += "  " + (under ? c.path.substr(prefix.size()) : c.path) + "   (method "
                + (c.method.empty() ? "none" : c.method) + ", stage " + (c.stage.empty() ? "none" : c.stage) + ")\n";
    }
    return text;
}

// The one .clu of @p group that @p words name: none, <stage>, or <stage> <method>.
inline Resolution resolve(const std::string& dir, int group, const std::vector<std::string>& words)
{
    Resolution r;
    const std::string g = std::to_string(group);
    if (words.size() > 2) {
        r.error = "klusters: after the group " + g + " come a stage and a method at most\n";
        return r;
    }
    const std::vector<Candidate> all = cluFiles(dir, group);
    if (all.empty()) {
        r.error = "klusters: no .clu file of group " + g + " in " + dir
                  + " (run it in the session directory, or name the file)\n";
        return r;
    }
    std::vector<Candidate> hits;
    std::string wanted;
    auto keep = [&](const std::string& stage, const std::string* method) {
        hits.clear();
        for (const Candidate& c : all)
            if (c.stage == stage && (!method || c.method == *method)) hits.push_back(c);
    };
    if (words.empty()) {
        keep(std::string(), nullptr);
        wanted = "without a stage";
    } else if (words.size() == 1) {
        keep(words[0], nullptr);
        wanted = "of stage " + words[0];
        if (hits.empty()) {                       // not a stage: a method, without a stage
            keep(std::string(), &words[0]);
            if (!hits.empty()) wanted = "of method " + words[0] + " without a stage";
            else wanted = "of stage " + words[0] + ", or of method " + words[0] + " without a stage";
        }
    } else {
        keep(words[0], &words[1]);
        wanted = (words[0].empty() ? std::string("without a stage") : "of stage " + words[0])
                 + " and method " + words[1];
    }
    if (hits.size() == 1) {
        r.path = hits.front().path;
        return r;
    }
    if (hits.empty())
        r.error = "klusters: group " + g + " has no .clu " + wanted + ".  It has:\n" + describe(all, dir);
    else
        r.error = "klusters: group " + g + " has " + std::to_string(hits.size()) + " .clu files " + wanted
                  + ":\n" + describe(hits, dir)
                  + (words.size() < 2 ? "Name the method too: klusters " + g + " "
                                            + (words.empty() ? std::string("\"\"") : words[0]) + " <method>\n"
                                      : std::string("Name the file itself.\n"));
    return r;
}

}  // namespace cluargument

#endif  // KLUSTERS_CLUARGUMENT_H
