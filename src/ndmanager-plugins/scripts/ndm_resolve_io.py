"""Chain-of-custody file relationships for neurosuite-3 — Python mirror.

This is the Python counterpart of ``neurosuite::custody`` (custody.hpp, the C++
single source of truth) and the bash ``ndm_*`` helpers.  It owns the POLICY:
which artifact types are method-specific, which are shared across methods, and
which are session-wide -- so no ``process_*.py`` / viewer / ``neurosuite_compare``
caller hand-rolls ``.spk``/``.spkD`` checks again.

Naming model::

    <base>.<type>.<method>.<group>     per-group, method-tagged
    <base>.<type>.<group>              per-group, untagged/legacy
    <base>.<type>                       session-wide (fil/dat/...)

Classes::

    MethodSpecific  clu fet pca col model klg nst   strict, no fallback
    Shared          res spk                     method -> waveform token -> standard -> untagged
    SessionWide     fil dat xml yaml par ...     <base>.<type>

Kept in lock-step with custody.hpp via the shared conformance vectors
(custody_vectors.tsv); see test_custody_conformance.py.
"""

import os
from collections import namedtuple

__all__ = [
    "classify", "is_per_group_type", "is_session_wide_type", "is_known_type",
    "method_path", "untagged_path", "session_path", "file_exists",
    "method_of", "parse_anchor", "resolve", "resolve_any", "resolved_is_stderiv",
    "parse_method_token", "is_stderiv_method",
    # the databank layout: where a session's files are
    "Databank", "read_databank", "read_databank_text", "databank_line", "make_layout",
    "Session", "session_of_base", "locate_session", "group_files", "probes_from_yaml",
    "strip_working_suffix", "flat_group_files_exist", "set_databank_text", "write_flat_copy", "group_of_file",
    # backward-compatible Stage-1 names
    "resolve_input", "method_from_path",
]

DEFAULT_METHOD = "standard"

_PER_GROUP = {"res", "spk", "clu", "clc", "fet", "pca", "col", "model", "klg", "nst"}
_SESSION_WIDE = {"fil", "dat", "xml", "yaml", "nrs", "par", "eeg", "lfp"}


def is_per_group_type(type_):
    return type_ in _PER_GROUP


def is_session_wide_type(type_):
    return type_ in _SESSION_WIDE


def is_known_type(token):
    return token in _PER_GROUP or token in _SESSION_WIDE


def classify(type_):
    """Return 'MethodSpecific' | 'Shared' | 'SessionWide'."""
    if is_session_wide_type(type_):
        return "SessionWide"
    if type_ in ("res", "spk"):
        return "Shared"
    return "MethodSpecific"


# ── path composition ─────────────────────────────────────────────────────────

def method_path(base, type_, method, group):
    return "{}.{}.{}.{}".format(base, type_, method, group)


def untagged_path(base, type_, group):
    return "{}.{}.{}".format(base, type_, group)


def session_path(base, type_):
    return "{}.{}".format(base, type_)


def file_exists(path):
    return os.path.isfile(path)


# ── method parsing ───────────────────────────────────────────────────────────

def method_of(path):
    """Method token of ``<base>.<type>.<method>.<group>``; '' if untagged.

    Robust against a dotted base: the slot before the group is only the method
    if it is NOT a known type token.
    """
    p = os.path.basename(path).split(".")
    if len(p) < 3:
        return ""
    if not p[-1].isdigit():
        return ""
    cand = p[-2]
    if is_known_type(cand):
        return ""
    return cand


Anchor = namedtuple("Anchor", "base type method group suffix ok")


def _ascii_digits(s):
    """Non-empty and only 0-9 (str.isdigit also accepts other scripts' digits;
    the C++ isAllDigits does not)."""
    return bool(s) and all("0" <= c <= "9" for c in s)


def parse_anchor(path):
    """Parse ``<base>.<type>.<method>.<grp>[.<suffix>]`` (or untagged).

    The group is at most 9 ASCII digits, as in custody.hpp."""
    p = os.path.basename(path).split(".")
    type_idx = -1
    for i in range(len(p) - 2, 0, -1):
        if is_known_type(p[i]):
            type_idx = i
            break
    if type_idx < 0:
        return Anchor("", "", "", -1, "", False)

    type_ = p[type_idx]
    base = ".".join(p[:type_idx])
    idx = type_idx + 1
    method = ""
    if idx < len(p) and not _ascii_digits(p[idx]):
        method = p[idx]
        idx += 1
    if idx >= len(p) or not _ascii_digits(p[idx]) or len(p[idx]) > 9:
        return Anchor(base, type_, method, -1, "", False)
    group = int(p[idx])
    idx += 1
    suffix = ".".join(p[idx:])
    return Anchor(base, type_, method, group, suffix, True)


# ── resolution ───────────────────────────────────────────────────────────────

Resolved = namedtuple("Resolved", "path method found")


def resolve(base, type_, group, method):
    """Resolve an input by class (see module docstring).  A .res is always the
    BASE-RATE one: a _U<factor> method resolves it as its base-rate token (its own
    _U res holds ticks -- base_rate_token); its .spk is its own."""
    k = classify(type_)
    if type_ == "res":
        method = base_rate_token(method)
    if k == "SessionWide":
        path = session_path(base, type_)
        return Resolved(path, "", file_exists(path))
    if k == "MethodSpecific":
        path = method_path(base, type_, method, group)
        return Resolved(path, method, file_exists(path))
    # Shared: method -> its waveform token -> standard -> untagged.  A _D<lag><dims>
    # token names a feature space over the waveforms of the token without it.
    cands = [method_path(base, type_, method, group)]
    wave = waveform_token(method)
    if wave != method and wave != DEFAULT_METHOD:
        cands.append(method_path(base, type_, wave, group))
    if method != DEFAULT_METHOD:
        cands.append(method_path(base, type_, DEFAULT_METHOD, group))
    cands.append(untagged_path(base, type_, group))
    for c in cands:
        if file_exists(c):
            return Resolved(c, method_of(c), True)
    # Nothing exists: the waveform token's path, so a writer never makes a _D-named
    # copy of the waveforms.
    return Resolved(method_path(base, type_, wave, group), wave, False)


def waveform_token(method):
    """Waveform token of a feature-space token: stderiv_C5_D34 -> stderiv_C5,
    stderiv_D34 -> stderiv.  Returns `method` unchanged when it carries no
    well-formed single-digit lag, so an opaque token is never rewritten.  Mirrors
    waveformToken (custody.hpp) and ndm_waveform_token (ndm_custody)."""
    s = parse_method_token(method)
    if s.lag < 1:
        return method
    # stderivex: its waveforms are the plain stderiv ones.
    return ((s.family if s.implied_lag else s.stem) + _written_kind(s)
            + (f"_U{s.supersample}" if s.supersample > 1 else ""))


def supersample_of(method):
    """The super-sampling factor a token carries (1 when none): standard_U4 -> 4,
    stderiv_C5_U4_D34 -> 4.  Mirrors supersampleOf (custody.hpp), ndm_supersample_of
    (ndm_custody) and supersample_of (fiber-kit neuro_io)."""
    return parse_method_token(method).supersample


def supersampled_token(method, factor):
    """The token of the super-sampled space over `method` by `factor`: _U<factor> after
    the kind, before any lag written (stderiv_C5_D34, 4 -> stderiv_C5_U4_D34;
    stderivex -> stderivex_U4; "" -> standard_U4).  Unchanged when the factor is not
    2-9 or the token already carries _U.  Mirrors supersampledToken (custody.hpp),
    ndm_supersampled_token (ndm_custody) and supersampled_token (fiber-kit neuro_io)."""
    method = method or DEFAULT_METHOD
    s = parse_method_token(method)
    if not (2 <= factor <= 9) or s.supersample != 1:
        return method
    return s.stem + _written_kind(s) + f"_U{factor}" + _written_lag(s)


def base_rate_token(method):
    """The base-rate token of a super-sampled one: the _U<factor> dropped, kind and
    lag kept (stderiv_C5_U4_D34 -> stderiv_C5_D34); unchanged without _U.  A .res
    under a _U token holds timestamps in TICKS (sample x factor + phase, Klusters'
    super-sampled .res) and a _U .spk another geometry, so the SHARED base-rate
    copy is the one under this token.  Mirrors baseRateToken (custody.hpp),
    ndm_base_rate_token (ndm_custody) and base_rate_token (fiber-kit neuro_io)."""
    s = parse_method_token(method)
    if s.supersample <= 1:
        return method
    return s.stem + _written_kind(s) + _written_lag(s)


# lag/dims default to 0 so existing unpacking by position keeps working.  stem is the
# family as written (stderivex, cmstd; the whole token when opaque) and implied_kind /
# implied_lag say the kind / lag came from an alias, not the name, so the composers
# rebuild the name as written.
MethodSpec = namedtuple("MethodSpec",
                        "family kind order lag dims supersample stem implied_kind implied_lag",
                        defaults=(0, 0, 1, None, False, False))

# stem -> (kind, order, lag, dims): the tokens that stand for a fixed kind (and lag).
#   stderiv    stderiv_C6      the expression pattern; a written kind wins (stderiv_C5)
#   stderivex  stderiv_C6_D34  its lag feature space; no kind or lag may be written
#   cmstd      stderiv_S3      all-pairs order 3, the detection preset; no kind written
_ALIASES = {"stderiv": ("C", 6, 0, 0), "stderivex": ("C", 6, 3, 4), "cmstd": ("S", 3, 0, 0)}


def _written_kind(s):
    return f"_{s.kind}{s.order}" if s.kind and not s.implied_kind else ""


def _written_lag(s):
    return f"_D{s.lag}{s.dims}" if s.lag >= 1 and not s.implied_lag else ""


def parse_method_token(method):
    """Decompose a method token <family>[_<kind><order>][_U<factor>][_D<lag><dims>].

    Suffixes peel from the RIGHT, so a token may carry more than one:
    stderiv_C5_D34 is the custom sdiffPairs pattern AND the lag feature space.
    _U<factor> (one digit, 2-9) marks a SUPER-SAMPLED waveform space (each raw
    sample interpolated into <factor>; Klusters' super-sample mode): it belongs to
    the waveform token, so stderiv_C5_U4_D34 -> waveforms stderiv_C5_U4.

    kind is "S" (plain methodOrder derivative) or "C" (the session's custom
    sdiffPairs pattern); order is the spatial-derivative order actually applied.
    A token that does not match the suffix grammar is opaque: the whole string
    becomes the family, so an unknown token never masquerades as a known one.
    """
    opaque = MethodSpec(method, None, None, 0, 0, 1, method)
    rest, kind, order, lag, dims, up = method, None, None, 0, 0, 1
    while True:
        cut = rest.rfind("_")
        if cut == -1:
            break
        suffix = rest[cut + 1:]
        if len(suffix) < 2 or not all("0" <= c <= "9" for c in suffix[1:]):   # ASCII, as the C++
            break
        if suffix[0] == "D":
            if lag or len(suffix) != 3 or suffix[1] == "0":   # repeated, not _D<lag><dims>, lag 0
                return opaque
            lag, dims = int(suffix[1]), int(suffix[2])
        elif suffix[0] == "U":
            if up != 1 or len(suffix) != 2 or int(suffix[1]) < 2:   # repeated, not one digit, 0 or 1
                return opaque
            up = int(suffix[1])
        elif suffix[0] in ("S", "C"):
            if kind or len(suffix) - 1 > 9:   # repeated, or an order longer than 9 digits
                return opaque
            kind, order = suffix[0], int(suffix[1:])
        else:
            return opaque
        rest = rest[:cut]
    if rest in _ALIASES:
        a_kind, a_order, a_lag, a_dims = _ALIASES[rest]
        if rest != "stderiv" and (kind or (a_lag and lag)):   # stderivex_C5, stderivex_D21, cmstd_S2
            return opaque
        ik, il = kind is None, bool(a_lag)
        if ik:
            kind, order = a_kind, a_order
        if il:
            lag, dims = a_lag, a_dims
        return MethodSpec("stderiv", kind, order, lag, dims, up, rest, ik, il)
    if kind is None and not lag and up == 1:
        return opaque
    return MethodSpec(rest, kind, order, lag, dims, up, rest)


def is_stderiv_method(method):
    """True for the stderiv family: stderiv, stderivex, cmstd and any stderiv_<kind><order>.

    Not a prefix test - "stderivfoo" is a different family.
    """
    return parse_method_token(method).family == "stderiv"


def resolve_any(base, type_, group, preferred=""):
    """Resolve a SHARED artifact across EVERY method.

    Spike times (.res) and the raw .spk are one physical copy whatever produced
    them, so the writing token need not match the caller's method.  resolve() only
    walks method -> standard -> untagged; this also finds any other method-tagged
    copy, including suffixed tokens no fixed list can enumerate.  Mirrors
    ndm_resolve_any (bash) and custody::resolveAny (C++).
    """
    # The ONE base-rate copy: a _U preferred is tried as its base-rate token and a
    # _U-tagged copy is never scanned to (ticks / another geometry; base_rate_token).
    preferred = base_rate_token(preferred) if preferred else preferred
    order = ([preferred] if preferred else []) + \
            [m for m in ("standard", "stderiv", "sdiff") if m != preferred]
    for m in order:
        cand = method_path(base, type_, m, group)
        if file_exists(cand):
            return Resolved(cand, m, True)
    directory = os.path.dirname(base) or "."
    stem, suffix = os.path.basename(base) + f".{type_}.", f".{group}"
    try:
        names = sorted(os.listdir(directory))
    except OSError:
        names = []
    for name in names:
        if not (name.startswith(stem) and name.endswith(suffix)):
            continue
        m = name[len(stem):len(name) - len(suffix)]
        if not m or "." in m or supersample_of(m) > 1:
            continue
        return Resolved(os.path.join(directory, name), m, True)
    untagged = untagged_path(base, type_, group)
    if file_exists(untagged):
        return Resolved(untagged, "", True)
    return Resolved(method_path(base, type_, preferred or DEFAULT_METHOD, group), preferred, False)


def supersampled_res(base, group, factor, preferred=""):
    """The super-sampled .res of a group at `factor`: ONE file for every _U<factor> space
    (spike times are one thing for all of them), named after the shared base-rate .res --
    its token (standard for an untagged one) with _U<factor>:
    <base>.res.<resToken>_U<factor>.<group>, sample x factor + phase in ticks.  Mirrors
    supersampledRes (custody.hpp), ndm_supersampled_res (ndm_custody) and supersampled_res
    (fiber-kit neuro_io).  Returns Resolved(path, token, found)."""
    shared = resolve_any(base, "res", group, preferred)
    tok = shared.method if shared.found else base_rate_token(preferred)
    tok = tok or DEFAULT_METHOD
    method = supersampled_token(tok, factor)
    path = method_path(base, "res", method, group)
    return Resolved(path, method, file_exists(path))


def resolved_is_stderiv(resolved):
    """True iff the file actually resolved is in the stderiv domain."""
    return is_stderiv_method(resolved.method)


def sdiff_drops_last(order):
    """True when a spatial derivative of `order` leaves one channel the PCA stage drops:
    1 and 3 are rank deficient, 4's root output is redundant, 5 drops by convention;
    2, 6 and 0 keep every channel.  Mirrors sdiffDropsLastChannel (custody.hpp) and
    ndm_sdiff_drops_last (ndm_custody)."""
    return int(order) in (1, 3, 4, 5)


# ── backward-compatible Stage-1 names ────────────────────────────────────────

def resolve_input(base, type_, group, method):
    """Stage-1 shim: returns ``(path, found)`` using the class-aware resolver."""
    r = resolve(base, type_, group, method)
    return r.path, r.found


def method_from_path(path):
    """Stage-1 alias for :func:`method_of`."""
    return method_of(path)


# ── the databank layout: WHERE a session's files are ─────────────────────────
#
# Python mirror of neurosuite::databank (databank.hpp): the session YAML names
# the layout, ``databank: {layout: units, version: 1}``; without the key a session
# is flat, version 1.
#
#   flat  1   <session dir>/<session>.<type>.<method>.<group>
#   units 1   <session dir>/units/probe_<PPPP>/spk_group_<GGGG>/<session>.<type>.<method>.<group>
#             PPPP = the group's probe id + 1, GGGG = the spike group, 4 digits at least.
#
# Session-wide files stay in the session directory.  A program passes
# ``Session.group_base(g)`` wherever the functions above want a base, and
# ``Session.base()`` for session-wide files.  Held to databank_vectors.tsv
# (test_databank_conformance.py; the bash mirror calls the command line below).

DATABANK_KEY = "databank"

Databank = namedtuple("Databank", "layout version present ok")

_WORKING_SUFFIXES = (".pending.sync", ".pending.tmp", ".pending", ".saving")


def strip_working_suffix(path):
    """The file a Klusters working copy or staging file stands for (custody.hpp)."""
    for suf in _WORKING_SUFFIXES:
        if len(path) > len(suf) and path.endswith(suf):
            return path[:-len(suf)]
    return path


def _databank_of(doc):
    if not isinstance(doc, dict) or DATABANK_KEY not in doc:
        return Databank("flat", 1, False, True)
    v = doc[DATABANK_KEY]
    if not isinstance(v, dict):
        return Databank("flat", 1, True, False)
    layout, version, ok = "flat", 1, True
    saw_layout = saw_version = False
    if "layout" in v and v["layout"] is not None:
        layout, saw_layout = str(v["layout"]), True
    if "version" in v:
        ver = v["version"]
        if isinstance(ver, int) and not isinstance(ver, bool) and 0 <= ver:
            version, saw_version = ver, True
        elif isinstance(ver, str) and _ascii_digits(ver) and len(ver) <= 9:
            version, saw_version = int(ver), True
        else:
            ok = False
    if not saw_layout or not saw_version or not layout:
        ok = False
    return Databank(layout, version, True, ok)


def read_databank_text(text):
    """The databank key of a session YAML's text."""
    import yaml
    try:
        doc = yaml.safe_load(text) if text.strip() else None
    except yaml.YAMLError:
        return Databank("flat", 1, False, False)
    return _databank_of(doc)


def read_databank(yaml_path):
    if not os.path.isfile(yaml_path):
        return Databank("flat", 1, False, True)
    with open(yaml_path, encoding="utf-8") as fh:
        return read_databank_text(fh.read())


def databank_line(layout, version):
    """The key as the session YAML writers put it."""
    return "%s: {layout: %s, version: %d}" % (DATABANK_KEY, layout, version)


def _number4(n):
    return "%04d" % max(int(n), 0)


def _numbered(name, prefix):
    if len(name) < len(prefix) + 4 or not name.startswith(prefix):
        return -1
    digits = name[len(prefix):]
    return int(digits) if _ascii_digits(digits) and len(digits) <= 9 else -1


def _parent(d):
    return os.path.dirname(d) or "."


class FlatLayout:
    name, version = "flat", 1

    def group_dir(self, group, probe_id):
        return ""

    def existing_group_dirs(self, session_dir, group):
        return [""]

    def session_dir_of(self, d):
        return d


class UnitsLayout:
    name, version = "units", 1

    def group_dir(self, group, probe_id):
        return "units/probe_%s/spk_group_%s" % (_number4(probe_id + 1), _number4(group))

    def existing_group_dirs(self, session_dir, group):
        out = []
        units = os.path.join(session_dir, "units")
        try:
            probes = os.listdir(units)
        except OSError:
            return out
        for probe in probes:
            pd = os.path.join(units, probe)
            if _numbered(probe, "probe_") < 1 or not os.path.isdir(pd):
                continue
            try:
                leaves = os.listdir(pd)
            except OSError:
                continue
            for leaf in leaves:
                if _numbered(leaf, "spk_group_") == group and os.path.isdir(os.path.join(pd, leaf)):
                    out.append("units/%s/%s" % (probe, leaf))
        return sorted(out)

    def session_dir_of(self, d):
        probe_dir = _parent(d)
        units_dir = _parent(probe_dir)
        if (_numbered(os.path.basename(d), "spk_group_") < 0 or _numbered(os.path.basename(probe_dir), "probe_") < 1
                or os.path.basename(units_dir) != "units"):
            return None
        return _parent(units_dir)


_LAYOUTS = {("flat", 1): FlatLayout, ("units", 1): UnitsLayout}


def make_layout(name, version):
    """The layout called ``name`` at ``version``; None when not known here."""
    cls = _LAYOUTS.get((name, version))
    return cls() if cls else None


def known_layouts():
    """Most specific first: locate_session tries each in turn."""
    return [UnitsLayout(), FlatLayout()]


def probes_from_yaml(doc):
    """{spike group: probe id} from a session YAML document (spikeDetection.channelGroups,
    numbered from 1; probeId 0 when absent, as the session reader has it)."""
    out = {}
    try:
        groups = (doc or {}).get("spikeDetection", {}).get("channelGroups") or []
    except AttributeError:
        return out
    for i, g in enumerate(groups, 1):
        pid = g.get("probeId", 0) if isinstance(g, dict) else 0
        # as ParameterYamlReader::getProbeId: an int, or a number rounded (1.0 is 1); anything else 0
        if isinstance(pid, bool) or not isinstance(pid, (int, float)) or pid != pid or abs(pid) >= 2.0e9:
            pid = 0
        out[i] = int(round(pid))
    return out


def _join(a, b):
    if not b:
        return a
    if not a or a == ".":
        return b
    return a.rstrip("/") + "/" + b


class Session:
    """Where one session's files are: its directory, name and layout."""

    def __init__(self, dir_, name, layout=None):
        self.dir = dir_
        self.name = name
        self.layout = layout or FlatLayout()
        self.ok = True
        self.problem = ""
        self.probe_of_group = {}

    def base(self):
        """<dir>/<name>: the base of the session-wide files."""
        return _join(self.dir, self.name)

    def yaml_path(self):
        return self.base() + ".yaml"

    def group_dir_rel(self, group):
        if group in self.probe_of_group:
            return self.layout.group_dir(group, self.probe_of_group[group])
        there = self.layout.existing_group_dirs(self.dir, group)
        return there[0] if there else self.layout.group_dir(group, 0)

    def group_dir(self, group):
        return _join(self.dir, self.group_dir_rel(group))

    def group_base(self, group):
        """What the custody functions want as the base of group ``group``'s files."""
        return _join(self.group_dir(group), self.name)

    def base_for(self, type_, group):
        return self.base() if is_session_wide_type(type_) else self.group_base(group)

    def ensure_group_dir(self, group):
        os.makedirs(self.group_dir(group), exist_ok=True)
        return os.path.isdir(self.group_dir(group))

    # custody through the session
    def method_path(self, type_, method, group):
        return method_path(self.base_for(type_, group), type_, method, group)

    def stage_path(self, type_, method, group, stage=""):
        p = self.method_path(type_, method, group)
        return p + "." + stage if stage else p

    def untagged_path(self, type_, group):
        return untagged_path(self.base_for(type_, group), type_, group)

    def session_path(self, type_):
        return session_path(self.base(), type_)

    def resolve(self, type_, group, method):
        return resolve(self.base_for(type_, group), type_, group, method)

    def resolve_any(self, type_, group, preferred=""):
        return resolve_any(self.base_for(type_, group), type_, group, preferred)

    def supersampled_res(self, group, factor, preferred=""):
        return supersampled_res(self.group_base(group), group, factor, preferred)


def _apply_databank(s, d):
    if not d.ok:
        s.ok, s.problem = False, "the session's databank key is not understood"
        return
    layout = make_layout(d.layout, d.version)
    if layout is None:
        s.ok = False
        s.problem = "databank layout '%s' version %d is not known to this program" % (d.layout, d.version)
        return
    s.layout = layout


def _load_yaml(path):
    import yaml
    try:
        with open(path, encoding="utf-8") as fh:
            text = fh.read()
    except OSError:
        return None, ""
    try:
        return yaml.safe_load(text) if text.strip() else None, text
    except yaml.YAMLError:
        return None, text


def session_of_base(base, read_probes=True):
    """The session whose base is ``base`` (<session dir>/<session>); its layout and
    (with read_probes) each spike group's probe from <base>.yaml."""
    s = Session(os.path.dirname(base) or ".", os.path.basename(base))
    if os.path.isfile(s.yaml_path()):
        doc, text = _load_yaml(s.yaml_path())
        _apply_databank(s, read_databank_text(text))
        if read_probes:
            s.probe_of_group = probes_from_yaml(doc)
    return s


def locate_session(path, read_probes=True):
    """The session a file belongs to: a group's file in any layout, or a session-wide one."""
    p = strip_working_suffix(path)
    d = os.path.dirname(p) or "."
    a = parse_anchor(p)
    if a.ok:
        name = a.base
    else:
        name = os.path.basename(p)
        dot = name.rfind(".")
        if dot > 0:
            name = name[:dot]
    s = Session(d, name)
    # a session YAML beside the file: its directory is the session's (no layout keeps the YAML
    # in a group directory -- a sub-session or a copy there is a session of its own)
    for layout in ([] if os.path.isfile(os.path.join(d, name + ".yaml")) else
                    known_layouts()):
        sd = layout.session_dir_of(d)
        if sd is not None:
            s.dir, s.layout = sd, layout
            break
    if os.path.isfile(s.yaml_path()):
        doc, text = _load_yaml(s.yaml_path())
        db = read_databank_text(text)
        if db.present or s.layout.name == "flat":
            _apply_databank(s, db)
        if read_probes:
            s.probe_of_group = probes_from_yaml(doc)
    return s


def group_files(session, group):
    """Every file of group ``group`` in its directory, working copies and stages
    included, sorted (full paths)."""
    gd = session.group_dir(group) or "."
    try:
        names = os.listdir(gd)
    except OSError:
        return []
    out = []
    for n in names:
        full = os.path.join(gd, n)
        if not os.path.isfile(full):
            continue
        if group_of_file(n, session.name) == group:
            out.append(full)
    return sorted(out)


def is_session_type_for_layout(type_):
    """The session's own types, which stay in the session directory in every layout: the
    session-wide ones, .yml, the probes' geometry (.probe.<id>.probe), NeuroScope's events,
    ndm_extractemg's per-probe .emg.<id>."""
    return type_ in (_SESSION_WIDE | {"yml", "probe", "evt", "emg"})


def is_session_method_for_layout(method):
    """A method whose files are the session's whatever their type: emg (.res.emg.<probe>)."""
    return method == "emg"


def group_of_file(file_name, name):
    """The spike group of the file named ``file_name`` in session ``name``, or -1: it is the
    group's when named <name>.<type>[.<method>...].<g>[.<stage>...] -- the type starting with a
    letter and not one of the session's own, the first all-digit token after it the group.
    Custody's types and the writers' own (.shadowmark, .strip, .wti, .eap, ...) alike."""
    fn = strip_working_suffix(file_name)
    if not name or len(fn) <= len(name) + 1 or not fn.startswith(name + "."):
        return -1
    parts = fn[len(name) + 1:].split(".")
    if len(parts) < 2 or not parts[0] or not parts[0][0].isalpha() or not parts[0][0].isascii() \
            or is_session_type_for_layout(parts[0]) or is_session_method_for_layout(parts[1]):
        return -1
    for p in parts[1:]:
        if _ascii_digits(p) and len(p) <= 9:
            return int(p)
    return -1


def flat_group_files_exist(d, name):
    """True when ``d`` holds a file of a spike group of session ``name`` in the flat
    layout.  A writer of a NEW session YAML asks this: such a session is flat."""
    try:
        names = os.listdir(d or ".")
    except OSError:
        return False
    for n in names:
        if not os.path.isfile(os.path.join(d or ".", n)):
            continue
        if group_of_file(n, name) >= 0:
            return True
    return False


def set_databank_text(text, layout, version):
    """The YAML text with its databank key set to ``layout``/``version``: the key it has
    (flow form, or block form with its indented lines) replaced in place, else one line
    added at the top; the rest of the text as it is."""
    lines = text.split("\n")
    out, i, placed = [], 0, False
    new = databank_line(layout, version)
    while i < len(lines):
        if lines[i].startswith(DATABANK_KEY + ":"):
            i += 1
            while i < len(lines) and lines[i][:1] in (" ", "\t"):
                i += 1
            if not placed:
                out.append(new)
                placed = True
            continue
        out.append(lines[i])
        i += 1
    if not placed:
        out.insert(0, new)
    return "\n".join(out)


def write_flat_copy(src, dst):
    """A copy of the session YAML ``src`` at ``dst`` that names the flat layout: for a
    session of its own beside a group's files (a sandbox, a sub-session)."""
    with open(src, encoding="utf-8") as fh:
        text = fh.read()
    tmp = dst + ".nstmp"
    with open(tmp, "w", encoding="utf-8") as fh:
        fh.write(set_databank_text(text, "flat", 1))
    os.replace(tmp, dst)


# ── command line, for the bash mirror (ndm_custody) ─────────────────────────

def _main(argv):
    """ndm_resolve_io.py databank <command> ...: the layout for shell scripts.

      layout-text TEXT                 -> present ok layout version known
      group-dir LAYOUT VERSION G PROBE -> the group directory
      session-dir-of LAYOUT DIR        -> the session directory, or -
      locate FILE                      -> dir, name, layout, ok (one per line)
      group-base BASE G [g:p,...]      -> the group base (probes from the YAML, or as given)
      base-for BASE TYPE G             -> the base for a file of TYPE
      group-files BASE G               -> one path per line
      ensure-group-dir BASE G          -> makes it; prints it
      flat-files DIR NAME              -> 1 when DIR holds NAME's group files in the flat layout, else 0
      flat-copy SRC DST                -> DST: a copy of the YAML SRC that names the flat layout
      group-of-file FILE NAME          -> the spike group of FILE in session NAME, or -
      group-bases BASE                 -> "layout <name> <ok>", then "<g> <group base>" per spike group
                                          (the problem on stderr when not ok)
    """
    if len(argv) < 2 or argv[0] != "databank":
        print(_main.__doc__.strip(), file=__import__("sys").stderr)
        return 2
    cmd, a = argv[1], argv[2:]
    if cmd == "layout-text":
        d = read_databank_text(a[0].replace("\\n", "\n"))
        known = d.ok and make_layout(d.layout, d.version) is not None
        print(int(d.present), int(d.ok), d.layout, d.version, int(known))
    elif cmd == "group-dir":
        layout = make_layout(a[0], int(a[1]))
        print(layout.group_dir(int(a[2]), int(a[3])) if layout else "?")
    elif cmd == "session-dir-of":
        layout = make_layout(a[0], 1)
        sd = layout.session_dir_of(a[1]) if layout else None
        print("-" if sd is None else sd)
    elif cmd == "locate":
        s = locate_session(a[0])
        print(s.dir, s.name, s.layout.name, int(s.ok), sep="\n")
        if not s.ok:
            print(s.problem, file=__import__("sys").stderr)
    elif cmd == "group-of-file":
        g = group_of_file(a[0], a[1])
        print("-" if g < 0 else g)
    elif cmd == "flat-copy":
        write_flat_copy(a[0], a[1])
    elif cmd == "group-bases":
        s = session_of_base(a[0])
        print("layout", s.layout.name, int(s.ok))
        if not s.ok:
            print(s.problem, file=__import__("sys").stderr)
        for g in sorted(s.probe_of_group):
            print(g, s.group_base(g))
    elif cmd == "flat-files":
        print(int(flat_group_files_exist(a[0], a[1])))
    elif cmd in ("group-base", "base-for", "group-files", "ensure-group-dir"):
        s = session_of_base(a[0])
        if cmd == "group-base":
            if len(a) > 2 and a[2]:
                s.probe_of_group = {int(g): int(p) for g, p in (x.split(":") for x in a[2].split(","))}
            print(s.group_base(int(a[1])))
        elif cmd == "base-for":
            print(s.base_for(a[1], int(a[2])))
        elif cmd == "group-files":
            for f in group_files(s, int(a[1])):
                print(f)
        else:
            if not s.ok:
                print(s.problem, file=__import__("sys").stderr)
                return 1
            s.ensure_group_dir(int(a[1]))
            print(s.group_dir(int(a[1])))
    else:
        print(_main.__doc__.strip(), file=__import__("sys").stderr)
        return 2
    return 0


if __name__ == "__main__":
    import sys as _sys
    _sys.exit(_main(_sys.argv[1:]))
