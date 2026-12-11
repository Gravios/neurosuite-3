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

const QVector<PaletteColour>& paletteColours()
{
    // The dark design's colours that the style sheets use more than once, by
    // role.  Colours used in one place only are still written out there
    // (#rrggbb); they join this table when the look is next gone over.
    static const QVector<PaletteColour> s_colours = {
        { "accent", "#4a9eff", "what can be acted on, and the focus: borders, links, the primary button" },
        { "accent-light", "#7bc8ff", "text on an accent background, a focused section header" },
        { "accent-bg", "#0d2240", "the primary button" },
        { "accent-bg-hover", "#143060", "... under the pointer" },
        { "panel", "#0d1117", "the background of the toolbar, the palette and the inspector" },
        { "field", "#0a0f18", "the background of a field one types in" },
        { "bar", "#0f1826", "the stage line and the console title" },
        { "raised", "#131e2d", "a quiet button (Fit, Top-down, Snap)" },
        { "line", "#1e2736", "thin separating lines and field borders" },
        { "line-strong", "#2a3650", "borders of buttons and boxes, the scroll handle" },
        { "text-field", "#8fa8c8", "what is typed in a field" },
        { "text-caption", "#4a6080", "small captions: parameter names, hints" },
        { "text-muted", "#6b7280", "secondary text" },
        { "text-button", "#8899aa", "text on a quiet button" },
        { "text-heading", "#4a5568", "the headings INSPECTOR and Script Palette" },
        { "text-section", "#6b7c93", "a section header of the inspector" },
        { "text-note", "#94a3b8", "notes" },
        { "ok", "#2dd4bf", "done, saved" },
        { "danger", "#ef4444", "Clear, Stop" },
        { "danger-light", "#fca5a5", "text on a danger background" },
        { "warn", "#fbbf24", "a notice" },
    };
    return s_colours;
}

QString withColours(const QString& sheet)
{
    if (!sheet.contains(QLatin1Char('@'))) return sheet;
    static const QRegularExpression name(QStringLiteral("@([a-z]+(?:-[a-z]+)*)"));
    QString out;
    out.reserve(sheet.size());
    int last = 0;
    auto it = name.globalMatch(sheet);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const char* hex = nullptr;
        for (const PaletteColour& c : paletteColours())
            if (m.captured(1) == QLatin1String(c.name)) hex = c.dark;
        out += sheet.mid(last, m.capturedStart() - last);
        out += hex ? QString::fromLatin1(hex) : m.captured(0);     // not a colour's name: left as it is
        last = m.capturedEnd();
    }
    return out + sheet.mid(last);
}

void setSheet(QWidget* w, const QString& sheet)
{
    const QString dark = withColours(sheet);
    w->setProperty(kDarkSheet, dark);
    w->setStyleSheet(themedSheet(dark));
}

}  // namespace pipelinetheme
