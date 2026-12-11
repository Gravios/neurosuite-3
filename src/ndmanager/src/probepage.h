/***************************************************************************
 * probepage.h
 *
 * ndmanager Probe tab — list of probes implanted in this session, with
 * inspector and embedded geometry editor.
 *
 * Layout (single wide page, no sub-tabs):
 *
 *   ┌──────────┬──────────────────────────┬─────────────────────────────┐
 *   │ Probes   │ Inspector                │ Probe Geometry              │
 *   │ ──────   │ ─────────                │ (ProbeMakerPage)            │
 *   │ • 1      │ Label:  [_______]        │   ★ ROOT                    │
 *   │ • 2  ◄   │ File:   [_______]        │     │                       │
 *   │ • 3      │ Channel offset: [16]     │  Shank A   Shank B          │
 *   │   +      │                          │     │        │              │
 *   │   −      │ Anatomical groups: 1, 2  │   ch 0..7  ch 8..15         │
 *   │          │ Spike groups:      1, 2  │                             │
 *   └──────────┴──────────────────────────┴─────────────────────────────┘
 *
 * Selecting a probe in the list loads its .probe file into the right-
 * hand ProbeMakerPage; edits there are persisted to
 *   <session>.probe.<id>.probe
 * automatically.  Adding a probe (+) clones the system-wide
 *   /usr/local/share/neurosuite/probes/empty.probe
 * template so the user has a working starter file to edit immediately.
 *
 * The data model still uses ProbeEntry from libklustersshared.  Anat/
 * spike group lists are computed by computeLayout from the probe
 * geometry on import or save; the inspector shows them read-only.
 *
 * Copyright (C) 2025–2026 neurosuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#ifndef PROBEPAGE_H
#define PROBEPAGE_H

#include "sdiffpatterns.h"
#include <QPointF>
#include <klustersshared/parameteryamlreader_probes.h>

#include <QList>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>

class QComboBox;
class QListWidget;
class QListWidgetItem;
class QLineEdit;
class QSpinBox;
class QLabel;
class QPushButton;
class QSplitter;

class ProbeMakerPage;

/**
 * @brief The Probe tab in ndmanager's expert-mode parameter view.
 *
 * Replaces the original ProbeLayout (.ui-driven QTableWidget) with a
 * three-pane single-page layout: probe-id list on the left, inspector
 * form in the middle, embedded ProbeMakerPage geometry editor on the
 * right.  No tabs, no sub-pages — everything is on one wide canvas.
 */
class ProbePage : public QWidget
{
    Q_OBJECT

public:
    explicit ProbePage(QWidget* parent = nullptr);
    ~ProbePage() override;

    // ---- Data setters / getters (called by ParameterView) ----------------

    void setProbes(const QList<ProbeEntry>& probes);
    void getProbes(QList<ProbeEntry>& probes) const;

    /** The session's probeLibraryPath: an explicitly chosen library,
     *  searched first.  Empty when the session names none -- the
     *  installed libraries are then found at run time and nothing is
     *  written back.  See librarySearchDirs(). */
    void setLibraryPath(const QString& path);
    QString getLibraryPath() const;

    /** Where the session file is: @p provider returns the document's
     *  current path (it follows Save As).  Session-local probe files are
     *  read and written next to it, named after it.  Set before
     *  setProbes(). */
    void setSessionFileProvider(std::function<QString()> provider);

    bool isModified() const { return modified; }
    void setModified(bool b) { modified = b; }
    /** Total recording channels — used to compute the leftover group on import. */
    void setNbChannels(int n) { nbChannels = n; }

signals:
    /** Emitted whenever any inspector field is edited or a probe is
     *  added/removed/reordered. */
    void probesModified();

    /**
     * Emitted after a probe geometry is imported or saved.
     *
     * @param probes         Updated full probe list.
     * @param anatomyGroups  groupId → channel list (0-based), derived from
     *                       the probe geometry.  Ready to pass directly to
     *                       AnatomyPage::setGroups().
     * @param spikeGroups    Same shape; equals anatomyGroups when the probe
     *                       has no separate spike-group override.
     * @param firstNewGroupId 1-based group ID assigned to the first new
     *                       group on import (= previous max + 1).
     */
    void probeLayoutImported(QList<ProbeEntry>             probes,
                             QMap<int, QList<int>>         anatomyGroups,
                             QMap<int, QList<int>>         spikeGroups,
                             int                           firstNewGroupId);

public slots:
    /** Called after the document is saved: clears the modified flag and,
     *  after Save As into another directory, copies the session's own
     *  probe files there. */
    void resetModificationStatus();

    /**
     * Recompute anatomical/spike group memberships for every probe from
     * scratch by re-parsing each .probe file.  Called after Browse,
     * Add, Remove, or any inspector edit that affects channelOffset.
     * Propagates the result via probeLayoutImported.
     */
    void recalculateAll();

private slots:
    void onListSelectionChanged();
    void onAddClicked();          ///< clone empty.probe into a new entry
    void onAddFromLibraryClicked();///< new entry, geometry copied from a library file
    void onAddFromFileClicked();  ///< new entry, geometry copied from a chosen path
    void onRemoveClicked();       ///< remove current entry; its session copy goes on the next save
    void onBrowseLibraryClicked();///< replace current probe's geometry from a chosen file
    void onLabelEdited();
    void onOffsetEdited();
    void onMakerEdited();         ///< maker reports an edit → save .probe.N

private:
    void buildUi();
    void rebuildList();           ///< redraw the probe list from probes
    void loadProbeIntoMaker(int probeIndex);
    void refreshInspector();      ///< populate inspector fields from the current selection
    void updateGroupsLabels();    ///< populate the anat/spike read-only labels

private slots:
    void saveCurrentProbeFile();  ///< write maker state to <session>.probe.<id>.probe

    /** Show a transient feedback line in the inspector status area.
     *  @p isError styles the text in red so failed operations stand
     *  out from successful ones.  Pass an empty string to clear. */
    void setStatus(const QString& msg, bool isError = false);

private:
    /** Helper used by Add/Add-from-library/Add-from-file: allocates a
     *  fresh probe id, copies @p sourcePath (or the empty template if
     *  empty) into the session, appends a ProbeEntry, selects it, and
     *  triggers recalculateAll.  Returns the new id, or -1 on failure. */
    int  appendProbe(const QString& sourcePath);

    /** True when the file at @p path is byte-equivalent to the empty
     *  template (or close to it — same size and a valid parse).  Used
     *  by onBrowseLibraryClicked to skip the "overwrite?" confirmation
     *  when the current probe is still the unmodified starter file. */
    bool probeIsUntouched(const QString& path) const;

    /** Returns the local filename a probe with @p probeId should have
     *  in the session directory: <session>.probe.<probeId>.probe, where
     *  <session> is the session file's name without .yaml. */
    QString sessionProbeFilename(int probeId) const;

    /** Absolute path of sessionProbeFilename(@p probeId); empty while the
     *  session has no file. */
    QString sessionProbePath(int probeId) const;

    /** Directory of the session file; empty while it has none. */
    QString sessionDir() const;

    /** Session file name without its .yaml/.yml extension. */
    QString sessionStem() const;

    enum class ExistingFile { Write, Keep, Cancel };
    /** Write when @p path does not exist; otherwise ask whether to
     *  overwrite it (Write), use it as it is (Keep) or cancel. */
    ExistingFile askAboutExistingFile(const QString& path);

    /** Resolve a probeFile cell value to an existing file: an absolute
     *  path as is, else relative to the session directory, then
     *  <session dir>/probes, then each of librarySearchDirs().  Empty
     *  when none exists. */
    QString resolveProbePath(const QString& cellValue) const;

    /** general/empty.probe from the first library directory that has
     *  it, or empty. */
    QString emptyTemplatePath() const;

    /** Probe library directories in search order: probeLibraryPath,
     *  $NEUROSUITE_PROBE_PATH, $NS3_PROBE_LIBRARY_PATH (legacy), then
     *  neurosuite/probes in every QStandardPaths generic data dir. */
    QStringList librarySearchDirs() const;

    /** First existing library directory -- where file dialogs open. */
    QString defaultLibraryDir() const;

    /**
     * Copy @p srcPath into the session directory, renamed to
     * <session>.probe.<probeId>.probe.  Returns the bare filename to
     * store on the entry, or empty on failure / cancel.
     */
    QString copyProbeIntoSession(const QString& srcPath, int probeId);

    /** Channels a .probe file occupies from its offset (sites, or the
     *  highest mapped channel + 1), or 0 when it cannot be read. */
    static int probeChannelCount(const QString& probePath);

public:
    /** The sites of a .probe file, shank by shank in file order: their
     *  positions (µm) into @p shankPositions, and the file's default
     *  difference pattern into @p rule (not set when it has none).  False,
     *  with the reason in @p error, when the file cannot be read or a site
     *  has no position. */
    static bool probeSites(const QString& probePath, QList<QList<QPointF>>* shankPositions,
                           sdiffpattern::Rule* rule, QString* error = nullptr);

private slots:
    void onDiffPatternChosen(int index);
    void refreshDiffPattern();

private:
    /** The default difference pattern of the probe in the editor. */
    QComboBox* inspDiff = nullptr;

    /** Channel count of @p e's probe, or the span remembered for it when
     *  its file cannot be read now. */
    int probeSpan(const ProbeEntry& e) const;

    /** Offset probe @p index gets when it follows the previous probe. */
    int automaticOffset(int index) const;

    /** On load: offsets that differ from the automatic value are the
     *  user's (manualOffsetIds); remember each probe's span. */
    void classifyOffsets();

    /** After a save: delete the session copies of removed probes that the
     *  saved document no longer uses.  Copies of a document saved under
     *  another name, or still listed in the file, are kept. */
    void applyPendingDeletions();

    /** Walk @p list assigning automatic offsets and building one group
     *  per shank (plus a leftover anatomy group), and record each entry's
     *  file layout.  Returns false when a probe file could not be read --
     *  the layout is then incomplete. */
    bool computeLayout(QList<ProbeEntry>&    list,
                       QMap<int,QList<int>>& outAnatomy,
                       QMap<int,QList<int>>& outSpike,
                       QStringList&          warnings);

    // ── Data ─────────────────────────────────────────────────────────────
    QList<ProbeEntry> probes;
    int               currentIndex = -1;     ///< -1 = no selection
    bool              modified     = false;
    QString           libraryPath;           ///< session's probeLibraryPath (may be empty)
    int               nbChannels   = 0;
    bool              loadingMaker = false;  ///< suppress save during programmatic load
    bool              makerHasProbe = false; ///< maker holds the current probe's file
    std::function<QString()> sessionFileProvider;  ///< document's current path
    QSet<int>         manualOffsetIds;       ///< probe ids whose offset the user set
    QMap<int,int>     knownSpan;             ///< probe id -> channels, last known
    struct PendingDeletion {
        QString path;       ///< absolute path of the removed probe's session copy
        QString document;   ///< session file it was removed from
    };
    QList<PendingDeletion> pendingDeletions; ///< removed probes' copies, deleted on save
    QMap<int,QList<int>> lastAnatomy;        ///< probe-derived groups last applied
    QMap<int,QList<int>> lastSpike;
    QString           probeFilesDir;         ///< where the session's probe files are

    // ── UI ───────────────────────────────────────────────────────────────
    QSplitter*       split          = nullptr;
    QListWidget*     list           = nullptr;
    QPushButton*     removeBtn      = nullptr;
    QPushButton*     browseBtn      = nullptr;

    // Inspector
    QLineEdit*       inspLabel      = nullptr;
    QLineEdit*       inspFile       = nullptr;
    QSpinBox*        inspOffset     = nullptr;
    QLabel*          inspAnatomy    = nullptr;   ///< read-only display
    QLabel*          inspSpike      = nullptr;   ///< read-only display

    /** Transient status line at the bottom of the inspector pane.
     *  Populated by setStatus() with feedback from Browse/Add/Save
     *  actions; cleared (or overwritten) on the next action.  Two
     *  flavours: neutral (#9ca3af) and error (#f87171). */
    QLabel*          status         = nullptr;

    // Geometry editor
    ProbeMakerPage*  maker          = nullptr;
};

#endif // PROBEPAGE_H
