/***************************************************************************
 *  ndmtemplates_test.cpp  -  ndmanager's installed templates read back whole.
 *
 *  ndmanager installs src/ndmanager/src/Template-<N>-<tetrodes|octrodes>-<rate>Hz.yaml for
 *  File > Use Template, and opens them with ParameterYamlReader like any session.  Each must give
 *  back what its name says: N anatomical groups and N spike groups of 4 (tetrodes) or 8
 *  (octrodes) consecutive channels, the rate, and a colour and an offset for every channel.
 *
 *  Self-contained (own main); the repository root is the first argument.
 ***************************************************************************/

#include <klustersshared/channelcolorentry.h>
#include <klustersshared/parameteryamlreader.h>

#include <QDir>
#include <QRegularExpression>

#include <cmath>
#include <cstdio>

static int fails = 0;
static void report(bool cond, const QString& msg)
{
    std::printf("  %s  %s\n", cond ? "PASS" : "FAIL", qPrintable(msg));
    if (!cond) ++fails;
}

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("usage: %s <repository root>\n", argv[0]); return 2; }
    const QDir dir(QString::fromLocal8Bit(argv[1]) + QStringLiteral("/src/ndmanager/src"));
    const QStringList names = dir.entryList({QStringLiteral("Template-*.yaml")}, QDir::Files, QDir::Name);
    report(names.size() >= 16, QStringLiteral("the templates are there (%1)").arg(names.size()));
    static const QRegularExpression re(QStringLiteral("^Template-(\\d+)-(tetrode|octrode)s?-(\\d+)Hz\\.yaml$"));
    for (const QString& name : names) {
        const auto m = re.match(name);
        if (!m.hasMatch()) { report(false, name + QStringLiteral(": name not understood")); continue; }
        const int nGroups = m.captured(1).toInt();
        const int perGroup = m.captured(2) == QLatin1String("octrode") ? 8 : 4;
        const double rate = m.captured(3).toDouble();
        ParameterYamlReader r;
        if (!r.parseFile(dir.filePath(name))) { report(false, name + QStringLiteral(": parses")); continue; }
        const int nCh = r.getNbChannels();
        QMap<int, QList<int>> anat, spike;
        QMap<QString, QMap<int, QString>> attrs;
        QMap<int, QMap<QString, QString>> info;
        QList<ChannelColorEntry> colors;
        QMap<int, int> offsets;
        bool ok = true;
        try {
            r.getAnatomicalDescription(nCh, anat, attrs);
            r.getSpikeDescription(nCh, spike, info);
            r.getChannelColors(colors);
            r.getChannelDefaultOffset(offsets);
        } catch (...) {
            ok = false;
        }
        QStringList bad;
        if (!ok) bad << QStringLiteral("the reader threw");
        if (nCh != nGroups * perGroup) bad << QStringLiteral("nChannels %1").arg(nCh);
        if (std::abs(r.getSamplingRate() - rate) >= 1.0)            // (32552Hz names 32552.083)
            bad << QStringLiteral("samplingRate %1").arg(r.getSamplingRate());
        auto groupsOk = [&](const QMap<int, QList<int>>& g) {
            if (g.size() != nGroups) return false;
            for (int k = 1; k <= nGroups; ++k) {
                QList<int> want;
                for (int c = 0; c < perGroup; ++c) want << (k - 1) * perGroup + c;
                if (g.value(k) != want) return false;
            }
            return true;
        };
        if (!groupsOk(anat)) bad << QStringLiteral("%1 anatomical groups read").arg(anat.size());
        if (!groupsOk(spike)) bad << QStringLiteral("%1 spike groups read").arg(spike.size());
        for (int k = 1; k <= spike.size(); ++k)
            if (info.value(k).value(QStringLiteral("nSamples")).toInt() <= 0) { bad << QStringLiteral("spike group %1 has no nSamples").arg(k); break; }
        if (colors.size() != nCh) bad << QStringLiteral("%1 channel colours").arg(colors.size());
        if (offsets.size() != nCh) bad << QStringLiteral("%1 channel offsets").arg(offsets.size());
        report(bad.isEmpty(), name + (bad.isEmpty() ? QStringLiteral(": %1 groups of %2, %3 Hz, every channel coloured")
                                                          .arg(nGroups).arg(perGroup).arg(rate)
                                                    : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
    }
    std::printf(fails ? "ndmtemplates_test: %d failure(s)\n" : "ndmtemplates_test: all passed\n", fails);
    return fails ? 1 : 0;
}
