/*
 * SafeTableWidget — QTableWidget subclass that prevents the infinite recursion
 * crash on Qt6 + Wayland when inputMethodEvent re-enters edit() via setFocus().
 *
 * Root cause (confirmed by backtrace with 51,000 frames):
 *   QAbstractItemView::inputMethodEvent()
 *     -> edit() -> creates editor widget -> setFocus() on editor
 *     -> Wayland compositor sends InputMethod event back to the viewport
 *     -> inputMethodEvent() called again -> edit() -> setFocus() -> ...
 *
 * Fix: ignore inputMethodEvent entirely while an editor is already being opened.
 * The guard flag is reset after edit() returns so normal IME composition still
 * works between edits.
 */
#ifndef SAFETABLEWIDGET_H
#define SAFETABLEWIDGET_H

#include <QTableWidget>
#include <QInputMethodEvent>
#include <QAbstractItemDelegate>

class SafeTableWidget : public QTableWidget
{
    Q_OBJECT
public:
    explicit SafeTableWidget(QWidget *parent = nullptr)
        : QTableWidget(parent), editingInProgress(false) {}

    explicit SafeTableWidget(int rows, int columns, QWidget *parent = nullptr)
        : QTableWidget(rows, columns, parent), editingInProgress(false) {}

protected:
    /** Tab moves cell to cell and, from the last cell, on to the next control;
     *  Shift+Tab mirrors it from the first cell.  (QTableView's own MoveNext
     *  wraps around inside the table, so Tab could never leave it.) */
    QModelIndex moveCursor(CursorAction cursorAction, Qt::KeyboardModifiers modifiers) override;
    /** The same when Tab ends an edit in the last (or Shift+Tab in the first) cell. */
    void closeEditor(QWidget* editor, QAbstractItemDelegate::EndEditHint hint) override;
    /** And when the focus is in a widget placed in the last (first) cell -- a
     *  combo box set with setCellWidget.  Such a widget is at the end of the
     *  window's Tab order, wherever the table is, so Tab from it would skip
     *  the controls that follow the table. */
    bool focusNextPrevChild(bool next) override;

    void inputMethodEvent(QInputMethodEvent *event) override
    {
        // Re-entrancy guard: if we are already inside edit() (which called setFocus()
        // on the new editor, which caused Wayland to send another InputMethod event
        // back to us), drop the event. Without this guard, the call stack grows by
        // ~4 frames per event until a stack overflow segfault occurs.
        if (editingInProgress) {
            event->accept();
            return;
        }
        editingInProgress = true;
        QTableWidget::inputMethodEvent(event);
        editingInProgress = false;
    }

private:
    /** True when the current cell is the last (@p forward) or first cell
     *  Tab visits: moving on from it would wrap around. */
    bool atEdge(bool forward);
    /** Gives the focus to the Tab stop after (@p forward) or before the
     *  table; false when there is none. */
    bool leaveTable(bool forward);

    bool editingInProgress;
};

#endif // SAFETABLEWIDGET_H
