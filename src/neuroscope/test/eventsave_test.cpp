// NeuroScope's event-file save (EventsProvider::saveTo).
//
// The .evt was written through QFile(path): truncated first, so a failed write lost the events,
// and the result was isOpen(), so the failure was reported as a success and `modified` cleared.
//   1. A modified provider saves; the file reads back with the added event; it is unmodified.
//   2. The file is replaced, not rewritten: another hard link of it keeps the old events
//      (fails with the old code, which wrote in place).
//   3. A save that cannot be made (the name taken by a directory) returns false and the provider
//      stays modified -- NEGATIVE CONTROL for 1: the same provider then saves to a real file.
#include "eventsprovider.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

static int fails = 0, ran = 0;
static void check(bool ok, const char* what)
{
    ++ran;
    std::printf("  %s %s\n", ok ? "[PASS]" : "[FAIL]", what);
    fails += !ok;
}

static QByteArray slurp(const QString& p)
{
    QFile f(p);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid()) { std::printf("SKIPPED: no temporary directory\n"); return 0; }
    const QString evt = dir.filePath("s.abc.evt"), twin = dir.filePath("twin.abc.evt");
    {
        QFile f(evt);
        if (!f.open(QIODevice::WriteOnly)) { std::printf("cannot write %s\n", qPrintable(evt)); return 1; }
        f.write("100.5\tstart\n2000.25\tstop\n");
    }
    const QByteArray before = slurp(evt);
    std::error_code ec;
    std::filesystem::create_hard_link(evt.toStdString(), twin.toStdString(), ec);
    const bool linked = !ec;

    EventsProvider p(evt, 20000.0, 0);
    check(p.loadData() == EventsProvider::OK && p.getNbEvents() == 2, "the .evt loads");
    p.addEvent("start", 500.0);
    check(p.isModified() && p.getNbEvents() == 3, "an event added: modified");

    // 3. first: the name taken by a directory
    const QString blocked = dir.filePath("blocked.evt");
    QDir().mkpath(blocked);
    check(!p.saveTo(blocked), "a save that cannot be made returns false");
    check(p.isModified(), "... and the provider stays modified");

    // 1.
    check(p.saveTo(evt), "NEGATIVE CONTROL: the same provider saves to the event file");
    check(!p.isModified(), "... and is no longer modified");
    const QByteArray after = slurp(evt);
    check(after.count('\n') == 3 && after.contains("500\tstart"), "the file holds the three events");

    // 2.
    if (linked) check(slurp(twin) == before, "another hard link of the old file keeps the old events");
    else std::printf("  skip: no hard link here\n");

    std::printf(fails ? "FAILED (%d of %d)\n" : "PASSED (%d checks)\n", fails ? fails : ran, ran);
    return fails ? 1 : 0;
}
