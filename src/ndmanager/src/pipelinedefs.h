/***************************************************************************
 * pipelinedefs.h
 *
 * What the Pipeline tab knows of the plugins: their definitions (generated
 * from templates/template.yaml and tools/pipeline_script_defs.py), the
 * conditions under which a parameter applies, the parameters that follow an
 * earlier step, the profiles, and the look of each category.
 *
 * copyright  (C) 2026 Gravios / NeuroSuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#pragma once

#include <functional>
#include <QColor>
#include <QList>
#include <QMap>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include "pipelinegraph.h"

// ── Script metadata ──────────────────────────────────────────────────────────

struct NdmParamDef {
    QString name;
    QString defaultValue;
    QString status;       ///< "Mandatory" or "Optional"
    /** The condition under which the plugin reads the parameter, over its
     *  other parameters ("filter = butterworth"; the grammar is described in
     *  tools/parameter_conditions.yaml); empty = always. */
    QString when;
};

struct NdmScriptDef {
    QString              type;       ///< "ndm_extractspikes"
    QString              label;      ///< "Extract Spikes"
    QString              brief;      ///< one-line tooltip
    QString              category;   ///< "detection"
    QString              startFlag;  ///< "spikes" / "wideband" / ""
    QVector<NdmParamDef> params;
    /** What an empty value of a parameter that conditions look at means:
     *  the plugin's default. */
    QVector<QPair<QString,QString>> assume;
};

/** Whether the condition @p when (NdmParamDef::when) holds; @p value gives a
 *  parameter's value. */
bool ndmConditionHolds(const QString& when, const std::function<QString(const QString&)>& value);

/** Whether the plugin reads parameter @p name with the values @p value gives:
 *  its condition holds -- an empty deciding parameter counting as the
 *  plugin's default -- and every parameter that decides it applies too. */
bool ndmParamApplies(const NdmScriptDef& def, const QString& name,
                     const std::function<QString(const QString&)>& value, int depth = 0);

// ── Parameters that follow an earlier step ──────────────────────────────────

/** A step a linked parameter follows: its parameter @c param, or -- a step
 *  without it -- the value it stands for (@c constant).  While @c suffixParam
 *  of the step is 2 or more, @c suffixText and that number are appended.
 *  With neither @c param nor @c constant: a step the value is not followed
 *  through. */
struct NdmLinkSource {
    QString type, param, constant, suffixParam, suffixText;
};

/** A parameter that names what an earlier step wrote: it follows the nearest
 *  of its sources before the node (tools/parameter_links.yaml). */
struct NdmParamLink {
    QString                type, param;
    QVector<NdmLinkSource> sources;
};

/** A named set of values for parameters of a plugin that belong together
 *  (tools/parameter_profiles.yaml); an empty value leaves the parameter to
 *  the plugin. */
struct NdmParamProfile {
    QString type, name, about;
    QVector<QPair<QString, QString>> values;
};

const QVector<NdmParamProfile>& ndmParamProfiles();

/** The values a parameter can take, offered in the inspector (a list in its
 *  field); tools/parameter_choices.yaml.  `command`, when given, is asked for
 *  the values (one per output line) the first time they are wanted. */
struct NdmParamChoices {
    QString     type;       ///< "ndm_fiber-kit"
    QString     param;      ///< "profile"
    QStringList values;     ///< the values when the command is not given or fails
    QStringList command;    ///< program and arguments ("fk list profiles --names"); empty = none
    QString     about;      ///< what the list is
    /** What each value does (`describe`), for a node's hover help; may be empty. */
    QVector<QPair<QString, QString>> describe;
};
const QVector<NdmParamChoices>& ndmParamChoices();
const NdmParamChoices* ndmParamChoice(const QString& type, const QString& param);
/** The values to offer: the command's output lines, else `values`.  The command
 *  is asked once per run of ndmanager, in the background: the first call starts it
 *  and gets `values` at once (the window never waits on it), a later one its answer.
 *  @p waitMs: how long to wait for an answer still to come (headless commands).
 *  A command that has not answered in 30 s is stopped.  @p asked: whether the
 *  command gave them. */
QStringList ndmChoiceValues(const NdmParamChoices& c, bool* asked = nullptr, int waitMs = 0);

const QVector<NdmParamLink>& ndmParamLinks();
const NdmParamLink* ndmParamLink(const QString& type, const QString& param);

/** Where a linked parameter of a node stands. */
struct NdmLinkState {
    enum Kind {
        None,      ///< the parameter follows nothing
        Open,      ///< no step it follows is before the node
        Follows,   ///< it has the value the steps before give
        Differs,   ///< it has another value
        Unclear    ///< the nearest steps before do not give one value
    };
    Kind        kind = None;
    QString     value;     ///< what the steps before give (Follows, Differs)
    QStringList sources;   ///< their node ids
    QStringList values;    ///< what each gives (Unclear: more than one)
};

/** A condition in words ("filter is butterworth"). */
QString ndmConditionWords(const QString& when);

/** Returns the full list of known ndm_ script definitions (static). */
const QVector<NdmScriptDef>& ndmScriptDefs();

/** Returns the definition for @p type, or nullptr if unknown. */
const NdmScriptDef* ndmScriptDef(const QString& type);

/** The opening paragraph of the plugin's help in templates/template.yaml (what
 *  it does), or an empty string (an external plugin). */
QString ndmProgramAbout(const QString& type);

/** What the node does with its parameters as set: for every parameter with
 *  described values (parameter_choices.yaml `describe`) that applies with the
 *  others, (parameter, value, what that value does).  @p value gives a
 *  parameter's value; an empty one stands for the plugin's default (the
 *  template's value, or what the conditions assume). */
struct NdmModeLine { QString param, value, what; bool isDefault = false; };
QVector<NdmModeLine> ndmModeLines(const QString& type, const std::function<QString(const QString&)>& value);

// ── Category visual style ─────────────────────────────────────────────────────

struct CategoryStyle {
    QString label;
    QColor  bg;      ///< node body fill
    QColor  accent;  ///< header stripe, port, border when selected
};

const QMap<QString, CategoryStyle>& categoryStyles();

/** The categories of the built-in plugins, in the order the table lists them
 *  (the order purpose branches are shown in; plugincategory.h). */
QStringList ndmCategoryOrder();

/** The display name of a category ("postprocess" -> "Post-sort"); one the
 *  built-in table does not style is named from its key. */
QString ndmCategoryLabel(const QString& category);

// ── Shared by the page and the canvas ─────────────────────────────────────────

/** The type of the root node every pipeline starts from (ndm_start). */
extern const QString kRootType;
/** The index of the ndm_start node in @p nodes, or -1. */
int rootIndexIn(const QList<PipelineNode>& nodes);
/** The style of a category in the theme in use (one not in the table gets a neutral one). */
CategoryStyle catStyle(const QString& cat);
