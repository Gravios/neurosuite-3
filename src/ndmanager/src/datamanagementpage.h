/***************************************************************************
 *   Data management page: where the session's files are kept.             *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 ***************************************************************************/
#ifndef DATAMANAGEMENTPAGE_H
#define DATAMANAGEMENTPAGE_H

#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QVBoxLayout;

/**
 * The Data management page.  It is made of sections, one per subject, so
 * that more can be added (addSection).  The first one is the session's
 * directory structure, its databank layout
 * (doc/ndmanager-plugins/formats/databank.md):
 *
 *   flat   every file in the session directory
 *   units  each spike group's files in units/probe_<PPPP>/spk_group_<GGGG>/
 *
 * The page shows the layout the session file names and where each spike
 * group's files are, and moves the session to the other layout.  It does
 * neither itself: it runs `ndm_databank` (show, migrate, sync), so the
 * page, the command line and the pipeline's steps agree on where a file is.
 * ndm_databank works on the session file as saved.
 */
class DataManagementPage : public QWidget
{
    Q_OBJECT
public:
    explicit DataManagementPage(QWidget* parent = nullptr);

    /** The session file the page is about (asked each time it is needed), and
     *  whether the document has changes that are not saved. */
    void setSession(std::function<QString()> file, std::function<bool()> unsaved);

    /** Add a section: a title, a line saying what it is for, and its widget. */
    void addSection(const QString& title, const QString& about, QWidget* body);

    /** What `ndm_databank` answered last, as shown. */
    QString report() const;

    /**
     * Run one action of the layout section, as its buttons do, without
     * asking: "show", "preview:<layout>", "migrate:<layout>", "sync",
     * "preview-sync".  Returns ndm_databank's exit status (-1: it could not
     * be run, or there is no saved session); the answer is in report().
     */
    int run(const QString& action);

    /** The layout the session file names ("flat", "units"; "" when not known). */
    QString layout() const { return currentLayout; }

protected:
    void showEvent(QShowEvent* event) override;

private Q_SLOTS:
    void onPreview();
    void onMove();
    void onSync();

private:
    QString sessionBase() const;
    static QString tool();
    int runTool(const QStringList& arguments, QString* output);
    void refresh();
    bool readyToMove(const QString& what);

    std::function<QString()> sessionFile;
    std::function<bool()>    sessionUnsaved;
    QVBoxLayout*    sections = nullptr;
    QLabel*         layoutLabel = nullptr;
    QComboBox*      targetCombo = nullptr;
    QPushButton*    previewButton = nullptr;
    QPushButton*    moveButton = nullptr;
    QPushButton*    syncButton = nullptr;
    QPushButton*    refreshButton = nullptr;
    QPlainTextEdit* reportView = nullptr;
    QString         currentLayout;
};

#endif // DATAMANAGEMENTPAGE_H
