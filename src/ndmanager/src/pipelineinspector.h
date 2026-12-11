/***************************************************************************
 * pipelineinspector.h
 *
 * The inspector of the Pipeline tab: the selected node's parameters (with
 * their hover help, the profile drop-down, the marks of parameters that
 * follow an earlier step, and the ones that do not apply folded away), its
 * run flow (rows, rounds, base) and its loop.
 *
 * It shows; it does not edit.  What the person did it says with a signal
 * (paramsEdited, enabledToggled, flowEdited, profileChosen, takeUpstream,
 * releaseGate), and the page - which holds the edit guard - reads what was
 * entered (pendingEdits, rows, roundsText ...) and changes the model.  It
 * reads the model's lists, and asks the page two things it cannot know from
 * them: where a linked parameter stands, and which profile a node has.
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#pragma once

#include <functional>
#include <QPair>
#include <QScrollArea>
#include <QString>
#include <QStringList>
#include <QVector>

#include "pipelinedefs.h"
#include "pipelinegraph.h"

class QAction;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

class PipelineInspector : public QScrollArea
{
    Q_OBJECT
public:
    explicit PipelineInspector(const PipelineGraph* graph, QWidget* parent = nullptr);

    /** What the model's lists do not say: where a linked parameter of a node
     *  stands, and the profile whose values a node has. */
    void setSources(std::function<NdmLinkState(const QString& nodeId, const QString& param)> linkState,
                    std::function<QString(const PipelineNode&)> profileOf);
    /** The round of a loop the canvas shows (its badges; 0 = every round). */
    void setRoundSource(std::function<int(const QString& loopId)> round) { roundOf = std::move(round); }
    /** The round the fields show (0: the node's own values) and its loop. */
    int round() const { return shownRoundNo; }
    QString roundLoop() const { return shownLoop; }
    /** What a field shows for parameter @p param of @p n: the round's value from the
     *  loop's table, else the node's own. */
    QString valueShown(const PipelineNode& n, const QString& param) const;
    QString fieldText(int row) const;

    // ── showing ──
    /** Show node @p id (nothing, when there is no such node). */
    void inspect(const QString& id);
    /** Show no node. */
    void clear();
    QString nodeId() const { return inspectedId; }
    /** The fields and the Enabled switch show the node again, as it is. */
    void revert();
    /** The run-flow and loop fields show @p n. */
    void populateFlow(const PipelineNode& n);
    void refreshProfile();
    void refreshLinkMarks();
    void updateParamApplicability();
    /** While the pipeline runs: nothing in it can be entered. */
    void setLocked(bool locked);

    // ── what was entered ──
    /** The parameters whose field differs from the node: (name, new value). */
    QVector<QPair<QString, QString>> pendingEdits() const;
    /** What is being typed is entered (the fields lose the focus). */
    void releaseFocus();
    QVector<QVector<QPair<QString, QString>>> rows() const;
    QString roundsText() const;
    QString baseText() const;
    QString loopId() const;
    QString loopRoundsText() const;
    QVector<QPair<QString, QStringList>> loopTable() const;
    /** A red border on the rounds field (the loop's rounds field) whose entry was not taken. */
    void markRounds(bool ok);
    void markLoopRounds(bool ok);

    // ── hover help ──
    /** The hover help of a parameter: its status and starting value, then its
     *  section of the plugin's help (ParameterCatalog). */
    static QString paramHelpText(const QString& type, const QString& name);
    /** Set a parameter's hover help on its field and its label. */
    static void setParamTip(QWidget* field, QWidget* label, const QString& text);

    // ── driven without a window (the headless commands, the tests) ──
    int rowOf(const QString& param) const;
    QString tipText(int row) const;
    void typeValue(int row, const QString& value);     ///< typed into the field and entered
    bool takeArrow(int row);                           ///< the arrow of a linked field; false: none shown
    QStringList linkRows() const;                      ///< "<label> | <value> | arrow shown|hidden | <tip>"
    bool hasProfiles() const;
    QString profileText() const;
    bool chooseProfile(const QString& name);           ///< false: the node has no such profile
    /** The values the list of a parameter's field offers (none: it has no list);
     *  @p asked: they came from the command of parameter_choices.yaml. */
    QStringList choicesOf(int row, bool* asked = nullptr, int waitMs = 0) const;
    /** An entry of that list chosen; false: no list, or not one of its values. */
    bool pickChoice(int row, const QString& value);
    /** A run-flow or loop field filled in and entered: rows, rounds, base,
     *  loop, looprounds, table ("\n" in @p value is a line break).  False: no such field. */
    bool enterFlow(const QString& field, const QString& value);

signals:
    /** A parameter field was entered (pendingEdits() says what changed, if anything). */
    void paramsEdited();
    void enabledToggled(bool on);
    /** A run-flow or loop field was entered. */
    void flowEdited();
    void profileChosen(const QString& name);
    /** The arrow of a linked parameter: take what the step before gives. */
    void takeUpstream(const QString& param);
    /** Release gate, on the node shown. */
    void releaseGate();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void chooseInField(QLineEdit* field, const QString& value);

private:
    const PipelineGraph* graph;
    std::function<NdmLinkState(const QString&, const QString&)> linkState;
    std::function<QString(const PipelineNode&)> profileOf;
    std::function<int(const QString&)> roundOf;
    QString shownLoop;
    int     shownRoundNo = 0;
    int     roundsOfLoop = 0;
    QString inspectedId;

    QWidget*     inspWidget = nullptr;
    QLabel*      inspTitle = nullptr;
    QCheckBox*   inspEnabled = nullptr;
    QWidget*     inspParamArea = nullptr;
    QFormLayout* inspForm = nullptr;
    /** Parallel to the node's params: its field, its label, and the "take the
     *  value of the step before" action of a linked parameter (else null). */
    QVector<QLineEdit*> paramEdits;
    QVector<QLabel*>    paramLabels;
    QVector<QAction*>   linkActions;
    /** The note under the parameters: how many do not apply (and the link that shows them, dimmed). */
    QLabel*      inspHiddenNote = nullptr;
    bool         showAllParams = false;
    /** The Profile drop-down (null: the plugin has no profiles). */
    QComboBox*   inspProfile = nullptr;

    QWidget*        inspFlowArea = nullptr;
    QPlainTextEdit* rowsEdit = nullptr;       ///< "name=value; name=value" per row
    QLineEdit*      roundsEdit = nullptr;
    QLineEdit*      baseEdit = nullptr;
    QLineEdit*      loopEdit = nullptr;       ///< the loop id the node is in
    QLineEdit*      loopRoundsEdit = nullptr;
    QPlainTextEdit* loopTableEdit = nullptr;  ///< "node.param = v1 | v2" per line
    QPushButton*    releaseBtn = nullptr;
};
