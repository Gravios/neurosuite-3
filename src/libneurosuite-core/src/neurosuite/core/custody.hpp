// custody.hpp — single source of truth for neurosuite-3 chain-of-custody file
// relationships.  Header-only and DEPENDENCY-FREE (std + <fstream> only; no Qt,
// no yaml, no libneurosuite-core linkage) so every program can use it by
// #include alone — the Qt apps (Klusters, Neuroscope) and the standalone
// ndmanager-plugins binaries that do not link the core library alike.
//
// The value here is the POLICY, not the string juggling: which artifact types
// are method-specific, which are shared across methods, and which are
// session-wide.  Centralising it means no call site ever again decides
// strict-vs-fallback resolution by hand.
//
//   Naming model:  <base>.<type>.<method>.<group>      (per-group, method-tagged)
//                  <base>.<type>.<group>               (per-group, untagged/legacy)
//                  <base>.<type>                        (session-wide: fil/dat/...)
//
//   Artifact classes:
//     MethodSpecific (clu, fet, pca, col, model, klg, …) — strict: the file is
//         exactly <base>.<type>.<method>.<group>, no fallback.
//     Shared (res, spk) — one physical copy across methods: prefer the
//         method-tagged path, then the waveform token's (a _D<lag><dims>
//         feature-space token reads the waveforms it was computed from),
//         then .standard, then untagged.  (Spike times are
//         method-independent; the raw .spk is shared, the stderiv transform
//         being applied downstream at PCA time rather than stored separately.)
//     SessionWide (fil, dat, xml, yaml, nrs, par) — <base>.<type>, no method,
//         no group.
//
// Keep this file in lock-step with the bash (ndm_custody) and Python
// (ndm_resolve_io) mirrors via the shared conformance vectors.

#ifndef NEUROSUITE_CUSTODY_HPP
#define NEUROSUITE_CUSTODY_HPP

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>
#include <fstream>

namespace neurosuite {
namespace custody {

enum class Klass { MethodSpecific, Shared, SessionWide };

inline const char* kDefaultMethod() { return "standard"; }

// ── method tokens ───────────────────────────────────────────────────────────
// A method token is <family>[_<kind><order>], e.g. "stderiv_C4":
//   family  the engine — standard | sdiff | stderiv
//   kind    'S' the plain methodOrder spatial derivative, 'C' the session's
//           custom difference pattern (sdiffPairs); absent on bare standard /
//           sdiff (bare stderiv is stderiv_C6: see the aliases below)
//   order   the spatial-derivative order actually applied; -1 when absent
// Recording kind+order in the NAME is what lets a consumer know how a file was
// produced without re-reading session parameters that may have been edited
// since.  A token that does not match the suffix grammar is opaque: the whole
// string is the family, so unknown tokens never masquerade as a known one.
struct MethodSpec {
    std::string family;
    char        kind;    // 'S', 'C', or '\0' when absent
    int         order;   // -1 when absent
    int         lag;     // feature-space lag from a _D<lag><dims> suffix; 0 when absent
    int         dims;    // features per channel from that suffix; 0 when absent
    int         supersample = 1;   // _U<factor>: the waveforms are super-sampled by this factor (1 = not)
    // The stem as written (stderivex, cmstd, stderiv_foo for an opaque token), and
    // whether the kind / lag came from an alias rather than the name: the composers
    // (waveformToken, supersampledToken, baseRateToken) rebuild the name as written.
    std::string stem;
    bool        impliedKind = false;
    bool        impliedLag  = false;
};

// Peel one <letter><digits> suffix off the end of @p m, if the LAST underscore
// introduces one.  Returns false and leaves @p m alone otherwise.  The value is
// accumulated only while it fits: with more than kMaxOrderDigits digits it is
// -1 (the caller rejects it), instead of overflowing int.
// An order (or lag+dims) longer than this is malformed: it makes the whole token
// opaque in all four parsers (custody_vectors.tsv, method_token).
inline constexpr std::string::size_type kMaxOrderDigits = 9;

inline bool peelSuffix(std::string& m, char& letter, int& value)
{
    const std::string::size_type u = m.rfind('_');
    if (u == std::string::npos) return false;
    const std::string suffix = m.substr(u + 1);
    if (suffix.size() < 2) return false;
    int val = 0;
    const bool fits = suffix.size() - 1 <= kMaxOrderDigits;
    for (std::string::size_type i = 1; i < suffix.size(); ++i) {
        if (suffix[i] < '0' || suffix[i] > '9') return false;
        if (fits) val = val * 10 + (suffix[i] - '0');
    }
    if (!fits) val = -1;
    letter = suffix[0];
    value  = val;
    m      = m.substr(0, u);
    return true;
}

// <family>[_<kind><order>][_U<factor>][_D<lag><dims>]
//
// _U<factor> (one digit, 2-9): the waveform space is SUPER-SAMPLED -- each raw sample
// interpolated into <factor> (cubic spline from the recording, Klusters' super-sample
// mode), so a waveform of the group's nSamples is factor x nSamples samples long and
// its peak tick is (peakSampleIndex - 1) x factor.  It belongs to the WAVEFORM token
// (standard_U4, stderiv_C5_U4), and a lag space over it keeps it (stderiv_C5_U4_D34
// -> waveforms stderiv_C5_U4).  Repeated, 0, 1 or more than one digit: opaque.
//
// Suffixes are peeled from the RIGHT, so a token may carry more than one.  This
// matters because fiber-session emits stderiv_C5_D34: _C5 is the custom spatial
// difference and _D34 is the lag feature space -- PC1 sampled at -3/0/+3 plus PC2,
// four columns per channel instead of three.
//
// Parsing only the last suffix, as this did, made stderiv_C5_D34 opaque: 'D' is
// neither 'S' nor 'C', so the whole string became the family and
// isStderivMethod() returned FALSE for a session that is plainly stderiv.  The
// nudge then took the non-stderiv extraction and re-featurisation path.  That was
// the grammar's documented behaviour for a malformed token applied to a token
// that is not malformed, only newer.
//
// An unrecognised suffix (a letter other than S, C or D), a repeated one, an order
// longer than kMaxOrderDigits (9), or a _D without exactly two digits or with
// lag 0 makes the WHOLE string opaque --
// family = the token, no kind, no lag -- deliberately: a token nobody understands
// must not masquerade as a known family.  (Peeling stops quietly, keeping what
// was peeled, only at a part that is not _<char><digits> at all.)  The four mirrors --
// this, ndm_resolve_io.parse_method_token, ndm_custody's ndm_parse_method_token
// and fiber-kit's neuro_io.parse_variant_token -- are held to the same rows of
// custody_vectors.tsv (method_token, waveform_token).
//
// ALIASES.  Three stems stand for a fixed kind (and lag), written without them:
//   stderiv    stderiv_C6      the expression pattern; a written kind wins (stderiv_C5)
//   stderivex  stderiv_C6_D34  its lag feature space; no kind or lag may be written
//   cmstd      stderiv_S3      all-pairs order 3, the detection preset; no kind written
// The family is "stderiv" for all three; `stem` keeps the written one.
inline MethodSpec parseMethodToken(const std::string& m)
{
    MethodSpec spec;
    spec.family = m;
    spec.stem   = m;
    spec.kind   = '\0';
    spec.order  = -1;
    spec.lag    = 0;
    spec.dims   = 0;

    const MethodSpec opaque = spec;   // the whole token is the family
    std::string rest = m;
    char letter = '\0'; int value = 0;
    bool sawKind = false, sawDims = false, sawUp = false;

    for (;;) {
        std::string before = rest;
        if (!peelSuffix(rest, letter, value)) break;      // not _<letter><digits>: stop
        const std::string digits = before.substr(rest.size() + 2);
        if (letter == 'D') {
            // _D<lag><dims>: exactly two digits, lag 1-9, so 34 is lag 3, 4 dims
            // per channel.
            if (sawDims || digits.size() != 2 || digits[0] == '0') return opaque;
            spec.lag  = value / 10;
            spec.dims = value % 10;
            sawDims = true;
        } else if (letter == 'U') {
            // _U<factor>: exactly one digit, 2-9.
            if (sawUp || digits.size() != 1 || value < 2) return opaque;
            spec.supersample = value;
            sawUp = true;
        } else if (letter == 'S' || letter == 'C') {
            if (sawKind) return opaque;                   // repeated
            if (digits.size() > kMaxOrderDigits) return opaque;   // order does not fit
            spec.kind  = letter;
            spec.order = value;
            sawKind = true;
        } else {
            return opaque;                                // unknown letter
        }
        spec.family = rest;
    }
    spec.stem = spec.family;
    if (spec.family == "stderiv") {
        if (!sawKind) { spec.kind = 'C'; spec.order = 6; spec.impliedKind = true; }
    } else if (spec.family == "stderivex") {
        if (sawKind || sawDims) return opaque;
        spec.family = "stderiv";
        spec.kind = 'C'; spec.order = 6; spec.impliedKind = true;
        spec.lag = 3; spec.dims = 4; spec.impliedLag = true;
    } else if (spec.family == "cmstd") {
        if (sawKind) return opaque;
        spec.family = "stderiv";
        spec.kind = 'S'; spec.order = 3; spec.impliedKind = true;
    }
    return spec;
}

// The parts of a parsed token as written: "_<kind><order>" / "_D<lag><dims>"
// unless absent or implied by an alias.
inline std::string writtenKind(const MethodSpec& s)
{
    if (s.kind == '\0' || s.impliedKind) return {};
    return std::string("_") + s.kind + std::to_string(s.order);
}
inline std::string writtenLag(const MethodSpec& s)
{
    if (s.lag < 1 || s.impliedLag) return {};
    return "_D" + std::to_string(s.lag) + std::to_string(s.dims);
}

// True for the stderiv family: stderiv, stderivex, cmstd and any stderiv_<kind><order>.
// Deliberately not a plain "stderiv" prefix test — "stderivfoo" is a different
// family and must not be treated as the transformed domain.
inline bool isStderivMethod(const std::string& m)
{ return parseMethodToken(m).family == "stderiv"; }

// The WAVEFORM token of a feature-space token: a _D<lag><dims> suffix names a
// feature space computed over the waveforms of the token without it, so
// stderiv_C5_D34 -> stderiv_C5, stderiv_D34 -> stderiv and stderivex -> stderiv.
// Returns @p m itself when it carries no lag, so opaque tokens are never
// rewritten.  Mirrors ndm_waveform_token (ndm_custody) and waveform_token
// (ndm_resolve_io.py).
inline std::string waveformToken(const std::string& m)
{
    const MethodSpec s = parseMethodToken(m);
    if (s.lag < 1) return m;
    // stderivex: its waveforms are the plain stderiv ones.
    std::string w = (s.impliedLag ? s.family : s.stem) + writtenKind(s);
    if (s.supersample > 1) { w += "_U"; w += std::to_string(s.supersample); }
    return w;
}

// The super-sampling factor a token carries (1 when none): a _U<factor> suffix on the
// waveform token (standard_U4, stderiv_C5_U4_D34 -> 4).  Mirrors supersample_of
// (ndm_resolve_io.py), ndm_supersample_of (ndm_custody) and supersample_of (neuro_io.py).
inline int supersampleOf(const std::string& m)
{ return parseMethodToken(m).supersample; }

// The token of the super-sampled space over @p m by @p factor: the _U suffix placed
// after the family and kind, before any _D lag suffix (stderiv_C5_D34, 4 ->
// stderiv_C5_U4_D34).  A token already super-sampled, opaque, or a factor outside
// 2..9 comes back unchanged.  The empty token of an untagged legacy file
// (<base>.spk.<group>, methodOf -> "") is the default method: standard_U4, never
// a bare "_U4".
inline std::string supersampledToken(const std::string& mIn, int factor)
{
    const std::string m = mIn.empty() ? std::string(kDefaultMethod()) : mIn;
    const MethodSpec s = parseMethodToken(m);
    if (factor < 2 || factor > 9 || s.supersample != 1) return m;
    return s.stem + writtenKind(s) + "_U" + std::to_string(factor) + writtenLag(s);
}

// The base-rate token of a super-sampled one: the _U<factor> dropped, kind and lag
// kept (stderiv_C5_U4_D34 -> stderiv_C5_D34; a token without _U, or opaque, comes
// back unchanged).  A .res under a _U token holds timestamps in TICKS (sample x
// factor + phase: Klusters' super-sampled .res), and a _U .spk another geometry,
// so the SHARED base-rate copy a consumer wants is the one under this token.
// Mirrors base_rate_token (ndm_resolve_io.py, fiber-kit neuro_io) and
// ndm_base_rate_token (ndm_custody).
inline std::string baseRateToken(const std::string& m)
{
    const MethodSpec s = parseMethodToken(m);
    if (s.supersample <= 1) return m;
    return s.stem + writtenKind(s) + writtenLag(s);
}

// True when a spatial derivative of @p order leaves one channel that the PCA stage
// drops (process_pca_stderiv; ndm_pca's -D): 1 (first difference) and 3
// (all-pairs) are rank deficient by construction, 4's root output is redundant,
// and 5 drops its last channel by convention.  2 (Laplacian), 6 (expressions) and
// 0 keep every channel.  Mirrors ndm_sdiff_drops_last (ndm_custody) and
// sdiff_drops_last (ndm_resolve_io.py); custody_vectors.tsv, drops_last.
inline bool sdiffDropsLastChannel(int order)
{
    return order == 1 || order == 3 || order == 4 || order == 5;
}

// ── type classification ─────────────────────────────────────────────────────

// Per-group types that participate in chain-of-custody naming.
inline bool isPerGroupType(const std::string& type)
{
    return type == "res" || type == "spk" || type == "clu" ||
           type == "clc" ||                                  // microfiber / pure-shape children (writeClu format)
           type == "fet" || type == "pca" || type == "col" ||
           type == "model" || type == "klg" ||
           type == "nst";                                    // noise statistics (noise_stats.hpp)
}

// Session-wide types (no method, no group).
inline bool isSessionWideType(const std::string& type)
{
    return type == "fil" || type == "dat" || type == "xml" ||
           type == "yaml" || type == "nrs" || type == "par" ||
           type == "eeg" || type == "lfp";
}

// Any token the parser may legitimately see in the type slot.
inline bool isKnownType(const std::string& token)
{
    return isPerGroupType(token) || isSessionWideType(token);
}

// Positional cluster-id files: .clu (fibers / general units) and .clc (their
// microfiber pure-shape children) share the writeClu binary format (int32
// nClusters header + per-spike int32 ids, aligned to .res) and are both loaded
// as the cluster source.  The policy of which types ARE cluster-id files lives
// here so no call site decides it by hand.
inline bool isClusterIdType(const std::string& type)
{
    return type == "clu" || type == "clc";
}

inline Klass classify(const std::string& type)
{
    if (isSessionWideType(type))           return Klass::SessionWide;
    if (type == "res" || type == "spk")    return Klass::Shared;
    return Klass::MethodSpecific;          // clu/fet/pca/col/model/klg/…
}

// ── path composition ────────────────────────────────────────────────────────

inline std::string methodPath(const std::string& base, const std::string& type,
                              const std::string& method, int group)
{
    return base + "." + type + "." + method + "." + std::to_string(group);
}

// Compose a stage-tagged per-group path:
//     <base>.<type>.<method>.<group>[.<stage>]
// `stage` is the trailing stage/tag token parseAnchor reads back as
// Anchor::suffix (supplied WITHOUT a leading dot); an empty stage yields the
// plain methodPath.  This is the write side of the suffix the parser already
// understands, so a staged file round-trips: parseAnchor(stagePath(...)).suffix
// == stage.
inline std::string stagePath(const std::string& base, const std::string& type,
                             const std::string& method, int group,
                             const std::string& stage)
{
    std::string p = methodPath(base, type, method, group);
    if (!stage.empty()) p += "." + stage;
    return p;
}

inline std::string untaggedPath(const std::string& base, const std::string& type,
                                int group)
{
    return base + "." + type + "." + std::to_string(group);
}

inline std::string sessionPath(const std::string& base, const std::string& type)
{
    return base + "." + type;
}

// ── small utilities ─────────────────────────────────────────────────────────

inline bool fileExists(const std::string& path)
{
    return std::ifstream(path).good();
}

inline std::vector<std::string> splitDots(const std::string& s)
{
    std::vector<std::string> out;
    std::string::size_type start = 0, dot;
    while ((dot = s.find('.', start)) != std::string::npos) {
        out.push_back(s.substr(start, dot - start));
        start = dot + 1;
    }
    out.push_back(s.substr(start));
    return out;
}

inline std::string baseName(const std::string& path)
{
    const std::string::size_type slash = path.find_last_of("/\\");
    return (slash == std::string::npos) ? path : path.substr(slash + 1);
}

inline bool isAllDigits(const std::string& s)
{
    return !s.empty() &&
           s.find_first_not_of("0123456789") == std::string::npos;
}

// ── method parsing ──────────────────────────────────────────────────────────

// Extract the method token from a per-group path <base>.<type>.<method>.<group>.
// Returns "" for an untagged name <base>.<type>.<group> (robust against a base
// that itself contains dots: the slot before the group is only the method if it
// is NOT a known type token).
inline std::string methodOf(const std::string& path)
{
    const std::vector<std::string> p = splitDots(baseName(path));
    if (p.size() < 3) return "";              // need at least base.type.group
    if (!isAllDigits(p.back())) return "";    // last field must be the group
    const std::string& cand = p[p.size() - 2];
    if (isKnownType(cand)) return "";         // <base>.<type>.<group> (untagged)
    return cand;                              // <base>.<type>.<method>.<group>
}

// Klusters' working copies and staging files sit beside the file they stand for
// with one of these suffixes: <file>.pending (the session's working copy),
// .pending.sync / .pending.tmp (a sync being built), .saving (a commit being
// staged).  methodOf() wants the group LAST, so on such a path it returns "" --
// which has read a stderiv working copy as standard and a super-sampled one as
// base-rate.  Strip the suffix first: methodOfLive() is methodOf() of the file
// the working copy stands for.
inline std::string stripWorkingSuffix(const std::string& path)
{
    static const char* const suffixes[] = { ".pending.sync", ".pending.tmp", ".pending", ".saving" };
    for (const char* s : suffixes) {
        const std::string suf(s);
        if (path.size() > suf.size() && path.compare(path.size() - suf.size(), suf.size(), suf) == 0)
            return path.substr(0, path.size() - suf.size());
    }
    return path;
}
// methodOfLive() is defined after parseAnchor(), below: a stage's own file
// (<base>.<type>.<method>.<group>.<stage>) is read with it.

// ── full anchor parse ───────────────────────────────────────────────────────

struct Anchor {
    std::string base;     // session base (may contain dots)
    std::string type;     // clu / spk / …
    std::string method;   // "" if untagged
    int         group = -1;
    std::string suffix;   // trailing post-group tokens, e.g. ".drift" (no leading dot)
    bool        ok = false;
};

// Parse <base>.<type>.<method>.<grp>[.<suffix>] (or untagged / with suffix).
// `path` is typically a .clu file the user opened; the parser finds the LAST
// known type token, then [.<method>].<grp>[.<suffix>].
inline Anchor parseAnchor(const std::string& path)
{
    Anchor a;
    const std::string name = baseName(path);
    const std::vector<std::string> p = splitDots(name);

    // Find the last known type token (scan from the right, but require at least
    // one base field before it).
    long typeIdx = -1;
    for (long i = static_cast<long>(p.size()) - 2; i >= 1; --i) {
        if (isKnownType(p[i])) { typeIdx = i; break; }
    }
    if (typeIdx < 0) return a;                  // ok stays false

    a.type = p[typeIdx];
    a.base = p[0];
    for (long i = 1; i < typeIdx; ++i) a.base += "." + p[i];

    // After the type token: [.<method>].<grp>[.<suffix>].
    long idx = typeIdx + 1;
    if (idx >= static_cast<long>(p.size())) return a;
    if (!isAllDigits(p[idx])) {                 // method token present
        a.method = p[idx];
        ++idx;
    }
    // The group must fit an int: at most kMaxOrderDigits (9) ASCII digits, so
    // std::stoi cannot throw (it did, with std::out_of_range, for a longer one).
    if (idx >= static_cast<long>(p.size()) || !isAllDigits(p[idx])
        || p[idx].size() > kMaxOrderDigits) return a;
    a.group = std::stoi(p[idx]);
    ++idx;
    for (long i = idx; i < static_cast<long>(p.size()); ++i) {
        if (i > idx) a.suffix += ".";
        a.suffix += p[i];
    }
    a.ok = true;
    return a;
}

// The method of a file Klusters has open: methodOf() of the file a working copy
// stands for (stripWorkingSuffix), and of a stage's OWN file, whose stage tag
// follows the group (<base>.spk.stderiv_C5.8.fc_unmix_t2_h_rs, Klusters'
// ownOfStage).  methodOf() wants the group last and returned "" for both --
// which read a stage's stderiv .spk as standard, so a realign or a re-extract
// in that stage cut raw windows for it.
inline std::string methodOfLive(const std::string& path)
{
    const std::string p = stripWorkingSuffix(path);
    const std::string m = methodOf(p);
    if (!m.empty()) return m;
    const Anchor a = parseAnchor(p);
    return (a.ok && !a.suffix.empty()) ? a.method : std::string();
}

// ── resolution ──────────────────────────────────────────────────────────────

struct Resolved {
    std::string path;     // composed path (first existing, or the canonical one)
    std::string method;   // method of the resolved file ("" if untagged/session)
    bool        found = false;
};

// Resolve an input by class:
//   SessionWide    -> <base>.<type>            (no method/group)
//   MethodSpecific -> <base>.<type>.<method>.<grp>   (strict; no fallback)
//   Shared         -> prefer <method>, then its waveform token (a _D<lag><dims>
//                     feature-space token reads the waveforms it was computed
//                     from: stderiv_C5_D34 -> stderiv_C5), then standard, then
//                     untagged; first that exists (else the waveform-token path,
//                     for writers and diagnostics).  A .res is always the
//                     BASE-RATE one: a _U<factor> method resolves its res as its
//                     base-rate token (the _U res holds ticks -- see
//                     baseRateToken), while its .spk is its own.
inline Resolved resolve(const std::string& base, const std::string& type,
                        int group, const std::string& methodIn)
{
    Resolved r;
    const std::string method = type == "res" ? baseRateToken(methodIn) : methodIn;
    switch (classify(type)) {
    case Klass::SessionWide: {
        r.path  = sessionPath(base, type);
        r.found = fileExists(r.path);
        return r;
    }
    case Klass::MethodSpecific: {
        r.path   = methodPath(base, type, method, group);
        r.method = method;
        r.found  = fileExists(r.path);
        return r;
    }
    case Klass::Shared:
    default: {
        std::vector<std::string> cands;
        cands.push_back(methodPath(base, type, method, group));
        const std::string wave = waveformToken(method);
        if (wave != method && wave != kDefaultMethod())
            cands.push_back(methodPath(base, type, wave, group));
        if (method != kDefaultMethod())
            cands.push_back(methodPath(base, type, kDefaultMethod(), group));
        cands.push_back(untaggedPath(base, type, group));
        for (const std::string& c : cands) {
            if (fileExists(c)) {
                r.path   = c;
                r.method = methodOf(c);
                r.found  = true;
                return r;
            }
        }
        // Nothing exists: offer the method-tagged path (for writers and the error
        // message) -- under the WAVEFORM token for a _D feature-space token, so a
        // writer never creates a second, _D-named copy of the waveforms.
        r.path   = methodPath(base, type, wave, group);
        r.method = wave;
        r.found  = false;
        return r;
    }
    }
}

// Convenience: true if the resolved file is in the stderiv (transformed) domain.
// Reads the method off the file actually resolved — so a Shared .spk that fell
// back to the raw copy is NOT stderiv even on a stderiv session.
// Resolve a SHARED artifact across EVERY method.  Spike times (.res) and the raw
// .spk are one physical copy whatever produced them, so which token wrote the file
// is not knowable from the caller's own method: detection may run at stderiv while
// extraction and alignment run at stderiv_C5.  resolve() only walks
// method -> standard -> untagged and therefore misses another method's copy --
// including any suffixed token, which no fixed list can enumerate.
//
// Order: preferred method, then standard / stderiv / sdiff, then any other
// method-tagged copy present in the directory -- the first in byte order of the
// file name, so the answer does not depend on the filesystem's listing order --
// then the untagged legacy name.  Mirrors ndm_resolve_any (ndm_custody) and
// resolve_any (ndm_resolve_io.py, fiber-kit neuro_io); custody_vectors.tsv.
// The ONE base-rate copy: a _U<factor> preferred is tried as its base-rate token
// and a _U-tagged copy is never scanned to -- a super-sampled .res holds ticks and
// a super-sampled .spk another geometry (baseRateToken); a _U consumer reads its
// own through resolve().
inline Resolved resolveAny(const std::string& base, const std::string& type,
                           int group, const std::string& preferredIn = std::string())
{
    Resolved r;
    const std::string preferred = baseRateToken(preferredIn);
    std::vector<std::string> order;
    if (!preferred.empty()) order.push_back(preferred);
    for (const char* m : { "standard", "stderiv", "sdiff" })
        if (preferred != m) order.push_back(m);
    for (const std::string& m : order) {
        const std::string cand = methodPath(base, type, m, group);
        if (fileExists(cand)) { r.path = cand; r.method = m; r.found = true; return r; }
    }

    // Any other method-tagged copy: <base>.<type>.<anything>.<group>.  Scanning the
    // directory is what makes suffixed tokens work without hard-coding them.
    namespace fs = std::filesystem;
    const fs::path bp(base);
    const std::string stem   = bp.filename().string() + "." + type + ".";
    const std::string suffix = "." + std::to_string(group);
    const fs::path dir = bp.has_parent_path() ? bp.parent_path() : fs::path(".");
    std::error_code ec;
    std::vector<std::string> names;   // every match; the first in byte order wins
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.size() <= stem.size() + suffix.size())               continue;
        if (name.compare(0, stem.size(), stem) != 0)                  continue;
        if (name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
        const std::string m = name.substr(stem.size(),
                                          name.size() - stem.size() - suffix.size());
        if (m.empty() || m.find('.') != std::string::npos) continue;  // not a bare token
        if (supersampleOf(m) > 1) continue;                            // another geometry (ticks)
        names.push_back(name);
    }
    if (!names.empty()) {
        const std::string name = *std::min_element(names.begin(), names.end());
        r.path   = (dir / name).string();
        r.method = name.substr(stem.size(), name.size() - stem.size() - suffix.size());
        r.found  = true;
        return r;
    }

    const std::string untagged = untaggedPath(base, type, group);
    if (fileExists(untagged)) { r.path = untagged; r.found = true; return r; }

    r.path = methodPath(base, type, preferred.empty() ? kDefaultMethod() : preferred.c_str(), group);
    r.method = preferred;
    r.found = false;
    return r;
}

// The super-sampled .res of a group at @p factor: ONE file for every _U<factor>
// space (spike times are one thing for all of them), named after the shared
// base-rate .res -- its token (standard for an untagged one) with _U<factor>:
// <base>.res.<resToken>_U<factor>.<group>, holding sample x factor + phase in
// ticks.  @p preferred narrows which base-rate copy is meant (resolveAny).
// `found` says whether the tick res exists; `method` is its token.  Mirrors
// supersampled_res (ndm_resolve_io.py, fiber-kit neuro_io) and
// ndm_supersampled_res (ndm_custody).
inline Resolved supersampledRes(const std::string& base, int group, int factor,
                                const std::string& preferred = std::string())
{
    Resolved r;
    const Resolved shared = resolveAny(base, "res", group, preferred);
    std::string tok = shared.found ? shared.method : baseRateToken(preferred);
    if (tok.empty()) tok = kDefaultMethod();
    r.method = supersampledToken(tok, factor);
    r.path   = methodPath(base, "res", r.method, group);
    r.found  = fileExists(r.path);
    return r;
}


inline bool resolvedIsStderiv(const Resolved& r) { return isStderivMethod(r.method); }

} // namespace custody
} // namespace neurosuite

#endif // NEUROSUITE_CUSTODY_HPP
