#ifndef PLUGINREGISTRY_H
#define PLUGINREGISTRY_H

// Discovery + parse of Klusters plugin descriptors (see docs/PLUGIN_API.md).
// A descriptor is a YAML file: the ndmanager description `program:` block
// (name, help, parameters) plus an optional `klusters:` block (kind / input /
// command / consumes / produces / integration / selection).  This class parses
// the descriptors, lists them, and assembles the invocation (buildArgv); the
// parameter dialog (PluginDialog) and the execute + integrate runner
// (KlustersApp::runPlugin) consume it.  XML descriptors are no longer read: one
// is listed in broken() with the command that converts it.

#include <QString>
#include <QStringList>
#include <QList>
#include <QMap>

struct PluginParameter {
    QString name;
    QString value;
    QString status;        // "Optional" | "Mandatory"
    // Optional typing (docs/PLUGIN_API.md "Parameter types"): how Preferences > Plugins and the run
    // dialog edit the parameter.  Empty type = inferred from the default (effectiveType()).
    QString type;          // bool | int | real | path | text | choice
    QString min, max, step;
    QStringList choices;   // choices: [a, b, c] or "a|b|c" (an empty entry = "unset")
    QString help;          // help: under the parameter

    enum class Type { Bool, Int, Real, Path, Text, Choice };
    /** The declared type, or the one inferred from the default: true/false/on/off/yes/no -> Bool, an
     *  integer literal -> Int, a real literal -> Real, a name ending in path/file/dir(ectory)/folder or a
     *  value with a slash and a dot -> Path, choices declared -> Choice, else Text. */
    Type effectiveType() const;
    /** The decimals a Real default is written with ("0.125" -> 3), at least 1. */
    int decimals() const;
    bool mandatory() const { return status.compare(QStringLiteral("Mandatory"), Qt::CaseInsensitive) == 0; }
};

struct KlustersPlugin {
    QString name;                       // program: name:
    QList<PluginParameter> parameters;  // program: parameters: [...]
    QString help;                       // program: help:
    // the klusters: block (empty for a plain ndManager description):
    QString kind;                       // recluster | repair | analysis | export
    QStringList consumes;               // base group variant tag selection children (positional form; a list or one string)
    QString produces;                   // clu | triple | report | none
    QString integration;                // recluster-integrate | hierarchy-reload | refine | none
    QString selection;                  // none | clusters | children
    /** input: what the engine runs on.  `session` (default): the session files on disk.
     *  `subsession`: the selected clusters' spikes exported as a session of their own (the temp-file
     *  method: KlustersDoc::createReclusterSubsession); %base then names the sub-session and %final the
     *  .clu Klusters reads back.  A `recluster` kind defaults to `subsession`. */
    QString input;
    /** command: the invocation as a template, instead of the positional consumes: tokens %base
     *  %group %variant %tag %dir %final %nsamp %nchan %rate (the context), %selection / %children (the
     *  selected ids, one argument each) and %params (where the "--name value" parameters go; appended
     *  when absent).  The first word is the program. */
    QString command;
    QString descriptorPath;
    bool valid = false;
    /** Why the descriptor did not load (valid == false): the YAML parser's message with its line and
     *  column, a list or map where a value belongs, the missing program name, or an XML descriptor
     *  (no longer read; the message names `ndm xml2yaml`). */
    QString error;

    bool runsOnSubsession() const {
        return input == QLatin1String("subsession") || (input.isEmpty() && kind == QLatin1String("recluster"));
    }
    /** integration: refine -- a sub-session engine that REFINES the selected unit(s) into
     *  children and never moves a spike between units.  Klusters sends the children of the selection (the
     *  seed .clu carries the PARENT ids, a seed .clc/.clp the children), and reads the final .clc back as
     *  the new children of the same parents -- the parents keep their ids; a plain recluster would renumber
     *  them.  fiber-kit's fiber-kit-manifold is one. */
    bool refines() const { return runsOnSubsession() && integration == QLatin1String("refine"); }
};

class PluginRegistry {
public:
    /** Scan all discovery dirs and (re)parse every *.yaml / *.yml descriptor.  Idempotent;
     *  later dirs override earlier ones on a name collision.  An *.xml is listed in broken()
     *  unless a *.yaml / *.yml of the same name beside it replaces it. */
    void reload();
    const QList<KlustersPlugin>& plugins() const { return mPlugins; }
    /** The descriptors the last reload could NOT load (valid == false; descriptorPath and error set),
     *  so a plugin that is missing from the menu says why instead of vanishing. */
    const QList<KlustersPlugin>& broken() const { return mBroken; }

    /** Discovery dirs, in increasing priority: standard app/data locations,
     *  the app-relative install share, then $KLUSTERS_PLUGIN_PATH entries. */
    static QStringList discoveryDirs();
    /** Parse one descriptor file.  Returns a plugin with valid==false on error. */
    static KlustersPlugin parseDescriptor(const QString& path);

    /** Assemble the program invocation.  With a command: template: its words with the %tokens
     *  substituted from @p context (%selection / %children expand to one argument per id, %params to
     *  the parameters).  Without: the program name, then the resolved consumes: tokens (in declared
     *  order; 'selection'/'children' expand to the selected ids), then the parameters.  A parameter
     *  is "--name value" (a Bool: the bare flag when true, nothing when false; an Optional parameter
     *  left empty is omitted).  The first element is the program. */
    static QStringList buildArgv(const KlustersPlugin& plugin,
                                 const QMap<QString, QString>& params,
                                 const QMap<QString, QString>& context,
                                 const QList<int>& selection);
    /** The "--name value" arguments alone (as buildArgv appends them).  A %token in a VALUE is
     *  substituted from @p context too (a descriptor default of `%variant` means "the open
     *  clustering's variant"). */
    static QStringList paramArgs(const KlustersPlugin& plugin, const QMap<QString, QString>& params,
                                 const QMap<QString, QString>& context = {});

private:
    QList<KlustersPlugin> mPlugins;
    QList<KlustersPlugin> mBroken;
};

#endif // PLUGINREGISTRY_H
