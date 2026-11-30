#include "pluginregistry.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QRegularExpression>
#include <QDebug>
#include <algorithm>

#include <yaml-cpp/yaml.h>

QStringList PluginRegistry::discoveryDirs()
{
    QStringList dirs;
    const QString rel = QStringLiteral("klusters/plugins/descriptions");

    // Standard per-user app data (covers $XDG_DATA_HOME/klusters/...).
    for (const QString& base : QStandardPaths::standardLocations(QStandardPaths::AppDataLocation))
        dirs << base + QStringLiteral("/plugins/descriptions");
    // Generic data dirs (covers the install share/klusters/... on most layouts).
    for (const QString& base : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation))
        dirs << base + QLatin1Char('/') + rel;
    // App-relative install fallback (<bindir>/../share/klusters/...).
    dirs << QCoreApplication::applicationDirPath() + QStringLiteral("/../share/") + rel;
    // Explicit override(s): $KLUSTERS_PLUGIN_PATH, listSeparator-delimited.
    const QString env = qEnvironmentVariable("KLUSTERS_PLUGIN_PATH");
    for (const QString& d : env.split(QDir::listSeparator(), Qt::SkipEmptyParts))
        dirs << d;

    dirs.removeDuplicates();
    return dirs;
}

namespace {

/** The value of @p key in the mapping @p map as text: empty when the key is absent or null, its text
 *  as written when it is a scalar (`0.125` stays "0.125").  A list or a map where a value belongs sets
 *  @p error (the first error wins) and gives empty. */
QString scalarAt(const YAML::Node& map, const char* key, const QString& where, QString& error)
{
    const YAML::Node v = map[key];
    if (!v || v.IsNull())
        return {};
    if (!v.IsScalar()) {
        if (error.isEmpty())
            error = QObject::tr("%1: '%2' is a list or a map, not a value").arg(where, QLatin1String(key));
        return {};
    }
    return QString::fromStdString(v.Scalar());
}

/** A list given either as a YAML list of values or as one string split at @p sep (empty entries kept
 *  only when @p keepEmpty: `choices: "|base|exp"` has the empty "unset" entry first). */
QStringList listAt(const YAML::Node& map, const char* key, const QString& where, QString& error,
                   const QRegularExpression& sep, bool keepEmpty)
{
    const YAML::Node v = map[key];
    QStringList out;
    if (!v || v.IsNull())
        return out;
    if (v.IsSequence()) {
        for (const YAML::Node& item : v) {
            if (item.IsNull()) { out << QString(); continue; }
            if (!item.IsScalar()) {
                if (error.isEmpty())
                    error = QObject::tr("%1: an entry of '%2' is a list or a map").arg(where, QLatin1String(key));
                return {};
            }
            out << QString::fromStdString(item.Scalar()).trimmed();
        }
        return out;
    }
    if (!v.IsScalar()) {
        if (error.isEmpty())
            error = QObject::tr("%1: '%2' is a map, not a list").arg(where, QLatin1String(key));
        return out;
    }
    out = QString::fromStdString(v.Scalar()).split(sep, keepEmpty ? Qt::KeepEmptyParts : Qt::SkipEmptyParts);
    for (QString& c : out) c = c.trimmed();
    return out;
}

} // namespace

KlustersPlugin PluginRegistry::parseDescriptor(const QString& path)
{
    KlustersPlugin p;
    p.descriptorPath = path;

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        p.error = QObject::tr("cannot read: %1").arg(f.errorString());
        return p;
    }
    if (path.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive)) {
        p.error = QObject::tr("an XML descriptor, which Klusters no longer reads; convert it with: ndm xml2yaml %1")
                      .arg(QFileInfo(path).fileName());
        return p;
    }

    YAML::Node root;
    try {
        root = YAML::Load(f.readAll().toStdString());
    } catch (const YAML::Exception& e) {
        p.error = QObject::tr("line %1, column %2: %3").arg(e.mark.line + 1).arg(e.mark.column + 1)
                      .arg(QString::fromStdString(e.msg));
        return p;
    }

    const YAML::Node program = root.IsMap() ? root["program"] : YAML::Node();
    QString& err = p.error;
    if (program && program.IsMap()) {
        p.name = scalarAt(program, "name", QStringLiteral("program"), err).trimmed();
        p.help = scalarAt(program, "help", QStringLiteral("program"), err).trimmed();
        const YAML::Node params = program["parameters"];
        if (params && !params.IsNull() && !params.IsSequence() && err.isEmpty())
            err = QObject::tr("program: 'parameters' is not a list");
        if (params && params.IsSequence()) {
            static const QRegularExpression bar(QStringLiteral("\\|"));
            int index = 0;
            for (const YAML::Node& entry : params) {
                ++index;
                const QString where = QObject::tr("parameter %1").arg(index);
                if (!entry.IsMap()) {
                    if (err.isEmpty())
                        err = QObject::tr("%1 is not a mapping (name: value: status: ...)").arg(where);
                    continue;
                }
                PluginParameter cur;
                cur.name   = scalarAt(entry, "name", where, err).trimmed();
                cur.value  = scalarAt(entry, "value", where, err);
                cur.status = scalarAt(entry, "status", where, err).trimmed();
                cur.type   = scalarAt(entry, "type", where, err).trimmed().toLower();
                cur.min    = scalarAt(entry, "min", where, err).trimmed();
                cur.max    = scalarAt(entry, "max", where, err).trimmed();
                cur.step   = scalarAt(entry, "step", where, err).trimmed();
                cur.choices = listAt(entry, "choices", where, err, bar, true);
                cur.help   = scalarAt(entry, "help", where, err).trimmed();
                if (!cur.name.isEmpty())
                    p.parameters.append(cur);
            }
        }
    }

    const YAML::Node klusters = root.IsMap() ? root["klusters"] : YAML::Node();
    if (klusters && !klusters.IsNull() && !klusters.IsMap() && err.isEmpty())
        err = QObject::tr("'klusters' is not a mapping");
    if (klusters && klusters.IsMap()) {
        static const QRegularExpression space(QStringLiteral("\\s+"));
        const QString where = QStringLiteral("klusters");
        p.kind        = scalarAt(klusters, "kind", where, err).trimmed();
        p.input       = scalarAt(klusters, "input", where, err).trimmed().toLower();
        p.command     = scalarAt(klusters, "command", where, err).simplified();
        p.consumes    = listAt(klusters, "consumes", where, err, space, false);
        p.produces    = scalarAt(klusters, "produces", where, err).trimmed();
        p.integration = scalarAt(klusters, "integration", where, err).trimmed();
        p.selection   = scalarAt(klusters, "selection", where, err).trimmed();
    }

    if (err.isEmpty() && p.name.isEmpty())
        err = QObject::tr("no program name (program: name:)");
    p.valid = err.isEmpty();
    return p;
}

PluginParameter::Type PluginParameter::effectiveType() const
{
    const QString t = type.trimmed().toLower();
    if (t == QLatin1String("bool"))   return Type::Bool;
    if (t == QLatin1String("int"))    return Type::Int;
    if (t == QLatin1String("real") || t == QLatin1String("float") || t == QLatin1String("double")) return Type::Real;
    if (t == QLatin1String("path") || t == QLatin1String("file") || t == QLatin1String("dir")) return Type::Path;
    if (t == QLatin1String("choice") || t == QLatin1String("enum") || !choices.isEmpty()) return Type::Choice;
    if (t == QLatin1String("text") || t == QLatin1String("string")) return Type::Text;
    // inferred from the default
    const QString v = value.trimmed();
    const QString lv = v.toLower();
    const QString ln = name.toLower();
    if (lv == QLatin1String("true") || lv == QLatin1String("false") || lv == QLatin1String("on")
        || lv == QLatin1String("off") || lv == QLatin1String("yes") || lv == QLatin1String("no"))
        return Type::Bool;
    if (ln.endsWith(QLatin1String("path")) || ln.endsWith(QLatin1String("file")) || ln.endsWith(QLatin1String("dir"))
        || ln.endsWith(QLatin1String("directory")) || ln.endsWith(QLatin1String("folder")))
        return Type::Path;
    static const QRegularExpression reInt(QStringLiteral("^[+-]?\\d+$"));
    static const QRegularExpression reReal(QStringLiteral("^[+-]?(\\d+\\.\\d*|\\.\\d+|\\d+)([eE][+-]?\\d+)?$"));
    if (reInt.match(v).hasMatch()) return Type::Int;
    if (!v.isEmpty() && reReal.match(v).hasMatch()) return Type::Real;
    if (v.contains(QLatin1Char('/')) && v.contains(QLatin1Char('.'))) return Type::Path;
    return Type::Text;
}

int PluginParameter::decimals() const
{
    const int dot = value.indexOf(QLatin1Char('.'));
    if (dot < 0) return 1;
    int n = 0;
    for (int i = dot + 1; i < value.size() && value[i].isDigit(); ++i) ++n;
    return qMax(1, n);
}

static bool isTrue(const QString& v)
{
    const QString l = v.trimmed().toLower();
    return l == QLatin1String("true") || l == QLatin1String("on") || l == QLatin1String("yes") || l == QLatin1String("1");
}

QStringList PluginRegistry::paramArgs(const KlustersPlugin& plugin, const QMap<QString, QString>& params,
                                      const QMap<QString, QString>& context)
{
    QStringList argv;
    // Descriptor parameters as "--name value".  An Optional parameter left empty
    // is omitted; a Bool is the bare flag when true and nothing when false.  A
    // %token in the value is the context's (so `%variant` follows the open clustering).
    for (const PluginParameter& p : plugin.parameters) {
        QString v = params.value(p.name, p.value).trimmed();
        if (v.contains(QLatin1Char('%')))
            for (auto it = context.constBegin(); it != context.constEnd(); ++it)
                v.replace(QLatin1Char('%') + it.key(), it.value());
        if (p.effectiveType() == PluginParameter::Type::Bool) {
            if (isTrue(v)) argv << (QStringLiteral("--") + p.name);
            continue;
        }
        if (v.isEmpty() && !p.mandatory())
            continue;
        argv << (QStringLiteral("--") + p.name);
        // A field may hold several whitespace-separated tokens (a list option, e.g.
        // "standard stderiv_C5_D34" or "drift adapt") that an nargs>=1 CLI needs as
        // DISTINCT arguments, not one glued string.  Split shell-style so a value
        // that genuinely contains a space can still be protected with quotes.
        if (!v.isEmpty())
            argv << QProcess::splitCommand(v);
    }
    return argv;
}

QStringList PluginRegistry::buildArgv(const KlustersPlugin& plugin,
                                     const QMap<QString, QString>& params,
                                     const QMap<QString, QString>& context,
                                     const QList<int>& selection)
{
    QStringList argv;
    const QStringList pargs = paramArgs(plugin, params, context);

    if (!plugin.command.isEmpty()) {
        // The command: template: %tokens from the context, %selection/%children as one argument per
        // id, %params where the parameters go (appended when the template has none).
        bool placedParams = false;
        for (const QString& word : QProcess::splitCommand(plugin.command)) {
            if (word == QLatin1String("%selection") || word == QLatin1String("%children")) {
                for (int c : selection) argv << QString::number(c);
            } else if (word == QLatin1String("%params")) {
                argv << pargs; placedParams = true;
            } else {
                QString w = word;
                // longest token first: %groupbase is not %group followed by "base"
                QStringList keys = context.keys();
                std::sort(keys.begin(), keys.end(), [](const QString& a, const QString& b) {
                    return a.size() != b.size() ? a.size() > b.size() : a < b; });
                for (const QString& k : keys)
                    w.replace(QLatin1Char('%') + k, context.value(k));
                argv << w;
            }
        }
        if (!placedParams) argv << pargs;
        return argv;
    }

    argv << plugin.name;
    // Resolved consumes: tokens, positional, in declared order.
    for (const QString& tok : plugin.consumes) {
        if (tok == QLatin1String("selection") || tok == QLatin1String("children")) {
            for (int c : selection)
                argv << QString::number(c);
        } else {
            argv << context.value(tok);     // base / group / variant / tag
        }
    }
    argv << pargs;
    return argv;
}

void PluginRegistry::reload()
{
    mPlugins.clear();
    mBroken.clear();
    const QStringList dirs = discoveryDirs();
    for (const QString& d : dirs) {
        QDir dir(d);
        if (!dir.exists())
            continue;
        const QStringList files = dir.entryList(QStringList{QStringLiteral("*.yaml"), QStringLiteral("*.yml"),
                                                            QStringLiteral("*.xml")},
                                                QDir::Files, QDir::Name);
        for (const QString& f : files) {
            // An XML descriptor is listed as not loaded (it says how to convert it), unless a YAML of the
            // same name beside it has replaced it.
            if (f.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive)) {
                const QString stem = f.left(f.size() - 4);
                if (files.contains(stem + QLatin1String(".yaml")) || files.contains(stem + QLatin1String(".yml")))
                    continue;
            }
            const KlustersPlugin p = parseDescriptor(dir.filePath(f));
            if (!p.valid) {
                qWarning().noquote() << "[plugins]" << p.descriptorPath << "not loaded:" << p.error;
                mBroken.append(p);
                continue;
            }
            // Later dir wins on a name collision.
            for (int i = mPlugins.size() - 1; i >= 0; --i)
                if (mPlugins[i].name == p.name)
                    mPlugins.removeAt(i);
            mPlugins.append(p);
        }
    }
    std::sort(mPlugins.begin(), mPlugins.end(),
              [](const KlustersPlugin& a, const KlustersPlugin& b) { return a.name < b.name; });
}
