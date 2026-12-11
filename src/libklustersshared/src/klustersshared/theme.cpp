/***************************************************************************
 *  theme.cpp  -  see theme.h
 ***************************************************************************/

#include "theme.h"
#include "appsettings.h"

#include <QtGlobal>
#include <QApplication>
#include <QGuiApplication>
#include <QCoreApplication>
#include <QPalette>
#include <QColor>
#include <QSettings>
#include <QStyleFactory>

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QStyleHints>
#endif

namespace neurosuite {

namespace {

bool  g_captured = false;   // has the OS appearance been sampled yet?
bool  g_systemDark = false; // sampled OS appearance (fallback for Qt < 6.5)
Theme g_current = Theme::System;

double luminance(const QColor& c)
{
    return 0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue();
}

// Sample the OS appearance once, before any palette override, so System can be
// resolved even on Qt versions without a colour-scheme query.
void captureSystem()
{
    if (g_captured) return;
    g_captured = true;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (QGuiApplication::styleHints()) {
        g_systemDark =
            QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
        return;
    }
#endif
    if (qApp) {
        const QColor w =
            QGuiApplication::palette().color(QPalette::Active, QPalette::Window);
        g_systemDark = luminance(w) < 128.0;
    }
}

// A coherent light or dark palette with sensible text and disabled colours.
QPalette buildPalette(bool dark)
{
    QColor window, windowText, base, altBase, text, button, buttonText, brightText,
        highlight, highlightedText, tooltipBase, tooltipText, link, placeholder,
        disabledText, disabledHighlight, disabledHighlightedText;

    if (dark) {
        window                 = QColor( 53,  53,  53);
        windowText             = QColor(220, 220, 220);
        base                   = QColor( 35,  35,  35);
        altBase                = QColor( 46,  46,  46);
        text                   = QColor(220, 220, 220);
        button                 = QColor( 60,  60,  60);
        buttonText             = QColor(220, 220, 220);
        brightText             = QColor(255,  90,  90);
        highlight              = QColor( 42, 130, 218);
        highlightedText        = QColor(255, 255, 255);
        tooltipBase            = QColor( 46,  46,  46);
        tooltipText            = QColor(220, 220, 220);
        link                   = QColor( 86, 156, 214);
        placeholder            = QColor(150, 150, 150);
        disabledText           = QColor(120, 120, 120);
        disabledHighlight      = QColor( 70,  70,  70);
        disabledHighlightedText= QColor(150, 150, 150);
    } else {
        window                 = QColor(239, 239, 239);
        windowText             = QColor( 20,  20,  20);
        base                   = QColor(255, 255, 255);
        altBase                = QColor(247, 247, 247);
        text                   = QColor( 20,  20,  20);
        button                 = QColor(239, 239, 239);
        buttonText             = QColor( 20,  20,  20);
        brightText             = QColor(200,   0,   0);
        highlight              = QColor( 48, 140, 198);
        highlightedText        = QColor(255, 255, 255);
        tooltipBase            = QColor(255, 255, 225);
        tooltipText            = QColor( 20,  20,  20);
        link                   = QColor(  0, 102, 204);
        placeholder            = QColor(120, 120, 120);
        disabledText           = QColor(160, 160, 160);
        disabledHighlight      = QColor(205, 205, 205);
        disabledHighlightedText= QColor(255, 255, 255);
    }

    QPalette p;
    p.setColor(QPalette::Window,          window);
    p.setColor(QPalette::WindowText,      windowText);
    p.setColor(QPalette::Base,            base);
    p.setColor(QPalette::AlternateBase,   altBase);
    p.setColor(QPalette::ToolTipBase,     tooltipBase);
    p.setColor(QPalette::ToolTipText,     tooltipText);
    p.setColor(QPalette::Text,            text);
    p.setColor(QPalette::Button,          button);
    p.setColor(QPalette::ButtonText,      buttonText);
    p.setColor(QPalette::BrightText,      brightText);
    p.setColor(QPalette::Link,            link);
    p.setColor(QPalette::Highlight,       highlight);
    p.setColor(QPalette::HighlightedText, highlightedText);
    p.setColor(QPalette::PlaceholderText, placeholder);

    p.setColor(QPalette::Disabled, QPalette::WindowText,      disabledText);
    p.setColor(QPalette::Disabled, QPalette::Text,            disabledText);
    p.setColor(QPalette::Disabled, QPalette::ButtonText,      disabledText);
    p.setColor(QPalette::Disabled, QPalette::Highlight,       disabledHighlight);
    p.setColor(QPalette::Disabled, QPalette::HighlightedText, disabledHighlightedText);

    return p;
}

// ns3-cold: the colours of ndmanager's Pipeline tab (ndmanager/src/pipelinetheme.cpp
// names them: panel, field, bar, raised, line, line-strong, accent ...).
QPalette buildNs3ColdPalette()
{
    const QColor panel("#0d1117"), field("#0a0f18"), bar("#0f1826"), raised("#131e2d"),
        line("#1e2736"), lineStrong("#2a3650"), text("#cbd5e1"), textButton("#94a3b8"),
        caption("#4a6080"), heading("#4a5568"), accent("#4a9eff"), selection("#1e4a80"),
        bright("#e2e8f0"), danger("#ef4444");
    QPalette p;
    p.setColor(QPalette::Window,          panel);
    p.setColor(QPalette::WindowText,      text);
    p.setColor(QPalette::Base,            field);
    p.setColor(QPalette::AlternateBase,   bar);
    p.setColor(QPalette::ToolTipBase,     raised);
    p.setColor(QPalette::ToolTipText,     text);
    p.setColor(QPalette::Text,            text);
    p.setColor(QPalette::Button,          raised);
    p.setColor(QPalette::ButtonText,      textButton);
    p.setColor(QPalette::BrightText,      danger);
    p.setColor(QPalette::Link,            accent);
    p.setColor(QPalette::LinkVisited,     QColor("#7bc8ff"));
    p.setColor(QPalette::Highlight,       selection);
    p.setColor(QPalette::HighlightedText, bright);
    p.setColor(QPalette::PlaceholderText, caption);
    // Fusion's bevels and frames
    p.setColor(QPalette::Light,    lineStrong);
    p.setColor(QPalette::Midlight, line);
    p.setColor(QPalette::Mid,      QColor("#1a2433"));
    p.setColor(QPalette::Dark,     QColor("#080c12"));
    p.setColor(QPalette::Shadow,   QColor("#000000"));
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    p.setColor(QPalette::Accent,   accent);
#endif
    p.setColor(QPalette::Disabled, QPalette::WindowText,      heading);
    p.setColor(QPalette::Disabled, QPalette::Text,            heading);
    p.setColor(QPalette::Disabled, QPalette::ButtonText,      heading);
    p.setColor(QPalette::Disabled, QPalette::Highlight,       line);
    p.setColor(QPalette::Disabled, QPalette::HighlightedText, textButton);
    return p;
}

// What the palette alone cannot give: the Pipeline tab's thin borders (also
// round text boxes and lists, which the dark ground would otherwise hide), the
// rounded corners, the accent on focus.  Kept to widgets a style sheet does not
// take apart (no combo boxes or spin boxes: a border there drops their arrows).
const char* const kNs3ColdSheet =
    "QPushButton{background:#131e2d;color:#94a3b8;border:1px solid #2a3650;border-radius:3px;"
    "padding:3px 10px;}"
    "QPushButton:hover{background:#1a2740;color:#cbd5e1;}"
    "QPushButton:pressed,QPushButton:checked{background:#143060;border-color:#4a9eff;color:#e2e8f0;}"
    "QPushButton:default{background:#0d2240;border-color:#4a9eff;color:#7bc8ff;}"
    "QPushButton:focus{border-color:#4a9eff;}"
    "QPushButton:disabled{color:#4a5568;border-color:#1e2736;background:#0f1826;}"
    "QLineEdit{background:#0a0f18;color:#cbd5e1;border:1px solid #1e2736;border-radius:3px;"
    "padding:2px 4px;selection-background-color:#1e4a80;}"
    "QLineEdit:focus{border-color:#4a9eff;}"
    "QLineEdit:disabled{color:#4a5568;}"
    "QTextEdit,QPlainTextEdit,QListView,QTreeView,QTableView{border:1px solid #1e2736;border-radius:3px;}"
    "QTextEdit:focus,QPlainTextEdit:focus,QListView:focus,QTreeView:focus,QTableView:focus{border-color:#2a3650;}"
    "QToolTip{background:#131e2d;color:#cbd5e1;border:1px solid #2a3650;padding:3px;}"
    "QScrollBar:vertical{background:#0d1117;width:10px;margin:0;}"
    "QScrollBar:horizontal{background:#0d1117;height:10px;margin:0;}"
    "QScrollBar::handle:vertical{background:#2a3650;border-radius:4px;min-height:24px;margin:1px;}"
    "QScrollBar::handle:horizontal{background:#2a3650;border-radius:4px;min-width:24px;margin:1px;}"
    "QScrollBar::handle:hover{background:#4a6080;}"
    "QScrollBar::add-line,QScrollBar::sub-line{width:0;height:0;}"
    "QScrollBar::add-page,QScrollBar::sub-page{background:none;}";

} // namespace

QList<Theme> allThemes()
{
    return { Theme::System, Theme::Light, Theme::Dark, Theme::Ns3Cold };
}

bool systemIsDark()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (QGuiApplication::styleHints())
        return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#endif
    captureSystem();
    return g_systemDark;
}

bool isDark(Theme theme)
{
    switch (theme) {
        case Theme::Dark:  return true;
        case Theme::Ns3Cold: return true;
        case Theme::Light: return false;
        case Theme::System:
        default:           return systemIsDark();
    }
}

void applyTheme(Theme theme)
{
    if (!qApp) return;
    const bool dark = isDark(theme);
    // Fusion honours a custom QPalette uniformly across platforms, where the
    // native styles may ignore it (notably for dark mode).
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QApplication::setPalette(theme == Theme::Ns3Cold ? buildNs3ColdPalette() : buildPalette(dark));
    // the style sheet is the theme's alone: another theme takes it away again
    qApp->setStyleSheet(theme == Theme::Ns3Cold ? QString::fromLatin1(kNs3ColdSheet) : QString());
    g_current = theme;
}

Theme currentTheme()
{
    return g_current;
}

QString themeToString(Theme theme)
{
    switch (theme) {
        case Theme::Light: return QStringLiteral("light");
        case Theme::Dark:  return QStringLiteral("dark");
        case Theme::Ns3Cold: return QStringLiteral("ns3-cold");
        case Theme::System:
        default:           return QStringLiteral("system");
    }
}

Theme themeFromString(const QString& token)
{
    const QString t = token.trimmed().toLower();
    if (t == QLatin1String("light")) return Theme::Light;
    if (t == QLatin1String("dark"))  return Theme::Dark;
    if (t == QLatin1String("ns3-cold")) return Theme::Ns3Cold;
    return Theme::System;
}

QString themeDisplayName(Theme theme)
{
    switch (theme) {
        case Theme::Light: return QCoreApplication::translate("neurosuite::Theme", "Light");
        case Theme::Dark:  return QCoreApplication::translate("neurosuite::Theme", "Dark");
        case Theme::Ns3Cold: return QCoreApplication::translate("neurosuite::Theme", "ns3-cold");
        case Theme::System:
        default:           return QCoreApplication::translate("neurosuite::Theme", "Match system");
    }
}

Theme loadThemePreference()
{
    QSettings s(settingsOrganization(), QStringLiteral("appearance"));
    return themeFromString(
        s.value(QStringLiteral("theme"), QStringLiteral("system")).toString());
}

void saveThemePreference(Theme theme)
{
    QSettings s(settingsOrganization(), QStringLiteral("appearance"));
    s.setValue(QStringLiteral("theme"), themeToString(theme));
}

void initThemeFromSettings()
{
    if (!qApp) return;
    captureSystem();                 // sample the OS before overriding the palette
    applyTheme(loadThemePreference());

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    static bool connected = false;
    if (!connected) {
        connected = true;
        QObject::connect(QGuiApplication::styleHints(),
                         &QStyleHints::colorSchemeChanged, qApp,
                         [](Qt::ColorScheme) {
                             if (currentTheme() == Theme::System)
                                 applyTheme(Theme::System);
                         });
    }
#endif
}

} // namespace neurosuite
