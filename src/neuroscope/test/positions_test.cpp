// NeuroScope's position-file reader (PositionsProvider::loadData).
//
//   1. Three lines of two coordinates load as three rows of two (the first line was written down
//      column 1 instead of along row 1: its second coordinate was lost -- fails with the old code).
//   2. A file whose last line has no new line loads whole (the last value was dropped, and the
//      file refused).
//   3. A line with more values than the first is refused (they were written past the array).
//   4. A value longer than the reader's buffer is refused (it was written past a char[255]).
//   5. A file of one line and two coordinates loads (the first line was written past the array:
//      two rows of column 1 for a one-row array).
//   6. NEGATIVE CONTROL: one coordinate a line loads, as it did before (column 1 is row 1 then).
// With the old code the third case corrupts the heap (glibc aborts).
#include "positionsprovider.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>
#include <string>
#include <vector>

static int fails = 0, ran = 0;
static void check(bool ok, const std::string& what)
{
    ++ran;
    std::printf("  %s %s\n", ok ? "[PASS]" : "[FAIL]", what.c_str());
    fails += !ok;
}

struct Loaded { int status; std::vector<long> values; };

static Loaded load(const QString& path, const QByteArray& text)
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
    f.close();
    PositionsProvider p(path, 39.0625, 368, 240, 0, 0);
    Loaded out{p.loadData(), {}};
    if (out.status == PositionsProvider::OK) {
        QObject::connect(&p, &PositionsProvider::dataReady, [&](Array<dataType>& data, QObject*) {
            for (long r = 1; r <= data.nbOfRows(); ++r)
                for (long c = 1; c <= data.nbOfColumns(); ++c) out.values.push_back(static_cast<long>(data(r, c)));
        });
        p.retrieveAllData(nullptr);
    }
    return out;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid()) { std::printf("SKIPPED: no temporary directory\n"); return 0; }
    const QString pos = dir.filePath("s.pos");

    Loaded a = load(pos, "10 20\n30 40\n50 60\n");
    check(a.status == PositionsProvider::OK && a.values == std::vector<long>{10, 20, 30, 40, 50, 60},
          "three lines of two coordinates load as three rows of two");

    Loaded b = load(pos, "10 20\n30 40");
    check(b.status == PositionsProvider::OK && b.values == std::vector<long>{10, 20, 30, 40},
          "a last line without a new line loads whole");

    Loaded c = load(pos, "10 20\n30 40 50 60 70\n");
    check(c.status == PositionsProvider::INCORRECT_CONTENT, "a line with more values than the first is refused");

    Loaded d = load(pos, "10 20\n" + QByteArray(300, '1') + " 40\n");
    check(d.status == PositionsProvider::INCORRECT_CONTENT, "a value longer than the reader's buffer is refused");

    Loaded e = load(pos, "7 8\n");
    check(e.status == PositionsProvider::OK && e.values == std::vector<long>{7, 8},
          "one line of two coordinates loads");

    Loaded f = load(pos, "5\n6\n7\n");
    check(f.status == PositionsProvider::OK && f.values == std::vector<long>{5, 6, 7},
          "NEGATIVE CONTROL: one coordinate a line loads");

    std::printf(fails ? "FAILED (%d of %d)\n" : "PASSED (%d checks)\n", fails ? fails : ran, ran);
    return fails ? 1 : 0;
}
