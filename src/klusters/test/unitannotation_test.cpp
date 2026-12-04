// unitannotation_test.cpp -- what a merge of units does to their curator's fields.
//
// Checked: unlabelled with unlabelled stays empty, and stays empty however many
// merges follow (before the fix every field became "--", then "----", ...); a value
// with empty, or with itself, is the value; a value already among the other's
// "--" parts is not added again; only a disagreement shows ("good--messy"), each
// value once, in order; whitespace-only parts are dropped; fields stay in column
// order.  QtCore only, own main, run via ctest.

#include "document/unitannotation.h"

#include <cstdio>

static int g_fail = 0, g_ran = 0;
static void check(bool ok, const char* what)
{
    ++g_ran;
    if (!ok) { std::printf("FAIL: %s\n", what); ++g_fail; }
}

int main()
{
    const UnitAnnotation empty;
    UnitAnnotation acc;
    for (int i = 0; i < 12; ++i) acc = acc.mergedWith(empty);
    check(acc.isEmpty(), "twelve merges of unlabelled units leave every field empty");

    UnitAnnotation good; good.quality = QStringLiteral("good"); good.structure = QStringLiteral("CA1");
    UnitAnnotation messy; messy.quality = QStringLiteral("messy");
    check(good.mergedWith(empty) == good && empty.mergedWith(good) == good, "a value with empty is the value");
    check(good.mergedWith(good) == good, "a value with itself is the value");
    const UnitAnnotation gm = good.mergedWith(messy);
    check(gm.quality == QStringLiteral("good--messy") && gm.structure == QStringLiteral("CA1"),
          "a disagreement shows, the other fields stay");
    check(gm.mergedWith(good).quality == QStringLiteral("good--messy")
          && gm.mergedWith(messy).mergedWith(empty).quality == QStringLiteral("good--messy"),
          "a value already among the parts is not added again");
    UnitAnnotation ws; ws.notes = QStringLiteral("  ");
    check(empty.mergedWith(ws).notes.isEmpty(), "whitespace-only is nothing");
    UnitAnnotation old; old.quality = QStringLiteral("----"); old.notes = QStringLiteral("good--");
    check(old.mergedWith(empty).quality.isEmpty() && old.mergedWith(empty).notes == QStringLiteral("good"),
          "the dashes an old merge left fall away at the next merge");
    UnitAnnotation r; r.regionId = QStringLiteral("UBERON:0003881");
    const QStringList f = good.mergedWith(r).fields();
    check(f.size() == UnitAnnotation::kFields && f.at(3) == QStringLiteral("good") && f.at(8) == r.regionId,
          "fields stay in column order");

    std::printf("%d/%d checks passed\n", g_ran - g_fail, g_ran);
    return g_fail ? 1 : 0;
}
