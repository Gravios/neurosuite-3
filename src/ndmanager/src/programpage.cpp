/***************************************************************************
 *   Copyright (C) 2004 by Lynn Hazan                                      *
 *   lynn.hazan@myrealbox.com                                              *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.             *
 ***************************************************************************/

//include files for the application
#include "programpage.h"
#include <QTabWidget>
#include <QLineEdit>
#include "parameterpage.h"
#include "descriptionyamlwriter.h"

// include files for QT
#include <QTabWidget>

#include <QPushButton>

#include <QFileInfo>

#include <QTextStream>
#include <QApplication>

#include <QRegularExpression>
#include <QDebug>
#include <QTextEdit>


#include <QGridLayout>
#include <QFrame>
#include <QList>
#include <QVBoxLayout>
#include <QFileDialog>
#include <QMessageBox>
#include <QDir>
#include "ndmanagerutils.h"


ProgramPage::ProgramPage(bool expertMode_,QWidget *parent, const QString& name)
    : QFrame(parent),
      scriptIsModified(false),
      isInit(true),
      programName(name),
      helpIsModified(false),
      descriptionNotSaved(true),
      expertMode(expertMode_)
{
    setObjectName(name);
    QVBoxLayout* frameLayout = new QVBoxLayout(this);
    frameLayout->setContentsMargins(0, 0, 0, 0);
    frameLayout->setSpacing(0);
    //Creat the upper part containing a tabWidget with 3 tabs, one with the parameters (ParameterPage), one with the script and one with the help.
    //In expert mode, the script tab does not exist.

    tabWidget = new QTabWidget(this);
    // script = new KTextEdit(tabWidget);
    help = new QTextEdit(tabWidget);
    help->setAcceptRichText(false);
    // Tab leaves the help text for the next control instead of typing a tab
    // (the plugin script editor keeps Tab for indentation; Ctrl+Tab leaves it).
    help->setTabChangesFocus(true);
    if(!expertMode_)
        help->setReadOnly(true);
    parameters = new ParameterPage(expertMode_,tabWidget);
    tabWidget->addTab(parameters,tr("Parameters"));

    tabWidget->addTab(help,tr("Help"));
    connect(tabWidget, &QTabWidget::currentChanged, this, &ProgramPage::tabChange);

    if(expertMode_){
        scriptView = new QTextEdit(this);
        scriptView->setAcceptRichText(false);
        tabWidget->addTab(scriptView,tr("Plugin"));
    } else {
        scriptView = 0;
    }

    frameLayout->addWidget(tabWidget);

    //Add the buttons
    QWidget* buttons = new QWidget(this);
    QGridLayout* gridLayout = new QGridLayout(buttons);
    frameLayout->addWidget(buttons);

    if(expertMode_){
        saveParametersButton = new QPushButton(tr("Save Plugin Description As …"),buttons);

        QSizePolicy policy(QSizePolicy::Fixed,QSizePolicy::Fixed);
        policy.setHorizontalStretch(0);
        policy.setVerticalStretch(0);
        policy.setHeightForWidth(saveParametersButton->sizePolicy().hasHeightForWidth());
        saveParametersButton->setSizePolicy(policy);

        saveParametersButton->setMinimumSize(QSize(200,0));
        saveParametersButton->setMaximumSize(QSize(300,32767));
        gridLayout->addWidget(saveParametersButton,0,1);

        saveScriptButton = new QPushButton(tr("Save Plugin As …"),buttons);
        policy = QSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
        policy.setHorizontalStretch(0);
        policy.setVerticalStretch(0);
        policy.setHeightForWidth(saveScriptButton->sizePolicy().hasHeightForWidth());

        saveScriptButton->setSizePolicy(policy);
        saveScriptButton->setMinimumSize(QSize(124,0));
        saveScriptButton->setMaximumSize(QSize(130,32767));
        gridLayout->addWidget(saveScriptButton,0,3);

        removeButton = new QPushButton(tr("Remove Plugin"),buttons);
        policy = QSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
        policy.setHorizontalStretch(0);
        policy.setVerticalStretch(0);
        policy.setHeightForWidth(removeButton->sizePolicy().hasHeightForWidth());

        removeButton->setSizePolicy(policy);
        removeButton->setMinimumSize(QSize(124,0));
        removeButton->setMaximumSize(QSize(124,32767));
        gridLayout->addWidget(removeButton,0,5);

        QSpacerItem* space1 = new QSpacerItem(112,16,QSizePolicy::Expanding,QSizePolicy::Minimum);
        gridLayout->addItem(space1,0,0);
        QSpacerItem* space2 = new QSpacerItem(29,16,QSizePolicy::Fixed,QSizePolicy::Minimum);
        gridLayout->addItem(space2,0,2);
        QSpacerItem* space3 = new QSpacerItem(29,16,QSizePolicy::Fixed,QSizePolicy::Minimum);
        gridLayout->addItem(space3,0,4);
        QSpacerItem* space4 = new QSpacerItem(112,16,QSizePolicy::Expanding,QSizePolicy::Minimum);
        gridLayout->addItem(space4,0,6);

        connect(saveScriptButton, &QAbstractButton::clicked, this, &ProgramPage::saveProgramScript);
        connect(saveParametersButton, &QAbstractButton::clicked, this, &ProgramPage::saveProgramParameters);
        connect(scriptView, &QTextEdit::textChanged, this, &ProgramPage::scriptModified);
        connect(help, &QTextEdit::textChanged, this, &ProgramPage::helpModified);
    } else {
        saveParametersButton = 0;
        saveScriptButton = 0;
        removeButton = new QPushButton(tr("Remove Plugin"),buttons);
        QSizePolicy policy(QSizePolicy::Fixed,QSizePolicy::Fixed);
        policy.setHorizontalStretch(0);
        policy.setVerticalStretch(0);
        policy.setHeightForWidth(removeButton->sizePolicy().hasHeightForWidth());

        removeButton->setSizePolicy(policy);
        removeButton->setMinimumSize(QSize(124,0));
        removeButton->setMaximumSize(QSize(124,32767));
        gridLayout->addWidget(removeButton,0,1);

        QSpacerItem* space1 = new QSpacerItem(112,16,QSizePolicy::Expanding,QSizePolicy::Minimum);
        gridLayout->addItem(space1,0,0);
        QSpacerItem* space2 = new QSpacerItem(112,16,QSizePolicy::Expanding,QSizePolicy::Minimum);
        gridLayout->addItem(space2,0,2);
    }

    connect(removeButton, &QAbstractButton::clicked, this, &ProgramPage::removeProgram);
    connect(parameters, &ParameterPage::nameChanged, this, &ProgramPage::nameChanged);
}


ProgramPage::~ProgramPage(){
}

QString ProgramPage::getHelp() const
{
    return help->toPlainText();
}

void ProgramPage::setHelp(const QString& helpContent){
    help->setPlainText(helpContent);
}

QString ProgramPage::loadScript(const QString& path){
    if(!scriptView)
        return QString();
    QString message;
    setScriptEditable(true);
    QFile file(path);
    if(!file.open(QIODevice::ReadOnly)){
        message = tr("The file %1 is not readable.").arg(path);
        scriptView->clear();
    } else {
        const QByteArray content = file.readAll();
        file.close();
        if(content.left(8192).contains('\0')){
            // A compiled plugin (e.g. the ndm_* executables found by Discover)
            // is a valid plugin with no script to show or save.
            scriptView->clear();
            setScriptEditable(false);
            scriptView->setPlaceholderText(tr("%1 is a compiled plugin; there is no script to edit.").arg(path));
        } else if(content.startsWith("#!")){
            // The whole file: the #! line is part of the script, and Save
            // Plugin As writes back what the editor holds.
            scriptView->setPlainText(QString::fromUtf8(content));
        } else {
            message = tr("The file %1 does not appear to be a plugin file (a script file should begin with #!).").arg(path);
            scriptView->clear();
        }
    }
    //Setting the content of the script view triggers scriptModified; loading is not a modification.
    scriptIsModified = false;
    return message;
}

void ProgramPage::setScriptEditable(bool editable){
    if(!scriptView)
        return;
    scriptView->setReadOnly(!editable);
    if(editable)
        scriptView->setPlaceholderText(QString());
    if(saveScriptButton)
        saveScriptButton->setEnabled(editable);
}

QString ProgramPage::defaultSaveDir() const{
    const QStringList pluginDirs = QString::fromLocal8Bit(qgetenv("NDM_PLUGIN_PATH")).split(QDir::listSeparator(), Qt::SkipEmptyParts);
    for(const QString& dir : pluginDirs){
        if(QFileInfo(dir).isDir())
            return dir;
    }
    if(!sessionDir.isEmpty() && QFileInfo(sessionDir).isDir())
        return sessionDir;
    return QDir::homePath();
}

bool ProgramPage::saveProgramScript(){
    bool recall = false;
    QString name = parameters->getProgramName();
    QString path;
    QString message;
    QString title;
    // Offer the user's plugin directory (or the session's), never the
    // installed copy found on $PATH: that is usually the system install.
    const QString scriptUrl = QFileDialog::getSaveFileName(this, tr("Save as…"),
                                                           QDir(defaultSaveDir()).filePath(name),
                                                           QLatin1String("*.*"));

    if(!scriptUrl.isEmpty()){
        path = scriptUrl;
        QFile file(path);
        if(!file.open(QIODevice::WriteOnly)){
            message = tr("The file %1 could not be saved possibly because of insufficient file access permissions.").arg(name);
            title = tr("IO Error!");
            recall = true;
        }
        else{
            QTextStream stream(&file);
            stream<<scriptView->toPlainText();
            file.close();
        }
    }

    //If the change in the programName lineedit has not yet been validated, a call to nameChanged will be done after this call. Therefore
    //programName has to be updated so no message will be display in that call (otherwise there will be conflict in the events)
    if(programName != parameters->getProgramName()) programName = parameters->getProgramName();
    // Cancelled: nothing was written, so the script is still unsaved.
    if(scriptUrl.isEmpty())
        return false;
    if(!title.isEmpty())
        QMessageBox::critical (this, title,message);
    if(recall)
        return saveProgramScript();
    else{
        if(!title.isEmpty())
            return false;
        else{
            scriptIsModified = false;
            return true;
        }
    }
}

void ProgramPage::saveProgramParameters(){
    //Always ask the user where to save the information. If as save has already be done, set the save location as the default location
    //for the new save
    QString startUrl = descriptionUrl;
    if(startUrl.isEmpty())
        startUrl = QDir::currentPath() + QDir::separator() + parameters->getProgramName() + QLatin1String(".yaml");
    const QString url = QFileDialog::getSaveFileName(this, tr("Save as…"),startUrl,tr("YAML Files (*.yaml)"));
    //a location has been chosen
    if(!url.isEmpty()){
        //Get the information
        ProgramInformation programInformation;
        programInformation.setProgramName(parameters->getProgramName());
        programInformation.setHelp(help->toPlainText());
        programInformation.setCategory(category);
        QMap<int, QStringList > parameterInformation = parameters->getParameterInformation();
        programInformation.setParameterInformation(parameterInformation);
        //Create the writer and save the data to disk
        DescriptionYamlWriter descriptionWriter;
        descriptionWriter.setProgramInformation(programInformation);
        bool status = descriptionWriter.writeTofile(url);
        if(!status){
            QString message = tr("The file %1 could not be saved possibly because of insufficient file access permissions.").arg(url);
            QMessageBox::critical (this, tr("IO Error!"),message);
            return;
        }
        // Saved: remember where, and what, so a later edit counts as unsaved again.
        descriptionUrl = url;
        descriptionNotSaved = false;
        savedName = programInformation.getProgramName();
        savedHelp = programInformation.getHelp();
        savedParameters = parameterInformation;
    }
}


bool ProgramPage::areParametersModified()const{
    return parameters->isValueModified();
}

bool ProgramPage::isDescriptionModified()const{
    return (parameters->isDescriptionModified() || helpIsModified);
}

bool ProgramPage::isDescriptionModifiedAndNotSaved()const{
    if(!isDescriptionModified())
        return false;
    if(descriptionNotSaved)
        return true;
    // Saved once: unsaved again if it differs from what was saved.
    return parameters->getProgramName() != savedName
            || help->toPlainText() != savedHelp
            || parameters->getParameterInformation() != savedParameters;
}

void ProgramPage::nameChanged(const QString& name){
    QString message;
    QString title;

    //If a call to saveProgram has been made, the check on the script has already be done.
    if(programName != parameters->getProgramName()){
        //Warn the programPage that the name has indeed been modified.
        parameters->programNameChanged();
        programName = parameters->getProgramName();

        //in expert mode, update the script
        if(expertMode){
            //find the file corresponding to the program name
            QString path = NdManagerUtils::findExecutable(name);

            if(!path.isNull()){
                message = loadScript(path);
                if(!message.isEmpty())
                    title = tr("IO Error!");
            }
            else{
                message =  tr("The file %1 could not be found in your PATH.").arg(name);
                title = tr("IO Error!");
                setScriptEditable(true);
                scriptView->clear();
                //Setting the content of the KTextEdit (named script) will trigger a scriptModified and therefore set scriptIsModified to true. The initial load of the script
                //should no be considered as a modification.
                scriptIsModified = false;
            }
        }
    }

    //will update the left iconList
    emit programNameChanged(this,name,message,title);
}

void ProgramPage::tabChange(int index){
    QWidget *w = tabWidget->widget(index);
    if(w == scriptView){
        emit scriptShown(scriptView);
    } else {
        emit scriptHidden();
    }
}

void ProgramPage::removeProgram(){
    emit programToRemove(this);
}


