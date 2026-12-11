/***************************************************************************
 *   Copyright (C) 2004 by Lynn Hazan                                      *
 *   lynn.hazan@myrealbox.com                                              *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.             *
 ***************************************************************************/


#include "config-ndmanager.h"
// include files for QT
#include <QDir>
#include <QFileInfo>

#include <QString>

#include <QApplication>
#include <QTextStream>
#include <QLocale>
#include <QDebug>
//Application specific include files
#include "ndmanager.h"
#include "pipelinedesignerpage.h"
#include <QImage>

#include <klustersshared/appicon.h>
#include <klustersshared/appsettings.h>
#include <klustersshared/theme.h>

QString version;

// Resolve a session directory to its parameter file.  A session directory holds
// its parameter file under the directory's own name (<dir>/<dir>.yaml), so build
// that name directly rather than globbing *.yaml: session directories routinely
// hold unrelated YAML (KlustaKwik priors, tuning files) and opening one of those
// as a parameter file fails with a parse error instead of doing nothing.
// Returns an empty string when the file is not there.
static QString sessionParameterFile(const QDir& dir)
{
    const QString stem = dir.dirName();
    const QStringList exts = { QStringLiteral(".yaml"), QStringLiteral(".yml") };
    for (const QString& ext : exts) {
        const QString candidate = dir.absoluteFilePath(stem + ext);
        if (QFileInfo::exists(candidate)) return candidate;
    }
    return QString();
}

int main(int argc, char **argv)
{
    // Settings in ~/.config/neurosuite-3/ndmanager.conf, session templates in
    // ~/.local/share/neurosuite-3/ndmanager/templates (moved from sourceforge/
    // on the first start; klustersshared/appsettings.h).
    neurosuite::initApplicationIdentity(QStringLiteral("ndmanager"));

    QApplication app(argc, argv);

    // Apply the suite-wide light/dark/system theme preference.
    neurosuite::initThemeFromSettings();

    // Window / taskbar / Dock icon, and the desktop file Wayland matches it by.
    neurosuite::installApplicationIcon(QStringLiteral("ndmanager"));

    // Pin the C locale for all numeric input and formatting.  ndmanager's
    // parameter pages (acquisition system, LFP, clusters, video, probe, ...)
    // edit sampling rates, gains, voltage ranges and offsets through
    // QIntValidator / QDoubleValidator line edits and spin boxes, which
    // otherwise inherit QLocale::system(); under a locale whose decimal
    // separator is not '.' (German uses ','), typing '.' in a double field is
    // rejected and '.' is read as a thousands separator in integer fields, so
    // the user cannot type the values the '.'-decimal, ungrouped Neurosuite
    // parameter files require.  Set after the QApplication is constructed so
    // platform locale initialisation does not overwrite it, and before any
    // page widget is created.  Mirrors the same pin in klusters and neuroscope.
    QLocale::setDefault(QLocale::c());

    QStringList args = QApplication::arguments();
    QStringList argsList;
    // --new: start with a new Untitled document (File > New in a window that
    // already holds a session starts another instance with it), instead of
    // opening <cwd>/<dir>.yaml.
    bool newDocument = false;
    // --model FILE: start a new document from FILE (File > Use Template); FILE
    // itself is never written.
    QString modelFile;
    for (int i = 1, n = args.size(); i < n; ++i) {
        const QString arg = args.at(i);
        if (arg == "-h" || arg == "--help" || arg == "-help") {
            qWarning() << "Usage: " << qPrintable(args.at(0))
                       << " [--new | --model file | file]"
                       << "\n\n"
                       << "Arguments:\n"
                       << "  file                    parameter file or session directory to open\n"
                       << "  --new                   start with a new, untitled parameter file\n"
                       << "  --model file            start a new parameter file from the template file\n"
                       << "  --pipeline-check in out [png]  read the pipeline file in, draw it (to png),\n"
                       << "                          write it to out\n"
                       << "                          and print each node's parameters\n"
                       << "                          (no window; the load warnings on stderr;\n"
                       << "                          exit 2 when ndm_pipeline.py check refuses out)\n"
                       << "  --pipeline-status file [png]  where the run of the pipeline file is, as the\n"
                       << "                          Pipeline tab shows it: the stage line and each node's\n"
                       << "                          marks (no window; the drawing to png)\n"
                       << "  -h, --help              print this help\n";
            return 1;
        }
        if (arg == QLatin1String("--new")) {
            newDocument = true;
            continue;
        }
        if (arg == QLatin1String("--pipeline-status")) {
            // Headless check of the Pipeline tab's run display: load the
            // file, ask `ndm status`, print the stage line and the marks the
            // nodes get, draw them (to png).  Exit 1 when the load fails, 3
            // when no run state could be had (ndm_pipeline.py not on PATH).
            if (i + 1 >= n) {
                qWarning() << "ndmanager: --pipeline-status needs a pipeline file";
                return 1;
            }
            PipelineDesignerPage page;
            QString message;
            if (!page.loadPipelineFile(args.at(i + 1), &message)) {
                qWarning().noquote() << "ndmanager: " + message;
                return 1;
            }
            page.refreshRunStatus(true);
            if (page.runStageText().isEmpty()) return 3;
            QTextStream out(stdout);
            out << "Stage: " << page.runStageText() << "\n";
            for (const QString& mark : page.runMarks()) out << mark << "\n";
            if (i + 2 < n && args.at(i + 2).endsWith(QLatin1String(".png"), Qt::CaseInsensitive))
                page.renderCanvas(QSize(1600, 900)).save(args.at(i + 2));
            return 0;
        }
        if (arg == QLatin1String("--pipeline-check")) {
            // Headless check of the Pipeline tab's file handling: load,
            // draw (rows, loop frames), save.  Exit 1 when the load fails.
            if (i + 2 >= n) {
                qWarning() << "ndmanager: --pipeline-check needs an input and an output file";
                return 1;
            }
            PipelineDesignerPage page;
            QString message;
            if (!page.loadPipelineFile(args.at(i + 1), &message)) {
                qWarning().noquote() << "ndmanager: " + message;
                return 1;
            }
            if (!message.isEmpty()) qWarning().noquote() << message;
            const QImage img = page.renderCanvas(QSize(1600, 900));
            if (img.isNull()) return 1;
            // the parameters each node offers, one line per node, on stdout
            {
                QTextStream params(stdout);
                for (const QString& line : page.nodeParameterLines()) params << line << "\n";
            }
            // an optional third file: the drawing, as PNG
            if (i + 3 < n && args.at(i + 3).endsWith(QLatin1String(".png"), Qt::CaseInsensitive))
                img.save(args.at(i + 3));
            if (!page.savePipelineFile(args.at(i + 2), &message)) {
                qWarning().noquote() << "ndmanager: " + message;
                return 1;
            }
            // what ndm_start would refuse in the saved file (ndm_pipeline.py check,
            // when it is on PATH), as the Pipeline tab's notice shows it on a save
            const QStringList problems = page.checkSavedFile(args.at(i + 2));
            for (const QString& p : problems)
                qWarning().noquote() << "ndmanager: ndm_start would refuse it: " + p;
            return problems.isEmpty() ? 0 : 2;
        }
        if (arg == QLatin1String("--model")) {
            if (i + 1 >= n) {
                qWarning() << "ndmanager: --model needs a file name";
                return 1;
            }
            modelFile = args.at(++i);
            continue;
        }
        argsList.push_back(arg);
    }


    ndManager* manager = new ndManager();
    manager->show();
    if (!modelFile.isEmpty()) {
        if (newDocument || !argsList.isEmpty())
            qWarning() << "ndmanager: --model given, ignoring the other arguments";
        manager->openModelFile(QFileInfo(modelFile).absoluteFilePath());
    } else if (newDocument) {
        if (!argsList.isEmpty())
            qWarning() << "ndmanager: --new given, ignoring" << argsList;
        manager->newDocumentFile();
    } else if(argsList.count()){
        QString file = argsList.at(0);
        QFileInfo fInfo(file);
        if (file.startsWith(QLatin1String("-")) ) {
            qWarning() << "it's not a filename :"<<file;
        } else {
            QString url = fInfo.isRelative()
                        ? QDir::currentPath() + QDir::separator() + file
                        : file;
            // Accept a session directory as well as a parameter file: resolve it
            // to <dir>/<dir>.yaml, the same rule used when no argument is given.
            if (QFileInfo(url).isDir()) {
                const QString resolved = sessionParameterFile(QDir(url));
                if (resolved.isEmpty()) {
                    qWarning() << "ndmanager:" << url
                               << "is a directory with no"
                               << (QDir(url).dirName() + QLatin1String(".yaml"))
                               << "- opening empty.";
                }
                url = resolved;   // empty => open empty, as with no argument
            }
            if (!url.isEmpty())
                manager->openDocumentFile(url);
        }
    } else {
        // No argument given: open the parameter file belonging to the current
        // directory, i.e. exactly <dir>/<dir>.yaml (or .yml).  Any other YAML in
        // the directory is not a parameter file and is never opened.
        const QString url = sessionParameterFile(QDir::current());
        if (!url.isEmpty()) {
            qInfo() << "ndmanager: no argument given, opening" << url;
            manager->openDocumentFile(url);
        } else {
            const QString expected = QDir::current().dirName() + QLatin1String(".yaml");
            qWarning() << "ndmanager: no argument given and no" << expected
                       << "in" << QDir::currentPath() << "- opening empty.";
            qWarning().noquote() << "  a session directory holds its parameter file as <dir>/<dir>.yaml;";
            qWarning().noquote() << "  pass a path explicitly to open anything else.";
        }
    }

    const int ret = app.exec();
    delete manager;
    return ret;
}
