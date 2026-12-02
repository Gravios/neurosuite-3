/***************************************************************************
                          main.cpp  -  description
                             -------------------
    begin                : Mon Sep  8 12:06:21 EDT 2003
    copyright            : (C) 2003 by Lynn Hazan
    email                : lynn.hazan@myrealbox.com
 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QApplication>
#include <QCommandLineParser>
#include <QLocale>

#include <cstdio>

#include "cluargument.h"
#include "klusters.h"
#include "threadhandoff.h"

#ifdef Q_OS_UNIX
#include <sys/resource.h>   // RLIMIT_NOFILE headroom for over-clustered sessions
#endif

#include <klustersshared/appicon.h>
#include <klustersshared/appsettings.h>
#include <klustersshared/theme.h>
#include "config-klusters.h"

int nbUndo;

int main(int argc, char* argv[])
{
#ifdef Q_OS_UNIX
    // Raise the soft file-descriptor limit to the hard limit before any Qt or
    // GLib machinery starts.  Every thread's event dispatcher costs a GWakeup
    // pipe (two descriptors), and a heavily over-clustered session (10k+
    // children) drives enough per-cluster machinery that the default soft limit
    // of 1024 is exhausted mid-load -- GLib then hard-aborts ("Creating pipes
    // for GWakeup: Too many open files") instead of failing an open.  The
    // hard limit on a systemd desktop is 2^19 or more, so this is free
    // headroom; raising soft to hard is the standard move for
    // many-descriptor applications.
    struct rlimit nofile;
    if (getrlimit(RLIMIT_NOFILE, &nofile) == 0
            && (nofile.rlim_max == RLIM_INFINITY
                || nofile.rlim_cur < nofile.rlim_max)) {
        nofile.rlim_cur = nofile.rlim_max;
        setrlimit(RLIMIT_NOFILE, &nofile);
    }
#endif
    // Settings in ~/.config/neurosuite-3/klusters.conf (moved there from
    // ~/.config/sourceforge/ on the first start; klustersshared/appsettings.h).
    neurosuite::initApplicationIdentity(QStringLiteral("klusters"));
    QApplication::setApplicationVersion(KLUSTERS_VERSION);

    QApplication app(argc, argv);
    threadhandoff::watchEventDelivery(&app);   // a ThreadSanitizer build only (threadhandoff.h)

    // Apply the suite-wide light/dark/system theme preference.
    neurosuite::initThemeFromSettings();

    // Window / taskbar / Dock icon, and the desktop file Wayland matches it by.
    neurosuite::installApplicationIcon(QStringLiteral("klusters"));

    // Pin the C locale for all numeric input and formatting.  Without this the
    // spin boxes and the QIntValidator / QDoubleValidator input fields inherit
    // QLocale::system(); in locales whose decimal separator is not '.' (German,
    // for instance, uses ',') typing '.' in a double field is rejected, and '.'
    // is interpreted as a thousands separator in integer fields — so the user
    // "cannot type certain numbers".  The C locale (decimal '.', no group
    // separator) makes numeric entry consistent across every field and matches
    // the '.'-decimal / ungrouped Neurosuite data files.  Set after the
    // QApplication is constructed (so it isn't overwritten by platform locale
    // initialisation) and before the main window — and therefore every widget —
    // is created, so the new default is inherited everywhere.
    QLocale::setDefault(QLocale::c());

    QCommandLineParser parser;
    parser.setApplicationDescription("Klusters - cluster cutting application");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument("file", "File to open: its name, or in the session directory the spike "
                                 "group's number, then the stage and the method of its .clu when "
                                 "there are several (klusters 8 fc_session stderiv_C5).",
                                 "[file | group [stage [method]]]");
    parser.process(app);

    // The file to open, before any window: a group number names the group's .clu
    // here (cluargument.h); when it names none, or more than one, the answer goes
    // to the terminal and nothing starts.  A file called by a number is a file.
    QString fileToOpen;
    const QStringList positional = parser.positionalArguments();
    if (!positional.isEmpty()) {
        const QString first = positional.at(0);
        if (cluargument::isGroupNumber(first.toStdString()) && !QFileInfo::exists(first)) {
            std::vector<std::string> words;
            for (int i = 1; i < positional.size(); ++i)
                words.push_back(QFile::encodeName(positional.at(i)).toStdString());
            const cluargument::Resolution found = cluargument::resolve(
                QFile::encodeName(QDir::currentPath()).toStdString(), first.toInt(), words);
            if (found.path.empty()) {
                std::fputs(found.error.c_str(), stderr);
                return 2;
            }
            fileToOpen = QFile::decodeName(found.path.c_str());
        } else {
            fileToOpen = QFileInfo(first).isRelative()
                ? QDir::currentPath() + QDir::separator() + first : first;
        }
    }

    KlustersApp* Klusters = new KlustersApp();
    Klusters->show();

    // Headless self-test: NS3_KLUSTERS_SELFTEST=<spec.json> opens the spec's .clu,
    // drives the steps and quits with the report written (klusters_selftest.cpp).
    const QString selfTest = qEnvironmentVariable("NS3_KLUSTERS_SELFTEST");
    if (!selfTest.isEmpty()) {
        Klusters->startSelfTest(selfTest);
        const int rc = app.exec();
        delete Klusters;
        return rc;
    }

    if (!fileToOpen.isEmpty()) Klusters->openDocumentFile(fileToOpen);

    int ret = app.exec();
    delete Klusters;
    return ret;
}
