/***************************************************************************
 * pipelinedefs.cpp
 *
 * See pipelinedefs.h
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "pipelinedefs.h"
#include "pipelinetheme.h"
#include "plugincategory.h"

#include <QHash>
#include <QObject>
#include <QCoreApplication>
#include <QTimer>
#include <QProcess>
#include <QStandardPaths>
#include <QRegularExpression>

using namespace pipelinetheme;

// ═══════════════════════════════════════════════════════════════════════════
// Script definitions
// ═══════════════════════════════════════════════════════════════════════════

const QVector<NdmScriptDef>& ndmScriptDefs()
{
    // One entry per placeable plugin, in palette order.  Parameters (names,
    // default values, status) come from templates/template.yaml; labels,
    // tooltips and categories from src/ndmanager/tools/pipeline_script_defs.py,
    // which generates this list — edit those and regenerate, not the .inc.
    static const QVector<NdmScriptDef> s_defs = {
#include "pipelinescriptdefs.inc"
    };
    return s_defs;
}

const NdmScriptDef* ndmScriptDef(const QString& type)
{
    for (const NdmScriptDef& d : ndmScriptDefs())
        if (d.type == type) return &d;
    return nullptr;
}

QString ndmProgramAbout(const QString& type)
{
    static const QHash<QString, QString> s_about = [] {
        QHash<QString, QString> h;
        const QPair<const char*, const char*> rows[] = {
#include "programabout.inc"
        };
        for (const auto& r : rows) h.insert(QString::fromUtf8(r.first), QString::fromUtf8(r.second));
        return h;
    }();
    return s_about.value(type);
}

QVector<NdmModeLine> ndmModeLines(const QString& type, const std::function<QString(const QString&)>& value)
{
    QVector<NdmModeLine> out;
    const NdmScriptDef* def = ndmScriptDef(type);
    if (!def) return out;
    // an empty value: the plugin's default -- what the conditions assume, else the template's value
    auto effective = [&](const QString& n, bool* dflt) {
        const QString v = value(n).trimmed();
        if (dflt) *dflt = v.isEmpty();
        if (!v.isEmpty()) return v;
        for (const auto& a : def->assume)
            if (a.first == n) return a.second;
        for (const NdmParamDef& p : def->params)
            if (p.name == n) return p.defaultValue;
        return QString();
    };
    for (const NdmParamDef& p : def->params) {
        const NdmParamChoices* c = ndmParamChoice(type, p.name);
        if (!c || c->describe.isEmpty()) continue;
        if (!ndmParamApplies(*def, p.name, value)) continue;
        bool dflt = false;
        const QString v = effective(p.name, &dflt);
        for (const auto& d : c->describe)
            if (d.first == v) { out.append({ p.name, v, d.second, dflt }); break; }
    }
    return out;
}

// ── Parameters that depend on other parameters ──────────────────────────────
// tools/parameter_conditions.yaml says which; tools/parameter_conditions.py is
// the same evaluation in Python (test_parameter_conditions.py compares them).

namespace {

struct CondTerm { QString name; QString op; QStringList values; };

// A condition as alternatives (||) of conjunctions (&&) of terms.
QVector<QVector<CondTerm>> parseCondition(const QString& when)
{
    static const QRegularExpression term(QStringLiteral("^([A-Za-z][\\w.]*)\\s*(!=|<=|=|>)\\s*(.*)$"));
    QVector<QVector<CondTerm>> alts;
    for (const QString& alt : when.split(QStringLiteral("||"))) {
        QVector<CondTerm> terms;
        for (const QString& t : alt.split(QStringLiteral("&&"))) {
            const QRegularExpressionMatch m = term.match(t.trimmed());
            if (!m.hasMatch()) continue;
            CondTerm c{ m.captured(1), m.captured(2), {} };
            if (c.op == QLatin1String(">") || c.op == QLatin1String("<=")) c.op += QLatin1Char('0');
            else for (const QString& v : m.captured(3).split(QLatin1Char('|'))) c.values << v.trimmed();
            terms.append(c);
        }
        alts.append(terms);
    }
    return alts;
}

// * = anything, ? = one character, the rest literally (fnmatch without sets).
bool globMatches(const QString& pattern, const QString& text)
{
    QString re = QRegularExpression::escape(pattern);
    re.replace(QLatin1String("\\*"), QLatin1String(".*")).replace(QLatin1String("\\?"), QLatin1String("."));
    return QRegularExpression(QLatin1String("\\A(?:") + re + QLatin1String(")\\z"),
                              QRegularExpression::DotMatchesEverythingOption).match(text).hasMatch();
}

}  // namespace

bool ndmConditionHolds(const QString& when, const std::function<QString(const QString&)>& value)
{
    static const QRegularExpression sep(QStringLiteral("[,\\s]+"));
    for (const QVector<CondTerm>& terms : parseCondition(when)) {
        bool ok = !terms.isEmpty();
        for (const CondTerm& c : terms) {
            const QString v = value(c.name);
            if (c.op == QLatin1String(">0") || c.op == QLatin1String("<=0")) {
                bool isNumber = false;
                const double d = v.trimmed().toDouble(&isNumber);
                const bool positive = isNumber && d > 0;
                ok = (c.op == QLatin1String(">0")) ? positive : !positive;
            } else {
                QStringList items = v.trimmed().split(sep, Qt::SkipEmptyParts);
                if (items.isEmpty()) items << QString();
                bool hit = false;
                for (const QString& item : items)
                    for (const QString& pattern : c.values)
                        if (globMatches(pattern, item)) hit = true;
                ok = (c.op == QLatin1String("=")) ? hit : !hit;
            }
            if (!ok) break;
        }
        if (ok) return true;
    }
    return false;
}

bool ndmParamApplies(const NdmScriptDef& def, const QString& name,
                     const std::function<QString(const QString&)>& value, int depth)
{
    QString when;
    for (const NdmParamDef& p : def.params)
        if (p.name == name) { when = p.when; break; }
    if (when.isEmpty() || depth > 8) return true;
    auto effective = [&](const QString& n) {
        const QString v = value(n).trimmed();
        if (!v.isEmpty()) return v;
        for (const auto& a : def.assume)
            if (a.first == n) return a.second;
        return QString();
    };
    if (!ndmConditionHolds(when, effective)) return false;
    for (const QVector<CondTerm>& terms : parseCondition(when))
        for (const CondTerm& c : terms)
            if (!ndmParamApplies(def, c.name, value, depth + 1)) return false;
    return true;
}

QString ndmConditionWords(const QString& when)
{
    QStringList alts;
    for (const QVector<CondTerm>& terms : parseCondition(when)) {
        QStringList parts;
        for (const CondTerm& c : terms) {
            QStringList shown;
            for (const QString& v : c.values) shown << (v.isEmpty() ? QObject::tr("empty") : v);
            const QString values = shown.join(QObject::tr(" or "));
            if (c.op == QLatin1String("="))       parts << QObject::tr("%1 is %2").arg(c.name, values);
            else if (c.op == QLatin1String("!=")) parts << QObject::tr("%1 is not %2").arg(c.name, values);
            else if (c.op == QLatin1String(">0")) parts << QObject::tr("%1 is over 0").arg(c.name);
            else                                  parts << QObject::tr("%1 is 0").arg(c.name);
        }
        alts << parts.join(QObject::tr(" and "));
    }
    return alts.join(QObject::tr("; or "));
}

// Sticky-root identifier.  ndm_start is the pipeline entry point: always
// present in the graph, always position 0 of the exported program list,
// undeletable, and rejects incoming edges.
const QString kRootType = QStringLiteral("ndm_start");

/** Returns the index of the ndm_start node in @p nodes, or -1 if absent. */
int rootIndexIn(const QList<PipelineNode>& nodes)
{
    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes[i].type == kRootType) return i;
    }
    return -1;
}

const QMap<QString, CategoryStyle>& categoryStyles()
{
    static const QMap<QString, CategoryStyle> s_styles {
        // Orchestrator — gold accent, distinct from any other category, so the
        // ndm_start root node reads as the entry point at a glance.
        { "orchestrator",{ "Orchestrator",QColor(0x2a,0x1d,0x05), QColor(0xfa,0xc1,0x5c) } },
        // Control — run-flow nodes (gates): slate with a white accent.
        { "control",     { "Control",     QColor(0x1c,0x21,0x2b), QColor(0xe2,0xe8,0xf0) } },
        { "conversion",  { "Conversion",  QColor(0x1e,0x1a,0x3d), QColor(0x81,0x8c,0xf8) } },
        { "preparation", { "Preparation", QColor(0x0f,0x23,0x3a), QColor(0x60,0xa5,0xfa) } },
        { "grouping",    { "Grouping",    QColor(0x0a,0x28,0x26), QColor(0x2d,0xd4,0xbf) } },
        { "detection",   { "Detection",   QColor(0x0b,0x2e,0x18), QColor(0x4a,0xde,0x80) } },
        { "alignment",   { "Alignment",   QColor(0x1a,0x2a,0x04), QColor(0xa3,0xe6,0x35) } },
        { "features",    { "Features",    QColor(0x2d,0x1f,0x04), QColor(0xfb,0xbf,0x24) } },
        { "sorting",     { "Sorting",     QColor(0x2d,0x12,0x03), QColor(0xfb,0x92,0x3c) } },
        { "postprocess", { "Post-sort",   QColor(0x2d,0x07,0x14), QColor(0xfb,0x71,0x85) } },
        { "analysis",    { "Analysis",    QColor(0x23,0x07,0x28), QColor(0xe8,0x79,0xf9) } },
        { "lfp",         { "LFP",         QColor(0x03,0x1a,0x22), QColor(0x22,0xd3,0xee) } },
        { "output",      { "Output",      QColor(0x18,0x18,0x18), QColor(0x94,0xa3,0xb8) } },
    };
    return s_styles;
}

QStringList ndmCategoryOrder()
{
    QStringList order;
    for (const NdmScriptDef& d : ndmScriptDefs())
        if (!order.contains(d.category)) order << d.category;
    return order;
}

QString ndmCategoryLabel(const QString& category)
{
    const auto& m = categoryStyles();
    const QString key = plugincategory::normalize(category);
    if (m.contains(key)) return m[key].label;
    return plugincategory::fallbackLabel(key);
}

CategoryStyle catStyle(const QString& cat)
{
    const auto& m = categoryStyles();
    CategoryStyle cs = m.contains(cat) ? m[cat] : CategoryStyle{ cat, QColor(0x20,0x25,0x35), QColor(0x64,0x74,0x8b) };
    cs.bg     = tc(cs.bg);          // the table holds the dark colours
    cs.accent = tc(cs.accent);
    return cs;
}

// ── Parameters that follow an earlier step ──────────────────────────────────
// tools/parameter_links.yaml says which; tools/parameter_links.py resolves a
// link the same way in Python (test_parameter_links.py compares them).

const QVector<NdmParamLink>& ndmParamLinks()
{
    static const QVector<NdmParamLink> s_links = {
#include "parameterlinks.inc"
    };
    return s_links;
}

const NdmParamLink* ndmParamLink(const QString& type, const QString& param)
{
    for (const NdmParamLink& l : ndmParamLinks())
        if (l.type == type && l.param == param) return &l;
    return nullptr;
}

// ── Profiles: named sets of values (tools/parameter_profiles.yaml) ──────────

const QVector<NdmParamProfile>& ndmParamProfiles()
{
    static const QVector<NdmParamProfile> s_profiles = {
#include "parameterprofiles.inc"
    };
    return s_profiles;
}

// ── Choices: the values a parameter can take (tools/parameter_choices.yaml) ──

const QVector<NdmParamChoices>& ndmParamChoices()
{
    static const QVector<NdmParamChoices> s_choices = {
#include "parameterchoices.inc"
    };
    return s_choices;
}

const NdmParamChoices* ndmParamChoice(const QString& type, const QString& param)
{
    for (const NdmParamChoices& c : ndmParamChoices())
        if (c.type == type && c.param == param) return &c;
    return nullptr;
}

QStringList ndmChoiceValues(const NdmParamChoices& c, bool* asked, int waitMs)
{
    if (asked) *asked = false;
    if (c.command.isEmpty()) return c.values;
    // asked once per run of ndmanager (a new fiber-kit is seen at the next start),
    // in the background: `fk list profiles` starts a Python, seconds on a cold disk
    static QHash<QString, QStringList> s_answers;          // the commands that have answered
    static QHash<QString, QProcess*>   s_asking;           // and those still asked
    const QString key = c.command.join(QLatin1Char(' '));
    if (!s_answers.contains(key) && !s_asking.contains(key)) {
        const QString program = QStandardPaths::findExecutable(c.command.first());
        if (program.isEmpty()) {
            s_answers.insert(key, {});
        } else {
            auto* proc = new QProcess(QCoreApplication::instance());
            s_asking.insert(key, proc);
            const auto done = [key, proc]() {
                if (!s_asking.contains(key)) return;        // answered already (finished after an error)
                s_asking.remove(key);
                QStringList got;
                if (proc->exitStatus() == QProcess::NormalExit && proc->exitCode() == 0)
                    for (const QString& line : QString::fromUtf8(proc->readAllStandardOutput()).split(QLatin1Char('\n'))) {
                        const QString v = line.trimmed();
                        if (!v.isEmpty() && !v.contains(QLatin1Char(' ')) && !got.contains(v)) got << v;
                    }
                s_answers.insert(key, got);
                proc->deleteLater();
            };
            QObject::connect(proc, &QProcess::finished, proc, done);
            QObject::connect(proc, &QProcess::errorOccurred, proc, [proc, done](QProcess::ProcessError e) {
                if (e == QProcess::FailedToStart) done();
            });
            QTimer::singleShot(30000, proc, [proc]() { proc->kill(); });   // finished follows
            proc->start(program, c.command.mid(1));
        }
    }
    if (waitMs > 0 && s_asking.contains(key)) s_asking.value(key)->waitForFinished(waitMs);
    const QStringList got = s_answers.value(key);
    if (got.isEmpty()) return c.values;
    if (asked) *asked = true;
    // the listed order first (the default at the top), then what the command adds
    QStringList out;
    for (const QString& v : c.values) if (got.contains(v)) out << v;
    for (const QString& v : got) if (!out.contains(v)) out << v;
    return out;
}
