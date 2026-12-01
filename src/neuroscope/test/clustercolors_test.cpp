// NeuroScope's ClusterColors copy constructor copies the colours.
//
// Its body built a temporary ItemColors from the original and dropped it, so the base of the copy
// was default-constructed: an empty list (GCC -Wextra: "base class should be explicitly
// initialized in the copy constructor").
//   1. The copy holds the original's items, ids and colours (fails with the old code).
//   2. It is deep: changing the copy leaves the original.
//   3. NEGATIVE CONTROL: the original holds what was appended.
#include "clustercolors.h"

#include <cstdio>

static int fails = 0, ran = 0;
static void check(bool ok, const char* what)
{
    ++ran;
    std::printf("  %s %s\n", ok ? "[PASS]" : "[FAIL]", what);
    fails += !ok;
}

int main()
{
    ClusterColors a;
    a.append(3, QColor(Qt::red));
    a.append(7, QColor(Qt::green));
    check(a.numberOfItems() == 2 && a.color(3) == QColor(Qt::red), "NEGATIVE CONTROL: the original holds what was appended");

    ClusterColors b(a);
    check(b.numberOfItems() == 2 && b.color(3) == QColor(Qt::red) && b.color(7) == QColor(Qt::green),
          "the copy holds the original's ids and colours");
    b.setColor(3, QColor(Qt::blue));
    check(a.color(3) == QColor(Qt::red) && b.color(3) == QColor(Qt::blue), "the copy is deep");

    std::printf(fails ? "FAILED (%d of %d)\n" : "PASSED (%d checks)\n", fails ? fails : ran, ran);
    return fails ? 1 : 0;
}
