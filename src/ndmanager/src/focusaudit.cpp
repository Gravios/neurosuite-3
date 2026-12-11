/*
 * focusaudit.cpp — ndmanager --focus-audit (see focusaudit.h)
 *
 * copyright (C) 2026 neurosuite-3 contributors  GPL-3.0-or-later
 */
#include "focusaudit.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QLabel>
#include <QPair>
#include <QLineEdit>
#include <QMap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTextEdit>
#include <QTextStream>

#include <algorithm>

namespace {

QString describe(const QWidget* w)
{
    QString text;
    if (const auto* b = qobject_cast<const QAbstractButton*>(w)) text = b->text();
    else if (const auto* l = qobject_cast<const QLabel*>(w)) text = l->text();
    text = text.simplified();
    if (text.size() > 28) text = text.left(27) + QChar(0x2026);
    return QStringLiteral("%1 %2%3").arg(QString::fromLatin1(w->metaObject()->className()),
                                         w->objectName().isEmpty() ? QStringLiteral("(unnamed)") : w->objectName(),
                                         text.isEmpty() ? QString() : QStringLiteral(" \"%1\"").arg(text));
}

// A widget that is part of another one's inside (a spin box's line edit, a
// combo box's list, a scroll bar): not a stop of its own.
bool isInner(const QWidget* w)
{
    if (w->focusProxy()) return true;
    for (const QWidget* p = w->parentWidget(); p; p = p->parentWidget()) {
        if (qobject_cast<const QAbstractSpinBox*>(p) || qobject_cast<const QComboBox*>(p)) return true;
        if (qobject_cast<const QAbstractItemView*>(p)) return true;      // editors, headers, viewport
        if (qobject_cast<const QAbstractScrollArea*>(p) && w == static_cast<const QAbstractScrollArea*>(p)->viewport())
            return true;
    }
    return false;
}

QChar mnemonic(const QString& text)
{
    for (int i = 0; i + 1 < text.size(); ++i) {
        if (text[i] != QLatin1Char('&')) continue;
        if (text[i + 1] == QLatin1Char('&')) { ++i; continue; }
        return text[i + 1].toLower();
    }
    return QChar();
}

int auditContainer(QWidget* page, const QString& title, QTextStream& out, QWidget* entry = nullptr)
{
    int problems = 0;
    out << "== " << title << " (" << page->metaObject()->className() << ")\n";

    // The Tab order inside the page: the focus chain, kept to the widgets
    // of the page that Tab stops at.
    QList<QWidget*> stops;
    QWidget* w = page;
    do {
        w = w->nextInFocusChain();
        if (qEnvironmentVariableIsSet("NDM_FOCUS_DEBUG") && w)
            out << "      chain " << describe(w) << (page->isAncestorOf(w) ? "" : "  (outside)") << " policy " << int(w->focusPolicy()) << "\n";
        if (w != page && page->isAncestorOf(w) && w->isVisibleTo(page) && w->isEnabled()
            && (w->focusPolicy() & Qt::TabFocus) && !isInner(w))
            stops.append(w);
    } while (w && w != page);

    // What Tab really does: put the focus on the stop Tab enters at and press
    // Tab until the focus leaves the page or comes round again.  A widget may
    // keep the focus for several presses (a table goes through its cells); one
    // that never lets go is a trap.
    auto stopOf = [&](QWidget* f) -> QWidget* {
        for (QWidget* p = f; p; p = p->parentWidget())
            if (stops.contains(p)) return p;
        return f;
    };
    auto press = [](bool forward) {
        QWidget* f = QApplication::focusWidget();
        if (!f) return;
        QKeyEvent down(QEvent::KeyPress, forward ? Qt::Key_Tab : Qt::Key_Backtab,
                       forward ? Qt::NoModifier : Qt::ShiftModifier, forward ? QStringLiteral("\t") : QString());
        QApplication::sendEvent(f, &down);
        QApplication::processEvents();
    };
    QWidget* trap = nullptr;
    QWidget* leftTo = nullptr;
    QWidget* loopAt = nullptr;
    // from the focused stop @p from: (stop, presses spent in it) until out or round
    auto walk = [&](QWidget* from, bool forward) {
        QList<QPair<QWidget*, int>> seen;
        seen.append({ from, 0 });
        for (int n = 0; n < 20000; ++n) {
            press(forward);
            QWidget* now = QApplication::focusWidget() ? stopOf(QApplication::focusWidget()) : nullptr;
            if (qEnvironmentVariableIsSet("NDM_FOCUS_DEBUG") && QApplication::focusWidget())
                out << "      . " << describe(QApplication::focusWidget()) << "\n";
            if (!now || !page->isAncestorOf(now)) { if (forward) leftTo = now; break; }   // out of the page
            if (now == seen.last().first) {
                int allowed = 2;
                if (const auto* view = qobject_cast<const QAbstractItemView*>(now))
                    if (view->model()) allowed = view->model()->rowCount() * qMax(1, view->model()->columnCount()) + 4;
                if (++seen.last().second > allowed) { if (forward) trap = now; break; }
            } else if (now == from) {
                break;                                                                   // round again
            } else if (std::any_of(seen.cbegin(), seen.cend(), [now](const QPair<QWidget*, int>& p) { return p.first == now; })) {
                if (forward) loopAt = now;                                               // a ring that misses the start
                break;
            } else {
                seen.append({ now, 0 });
            }
        }
        return seen;
    };
    QList<QPair<QWidget*, int>> walked;
    if (!stops.isEmpty()) {
        // Where Tab enters the page: from the last stop before it in the window
        // (the list of pages, a tab bar), one Tab.  The focus chain is a ring,
        // so its order alone does not say which stop of the page comes first.
        // A dialog is entered where its focus is when it opens.
        QWidget* cur = nullptr;
        if (entry) {
            cur = stopOf(entry);
            out << QStringLiteral("      opens with the focus on %1\n").arg(describe(cur));
        } else {
            QWidget* outside = stops.first();
            for (int guard = 0; guard < 100000; ++guard) {
                outside = outside->previousInFocusChain();
                if (!outside || outside == stops.first()) { outside = nullptr; break; }
                if (!page->isAncestorOf(outside) && outside != page && outside->isVisibleTo(outside->window())
                    && outside->isEnabled() && (outside->focusPolicy() & Qt::TabFocus) && !isInner(outside))
                    break;
            }
            if (outside) {
                outside->setFocus(Qt::TabFocusReason);
                QApplication::processEvents();
                press(true);
                cur = QApplication::focusWidget() ? stopOf(QApplication::focusWidget()) : nullptr;
                if (cur && page->isAncestorOf(cur))
                    out << QStringLiteral("      Tab comes in from %1\n").arg(describe(outside));
                else cur = nullptr;
            }
        }
        if (!cur) {
            stops.first()->setFocus(Qt::TabFocusReason);
            QApplication::processEvents();
            cur = QApplication::focusWidget() ? stopOf(QApplication::focusWidget()) : nullptr;
            if (cur != stops.first()) cur = nullptr;
        }
        if (cur) {
            // the ring, starting at the entry
            while (!stops.isEmpty() && stops.first() != cur && stops.contains(cur)) stops.move(0, stops.size() - 1);
            walked = walk(cur, true);
        }
    }
    const bool measured = !walked.isEmpty();
    QList<QWidget*> order;
    if (measured) for (const auto& wk : walked) order.append(wk.first);
    else order = stops;
    if (!measured && !stops.isEmpty()) out << "  (the focus could not be set: the order below is the focus chain, not pressed)\n";

    // a page that is itself the one control (a help text): nothing to walk
    if (stops.isEmpty() && (page->focusPolicy() & Qt::TabFocus)) {
        out << QStringLiteral("   1  %1  (the page itself)\n").arg(describe(page));
        return problems;
    }

    QPoint before;
    for (int i = 0; i < order.size(); ++i) {
        QWidget* s = order[i];
        const QPoint at = s->mapTo(page, QPoint(0, 0));
        const int presses = measured ? walked[i].second : 0;
        out << QStringLiteral("  %1  %2  at %3,%4%5\n").arg(i + 1, 2).arg(describe(s)).arg(at.x()).arg(at.y())
                   .arg(presses > 0 ? QStringLiteral("  (%1 more Tab inside)").arg(presses) : QString());
        // reading order: not above the stop before it, nor left of it in its row
        if (i > 0) {
            const int rowTolerance = qMax(8, qMin(s->height(), order[i - 1]->height()) / 2);
            const bool above = at.y() + s->height() <= before.y();
            const bool leftInRow = qAbs(at.y() - before.y()) <= rowTolerance && at.x() < before.x();
            if (above || leftInRow) {
                out << QStringLiteral("  ! ORDER    %1 comes after %2 but is %3 it\n")
                           .arg(describe(s), describe(order[i - 1]), above ? QStringLiteral("above") : QStringLiteral("left of"));
                ++problems;
            }
        }
        before = at;
    }
    if (leftTo) out << QStringLiteral("      then out of the page, to %1\n").arg(describe(leftTo));
    if (loopAt) {
        out << QStringLiteral("  ! LOOP     Tab goes back to %1 and never returns to the first stop\n").arg(describe(loopAt));
        ++problems;
    }
    if (trap) {
        out << QStringLiteral("  ! TRAP     Tab does not leave %1\n").arg(describe(trap));
        ++problems;
    }
    // Shift+Tab: the same stops, the other way round.
    if (measured && !trap && order.size() > 1) {
        order.last()->setFocus(Qt::BacktabFocusReason);
        QApplication::processEvents();
        if (QApplication::focusWidget() && stopOf(QApplication::focusWidget()) == order.last()) {
            const auto back = walk(order.last(), false);
            QList<QWidget*> backOrder;
            for (const auto& wk : back) backOrder.prepend(wk.first);
            if (backOrder != order) {
                QStringList names;
                for (QWidget* b : backOrder) names.prepend(describe(b));
                out << QStringLiteral("  ! BACK     Shift+Tab from the last stop goes %1\n").arg(names.join(QStringLiteral(" -> ")));
                ++problems;
            }
        }
    }
    if (measured && !trap)
        for (QWidget* s : stops)
            if (!order.contains(s)) {
                out << QStringLiteral("  ! SKIPPED  Tab never stops at %1\n").arg(describe(s));
                ++problems;
            }
    if (stops.isEmpty()) out << "  (no Tab stops)\n";

    // Buttons and inputs the keyboard cannot reach.
    const QList<QWidget*> all = page->findChildren<QWidget*>();
    for (QWidget* c : all) {
        if (!c->isVisibleTo(page) || !c->isEnabled() || isInner(c)) continue;
        const bool control = qobject_cast<QAbstractButton*>(c) || qobject_cast<QLineEdit*>(c)
                          || qobject_cast<QComboBox*>(c) || qobject_cast<QAbstractSpinBox*>(c)
                          || qobject_cast<QAbstractItemView*>(c) || qobject_cast<QTextEdit*>(c)
                          || qobject_cast<QPlainTextEdit*>(c);
        if (!control || (c->focusPolicy() & Qt::TabFocus)) continue;
        if (QString::fromLatin1(c->metaObject()->className()) == QLatin1String("QToolButton")
            && c->parentWidget() && c->parentWidget()->inherits("QToolBar"))
            continue;                                   // tool bars are reached through the menus
        if (const auto* e = qobject_cast<QLineEdit*>(c)) if (e->isReadOnly()) continue;
        // a calendar's month and year buttons: the keyboard has Page Up / Page
        // Down and the arrows in the calendar itself
        bool inCalendar = false;
        for (const QWidget* p = c->parentWidget(); p; p = p->parentWidget())
            if (p->inherits("QCalendarWidget")) inCalendar = true;
        if (inCalendar) continue;
        out << QStringLiteral("  ! NOFOCUS  %1 cannot be reached with Tab\n").arg(describe(c));
        ++problems;
    }

    // Alt+letter shortcuts: one per letter, and a label needs a field.
    QMap<QChar, QStringList> letters;
    for (QWidget* c : all) {
        if (!c->isVisibleTo(page)) continue;
        QString text;
        if (const auto* b = qobject_cast<QAbstractButton*>(c)) text = b->text();
        else if (const auto* l = qobject_cast<QLabel*>(c)) {
            if (l->textFormat() == Qt::RichText) continue;
            text = l->text();
            if (!mnemonic(text).isNull() && !l->buddy()) {
                out << QStringLiteral("  ! MNEMONIC %1 has a shortcut letter but no field to go to\n").arg(describe(c));
                ++problems;
            }
        }
        const QChar m = mnemonic(text);
        if (!m.isNull()) letters[m] << describe(c);
    }
    for (auto it = letters.constBegin(); it != letters.constEnd(); ++it)
        if (it.value().size() > 1) {
            out << QStringLiteral("  ! MNEMONIC Alt+%1 is used by %2\n").arg(it.key().toUpper()).arg(it.value().join(QStringLiteral(" and ")));
            ++problems;
        }
    return problems;
}

int auditPages(QWidget* container, const QString& path, QTextStream& out)
{
    int problems = 0;
    if (auto* tabs = qobject_cast<QTabWidget*>(container)) {
        for (int i = 0; i < tabs->count(); ++i) {
            tabs->setCurrentIndex(i);
            QApplication::processEvents();
            problems += auditPages(tabs->widget(i), path + QStringLiteral(" > ") + tabs->tabText(i), out);
        }
        return problems;
    }
    if (auto* stack = qobject_cast<QStackedWidget*>(container)) {
        if (container->parentWidget() && qobject_cast<QTabWidget*>(container->parentWidget())) return 0;
        for (int i = 0; i < stack->count(); ++i) {
            stack->setCurrentIndex(i);
            QApplication::processEvents();
            QString name = stack->widget(i)->windowTitle();
            if (name.isEmpty()) name = stack->widget(i)->objectName();
            if (name.isEmpty()) name = QString::fromLatin1(stack->widget(i)->metaObject()->className());
            problems += auditPages(stack->widget(i), path + QStringLiteral(" > ") + name, out);
        }
        return problems;
    }
    // a page: audit it as it shows first, then each tab or stacked page inside it
    QList<QWidget*> switchers;
    for (QWidget* c : container->findChildren<QWidget*>()) {
        if (!(qobject_cast<QTabWidget*>(c) || qobject_cast<QStackedWidget*>(c))) continue;
        if (qobject_cast<QTabWidget*>(c->parentWidget())) continue;          // a tab widget's own stack
        bool nested = false;
        for (QWidget* s : switchers) if (s->isAncestorOf(c)) nested = true;
        if (!nested && c->isVisibleTo(container)) switchers.append(c);
    }
    if (switchers.isEmpty()) return auditContainer(container, path, out);
    for (QWidget* s : switchers) problems += auditPages(s, path, out);
    return problems;
}

}  // namespace

int runFocusAudit(QWidget* top, QTextStream& out)
{
    QApplication::processEvents();
    int problems = 0;
    // the window as a whole: where Tab goes between its parts
    QStringList parts;
    QWidget* w = top;
    do {
        w = w->nextInFocusChain();
        if (w != top && w->isVisibleTo(top) && (w->focusPolicy() & Qt::TabFocus) && !isInner(w)) {
            QWidget* part = w;
            while (part->parentWidget() && part->parentWidget() != top
                   && !qobject_cast<QStackedWidget*>(part->parentWidget()))
                part = part->parentWidget();
            const QString name = QString::fromLatin1(part->metaObject()->className());
            if (parts.isEmpty() || parts.last() != name) parts << name;
        }
    } while (w && w != top);
    out << "== the window: Tab goes through " << parts.join(QStringLiteral(" -> ")) << "\n";
    QStackedWidget* main = nullptr;
    for (QStackedWidget* s : top->findChildren<QStackedWidget*>())
        if (!qobject_cast<QTabWidget*>(s->parentWidget()) && (!main || s->isAncestorOf(main))) main = s;
    if (!main) { out << "no pages found\n"; return 1; }
    problems += auditPages(main, QStringLiteral("page"), out);
    out << "== " << problems << " problem(s)\n";
    return problems;
}

int runFocusAuditDialog(QWidget* dialog, const QString& title, QTextStream& out)
{
    dialog->show();
    dialog->activateWindow();
    QApplication::processEvents();
    QWidget* focus = dialog->focusWidget();
    // the button Enter presses as the dialog opens (it follows the focus from button to button later)
    QString enter = QStringLiteral("nothing");
    for (QPushButton* b : dialog->findChildren<QPushButton*>())
        if (b->isDefault() && b->isEnabled()) enter = describe(b);
    int problems = auditContainer(dialog, title, out, focus);
    if (!focus) {
        out << "  ! NOFOCUS  the dialog opens with the focus on nothing\n";
        ++problems;
    }
    out << "      Enter presses " << enter << " when the dialog opens\n";
    dialog->hide();
    return problems;
}
