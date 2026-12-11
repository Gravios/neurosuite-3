/***************************************************************************
 * pipelinetheme.cpp
 *
 * See pipelinetheme.h
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "pipelinetheme.h"

#include <QRegularExpression>
#include <QWidget>

#include <klustersshared/theme.h>

// ── Theme ────────────────────────────────────────────────────────────────────
// The tab was designed dark: every colour in this file is the dark one.  Under
// the light theme (Settings > Theme, neurosuite::Theme) each is mapped to its
// light counterpart by one rule -- the lightness is mirrored, the hue kept --
// so the two looks cannot drift apart.  tc() maps a colour, themedSheet() the
// #rrggbb colours of a style sheet or of rich text; setSheet() also keeps the
// dark sheet on the widget, so the page can restyle itself when the theme
// changes while it is open.

namespace pipelinetheme {


bool pipelineDark()
{
    return neurosuite::isDark(neurosuite::currentTheme());
}

QColor tc(const QColor& dark)
{
    if (pipelineDark()) return dark;
    float h, sat, l, a;
    dark.getHslF(&h, &sat, &l, &a);
    float out = 1.0f - l;
    // backgrounds (very dark -> very light): a hint of the hue only
    if (out > 0.82f) { out = 0.90f + (out - 0.82f) * 0.5f; sat *= 0.55f; }
    // mid tones are text and lines on a light ground: darker, for contrast
    else if (out > 0.30f) out -= 0.10f;
    // light text on dark (-> dark text): not pure black
    else out = qMax(out, 0.12f);
    QColor c = QColor::fromHslF(h < 0 ? 0 : h, qBound(0.0f, sat, 1.0f), qBound(0.0f, out, 1.0f));
    c.setAlphaF(a);
    return c;
}

QString themedSheet(const QString& dark)
{
    if (pipelineDark()) return dark;
    static const QRegularExpression hex(QStringLiteral("#[0-9a-fA-F]{6}\\b"));
    QString out;
    out.reserve(dark.size());
    int last = 0;
    auto it = hex.globalMatch(dark);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += dark.mid(last, m.capturedStart() - last);
        out += tc(QColor(m.captured())).name();
        last = m.capturedEnd();
    }
    return out + dark.mid(last);
}

const char* const kDarkSheet = "pipelineDarkSheet";

void setSheet(QWidget* w, const QString& dark)
{
    w->setProperty(kDarkSheet, dark);
    w->setStyleSheet(themedSheet(dark));
}

}  // namespace pipelinetheme
