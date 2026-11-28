/***************************************************************************
 *  databank_yaml_test.cpp  -  the databank key in the session YAML.
 *
 *  ParameterYamlReader::getDatabank reads the key with the rules of
 *  databank::readDatabankText and ndm_resolve_io (databank_vectors.tsv, whose
 *  `databank` rows are run here through the reader too), and getSession puts
 *  each spike group under its probe's directory.  ParameterYamlWriter gives a
 *  new session the units layout -- flat beside a directory already holding a
 *  session's group files in the flat layout -- and keeps a base document's key,
 *  or its absence, as it is.  A file that gives a units group with files
 *  another probe moves its directory (setMoveGroupDirs) or is not written.
 *
 *  Self-contained (own main); the repository root is the first argument.
 ***************************************************************************/

#include <klustersshared/parameteryamlreader.h>
#include <klustersshared/parameteryamlwriter.h>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace db = neurosuite::databank;

static int fails = 0;
static void report(bool cond, const std::string& msg)
{
    std::printf("  %s  %s\n", cond ? "PASS" : "FAIL", msg.c_str());
    if (!cond) ++fails;
}

static void writeText(const QString& path, const std::string& text)
{
    std::ofstream(path.toStdString()) << text;
}

static std::string readText(const QString& path)
{
    std::ifstream in(path.toStdString());
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static std::vector<std::string> tabs(const std::string& line)
{
    std::vector<std::string> out;
    std::string::size_type start = 0, at;
    while ((at = line.find('\t', start)) != std::string::npos) { out.push_back(line.substr(start, at - start)); start = at + 1; }
    out.push_back(line.substr(start));
    return out;
}

static std::string unescape(const std::string& s)
{
    std::string out;
    for (std::string::size_type i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == 'n') { out += '\n'; ++i; }
        else out += s[i];
    }
    return out;
}

static const char* kSession =
    "parameters: {version: '1.0', creator: test}\n"
    "acquisitionSystem: {nBits: 16, nChannels: 8, samplingRate: 20000}\n"
    "spikeDetection:\n"
    "  channelGroups:\n"
    "    - channels: [0, 1, 2, 3]\n"
    "      nSamples: 32\n"
    "    - channels: [4, 5, 6, 7]\n"
    "      nSamples: 32\n"
    "      probeId: 1\n";

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("usage: %s <repository root>\n", argv[0]); return 2; }
    QTemporaryDir tmp;
    const QDir d(tmp.path());

    // ── the reader takes the key as the other readers do: the table's databank rows ──
    {
        std::ifstream in(QString::fromLocal8Bit(argv[1]).toStdString() + "/src/libneurosuite-core/test/databank_vectors.tsv");
        std::string line;
        int rows = 0, agree = 0;
        while (std::getline(in, line)) {
            if (line.rfind("databank\t", 0) != 0) continue;
            const auto f = tabs(line);
            const QString p = d.filePath(QStringLiteral("row.yaml"));
            // the reader needs a mapping: a row without one (empty text) reads as no key
            writeText(p, unescape(f[1]).empty() ? std::string("parameters: {version: '1.0'}\n")
                                                : unescape(f[1]) + "\nparameters: {version: '1.0'}\n");
            ParameterYamlReader r;
            ++rows;
            if (!r.parseFile(p)) { report(false, "row parses: " + f[1]); continue; }
            const db::Databank got = r.getDatabank();
            const bool ok = got.present == (f[2] == "1") && got.ok == (f[3] == "1") && got.layout == f[4]
                            && std::to_string(got.version) == f[5];
            if (ok) ++agree;
            else report(false, "reader: databank [" + f[1] + "] -> " + f[4] + " " + f[5] + " ok " + f[3]
                                   + " (got " + got.layout + " " + std::to_string(got.version) + " ok "
                                   + std::to_string(got.ok) + ")");
        }
        report(rows >= 10 && agree == rows, "the reader agrees with every databank row of databank_vectors.tsv ("
                                                + std::to_string(agree) + "/" + std::to_string(rows) + ")");
    }

    // ── getSession: each group under its probe ──
    {
        const QString yaml = d.filePath(QStringLiteral("s.yaml"));
        writeText(yaml, std::string("databank: {layout: units, version: 1}\n") + kSession);
        ParameterYamlReader r;
        r.parseFile(yaml);
        const db::Session s = r.getSession(d.filePath(QStringLiteral("s")));
        const QString g1 = QString::fromStdString(s.groupBase(1));
        const QString g2 = QString::fromStdString(s.groupBase(2));
        report(s.ok && s.layout->name() == "units"
                   && g1 == d.filePath(QStringLiteral("units/probe_0001/spk_group_0001/s"))
                   && g2 == d.filePath(QStringLiteral("units/probe_0002/spk_group_0002/s"))
                   && QString::fromStdString(s.base()) == d.filePath(QStringLiteral("s")),
               "getSession: group 1 (probe 0) in probe_0001, group 2 (probeId 1) in probe_0002 -- " + g2.toStdString());
        writeText(yaml, std::string("databank: {layout: units, version: 7}\n") + kSession);
        ParameterYamlReader r7;
        r7.parseFile(yaml);
        const db::Session s7 = r7.getSession(d.filePath(QStringLiteral("s")));
        report(!s7.ok && s7.problem.find("version 7") != std::string::npos,
               "getSession: a version not known is not ok, and says which (" + s7.problem + ")");
        writeText(yaml, kSession);
        ParameterYamlReader rf;
        rf.parseFile(yaml);
        const db::Session sf = rf.getSession(d.filePath(QStringLiteral("s")));
        report(sf.ok && sf.layout->name() == "flat" && QString::fromStdString(sf.groupBase(2)) == d.filePath(QStringLiteral("s")),
               "getSession: no key is flat; a group's base is the session's");
    }

    // ── the writer: a new session is units ──
    {
        const QDir n(d.filePath(QStringLiteral("new")));
        QDir().mkpath(n.path());
        ParameterYamlWriter w;
        const QString p = n.filePath(QStringLiteral("rat.yaml"));
        report(w.writeTofile(p), "a fresh writer writes");
        ParameterYamlReader r;
        r.parseFile(p);
        const db::Databank got = r.getDatabank();
        report(got.present && got.ok && got.layout == "units" && got.version == 1 && r.getVersion() == QStringLiteral("1.1"),
               "a new session: databank units, version 1, schema 1.1 -- " + readText(p).substr(0, 120));
    }
    // NEGATIVE CONTROL: the same, beside flat group files, is flat
    {
        const QDir n(d.filePath(QStringLiteral("old")));
        QDir().mkpath(n.path());
        writeText(n.filePath(QStringLiteral("rat.dat")), "x");
        writeText(n.filePath(QStringLiteral("rat.clu.standard.3")), "x");
        ParameterYamlWriter w;
        const QString p = n.filePath(QStringLiteral("rat.yaml"));
        w.writeTofile(p);
        ParameterYamlReader r;
        r.parseFile(p);
        const db::Databank got = r.getDatabank();
        report(got.present && got.ok && got.layout == "flat" && got.version == 1,
               "a new YAML beside rat.clu.standard.3: databank flat, version 1");
        // another session's files beside it do not count
        const QDir o(d.filePath(QStringLiteral("other")));
        QDir().mkpath(o.path());
        writeText(o.filePath(QStringLiteral("mouse.clu.standard.3")), "x");
        ParameterYamlWriter w2;
        w2.writeTofile(o.filePath(QStringLiteral("rat.yaml")));
        ParameterYamlReader r2;
        r2.parseFile(o.filePath(QStringLiteral("rat.yaml")));
        report(r2.getDatabank().layout == "units", "another session's group files beside it: still units");
    }
    // a base document keeps its key, or its absence
    {
        const QString p = d.filePath(QStringLiteral("keep.yaml"));
        writeText(p, kSession);
        ParameterYamlWriter w;
        w.setBaseDocument(p);
        w.writeTofile(p);
        ParameterYamlReader r;
        r.parseFile(p);
        report(!r.getDatabank().present && readText(p).find("databank") == std::string::npos,
               "a session saved over without the key: no key written (it stays flat)");
        writeText(p, std::string("databank:\n  layout: units\n  version: 1\n") + kSession);
        ParameterYamlWriter w2;
        w2.setBaseDocument(p);
        w2.writeTofile(p);
        ParameterYamlReader r2;
        r2.parseFile(p);
        report(r2.getDatabank().layout == "units" && r2.getDatabank().ok, "a session saved over with the key: kept");
        ParameterYamlWriter w3;
        w3.setBaseDocument(p);
        w3.setDatabank(QStringLiteral("flat"), 1);
        w3.writeTofile(p);
        ParameterYamlReader r3;
        r3.parseFile(p);
        report(r3.getDatabank().layout == "flat", "setDatabank sets it outright");
    }

    // ── a group given another probe: its directory moves with it, or nothing is written ──
    // Session s: group 2 (channels 4-7) on probe 1, its files in units/probe_0002/spk_group_0002/.
    // The probe tab now has one probe (id 0) with both shanks: writeProbesSection stamps group 2
    // with probeId 0, so the file puts it in units/probe_0001/spk_group_0002/.
    {
        QTemporaryDir td;
        const QDir sd(td.path());
        const QString p = sd.filePath(QStringLiteral("s.yaml"));
        const std::string units = std::string("databank: {layout: units, version: 1}\n") + kSession;
        const QString from = sd.filePath(QStringLiteral("units/probe_0002/spk_group_0002"));
        const QString to = sd.filePath(QStringLiteral("units/probe_0001/spk_group_0002"));
        auto setUp = [&](const std::vector<std::string>& extra) {
            QDir(sd.filePath(QStringLiteral("units"))).removeRecursively();
            writeText(p, units);
            QDir().mkpath(from);
            writeText(from + QStringLiteral("/s.clu.standard.2"), "clu");
            for (const std::string& n : extra) {
                QDir().mkpath(QFileInfo(sd.filePath(QString::fromStdString(n))).absolutePath());
                writeText(sd.filePath(QString::fromStdString(n)), "x");
            }
        };
        auto writerFor = [&](ParameterYamlWriter& w) {
            w.setBaseDocument(p);
            ProbeEntry e;
            e.id = 0;
            e.probeFile = QStringLiteral("two-shanks.probe");
            e.layoutKnown = true;
            e.shankChannels = { {0, 1, 2, 3}, {4, 5, 6, 7} };
            w.setProbesInformation({ e }, QString());
        };
        auto probeOf2 = [&]() {
            ParameterYamlReader r;
            r.parseFile(p);
            return r.getProbeId(2);
        };

        setUp({});
        ParameterYamlWriter w;
        writerFor(w);
        const auto moves = w.groupMoves(p);
        report(moves.size() == 1 && moves[0].group == 2 && moves[0].fromRel == "units/probe_0002/spk_group_0002"
                   && moves[0].toRel == "units/probe_0001/spk_group_0002" && !moves[0].blocked,
               "groupMoves: group 2, given probe 0, moves from probe_0002 to probe_0001");
        const bool wrote = w.writeTofile(p);
        report(!wrote && readText(p) == units && QFile::exists(from + QStringLiteral("/s.clu.standard.2"))
                   && w.problem().contains(QStringLiteral("group 2's files are in units/probe_0002/spk_group_0002/")),
               "NEGATIVE CONTROL: without setMoveGroupDirs the write refuses; the YAML and the files as they were");

        ParameterYamlWriter w2;
        writerFor(w2);
        w2.setMoveGroupDirs(true);
        const bool wrote2 = w2.writeTofile(p);
        report(wrote2 && probeOf2() == 0 && QFile::exists(to + QStringLiteral("/s.clu.standard.2"))
                   && !QDir(sd.filePath(QStringLiteral("units/probe_0002"))).exists(),
               "with setMoveGroupDirs: the directory moved to probe_0001, the emptied probe_0002 removed, "
               "the YAML says probe 0");
        ParameterYamlWriter w3;
        writerFor(w3);
        report(w3.groupMoves(p).empty(), "saved again: nothing to move");

        setUp({ "units/probe_0001/spk_group_0002/s.res.standard.2" });
        ParameterYamlWriter w4;
        writerFor(w4);
        w4.setMoveGroupDirs(true);
        report(!w4.writeTofile(p) && readText(p) == units && w4.problem().contains(QStringLiteral("holds files already"))
                   && QFile::exists(from + QStringLiteral("/s.clu.standard.2")),
               "a destination that holds files: refused even with setMoveGroupDirs, nothing moved or written");

        setUp({ "units/probe_0002/spk_group_0002/s.clu.standard.2.pending" });
        ParameterYamlWriter w5;
        writerFor(w5);
        w5.setMoveGroupDirs(true);
        report(!w5.writeTofile(p) && readText(p) == units && w5.problem().contains(QStringLiteral("working copies")),
               "a group open in Klusters (.pending): refused, nothing written");

        // flat: the directories do not name probes, so a probe change moves nothing
        QDir(sd.filePath(QStringLiteral("units"))).removeRecursively();
        writeText(p, kSession);
        writeText(sd.filePath(QStringLiteral("s.clu.standard.2")), "clu");
        ParameterYamlWriter w6;
        writerFor(w6);
        report(w6.groupMoves(p).empty() && w6.writeTofile(p) && probeOf2() == 0,
               "a flat session: the probe changes, nothing to move");
    }

    std::printf(fails ? "databank_yaml_test: %d failure(s)\n" : "databank_yaml_test: all passed\n", fails);
    return fails ? 1 : 0;
}
