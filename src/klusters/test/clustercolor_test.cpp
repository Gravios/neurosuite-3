// The colour Klusters gives a cluster id (clustercolor.h), against the formulas it replaces.
//
// The rule was spelt out at each place a cluster is made, in three spellings:
//   double: setHsv(static_cast<int>(fmod(static_cast<double>(id) * 7, 36)) * 10, 200, 255)
//   float:  setHsv(static_cast<int>(fmod(static_cast<float>(id) * 7, 36)) * 10, 200, 255)
//   int:    setHsv(static_cast<int>((id * 7) % 36) * 10, 200, 255)
// and cluster 1 grey, setHsv(0, 0, 220), where a clustering is opened.  For every id from 0 to
// 200000 (beyond any clustering's ids) the helpers give the same colour as each spelling.
// NEGATIVE CONTROL: two consecutive ids differ.
#include "clustercolor.h"

#include <cstdio>

int main()
{
    int fails = 0;
    for (int id = 0; id <= 200000; ++id) {
        QColor d, f, i;
        d.setHsv(static_cast<int>(std::fmod(static_cast<double>(id) * 7, 36)) * 10, 200, 255);
        f.setHsv(static_cast<int>(std::fmod(static_cast<float>(id) * 7, 36)) * 10, 200, 255);
        i.setHsv(static_cast<int>((id * 7) % 36) * 10, 200, 255);
        const QColor h = clusterHueColor(id);
        if (h != d || h != f || h != i) { if (fails++ < 5) std::printf("FAIL: id %d\n", id); }
        QColor open;
        if (id == 1) open.setHsv(0, 0, 220); else open = d;
        if (defaultClusterColor(id) != open) { if (fails++ < 5) std::printf("FAIL: opened id %d\n", id); }
    }
    if (clusterHueColor(5) == clusterHueColor(6)) { ++fails; std::printf("FAIL: NEGATIVE CONTROL: ids 5 and 6 have one colour\n"); }
    if (noiseClusterColor() != QColor::fromHsv(0, 0, 220)) { ++fails; std::printf("FAIL: the noise grey\n"); }
    std::printf(fails ? "FAILED (%d)\n" : "PASSED: 200001 ids, three spellings\n", fails);
    return fails ? 1 : 0;
}
