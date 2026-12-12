// databank.hpp — WHERE a session's files are: the databank layout.
//
// custody.hpp names a file (<session>.<type>.<method>.<group>[.<stage>]) and decides
// which copy a program reads.  This header decides the DIRECTORY the name lives in.
// The two are kept apart so a new directory structure is one Layout class here (and
// one in each mirror), and no program changes: a program asks a Session for a
// path, and passes Session::groupBase(group) wherever custody wants a base.
//
// The layout is named in the session YAML, with a version:
//
//     databank: {layout: units, version: 1}
//
// A session without the key is flat, version 1 (every file in the session
// directory, as every session before this one).  Layouts:
//
//   flat  1   <session dir>/<session>.<type>.<method>.<group>
//   units 1   <session dir>/units/probe_<PPPP>/spk_group_<GGGG>/<session>.<type>.<method>.<group>
//             PPPP = the group's probe id + 1, GGGG = the spike group (the file's own
//             group number), both 4 digits at least.  The probe of a group is
//             spikeDetection.channelGroups[g-1].probeId (0 when absent, as the
//             session reader has it).
//
// In every layout the session-wide files (.dat .fil .yaml .xml .nrs .par .eeg .lfp,
// and anything not of a spike group) stay in the session directory.
//
// A layout or version this program does not know: Session::ok is false and
// Session::problem says so -- a program must not write into it (guessing paths
// would scatter a session's files).
//
// Header-only and dependency-free like custody.hpp (std only, no Qt, no yaml): the
// databank key is read by a small scanner (readDatabank) that knows the two forms
// a YAML mapping takes for it; the probe of each group is filled in by a program
// that reads the session YAML (setProbeOfGroup).  Without it a group's directory is
// found by its number alone -- group numbers are unique in a session, so
// units/probe_*/spk_group_<GGGG> is that group's -- and a group with no directory
// yet goes under probe 0.
//
// Mirrors: ndm_resolve_io.py (Databank, Session, locate_session), ndm_custody
// (ndm_group_base and friends) and fiber-kit's neuro_io; one table holds them to the
// same answers: libneurosuite-core/test/databank_vectors.tsv.

#ifndef NEUROSUITE_DATABANK_HPP
#define NEUROSUITE_DATABANK_HPP

#include "custody.hpp"
#include "lineage.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace neurosuite {
namespace databank {

inline const char* kKey() { return "databank"; }

// The layout a session names, as written.  present: the YAML has the key.
struct Databank {
    std::string layout = "flat";
    int         version = 1;
    bool        present = false;
    bool        ok = true;          // false: the key is there but not understood
};

// ── the databank key, read without a YAML library ──────────────────────────
// Understands the top-level key in its flow and block forms:
//     databank: {layout: units, version: 1}
//     databank:
//       layout: units
//       version: 1
// with quoted or bare scalars and trailing comments.  Anything else under the key
// (a list, an alias, a multi-line flow mapping) is not ok.

namespace detail {

inline std::string trim(const std::string& s)
{
    const auto b = s.find_first_not_of(" \t\r");
    if (b == std::string::npos) return std::string();
    const auto e = s.find_last_not_of(" \t\r");
    return s.substr(b, e - b + 1);
}

// Drop a comment (" #..." outside quotes) and the quotes around a scalar.
inline std::string scalar(const std::string& raw)
{
    std::string s = trim(raw);
    if (!s.empty() && (s[0] == '"' || s[0] == '\'')) {
        const auto end = s.find(s[0], 1);
        return end == std::string::npos ? std::string() : s.substr(1, end - 1);
    }
    const auto hash = s.find(" #");
    if (hash != std::string::npos) s = s.substr(0, hash);
    return trim(s);
}

inline bool keyValue(const std::string& part, std::string& key, std::string& value)
{
    const auto colon = part.find(':');
    if (colon == std::string::npos) return false;
    key = scalar(part.substr(0, colon));
    value = scalar(part.substr(colon + 1));
    return !key.empty();
}

inline bool toInt(const std::string& s, int& v)
{
    if (s.empty() || s.size() > 9 || s.find_first_not_of("0123456789") != std::string::npos) return false;
    v = std::stoi(s);
    return true;
}

inline void take(Databank& d, const std::string& key, const std::string& value, bool& sawLayout, bool& sawVersion)
{
    if (key == "layout") { d.layout = value; sawLayout = true; }
    else if (key == "version") { int v = 0; if (toInt(value, v)) { d.version = v; sawVersion = true; } else d.ok = false; }
}

} // namespace detail

inline Databank readDatabankText(const std::string& text)
{
    Databank d;
    std::istringstream in(text);
    std::string line;
    bool inBlock = false, sawLayout = false, sawVersion = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string t = detail::trim(line);
        if (inBlock) {
            if (t.empty() || t[0] == '#') continue;
            if (line[0] != ' ' && line[0] != '\t') break;          // the next top-level key
            std::string k, v;
            if (!detail::keyValue(t, k, v)) { d.ok = false; break; }
            detail::take(d, k, v, sawLayout, sawVersion);
            continue;
        }
        if (line.compare(0, 9, "databank:") != 0) continue;
        d.present = true;
        const std::string rest = detail::scalar(line.substr(9));
        if (rest.empty()) { inBlock = true; continue; }
        if (rest.front() != '{' || rest.back() != '}') { d.ok = false; break; }
        std::string body = rest.substr(1, rest.size() - 2);
        std::string::size_type start = 0;
        while (start <= body.size()) {
            const auto comma = body.find(',', start);
            const std::string part = body.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            if (!detail::trim(part).empty()) {
                std::string k, v;
                if (!detail::keyValue(part, k, v)) { d.ok = false; break; }
                detail::take(d, k, v, sawLayout, sawVersion);
            }
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        break;
    }
    if (d.present && (!sawLayout || !sawVersion || d.layout.empty())) d.ok = false;
    return d;
}

inline Databank readDatabank(const std::string& yamlPath)
{
    std::ifstream in(yamlPath);
    if (!in) return Databank{};
    std::stringstream ss;
    ss << in.rdbuf();
    return readDatabankText(ss.str());
}

// The key as the session YAML writers put it (one line, flow form).
inline std::string databankLine(const std::string& layout, int version)
{
    return std::string(kKey()) + ": {layout: " + layout + ", version: " + std::to_string(version) + "}";
}

// ── layouts ─────────────────────────────────────────────────────────────────

// A directory structure.  Paths are relative to the session directory, with '/'.
class Layout {
public:
    virtual ~Layout() = default;
    virtual std::string name() const = 0;
    virtual int version() const = 0;
    // The directory spike group @p group (on probe @p probeId, 0-based) keeps its files in.
    virtual std::string groupDir(int group, int probeId) const = 0;
    // The group directories that exist for @p group under @p sessionDir (its probe unknown).
    virtual std::vector<std::string> existingGroupDirs(const std::string& sessionDir, int group) const = 0;
    // If @p dir is a group directory of this layout, the session directory it is in.
    virtual bool sessionDirOf(const std::string& dir, std::string& sessionDir) const = 0;
};

namespace detail {

inline std::string number4(int n)
{
    std::string s = std::to_string(n < 0 ? 0 : n);
    if (s.size() < 4) s.insert(0, 4 - s.size(), '0');
    return s;
}

// "<prefix><4+ digits>" -> the number, or -1.
inline int numbered(const std::string& name, const std::string& prefix)
{
    if (name.size() < prefix.size() + 4 || name.compare(0, prefix.size(), prefix) != 0) return -1;
    const std::string digits = name.substr(prefix.size());
    int v = -1;
    return toInt(digits, v) ? v : -1;
}

inline std::string parentOf(const std::string& dir)
{
    const std::filesystem::path p(dir);
    return p.has_parent_path() ? p.parent_path().generic_string() : std::string(".");
}

inline std::string leafOf(const std::string& dir)
{
    return std::filesystem::path(dir).filename().generic_string();
}

} // namespace detail

class FlatLayout : public Layout {
public:
    std::string name() const override { return "flat"; }
    int version() const override { return 1; }
    std::string groupDir(int, int) const override { return std::string(); }
    std::vector<std::string> existingGroupDirs(const std::string&, int) const override { return { std::string() }; }
    bool sessionDirOf(const std::string& dir, std::string& sessionDir) const override { sessionDir = dir; return true; }
};

class UnitsLayout : public Layout {
public:
    std::string name() const override { return "units"; }
    int version() const override { return 1; }
    std::string groupDir(int group, int probeId) const override
    {
        return "units/probe_" + detail::number4(probeId + 1) + "/spk_group_" + detail::number4(group);
    }
    std::vector<std::string> existingGroupDirs(const std::string& sessionDir, int group) const override
    {
        namespace fs = std::filesystem;
        std::vector<std::string> out;
        std::error_code ec;
        for (fs::directory_iterator it(fs::path(sessionDir) / "units", ec), end; !ec && it != end; it.increment(ec)) {
            const std::string probe = it->path().filename().generic_string();
            if (detail::numbered(probe, "probe_") < 1 || !it->is_directory(ec)) continue;
            for (fs::directory_iterator g(it->path(), ec), gend; !ec && g != gend; g.increment(ec)) {
                const std::string leaf = g->path().filename().generic_string();
                if (detail::numbered(leaf, "spk_group_") == group && g->is_directory(ec))
                    out.push_back("units/" + probe + "/" + leaf);
            }
            ec.clear();
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    bool sessionDirOf(const std::string& dir, std::string& sessionDir) const override
    {
        const std::string groupLeaf = detail::leafOf(dir);
        const std::string probeDir = detail::parentOf(dir);
        const std::string unitsDir = detail::parentOf(probeDir);
        if (detail::numbered(groupLeaf, "spk_group_") < 0 || detail::numbered(detail::leafOf(probeDir), "probe_") < 1
            || detail::leafOf(unitsDir) != "units") return false;
        sessionDir = detail::parentOf(unitsDir);
        return true;
    }
};

// The layout called @p name at @p version; null when this program does not know it.
inline std::shared_ptr<const Layout> makeLayout(const std::string& name, int version)
{
    if (name == "flat" && version == 1) return std::make_shared<FlatLayout>();
    if (name == "units" && version == 1) return std::make_shared<UnitsLayout>();
    return nullptr;
}

// Most specific first: locateSession tries each in turn on a file's directory.
inline std::vector<std::shared_ptr<const Layout>> knownLayouts()
{
    return { std::make_shared<UnitsLayout>(), std::make_shared<FlatLayout>() };
}

// ── a session ───────────────────────────────────────────────────────────────

class Session {
public:
    std::string dir;                                  // the session directory
    std::string name;                                 // <session>, or a signal base <session>-<lineage>
    std::string paramName;                            // a signal base's root (lineage.hpp): its parameter file
    std::shared_ptr<const Layout> layout = std::make_shared<FlatLayout>();
    bool        ok = true;
    std::string problem;                              // why not ok

    // <dir>/<name>: the base of the session-wide files (.dat, .fil, .yaml, ...).
    std::string base() const { return join(dir, name); }
    // The session's parameter file: a signal base's root's (rat01-es1 -> rat01.yaml, which
    // <base>.yaml at most links to), else <base>.yaml.
    std::string paramBase() const { return paramName.empty() ? base() : join(dir, paramName); }
    std::string yamlPath() const { return paramBase() + ".yaml"; }

    void setProbeOfGroup(const std::map<int, int>& probeOfGroup) { probes = probeOfGroup; }
    const std::map<int, int>& probeOfGroup() const { return probes; }

    // The directory of group @p group, relative to dir: its probe's when it is known,
    // else the one that exists, else on probe 0.
    std::string groupDirRel(int group) const
    {
        const auto it = probes.find(group);
        if (it != probes.end()) return layout->groupDir(group, it->second);
        const std::vector<std::string> there = layout->existingGroupDirs(dir, group);
        return there.empty() ? layout->groupDir(group, 0) : there.front();
    }
    std::string groupDir(int group) const { return join(dir, groupDirRel(group)); }

    // <group dir>/<name>: what custody wants as the base of group @p group's files.
    std::string groupBase(int group) const { return join(groupDir(group), name); }

    // The base for a file of @p type: the group's for a per-group type, the session's otherwise.
    std::string baseFor(const std::string& type, int group) const
    {
        return custody::classify(type) == custody::Klass::SessionWide ? base() : groupBase(group);
    }

    // Make the group's directory, for a writer.  False when it cannot be made.
    bool ensureGroupDir(int group) const
    {
        std::error_code ec;
        std::filesystem::create_directories(groupDir(group), ec);
        return !ec && std::filesystem::is_directory(groupDir(group), ec);
    }

private:
    std::map<int, int> probes;

    static std::string join(const std::string& a, const std::string& b)
    {
        if (b.empty()) return a;
        if (a.empty() || a == ".") return b;
        return a.back() == '/' ? a + b : a + "/" + b;
    }
};

// The layout the YAML at @p yamlPath names, set on @p s; a key not understood, or a
// layout or version not known here, leaves s.ok false with the reason.
inline void applyDatabank(Session& s, const Databank& d)
{
    if (!d.ok) { s.ok = false; s.problem = "the session's databank key is not understood"; return; }
    auto l = makeLayout(d.layout, d.version);
    if (!l) {
        s.ok = false;
        s.problem = "databank layout '" + d.layout + "' version " + std::to_string(d.version)
                    + " is not known to this program";
        return;
    }
    s.layout = l;
}

// The session whose base is @p base (<session dir>/<session>), its layout from <base>.yaml.
inline Session sessionOfBase(const std::string& base)
{
    Session s;
    const std::filesystem::path p(base);
    s.dir = p.has_parent_path() ? p.parent_path().generic_string() : std::string(".");
    s.name = p.filename().generic_string();
    const lineage::SignalBase sb = lineage::parse(s.base());
    if (sb.isSignal()) s.paramName = std::filesystem::path(sb.root).filename().generic_string();
    applyDatabank(s, readDatabank(s.yamlPath()));
    return s;
}

// The session a file belongs to -- a group's file in any layout, or a session-wide one.
// A session YAML beside the file (<dir>/<name>.yaml) makes <dir> the session directory: no
// layout keeps the YAML in a group directory, so the file is in a session of its own there
// (Klusters' recluster sub-session, a copy).  Otherwise the session directory is the one of
// the layout whose group directory the file is in.  The layout is then the session YAML's
// when it has the key, else the one the file was found in.
inline Session locateSession(const std::string& path)
{
    namespace fs = std::filesystem;
    const fs::path p(custody::stripWorkingSuffix(path));
    const std::string dir = p.has_parent_path() ? p.parent_path().generic_string() : std::string(".");
    const custody::Anchor a = custody::parseAnchor(p.generic_string());
    Session s;
    if (a.ok) s.name = a.base;
    else {
        s.name = p.filename().generic_string();
        const auto dot = s.name.find_last_of('.');
        if (dot != std::string::npos && dot > 0) s.name = s.name.substr(0, dot);
    }
    std::error_code ec;
    // a signal base (rat01-es1) whose root's parameter file is beside it counts as one beside it
    if (fs::exists(fs::path(dir) / (s.name + ".yaml"), ec)
        || lineage::parse((fs::path(dir) / s.name).generic_string()).isSignal()) {
        s.dir = dir;
    } else {
        for (const auto& l : knownLayouts()) {
            std::string sd;
            if (!l->sessionDirOf(dir, sd)) continue;
            s.dir = sd;
            s.layout = l;
            break;
        }
    }
    if (const lineage::SignalBase sb = lineage::parse(s.base()); sb.isSignal())
        s.paramName = fs::path(sb.root).filename().generic_string();
    if (fs::exists(s.yamlPath(), ec)) {
        const Databank d = readDatabank(s.yamlPath());
        if (d.present || s.layout->name() == "flat") applyDatabank(s, d);
    }
    return s;
}

// ── custody through a session ───────────────────────────────────────────────

inline std::string methodPath(const Session& s, const std::string& type, const std::string& method, int group)
{ return custody::methodPath(s.baseFor(type, group), type, method, group); }

inline std::string stagePath(const Session& s, const std::string& type, const std::string& method, int group,
                             const std::string& stage)
{ return custody::stagePath(s.baseFor(type, group), type, method, group, stage); }

inline std::string untaggedPath(const Session& s, const std::string& type, int group)
{ return custody::untaggedPath(s.baseFor(type, group), type, group); }

inline std::string sessionPath(const Session& s, const std::string& type)
{ return custody::sessionPath(s.base(), type); }

inline custody::Resolved resolve(const Session& s, const std::string& type, int group, const std::string& method)
{ return custody::resolve(s.baseFor(type, group), type, group, method); }

inline custody::Resolved resolveAny(const Session& s, const std::string& type, int group,
                                    const std::string& preferred = std::string())
{ return custody::resolveAny(s.baseFor(type, group), type, group, preferred); }

inline custody::Resolved supersampledRes(const Session& s, int group, int factor,
                                         const std::string& preferred = std::string())
{ return custody::supersampledRes(s.groupBase(group), group, factor, preferred); }

// ── which files are a group's ───────────────────────────────────────────────
// A layout moves every file of a spike group, not only the types custody resolves: the
// writers' own (.shadowmark, .strip, .wti, .eap, .tcl, .loc, .fibers, .chunks, ...) too.
// A file of session @p name is group g's when it is
//     <name>.<type>[.<method>...].<g>[.<stage>...]
// -- the type starting with a letter, the first all-digit token after it the group -- and
// the type is not one
// of the session's own: the session-wide types (.fil .dat .lfp .eeg .yaml .yml .xml .nrs
// .par), the probes' geometry (<name>.probe.<id>.probe), NeuroScope's events
// (<name>.evt.<id>) and ndm_extractemg's per-probe EMG files (<name>.emg.<id>, and the
// method emg: <name>.res.emg.<id>, <name>.spk.emg.<id>).  A working copy's suffix
// (.pending, .saving) is read through.
inline bool isSessionTypeForLayout(const std::string& type)
{
    return custody::isSessionWideType(type) || type == "yml" || type == "probe" || type == "evt" || type == "emg";
}

// A method whose files are the session's whatever their type: emg (named by probe).
inline bool isSessionMethodForLayout(const std::string& method) { return method == "emg"; }

// The group of the file named @p fileName in session @p name, or -1 when it is not a group's.
inline int groupOfFile(const std::string& fileName, const std::string& name)
{
    const std::string fn = custody::stripWorkingSuffix(fileName);
    if (name.empty() || fn.size() <= name.size() + 1 || fn.compare(0, name.size() + 1, name + ".") != 0) return -1;
    const std::vector<std::string> parts = custody::splitDots(fn.substr(name.size() + 1));
    // the type starts with a letter: jg.05.res.1 is session jg.05's, not jg's
    if (parts.size() < 2 || parts[0].empty() || !std::isalpha(static_cast<unsigned char>(parts[0][0]))
        || isSessionTypeForLayout(parts[0]) || isSessionMethodForLayout(parts[1])) return -1;
    for (std::size_t i = 1; i < parts.size(); ++i)
        if (custody::isAllDigits(parts[i]) && parts[i].size() <= custody::kMaxOrderDigits) return std::stoi(parts[i]);
    return -1;
}

// Every file of group @p group: in its directory, of the group by groupOfFile (working
// copies, stages and the writers' own types included), sorted.  Full paths.
inline std::vector<std::string> groupFiles(const Session& s, int group)
{
    namespace fs = std::filesystem;
    std::vector<std::string> out;
    std::error_code ec;
    const std::string gd = s.groupDir(group);
    for (fs::directory_iterator it(gd.empty() ? fs::path(".") : fs::path(gd), ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        if (groupOfFile(it->path().filename().generic_string(), s.name) == group)
            out.push_back(it->path().generic_string());
    }
    std::sort(out.begin(), out.end());
    return out;
}

// True when @p dir holds a file of a spike group of session @p name in the flat layout
// (groupOfFile).  A writer of a NEW session YAML asks this: a session whose groups are
// already there is flat.
inline bool flatGroupFilesExist(const std::string& dir, const std::string& name)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    for (fs::directory_iterator it(dir.empty() ? fs::path(".") : fs::path(dir), ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        if (groupOfFile(it->path().filename().generic_string(), name) >= 0) return true;
    }
    return false;
}

// ── a file a document names, after the session moved ────────────────────────
// Where the file named @p fileName (a name, no directory) of session @p s is now, for a
// document that keeps absolute paths (NeuroScope's .nrs) when the path it has no longer
// exists: in the session directory, else -- a group's file, after the session moved to
// another layout (ndm_databank migrate) or to another place -- in a directory of its group
// (any probe).  Empty when it is in neither.
inline std::string findSessionFile(const Session& s, const std::string& fileName)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path beside = fs::path(s.dir.empty() ? "." : s.dir) / fileName;
    if (fs::is_regular_file(beside, ec)) return beside.generic_string();
    const int g = groupOfFile(fileName, s.name);
    if (g < 0 || !s.ok) return std::string();
    for (const std::string& rel : s.layout->existingGroupDirs(s.dir, g)) {
        const fs::path there = fs::path(s.dir.empty() ? "." : s.dir) / rel / fileName;
        if (fs::is_regular_file(there, ec)) return there.generic_string();
    }
    return std::string();
}

// ── a group that changes probe ──────────────────────────────────────────────
// In units a group's directory names its probe.  A session YAML that gives a group another
// probe -- or gives its number to a group on another probe -- names another directory for
// its files than the one they are in.  A writer of such a YAML asks groupMoves() first: one
// GroupMove per group directory on disk that the new YAML does not name.  It either refuses
// (the files would be stranded) or moves each directory to where the YAML puts it
// (applyGroupMoves) before it writes, and puts them back (revertGroupMoves) when the write
// fails.  A move is blocked -- and the writer must refuse -- when the destination holds files
// already, when the group has directories under two probes, or when the directory holds
// Klusters working copies (.pending, .saving: the group is open).
struct GroupMove {
    int         group = 0;
    std::string fromRel;           // relative to the session directory
    std::string toRel;
    bool        blocked = false;
    std::string why;               // when blocked
};

// The moves a YAML whose layout and probes are @p next's needs (next.dir and next.name the
// session's; next.probeOfGroup() the YAML's groups).  Empty for a layout whose directories do
// not name probes (flat), or when every group's directory is where the YAML puts it.
inline std::vector<GroupMove> groupMoves(const Session& next)
{
    namespace fs = std::filesystem;
    std::vector<GroupMove> out;
    if (!next.ok) return out;
    std::error_code ec;
    const fs::path root(next.dir.empty() ? "." : next.dir);
    for (const auto& [group, probe] : next.probeOfGroup()) {
        (void)probe;
        const std::string want = next.groupDirRel(group);
        std::vector<std::string> there;
        for (const std::string& rel : next.layout->existingGroupDirs(next.dir, group))
            if (rel != want) there.push_back(rel);
        for (const std::string& rel : there) {
            GroupMove m;
            m.group = group;
            m.fromRel = rel;
            m.toRel = want;
            if (there.size() > 1) {
                m.blocked = true;
                m.why = "group " + std::to_string(group) + " has directories under more than one probe";
            }
            const fs::path to = root / want;
            if (!m.blocked && fs::exists(to, ec) && !fs::is_empty(to, ec)) {
                m.blocked = true;
                m.why = want + "/ holds files already";
            }
            for (fs::directory_iterator it(root / rel, ec), end; !m.blocked && !ec && it != end; it.increment(ec)) {
                const std::string n = it->path().filename().generic_string();
                if (custody::stripWorkingSuffix(n) != n) {
                    m.blocked = true;
                    m.why = rel + "/ holds Klusters working copies (" + n + "): close the session in Klusters first";
                }
            }
            out.push_back(m);
        }
    }
    return out;
}

// Undo the first @p done moves of @p moves (the last first).
inline void revertGroupMoves(const Session& s, const std::vector<GroupMove>& moves, std::size_t done)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path root(s.dir.empty() ? "." : s.dir);
    for (std::size_t i = done; i-- > 0;) {
        fs::create_directories((root / moves[i].fromRel).parent_path(), ec);
        fs::rename(root / moves[i].toRel, root / moves[i].fromRel, ec);
    }
}

// Move each directory of @p moves to where it goes (its probe directory made, an empty
// destination replaced, an emptied probe directory removed).  False, with nothing moved and
// @p err set, when one is blocked or a rename fails.
inline bool applyGroupMoves(const Session& s, const std::vector<GroupMove>& moves, std::string* err = nullptr)
{
    namespace fs = std::filesystem;
    for (const GroupMove& m : moves)
        if (m.blocked) { if (err) *err = m.why; return false; }
    const fs::path root(s.dir.empty() ? "." : s.dir);
    for (std::size_t i = 0; i < moves.size(); ++i) {
        std::error_code ec;
        const fs::path from = root / moves[i].fromRel, to = root / moves[i].toRel;
        fs::create_directories(to.parent_path(), ec);
        if (fs::exists(to, ec) && fs::is_empty(to, ec)) fs::remove(to, ec);
        fs::rename(from, to, ec);
        if (ec) {
            revertGroupMoves(s, moves, i);
            if (err) *err = "cannot move " + moves[i].fromRel + "/ to " + moves[i].toRel + "/: " + ec.message();
            return false;
        }
        const fs::path probeDir = from.parent_path();
        if (fs::is_empty(probeDir, ec)) fs::remove(probeDir, ec);
    }
    return true;
}

} // namespace databank
} // namespace neurosuite

#endif // NEUROSUITE_DATABANK_HPP
