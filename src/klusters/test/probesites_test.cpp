// probesites: each channel of a spike group placed on its probe from the session YAML and the
// .probe files, and each probe copied whole, for the curation log (compute/probesites.h).
//
// A session with two probes:
//   probe 0 (next to the session): two shanks of two sites, channelMap.map per shank [[1,0],[3,2]],
//     offset 0 -- so channel 3 is site 2 (shank 1) and channel 0 is site 1 (shank 0);
//   probe 1 (only in probeLibraryPath): one shank, no count_per_shank, offset 4.
// Group channels [3, 0, 5, 9]: 9 is on no probe.
//
// Checked: site, shank, probe and (x, y) of every channel, in the group's order; the map is
// followed (not c - offset); the library is searched; every site of each probe and the whole file
// are copied (content, sha256); a probe holding none of the group's channels is not listed.
// NEGATIVE CONTROLS: a channel on no probe is unknown and named in the error; a missing YAML
// gives no site; a multi-shank probe without count_per_shank is refused.
#include "probesites.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cmath>
#include <cstdio>

static int nOk = 0, nFail = 0;
static void check(bool ok, const char* what)
{
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    (ok ? nOk : nFail)++;
}

static void write(const QString& path, const char* text)
{
    QFile f(path);
    f.open(QIODevice::WriteOnly | QIODevice::Truncate);
    f.write(text);
}

int main()
{
    QTemporaryDir td;
    const QString dir = td.path();
    QDir().mkpath(dir + "/lib/vendor");
    write(dir + "/two.probe",
          "probeFile:\n"
          "  vendor: Acme\n  model: Two2\n"
          "  shanks: {count: 2, spacing_um: 200}\n"
          "  sites:\n    count_per_shank: [2, 2]\n    layout: linear\n    area_um2: 160\n"
          "    geometry:\n    - [0, 40]\n    - [0, 20]\n    - [200, 40]\n    - [200, 20]\n"
          "  channelMap: {map: [[1, 0], [3, 2]]}\n"
          "  notes: 'kept as text'\n");
    write(dir + "/lib/vendor/one.probe",
          "probeFile:\n  model: One\n  shanks: {count: 1, spacing_um: null}\n"
          "  sites:\n    geometry:\n    - [0, 100]\n    - [5, 80]\n");
    write(dir + "/lib/vendor/unused.probe",
          "probeFile:\n  model: Unused\n  sites:\n    geometry:\n    - [0, 1]\n");
    write(dir + "/s.yaml",
          ("probeLibraryPath: " + dir.toStdString() + "/lib\n"
           "probes:\n"
           "- {probeId: 0, probeFile: two.probe, channelOffset: 0, label: left}\n"
           "- {probeId: 1, probeFile: vendor/one.probe, channelOffset: 4}\n"
           "- {probeId: 2, probeFile: vendor/unused.probe, channelOffset: 20}\n").c_str());

    const probesites::GroupSites g = probesites::load(dir + "/s.yaml", { 3, 0, 5, 9 });
    const auto& c = g.channels;
    check(c.size() == 4 && c[0].channel == 3 && c[1].channel == 0 && c[2].channel == 5 && c[3].channel == 9,
          "one entry per channel, in the group's order");
    check(c[0].probeId == 0 && c[0].shank == 1 && c[0].site == 2 && c[0].x == 200 && c[0].y == 40,
          "channel 3: probe 0, shank 1, site 2 -- the channelMap is followed, not channel - offset");
    check(c[1].probeId == 0 && c[1].shank == 0 && c[1].site == 1 && c[1].x == 0 && c[1].y == 20,
          "channel 0: probe 0, shank 0, site 1");
    check(c[2].probeId == 1 && c[2].shank == 0 && c[2].site == 1 && c[2].x == 5 && c[2].y == 80 && c[2].known,
          "channel 5: probe 1 (found under probeLibraryPath), its site 1");
    check(!c[3].known && c[3].probeId == -1 && !g.allKnown() && g.error.contains("1 of 4"),
          "NEGATIVE CONTROL: channel 9 is on no probe -- unknown, and the error says so");
    check(g.probes.size() == 2 && g.probes[0].id == 0 && g.probes[1].id == 1,
          "the probes holding the group's channels are listed; the unused one is not");

    const QVariantMap v = probesites::toVariant(g);
    const QVariantMap p0 = v.value("probes").toList().value(0).toMap();
    const QVariantMap content = p0.value("content").toMap();
    QFile f(dir + "/two.probe"); f.open(QIODevice::ReadOnly);
    const QString sha = QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256).toHex();
    check(p0.value("site_channel").toList() == QVariantList{ 1, 0, 3, 2 }
              && p0.value("site_shank").toList() == QVariantList{ 0, 0, 1, 1 }
              && p0.value("site_x_um").toList().value(2).toDouble() == 200.0
              && p0.value("n_shanks").toInt() == 2 && p0.value("shank_spacing_um").toDouble() == 200.0
              && p0.value("site_area_um2").toDouble() == 160.0,
          "every site of the probe is copied, resolved to channel, shank and position");
    check(content.value("model").toString() == "Two2" && content.value("notes").toString() == "kept as text"
              && content.value("sites").toMap().value("geometry").toList().size() == 4
              && content.value("channelMap").toMap().value("map").toList().value(1).toList()
                     == QVariantList{ 3, 2 }
              && p0.value("probe_sha256").toString() == sha,
          "the whole .probe file is copied (numbers as numbers, text as text) with its sha256");
    const QVariantMap p1c = v.value("probes").toList().value(1).toMap().value("content").toMap();
    check(!p1c.value("shanks").toMap().value("spacing_um").isValid(),
          "a YAML null is copied as a null");
    check(v.value("channels").toList() == QVariantList{ 3, 0, 5, 9 } && !v.value("geometry_ok").toBool()
              && std::isnan(v.value("x_um").toList().value(3).toDouble()),
          "toVariant: per-channel lists, NaN where unknown, geometry_ok false");

    const probesites::GroupSites none = probesites::load(dir + "/missing.yaml", { 0 });
    check(!none.allKnown() && none.channels.size() == 1 && !none.error.isEmpty(),
          "NEGATIVE CONTROL: a missing session YAML gives no site and an error");
    write(dir + "/bad.probe", "probeFile:\n  shanks: {count: 2}\n  sites:\n    geometry:\n    - [0, 1]\n    - [0, 2]\n");
    write(dir + "/b.yaml", "probes:\n- {probeId: 0, probeFile: bad.probe, channelOffset: 0}\n");
    const probesites::GroupSites bad = probesites::load(dir + "/b.yaml", { 0, 1 });
    check(!bad.channels[0].known && bad.error.contains("count_per_shank"),
          "NEGATIVE CONTROL: two shanks without count_per_shank are refused, not guessed");

    std::printf("\n%d/%d checks passed\n", nOk, nOk + nFail);
    return nFail ? 1 : 0;
}
