// colors_test.cpp — ItemColors / ChannelColors copy semantics.
//
// Both containers own their entries through raw pointers.  A copy, by
// construction or by assignment, must be deep: the two objects never share an
// entry, so changing or destroying one leaves the other intact (the implicit
// operator= used to copy the pointers, and both destructors then freed them).
// ChannelColors' copy constructor also used to copy the FIRST channel N times.
// Run under AddressSanitizer to catch a double free directly.  Self-contained
// (own main), run via ctest.

#include "itemcolors.h"
#include "channelcolors.h"

#include <QColor>
#include <QMap>
#include <QSet>
#include <QString>

#include <cstdio>
#include <string>

static int g_fail = 0, g_ran = 0;
static void check(bool ok, const std::string& what) {
    ++g_ran;
    if (!ok) { std::printf("FAIL: %s\n", what.c_str()); ++g_fail; }
}

int main() {
    const QColor red(255, 0, 0), green(0, 255, 0), blue(0, 0, 255), grey(80, 80, 80);

    // ---- ItemColors ------------------------------------------------------
    {
        ItemColors a;
        a.append(2, QString("two"), red);
        a.append(5, QString("five"), green);
        a.setColorChanged(true);

        ItemColors b;
        b.append(9, blue);                  // replaced by the assignment
        b = a;
        check(b.numberOfItems() == 2 && b.color(2) == red && b.color(5) == green,
              "ItemColors assignment copies the items");
        check(b.itemLabelById(5) == QString("five"), "ItemColors assignment copies labels");
        check(b.isColorChanged(), "ItemColors assignment copies colorChanged");

        b.setColor(2, blue);
        check(a.color(2) == red, "ItemColors: changing the copy leaves the original");

        {
            ItemColors c;
            c = a;
        }                                   // c destroyed: a must be untouched
        check(a.numberOfItems() == 2 && a.color(5) == green,
              "ItemColors: destroying an assigned copy leaves the original");

        ItemColors& self = a;
        a = self;
        check(a.numberOfItems() == 2 && a.color(2) == red, "ItemColors self-assignment");

        ItemColors d(a);
        a.remove(2);
        check(d.numberOfItems() == 2 && d.color(2) == red, "ItemColors copy construction is deep");
    }

    // ---- ChannelColors ---------------------------------------------------
    {
        ChannelColors a;
        a.append(0, red, green, blue);
        a.append(1, green, blue, red);
        a.append(2, blue, red, grey);

        ChannelColors b(a);
        check(b.numberOfChannels() == 3, "ChannelColors copy keeps the count");
        check(b.channelId(0) == 0 && b.channelId(1) == 1 && b.channelId(2) == 2,
              "ChannelColors copy keeps every channel (not the first one repeated)");
        check(b.color(1) == green && b.groupColor(2) == red && b.spikeGroupColor(2) == grey,
              "ChannelColors copy keeps the colours");

        ChannelColors c;
        c.append(7, grey);
        c = a;
        check(c.numberOfChannels() == 3 && !c.contains(7) && c.color(2) == blue,
              "ChannelColors assignment replaces the contents");
        c.setColor(0, grey);
        check(a.color(0) == red, "ChannelColors: changing the copy leaves the original");
        {
            ChannelColors d;
            d = a;
        }
        check(a.numberOfChannels() == 3 && a.color(1) == green,
              "ChannelColors: destroying an assigned copy leaves the original");
        ChannelColors& self = a;
        a = self;
        check(a.numberOfChannels() == 3 && a.color(2) == blue, "ChannelColors self-assignment");
    }

    // ---- ItemColors: an entry that is not there ------------------------------
    // An item id the list does not hold, or an index past it, is no entry: the setters do
    // nothing and isColorChanged() is false (setColor / isColorChanged / setColorChanged by item
    // number dereferenced a null; by index they read past the list).  NEGATIVE CONTROL: the same
    // calls on an entry that is there act on it.
    {
        ItemColors a;
        a.append(4, red);
        a.setColor(99, green);
        a.setColorChanged(99, true);
        check(!a.isColorChanged(99) && !a.isColorChanged(5, ItemColors::BY_INDEX) && !a.isColorChanged(-1, ItemColors::BY_INDEX),
              "ItemColors: an id or index not there is not changed");
        a.setColor(3, green, ItemColors::BY_INDEX);
        a.setColorChanged(3, true, ItemColors::BY_INDEX);
        check(a.color(4) == red && !a.isColorChanged(4) && !a.isColorChanged(),
              "ItemColors: setting an id or index not there leaves the list as it was");
        check(a.color(99) == QColor(Qt::black) && a.color(7, ItemColors::BY_INDEX) == QColor(Qt::black),
              "ItemColors: the colour of an id or index not there is black");
        a.setColor(4, green);
        a.setColorChanged(4, true);
        check(a.color(4) == green && a.isColorChanged(4) && a.isColorChanged(0, ItemColors::BY_INDEX) && a.isColorChanged(),
              "NEGATIVE CONTROL: ItemColors: the same calls on an id that is there act on it");
    }

    // ---- ItemColors::renameItems / keepOnly: no id held twice -------------------------
    // A palette lists one item per colour entry, so an id held twice is a cluster drawn twice in
    // two colours.  It happened when a renumber renamed entries one by one in place and moved a
    // cluster onto the id of a stale entry (left by a cluster that was gone).  NEGATIVE CONTROL:
    // that in-place loop on the same list does hold the id twice.
    {
        auto count = [](ItemColors& c, int id) {
            int n = 0;
            for (int i = 0; i < static_cast<int>(c.numberOfItems()); ++i) n += c.itemId(i) == id;
            return n;
        };
        auto build = [&](ItemColors& c) {            // children 2, 3 and 7; 4 is gone but its entry stayed
            c.append(2, red); c.append(3, green); c.append(4, grey); c.append(7, blue);
        };
        const QMap<int,int> compact{{7, 4}};         // the renumber after an edit: 7 takes the free 4
        ItemColors old;
        build(old);
        for (auto it = compact.constBegin(); it != compact.constEnd(); ++it)
            old.changeItemId(old.itemIndex(it.key()), it.value());
        check(count(old, 4) == 2, "NEGATIVE CONTROL: renaming in place onto a stale entry holds the id twice");
        ItemColors a;
        build(a);
        check(a.renameItems(compact) == 1, "renameItems: one entry renamed");
        check(count(a, 4) == 1 && count(a, 7) == 0 && a.color(4) == blue && a.numberOfItems() == 3,
              "renameItems: the stale entry is replaced; the child keeps its colour under its new id");
        check(a.itemId(0) == 2 && a.itemId(1) == 3 && a.itemId(2) == 4, "renameItems: sorted by id");
        check(a.itemLabelById(4) == QString("4"), "renameItems: a label that was the old id follows it");
        ItemColors s;
        s.append(2, red); s.append(3, green);
        s.renameItems(QMap<int,int>{{2, 3}, {3, 2}});
        check(s.numberOfItems() == 2 && s.color(2) == green && s.color(3) == red, "renameItems: a swap");
        ItemColors ch;
        ch.append(3, red); ch.append(5, green); ch.append(6, blue);
        ch.renameItems(QMap<int,int>{{5, 3}, {6, 5}});    // 3 is gone; 5 -> 3 and 6 -> 5 in one step
        check(ch.numberOfItems() == 2 && ch.color(3) == green && ch.color(5) == blue, "renameItems: a chain");
        ItemColors d;
        d.append(2, red); d.append(2, green); d.append(5, blue); d.append(8, grey);
        d.setColorChanged(8, true);
        check(d.keepOnly(QSet<int>{2}, true) == 2 && d.numberOfItems() == 2 && d.color(2) == red && d.contains(8),
              "keepOnly: one entry per id, a gone item dropped, one whose colour was changed kept");
        check(d.keepOnly(QSet<int>{2}) == 1 && d.numberOfItems() == 1, "keepOnly without keepChanged drops it too");
    }

    std::printf("%d/%d checks passed\n", g_ran - g_fail, g_ran);
    return g_fail ? 1 : 0;
}
