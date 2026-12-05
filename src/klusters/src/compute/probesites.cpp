/***************************************************************************
 * probesites.cpp — see probesites.h.
 *
 * Copyright (C) 2026 neurosuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "probesites.h"

#include <klustersshared/parameteryamlreader_probes.h>
#include <yaml-cpp/yaml.h>

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QLatin1Char>
#include <QMap>
#include <QVector>

#include <exception>
#include <limits>

namespace probesites {

namespace {

QString str(const YAML::Node& n)
{
    try { return (n && n.IsScalar()) ? QString::fromStdString(n.as<std::string>()) : QString(); }
    catch (const std::exception&) { return QString(); }
}

bool num(const YAML::Node& n, double& v)
{
    try { if (n && n.IsScalar()) { v = n.as<double>(); return true; } }
    catch (const std::exception&) {}
    return false;
}

/// A YAML node as QVariant: maps, lists, and scalars as bool / integer / number / null / string.
QVariant toQVariant(const YAML::Node& n)
{
    if (!n || n.IsNull()) return QVariant();
    if (n.IsSequence()) {
        QVariantList l;
        for (const auto& e : n) l << toQVariant(e);
        return l;
    }
    if (n.IsMap()) {
        QVariantMap m;
        for (const auto& kv : n) m.insert(QString::fromStdString(kv.first.as<std::string>()), toQVariant(kv.second));
        return m;
    }
    const std::string t = n.Scalar();
    if (n.Tag() == "!" || n.Tag() == "tag:yaml.org,2002:str") return QString::fromStdString(t);   // quoted
    if (t == "true" || t == "True")   return true;
    if (t == "false" || t == "False") return false;
    if (t == "null" || t == "~")      return QVariant();
    bool ok = false;
    const QString q = QString::fromStdString(t);
    const qlonglong i = q.toLongLong(&ok);
    if (ok) return i;
    const double d = q.toDouble(&ok);
    if (ok) return d;
    return q;
}

/// One site of a .probe file: its channel relative to the probe's offset, shank and position.
struct Site { int rel = -1, shank = -1; double x = 0, y = 0; bool known = false; };

/// The sites of one .probe file, in file order.  Empty (with @p err) when unreadable.
QVector<Site> readSites(const QString& path, ProbeInfo& info, QString& err)
{
    QVector<Site> out;
    try {
        const YAML::Node pf = YAML::LoadFile(path.toStdString())["probeFile"];
        if (!pf || !pf.IsMap()) { err = QStringLiteral("%1: no probeFile").arg(path); return {}; }
        info.content = toQVariant(pf);
        info.vendor = str(pf["vendor"]);
        info.model  = str(pf["model"]);
        const YAML::Node shanks = pf["shanks"], sites = pf["sites"];
        double v = 0;
        int nShanks = 1;
        if (shanks && shanks.IsMap()) {
            if (num(shanks["count"], v)) nShanks = qMax(1, static_cast<int>(v));
            if (num(shanks["spacing_um"], v)) info.shankSpacingUm = v;
        }
        if (!sites || !sites.IsMap()) { err = QStringLiteral("%1: no sites").arg(path); return {}; }
        info.layout = str(sites["layout"]);
        info.plane  = str(sites["plane"]);
        if (num(sites["area_um2"], v)) info.siteAreaUm2 = v;
        const YAML::Node geom = sites["geometry"], cps = sites["count_per_shank"];
        const int nGeom = (geom && geom.IsSequence()) ? static_cast<int>(geom.size()) : 0;
        QList<int> counts;
        if (cps && cps.IsSequence()) {
            for (const auto& c : cps) counts.append(num(c, v) ? qMax(0, static_cast<int>(v)) : 0);
        } else if (cps && num(cps, v)) {
            for (int i = 0; i < nShanks; ++i) counts.append(qMax(0, static_cast<int>(v)));
        } else if (nShanks == 1) {
            counts.append(nGeom);
        } else {
            err = QStringLiteral("%1: %2 shanks and no count_per_shank").arg(path).arg(nShanks);
            return {};
        }
        info.nShanks = counts.size();
        int nSites = 0;
        for (int n : counts) nSites += n;

        QList<int> chans;                                       // channelMap.map, flat or per shank
        const YAML::Node cm = pf["channelMap"];
        const YAML::Node m  = (cm && cm.IsMap()) ? cm["map"] : YAML::Node();
        if (m && m.IsSequence() && m.size() > 0) {
            for (const auto& e : m) {
                if (e.IsSequence()) { for (const auto& k : e) chans.append(num(k, v) ? static_cast<int>(v) : -1); }
                else chans.append(num(e, v) ? static_cast<int>(v) : -1);
            }
            if (chans.size() != nSites || chans.contains(-1)) {
                err = QStringLiteral("%1: channelMap.map does not name one channel per site").arg(path);
                return {};
            }
        } else {
            for (int j = 0; j < nSites; ++j) chans.append(j);
        }

        int j = 0;
        for (int s = 0; s < counts.size(); ++s)
            for (int k = 0; k < counts[s]; ++k, ++j) {
                Site st; st.rel = chans[j]; st.shank = s;
                if (j < nGeom) {
                    const YAML::Node p = geom[static_cast<std::size_t>(j)];
                    st.known = p.IsSequence() && p.size() >= 2 && num(p[0], st.x) && num(p[1], st.y);
                }
                out.append(st);
            }
    } catch (const std::exception& e) {
        err = QStringLiteral("%1: %2").arg(path, QString::fromUtf8(e.what()));
        return {};
    }
    return out;
}

}  // namespace

bool GroupSites::allKnown() const
{
    if (channels.isEmpty()) return false;
    for (const auto& c : channels) if (!c.known) return false;
    return true;
}

GroupSites load(const QString& yamlPath, const QList<int>& groupChannels)
{
    GroupSites g;
    for (int c : groupChannels) { ChannelSite s; s.channel = c; g.channels.append(s); }
    QStringList errs;
    QList<ProbeEntry> probes;
    QString libPath;
    try {
        const YAML::Node root = YAML::LoadFile(yamlPath.toStdString());
        readProbesSection(root, probes, libPath);
    } catch (const std::exception& e) {
        g.error = QStringLiteral("cannot read %1: %2").arg(yamlPath, QString::fromUtf8(e.what()));
        return g;
    }
    if (probes.isEmpty()) { g.error = QStringLiteral("no probes section in %1").arg(yamlPath); return g; }

    const QString sessDir = QFileInfo(yamlPath).absolutePath();
    for (const ProbeEntry& pe : probes) {
        ProbeInfo info;
        info.id = pe.id; info.label = pe.label; info.file = pe.probeFile; info.channelOffset = pe.channelOffset;
        if (!pe.probeFile.isEmpty()) {
            const QString local = sessDir + QLatin1Char('/') + pe.probeFile;
            const QString lib   = libPath.isEmpty() ? QString() : libPath + QLatin1Char('/') + pe.probeFile;
            if (QFileInfo(local).isFile())                  info.path = local;
            else if (!lib.isEmpty() && QFileInfo(lib).isFile()) info.path = lib;
        }
        QVector<Site> sites;
        if (info.path.isEmpty()) {
            if (!pe.probeFile.isEmpty())
                errs << QStringLiteral("probe %1: %2 not found").arg(pe.id).arg(pe.probeFile);
        } else {
            QString err;
            sites = readSites(info.path, info, err);
            QFile f(info.path);
            if (f.open(QIODevice::ReadOnly))
                info.sha256 = QString::fromLatin1(
                    QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256).toHex());
            if (!err.isEmpty()) errs << err;
        }
        bool used = false;
        for (int j = 0; j < sites.size(); ++j) {
            const int ch = pe.channelOffset + sites[j].rel;
            info.siteChannel << ch; info.siteShank << sites[j].shank;
            info.siteX << (sites[j].known ? sites[j].x : std::numeric_limits<double>::quiet_NaN());
            info.siteY << (sites[j].known ? sites[j].y : std::numeric_limits<double>::quiet_NaN());
            for (ChannelSite& cs : g.channels) {
                if (cs.channel != ch || cs.probeId >= 0) continue;
                cs.probeId = pe.id; cs.shank = sites[j].shank; cs.site = j;
                cs.x = sites[j].x; cs.y = sites[j].y; cs.known = sites[j].known;
                used = true;
            }
        }
        if (used) g.probes.append(info);
    }
    int missing = 0;
    for (const auto& c : g.channels) if (!c.known) ++missing;
    if (missing) errs << QStringLiteral("%1 of %2 channels have no site position")
                             .arg(missing).arg(g.channels.size());
    g.error = errs.join(QStringLiteral("; "));
    return g;
}

QVariantMap toVariant(const GroupSites& g)
{
    QVariantList ch, pid, shank, site, xs, ys;
    for (const auto& c : g.channels) {
        ch << c.channel; pid << c.probeId; shank << c.shank; site << c.site;
        xs << (c.known ? QVariant(c.x) : QVariant(std::numeric_limits<double>::quiet_NaN()));
        ys << (c.known ? QVariant(c.y) : QVariant(std::numeric_limits<double>::quiet_NaN()));
    }
    QVariantList probes;
    for (const auto& p : g.probes) {
        QVariantMap m{
            { QStringLiteral("probe_id"), p.id },
            { QStringLiteral("label"), p.label },
            { QStringLiteral("probe_file"), p.file },
            { QStringLiteral("probe_path"), p.path },
            { QStringLiteral("probe_sha256"), p.sha256 },
            { QStringLiteral("vendor"), p.vendor },
            { QStringLiteral("model"), p.model },
            { QStringLiteral("layout"), p.layout },
            { QStringLiteral("plane"), p.plane.isEmpty() ? QStringLiteral("probe") : p.plane },
            { QStringLiteral("channel_offset"), p.channelOffset },
            { QStringLiteral("n_shanks"), p.nShanks },
        };
        if (p.shankSpacingUm >= 0) m.insert(QStringLiteral("shank_spacing_um"), p.shankSpacingUm);
        if (p.siteAreaUm2 >= 0)    m.insert(QStringLiteral("site_area_um2"), p.siteAreaUm2);
        QVariantList sc, ss, sx, sy;
        for (int c : p.siteChannel) sc << c;
        for (int c : p.siteShank)   ss << c;
        for (double v : p.siteX)    sx << v;
        for (double v : p.siteY)    sy << v;
        m.insert(QStringLiteral("site_channel"), sc);
        m.insert(QStringLiteral("site_shank"), ss);
        m.insert(QStringLiteral("site_x_um"), sx);
        m.insert(QStringLiteral("site_y_um"), sy);
        m.insert(QStringLiteral("content"), p.content);
        probes << m;
    }
    QVariantMap out{
        { QStringLiteral("channels"), ch },
        { QStringLiteral("probe_id"), pid },
        { QStringLiteral("shank"), shank },
        { QStringLiteral("site"), site },
        { QStringLiteral("x_um"), xs },
        { QStringLiteral("y_um"), ys },
        { QStringLiteral("probes"), probes },
        { QStringLiteral("geometry_ok"), g.allKnown() },
    };
    if (!g.error.isEmpty()) out.insert(QStringLiteral("geometry_error"), g.error);
    return out;
}

}  // namespace probesites
