// lineage.hpp — signal bases: a cleaned recording's name, <session>-<lineage>.
//
// ndm_extractemg and ndm_stripdat write a cleaned recording under a base of its own: rat01-e
// (EMG removed), rat01-es1 (round 1's units subtracted), rat01-es1s2 ...; every product of that
// signal takes the base (rat01-es1.clu.fc_unmix.7).  The session's parameters stay in the
// root's file (rat01.yaml); <base>.yaml is at most a link to it (ndm_lineage ensure-yaml).
// The grammar is doc/ndmanager-plugins/commands/ndm_lineage.md; ndm_lineage (Python) and
// fiber-kit's neuro_io.parse_signal_base are its other mirrors, all checked against
// test/lineage_vectors.tsv (contract.yaml: vectors).
//
// A base is <root>-<codes> only when the part after the last '-' is a run of codes (e, s<r>
// with r >= 1, c, a, w) and <root> has a real (not linked) parameter file beside it; anything
// else is a root itself, so a session name may contain '-' or end in "-e".
#pragma once

#include <filesystem>
#include <regex>
#include <string>
#include <system_error>
#include <vector>

namespace neurosuite::lineage {

struct SignalBase {
    std::string root;                 // <dir>/<root> -- the base itself when it is no signal base
    std::vector<std::string> codes;   // in the order applied; empty: a root
    bool isSignal() const { return !codes.empty(); }
};

// A session root: a real (not linked) <path>.yaml, .yml or .xml.
inline bool isRoot(const std::string& path)
{
    namespace fs = std::filesystem;
    for (const char* ext : {".yaml", ".yml", ".xml"}) {
        std::error_code ec;
        const fs::path f(path + ext);
        if (fs::exists(f, ec) && !fs::is_symlink(fs::symlink_status(f, ec))) return true;
    }
    return false;
}

// The root and codes of @p base (<dir>/<name>, no extension).
inline SignalBase parse(const std::string& base)
{
    static const std::regex lineageRe("^(?:e|s[1-9][0-9]*|c|a|w)+$");
    static const std::regex codeRe("e|s[1-9][0-9]*|c|a|w");
    SignalBase out{base, {}};
    const std::string::size_type slash = base.find_last_of('/');
    const std::string dir  = slash == std::string::npos ? std::string() : base.substr(0, slash + 1);
    const std::string name = slash == std::string::npos ? base : base.substr(slash + 1);
    const std::string::size_type dash = name.find_last_of('-');
    if (dash == std::string::npos || dash == 0) return out;
    const std::string head = name.substr(0, dash), tail = name.substr(dash + 1);
    if (!std::regex_match(tail, lineageRe) || !isRoot(dir + head)) return out;
    out.root = dir + head;
    for (std::sregex_iterator it(tail.begin(), tail.end(), codeRe), end; it != end; ++it)
        out.codes.push_back(it->str());
    return out;
}

} // namespace neurosuite::lineage
