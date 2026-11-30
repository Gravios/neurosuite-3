// pluginregistry_test.cpp -- the plugin descriptor contract: the YAML descriptor, typed parameters,
// the command: template and input:, buildArgv, and the per-plugin defaults store (PluginSettings).
//
//   * parseDescriptor reads type/min/max/step/choices/help under a parameter, and input/command
//     under klusters:; a `recluster` kind without input: runs on the sub-session; choices and
//     consumes are a YAML list or one string; a number is kept as the text it is written as;
//   * a descriptor that does not load says why: a YAML syntax error (its line), no program name,
//     a parameter that is not a mapping, a list where a value belongs, an XML descriptor (names
//     `ndm xml2yaml`); reload lists them in broken(), but skips an .xml that a .yaml of the same
//     name beside it replaces;
//   * every descriptor shipped in src/klusters/plugins/descriptions loads;
//   * effectiveType: declared wins, else inferred (true/false -> Bool, 12 -> Int, 0.125 -> Real with
//     3 decimals, *_path / a/b.c -> Path, choices -> Choice, else Text);
//   * buildArgv with a template: %tokens substituted, %selection one argument per id, %params where
//     placed (appended when absent), a Bool true = bare flag / false = nothing, an empty Optional
//     omitted, a list value split, %tokens in a value substituted; without a template: the positional form;
//   * PluginSettings: values() overlays stored on descriptor defaults, store() keeps only what differs
//     and drops stale keys, reset(), overridden(); the group name escapes '/'.
// QtCore and yaml-cpp, own main, run via ctest.
#include "pluginregistry.h"
#include "pluginsettings.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>

#include <cstdio>
#include <string>

static int g_fail = 0, g_ran = 0;
static void check(bool ok, const std::string& what)
{
    ++g_ran;
    std::printf("%s %s\n", ok ? "  ok:" : "FAIL:", what.c_str());
    g_fail += !ok;
}
static std::string S(const QStringList& l) { return l.join(QLatin1Char(' ')).toStdString(); }

static const char* kDescriptor = R"(# a comment
program:
  name: fiber-kit-recluster
  parameters:
    - name: profile
      value: ""
      status: Optional
      type: choice
      choices: ["", base, exp, best]
      help: config profile
    - {name: chunks, value: all, status: Optional}
    - {name: theta, value: 0.125, status: Optional, min: 0, max: 1}
    - {name: knn, value: 12, status: Mandatory, type: INT, min: 1}
    - {name: verbose, value: false, status: Optional}
    - {name: plan-file, value: "", status: Optional, type: path}
    - {name: methods, value: standard stderiv, status: Optional}
    - {value: no-name, status: Optional}
  help: |-
    Run a fiber-kit plan
    on the selection.
klusters:
  kind: recluster
  produces: triple
  integration: recluster-integrate
  selection: clusters
  command: "fk run %group   --session %base --final-clu %final %params"
)";

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir td;
    const QString path = td.filePath("fiber-kit-recluster.yaml");
    { QFile f(path); f.open(QIODevice::WriteOnly); f.write(kDescriptor); }

    const KlustersPlugin p = PluginRegistry::parseDescriptor(path);
    check(p.valid && p.error.isEmpty() && p.name == "fiber-kit-recluster" && p.parameters.size() == 7, "descriptor parsed, 7 parameters");
    check(p.help == "Run a fiber-kit plan\non the selection.", "the program help, a literal block");
    {   // descriptors that do not load, and say why
        auto write = [&](const QString& name, const char* text) {
            const QString f = td.filePath(name);
            QFile o(f); o.open(QIODevice::WriteOnly); o.write(text); o.close();
            return f;
        };
        const QString bad = write("broken.yaml", "program:\n  name: x\n  parameters: [\n");
        const KlustersPlugin b = PluginRegistry::parseDescriptor(bad);
        check(!b.valid && b.error.startsWith("line ") && b.descriptorPath == bad,
              "a YAML syntax error: valid=false, error names the line: " + b.error.toStdString());
        const QString noname = write("noname.yaml", "program:\n  parameters: []\n");
        check(!PluginRegistry::parseDescriptor(noname).valid && PluginRegistry::parseDescriptor(noname).error.contains("program name"),
              "a descriptor without program: name: says so");
        const QString notmap = write("notmap.yaml", "program:\n  name: x\n  parameters:\n    - just a string\n");
        const KlustersPlugin nm = PluginRegistry::parseDescriptor(notmap);
        check(!nm.valid && nm.error.contains("parameter 1 is not a mapping"), "a parameter that is not a mapping: " + nm.error.toStdString());
        const QString listval = write("listval.yaml", "program:\n  name: x\n  parameters:\n    - {name: a, value: [1, 2]}\n");
        const KlustersPlugin lv = PluginRegistry::parseDescriptor(listval);
        check(!lv.valid && lv.error.contains("parameter 1") && lv.error.contains("'value'"),
              "a list where a value belongs: " + lv.error.toStdString());
        const QString xml = write("old-plugin.xml", "<program><n>old-plugin</n></program>\n");
        const KlustersPlugin x = PluginRegistry::parseDescriptor(xml);
        check(!x.valid && x.error.contains("ndm xml2yaml old-plugin.xml"), "an XML descriptor is not read, and names the converter: " + x.error.toStdString());
        // an .xml that a .yaml of the same name replaces is left alone by reload
        const QString replacedXml = write("fiber-kit-recluster.xml", "<program><n>fiber-kit-recluster</n></program>\n");
        // choices as one string, consumes as a list
        const QString alt = write("alt.yaml", "program:\n  name: alt\n  parameters:\n"
                                              "    - {name: mode, value: '', choices: '|a|b'}\n"
                                              "klusters: {kind: analysis, consumes: [base, group]}\n");
        const KlustersPlugin a = PluginRegistry::parseDescriptor(alt);
        check(a.valid && a.parameters.size() == 1 && a.parameters[0].choices == QStringList{"", "a", "b"}
              && a.consumes == QStringList{"base", "group"}, "choices as one string, consumes as a list");
        qputenv("KLUSTERS_PLUGIN_PATH", td.path().toLocal8Bit());
        PluginRegistry reg; reg.reload();
        bool found = false;
        for (const KlustersPlugin& k : reg.plugins()) found |= (k.name == "fiber-kit-recluster");
        QStringList brokenNames;
        for (const KlustersPlugin& k : reg.broken()) brokenNames << QFileInfo(k.descriptorPath).fileName();
        check(found && reg.plugins().size() == 2 && brokenNames == QStringList{"broken.yaml", "listval.yaml", "noname.yaml", "notmap.yaml", "old-plugin.xml"},
              "reload loads the good descriptors, keeps the broken ones with their errors, skips the replaced .xml: "
              + S(brokenNames));
        for (const QString& f : {bad, noname, notmap, listval, xml, replacedXml, alt}) QFile::remove(f);
    }
    {   // the descriptors Klusters ships
        QDir shipped(QStringLiteral(KLUSTERS_SHIPPED_DESCRIPTORS));
        const QStringList files = shipped.entryList(QStringList{QStringLiteral("*.yaml")}, QDir::Files, QDir::Name);
        QStringList loaded;
        for (const QString& f : files) {
            const KlustersPlugin k = PluginRegistry::parseDescriptor(shipped.filePath(f));
            if (k.valid && !k.kind.isEmpty() && !k.help.isEmpty()) loaded << k.name;
            else check(false, "shipped descriptor " + f.toStdString() + ": " + k.error.toStdString());
        }
        check(loaded == QStringList{"fiber-refiber", "fiber-template", "klustakwik", "process_decomposecollisions"},
              "the four shipped descriptors load, each with its kind and help: " + S(loaded));
        check(shipped.entryList(QStringList{QStringLiteral("*.xml")}, QDir::Files).isEmpty(), "no XML descriptor is shipped");
    }
    check(p.kind == "recluster" && p.input.isEmpty() && p.runsOnSubsession(), "a recluster kind runs on the sub-session by default");
    check(p.command == "fk run %group --session %base --final-clu %final %params", "the command: template (white space simplified)");
    const PluginParameter& prof = p.parameters[0];
    check(prof.effectiveType() == PluginParameter::Type::Choice && prof.choices == QStringList{"", "base", "exp", "best"}
          && prof.help == "config profile", "choice parameter with its choices and help");
    check(p.parameters[1].effectiveType() == PluginParameter::Type::Text, "'all' is Text");
    check(p.parameters[2].effectiveType() == PluginParameter::Type::Real && p.parameters[2].decimals() == 3
          && p.parameters[2].min == "0" && p.parameters[2].max == "1", "0.125 is Real with 3 decimals, range read");
    check(p.parameters[3].effectiveType() == PluginParameter::Type::Int && p.parameters[3].mandatory() && p.parameters[3].value == "12",
          "declared int (INT, case ignored), mandatory");
    check(p.parameters[4].effectiveType() == PluginParameter::Type::Bool, "false is Bool");
    check(p.parameters[5].effectiveType() == PluginParameter::Type::Path, "declared path");
    PluginParameter inferredPath; inferredPath.name = "out_dir"; inferredPath.value = "";
    check(inferredPath.effectiveType() == PluginParameter::Type::Path, "a name ending in dir is a Path");
    PluginParameter slash; slash.name = "x"; slash.value = "a/b.c";
    check(slash.effectiveType() == PluginParameter::Type::Path, "a value with slash and dot is a Path");

    // buildArgv with the template
    QMap<QString, QString> ctx{{"base", "rat--12-15--t"}, {"group", "6"}, {"final", "rat--12-15--t.clu.klusters.6"},
                               {"variant", "stderiv"}, {"tag", "cur"}};
    QMap<QString, QString> params{{"profile", "best"}, {"knn", "8"}, {"verbose", "true"}, {"methods", "standard stderiv_C5"}};
    QStringList argv1 = PluginRegistry::buildArgv(p, params, ctx, QList<int>{12, 15});
    check(argv1 == QStringList{"fk", "run", "6", "--session", "rat--12-15--t", "--final-clu", "rat--12-15--t.clu.klusters.6",
                               "--profile", "best", "--chunks", "all", "--theta", "0.125", "--knn", "8", "--verbose",
                               "--methods", "standard", "stderiv_C5"},
          "template argv: tokens, %params in place, bool flag, defaults kept, empty optional omitted, list split: " + S(argv1));
    params["verbose"] = "false";
    argv1 = PluginRegistry::buildArgv(p, params, ctx, {});
    check(!argv1.contains("--verbose"), "a false Bool adds nothing");
    params["chunks"] = "%variant-%tag";
    argv1 = PluginRegistry::buildArgv(p, params, ctx, {});
    check(argv1.contains("stderiv-cur"), "%tokens in a parameter VALUE are substituted from the context: " + S(argv1));
    KlustersPlugin q = p; q.command = "engine %selection --n %nchan";
    ctx.insert("nchan", "8");
    QStringList argv2 = PluginRegistry::buildArgv(q, {}, ctx, QList<int>{3, 4});
    check(argv2.mid(0, 5) == QStringList{"engine", "3", "4", "--n", "8"} && argv2.contains("--knn") && argv2.last() == "stderiv",
          "%selection expands per id; %params appended when the template has none: " + S(argv2));
    KlustersPlugin r = p; r.command.clear(); r.consumes = QStringList{"base", "group", "selection"};
    QStringList argv3 = PluginRegistry::buildArgv(r, {}, ctx, QList<int>{3});
    check(argv3.mid(0, 4) == QStringList{"fiber-kit-recluster", "rat--12-15--t", "6", "3"}, "positional form unchanged: " + S(argv3));

    // PluginSettings on a private ini
    QSettings ini(td.filePath("klusters.ini"), QSettings::IniFormat);
    PluginSettings::setSettingsForTests(&ini);
    check(PluginSettings::values(p).value("theta") == "0.125" && !PluginSettings::overridden(p), "values() = descriptor defaults when nothing stored");
    QMap<QString, QString> v = PluginSettings::values(p);
    v["theta"] = "0.5"; v["knn"] = "12"; v["gone"] = "x";
    PluginSettings::store(p, v);
    QMap<QString, QString> st = PluginSettings::stored(p.name);
    check(st.size() == 1 && st.value("theta") == "0.5", "store keeps only what differs from the descriptor (knn 12 = default, 'gone' undeclared): "
                                                        + std::to_string(st.size()));
    check(PluginSettings::values(p).value("theta") == "0.5" && PluginSettings::values(p).value("knn") == "12" && PluginSettings::overridden(p),
          "values() overlays the stored theta; overridden()");
    v["theta"] = "0.125"; v["chunks"] = "1-3";
    PluginSettings::store(p, v);
    st = PluginSettings::stored(p.name);
    check(st.size() == 1 && st.value("chunks") == "1-3", "a value set back to the default is dropped, a new difference stored");
    PluginSettings::reset(p.name);
    check(PluginSettings::stored(p.name).isEmpty() && !PluginSettings::overridden(p), "reset forgets everything");
    check(PluginSettings::groupOf("a/b") == "Plugins/a%2Fb", "a '/' in the name does not nest settings groups");

    std::printf("%s (%d checks, %d failed)\n", g_fail ? "FAILED" : "OK", g_ran, g_fail);
    return g_fail ? 1 : 0;
}
