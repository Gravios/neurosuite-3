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

// include files for QT
#include <QCursor>

#include <QEvent>


#include <QTextStream>
#include <QList>
#include <QPixmap>
#include <QFileDialog>
#include <QMessageBox>
#include <QStatusBar>
#include <QProcess>
#include <QMenu>
#include <QMenuBar>
#include <QActionGroup>
#include <QDebug>
#include <QSettings>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QCoreApplication>
#include <QDate>
#include <stdexcept>
#include <QPointer>
#include <QTimer>

// application specific includes
#include "ndmanager.h"

#include <klustersshared/theme.h>
#include <QDialog>
#include <QRegularExpression>
#include <QFileInfo>
#include <QDir>
#include <qrecentfileaction.h>
#include "queryinputdialog.h"
#include "queryoutputdialog.h"
#include "qhelpviewer.h"
#include "config-ndmanager.h"
#include "yamlformat.h"   // emitWithLayout: the template is written with its comments
#include "unitsidecar.h"   // the per-clustering cluster-information files Klusters writes
#include <QListWidget>
#include <QDialogButtonBox>
#include <QVBoxLayout>
#include <QLabel>
#include <QDateTime>
#include <QLocale>
#include <algorithm>
#include <QSet>
#include <fstream>
#include <iterator>
#include <yaml-cpp/yaml.h>
#include "sessiontemplate.h"
#include "templatedialogs.h"
#include <QDirIterator>
#include <QPair>
#include <string>
#include <utility>
#include <vector>


ndManager::ndManager()
    :QMainWindow(0),
      mainDock(0),
      importedFile(false),
      newFile(false),
      parameterView(0),
      managerView(0L)
{

    setObjectName("NDManager");
    mMainToolBar = new QToolBar();
    mMainToolBar->setObjectName("maintoolbar");

    addToolBar(mMainToolBar);

    //Create a ndManagereDoc which will hold the document manipulated by the application.
    doc = new ndManagerDoc(this);

    //Setup the actions
    setupActions();

    initStatusBar();
    //Disable some actions at startup (see the ndManager.rc file)
    slotStateChanged("initState");

    slotViewStatusBar();
    readSettings();
}

ndManager::~ndManager(){
    //Clear the memory by deleting all the pointers
    delete doc;
    delete mainDock;
}

void ndManager::closeEvent(QCloseEvent *event)
{
    if (!queryClose()) {
        event->ignore();
        return;
    }
    QSettings settings;
    settings.beginGroup("geometry");
    settings.setValue("geometry", saveGeometry());
    settings.setValue("windowState", saveState());
    settings.endGroup();
    settings.sync();
    QMainWindow::closeEvent(event);
}


void ndManager::setupActions()
{
    //File Menu
    QMenu *fileMenu = menuBar()->addMenu(tr("&File"));

    mNewAction = fileMenu->addAction(tr("&New…"));
    mNewAction->setIcon(QPixmap(":/shared-icons/document-new"));
    mNewAction->setShortcut(QKeySequence::New);
    connect(mNewAction, &QAction::triggered, this, &ndManager::slotNewFile);

    mNewFromTemplateAction = fileMenu->addAction(tr("New from Project Te&mplate…"));
    mNewFromTemplateAction->setIcon(QPixmap(":/shared-icons/document-new"));
    mNewFromTemplateAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
    mNewFromTemplateAction->setToolTip(tr("Create a session parameter file from the project template, "
                                          "with every plugin parameter and its documentation"));
    connect(mNewFromTemplateAction, &QAction::triggered, this, &ndManager::slotNewFromTemplate);


    mOpenAction = fileMenu->addAction(tr("&Open…"));
    mOpenAction->setIcon(QPixmap(":/shared-icons/document-open"));
    mOpenAction->setShortcut(QKeySequence::Open);
    connect(mOpenAction, &QAction::triggered, this, &ndManager::slotFileOpen);

    mFileOpenRecent = new QRecentFileAction(this);
    QSettings settings;
    mFileOpenRecent->setRecentFiles(settings.value(QLatin1String("Recent Files"),QStringList()).toStringList());
    fileMenu->addAction(mFileOpenRecent);
    connect(mFileOpenRecent, &QRecentFileAction::recentFileSelected, this, &ndManager::slotFileOpenRecent);
    connect(mFileOpenRecent, &QRecentFileAction::recentFileListChanged, this, &ndManager::slotSaveRecentFiles);

    mUseTemplateAction = fileMenu->addAction(tr("Use &Template…"));
    connect(mUseTemplateAction, &QAction::triggered, this, &ndManager::slotImport);

    fileMenu->addSeparator();
    mSaveAction = fileMenu->addAction(tr("Save…"));
    mSaveAction->setIcon(QPixmap(":/shared-icons/document-save"));
    mSaveAction->setShortcut(QKeySequence::Save);
    connect(mSaveAction, &QAction::triggered, this, &ndManager::slotSave);

    mSaveAsAction = fileMenu->addAction(tr("&Save As…"));
    mSaveAsAction->setIcon(QPixmap(":/shared-icons/document-save-as"));
    mSaveAsAction->setShortcut(QKeySequence::SaveAs);
    connect(mSaveAsAction, &QAction::triggered, this, &ndManager::slotSaveAs);


    mSaveAsDefaultAction = fileMenu->addAction(tr("Save as &Default"));
    connect(mSaveAsDefaultAction, &QAction::triggered, this, &ndManager::slotSaveDefault);

    fileMenu->addSeparator();
    mExportTemplateAction = fileMenu->addAction(tr("E&xport Session as Template…"));
    mExportTemplateAction->setToolTip(tr("Save chosen sections of this session (groups, plugins, display, …) "
                                         "as a template for other sessions"));
    connect(mExportTemplateAction, &QAction::triggered, this, &ndManager::slotExportTemplate);

    mApplyTemplateAction = fileMenu->addAction(tr("Appl&y Template to Session…"));
    mApplyTemplateAction->setToolTip(tr("Replace chosen sections of this session with a template's"));
    connect(mApplyTemplateAction, &QAction::triggered, this, &ndManager::slotApplyTemplate);

    fileMenu->addSeparator();

    // Pipeline file actions — separate from the main Save flow because
    // pipelines are independent artefacts (`<session>.ndm.<n>.pipeline`)
    // not part of the session YAML.
    mSavePipelineAction = fileMenu->addAction(tr("Save &Pipeline"));
    mSavePipelineAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_P));
    mSavePipelineAction->setToolTip(tr("Save the Pipeline Designer graph to "
                                       "<session>.ndm.default.pipeline"));
    connect(mSavePipelineAction, &QAction::triggered, this, &ndManager::slotSavePipeline);

    mSavePipelineAsAction = fileMenu->addAction(tr("Save Pipeline &As…"));
    mSavePipelineAsAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_P));
    mSavePipelineAsAction->setToolTip(tr("Save the Pipeline Designer graph under a "
                                          "user-chosen name"));
    connect(mSavePipelineAsAction, &QAction::triggered, this, &ndManager::slotSavePipelineAs);

    mLoadPipelineAction = fileMenu->addAction(tr("Load Pipeline…"));
    mLoadPipelineAction->setToolTip(tr("Load a *.pipeline file into the Pipeline Designer"));
    connect(mLoadPipelineAction, &QAction::triggered, this, &ndManager::slotLoadPipeline);

    mReloadAction = fileMenu->addAction(tr("&Reload"));
    mReloadAction->setShortcut(Qt::Key_F5);
    connect(mReloadAction, &QAction::triggered, this, &ndManager::slotReload);


    fileMenu->addSeparator();


    mCloseAction = fileMenu->addAction(tr("Close"));
    mCloseAction->setIcon(QPixmap(":/shared-icons/document-close"));
    mCloseAction->setShortcut(QKeySequence::Close);
    connect(mCloseAction, &QAction::triggered, this, &ndManager::slotFileClose);


    fileMenu->addSeparator();

    mQuitAction = fileMenu->addAction(tr("Quit"));
    mQuitAction->setIcon(QPixmap(":/shared-icons/window-close"));
    mQuitAction->setShortcut(QKeySequence::Quit);
    connect(mQuitAction, &QAction::triggered, this, &QWidget::close);


    QMenu *actionMenu = menuBar()->addMenu(tr("&Actions"));
    mQueryAction = actionMenu->addAction(tr("&Query…"));
    mQueryAction->setStatusTip(tr("List a value (a path such as acquisitionSystem/samplingRate) "
                                  "from every YAML parameter file under a directory"));
    connect(mQueryAction, &QAction::triggered, this, &ndManager::slotQuery);

    mDiscoverPluginsAction = actionMenu->addAction(tr("Discover &Plugins"));
    mDiscoverPluginsAction->setStatusTip(
        tr("Scan $NDM_PLUGIN_PATH and $PATH for ndm_* plugins and add any that self-describe"));
    connect(mDiscoverPluginsAction, &QAction::triggered, this, &ndManager::slotDiscoverPlugins);

    mRecordUnitsAction = actionMenu->addAction(tr("&Record Curated Units…"));
    mRecordUnitsAction->setStatusTip(
        tr("Fill the Units table from the cluster information Klusters saved with each "
           "clustering, once its curation is finished"));
    connect(mRecordUnitsAction, &QAction::triggered, this, &ndManager::slotRecordCuratedUnits);

    //mProcessingManager = actionMenu->addAction(tr("Show Processing Manager"));

    QMenu *settingsMenu = menuBar()->addMenu(tr("&Settings"));

    //Settings
    mExpertMode = settingsMenu->addAction(tr("&Expert Mode"));
    mExpertMode->setCheckable(true);
    connect(mExpertMode, &QAction::triggered, this, &ndManager::slotExpertMode);
    settingsMenu->addSeparator();

    settings.beginGroup("General");
    if ( settings.contains("expertMode")) mExpertMode->setChecked(settings.value("expertMode").toBool());
	 else mExpertMode->setChecked(true);
    settings.endGroup();

    // Appearance: suite-wide light/dark/system theme. ndmanager has no page-based
    // preferences dialog, so the control lives here as a Settings submenu.
    settingsMenu->addSeparator();
    QMenu* themeMenu = settingsMenu->addMenu(tr("&Theme"));
    QActionGroup* themeGroup = new QActionGroup(this);
    themeGroup->setExclusive(true);
    const neurosuite::Theme currentTheme = neurosuite::loadThemePreference();
    const neurosuite::Theme themeChoices[] = {
        neurosuite::Theme::System, neurosuite::Theme::Light, neurosuite::Theme::Dark };
    for (const neurosuite::Theme t : themeChoices) {
        QAction* themeAction = themeMenu->addAction(neurosuite::themeDisplayName(t));
        themeAction->setCheckable(true);
        themeAction->setActionGroup(themeGroup);
        themeAction->setChecked(t == currentTheme);
        connect(themeAction, &QAction::triggered, this, [t]() {
            neurosuite::saveThemePreference(t);
            neurosuite::applyTheme(t);
        });
    }
    settingsMenu->addSeparator();

    viewMainToolBar = settingsMenu->addAction(tr("Show Main Toolbar"));

    viewMainToolBar->setCheckable(true);
    viewMainToolBar->setChecked(true);
    connect(viewMainToolBar,&QAction::triggered, this,&ndManager::slotViewMainToolBar);


    viewStatusBar = settingsMenu->addAction(tr("Show StatusBar"));
    viewStatusBar->setCheckable(true);
    connect(viewStatusBar,&QAction::triggered, this,&ndManager::slotViewStatusBar);
    viewStatusBar->setChecked(true);

    QMenu *helpMenu = menuBar()->addMenu(tr("Help"));
    QAction *handbook = helpMenu->addAction(tr("Handbook"));
    handbook->setShortcut(Qt::Key_F1);
    connect(handbook,&QAction::triggered, this,&ndManager::slotHanbook);

    QAction *about = helpMenu->addAction(tr("About"));
    connect(about,&QAction::triggered, this,&ndManager::slotAbout);

    mMainToolBar->addAction(mNewAction);
    mMainToolBar->addAction(mOpenAction);
    mMainToolBar->addAction(mSaveAction);

    resize(800,600);
}

void ndManager::initStatusBar()
{
    statusBar()->showMessage(tr("Ready."));
}


void ndManager::slotStatusMsg(const QString &text)
{
    ///////////////////////////////////////////////////////////////////
    // change status message permanently
    statusBar()->clearMessage();
    statusBar()->showMessage(text);
}

void ndManager::slotViewMainToolBar()
{
    slotStatusMsg(tr("Toggle the main toolbar…"));
    mMainToolBar->setVisible(viewMainToolBar->isChecked());
    slotStatusMsg(tr("Ready."));
}


void ndManager::slotViewStatusBar()
{
    slotStatusMsg(tr("Toggle the statusbar…"));
    ///////////////////////////////////////////////////////////////////
    //turn Statusbar on or off
    statusBar()->setVisible(viewStatusBar->isChecked());

    slotStatusMsg(tr("Ready."));
}


bool ndManager::rejectXmlFile(const QString& url)
{
    if(QFileInfo(url).suffix().compare(QLatin1String("xml"), Qt::CaseInsensitive) != 0)
        return false;
    QMessageBox::critical(this, tr("XML parameter file"),
                          tr("%1 is an XML parameter file. ndmanager reads and writes YAML only.\n\n"
                             "Convert it first with\n\n    ndm_xml2yaml %1\n\n"
                             "and open the .yaml file it writes.").arg(url));
    return true;
}

int ndManager::saveMovingGroups(const std::function<int()>& save)
{
    int status = save();
    if(status == ndManagerDoc::GROUP_MOVES_NEEDED){
        const auto answer = QMessageBox::question(this, tr("Move spike group directories?"),
            tr("This session keeps each spike group's files in a directory named after its probe "
               "(units/probe_<n>/spk_group_<g>/).  The probe layout now puts these groups on other probes:\n\n%1\n\n"
               "Move their directories, then save?  (No: nothing is saved.)").arg(doc->groupMovesDescription()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if(answer != QMessageBox::Yes)
            return status;
        doc->confirmGroupMoves();
        status = save();
    }
    if(status == ndManagerDoc::GROUP_MOVES_REFUSED)
        QMessageBox::critical(this, tr("Not saved"),
            tr("The probe layout puts spike groups on other probes, and their directories cannot be moved:\n\n%1\n\n"
               "Nothing was saved.").arg(doc->groupMovesDescription()));
    return status;
}

static bool reportedByMoves(int status)
{
    return status == ndManagerDoc::GROUP_MOVES_NEEDED || status == ndManagerDoc::GROUP_MOVES_REFUSED;
}

QString ndManager::askSaveFileName(const QString& caption, const QString& start)
{
    QFileDialog dialog(this, caption);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setNameFilters(QStringList() << tr("YAML files (*.yaml *.yml)"));
    dialog.setDefaultSuffix(QStringLiteral("yaml"));
    const QFileInfo startInfo(start);
    if(startInfo.isDir())
        dialog.setDirectory(startInfo.absoluteFilePath());
    else if(!start.isEmpty()){
        dialog.setDirectory(startInfo.absolutePath());
        dialog.selectFile(startInfo.fileName());
    }
    if(dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
        return QString();

    // ndmanager writes YAML only: give any other name the .yaml suffix.  The
    // dialog confirmed an overwrite (if any) for the name before that, so ask
    // again when the final name is a different, existing file.
    const QString chosen = dialog.selectedFiles().constFirst();
    const QString suffix = QFileInfo(chosen).suffix().toLower();
    if(suffix == QLatin1String("yaml") || suffix == QLatin1String("yml"))
        return chosen;
    const QString url = chosen + QLatin1String(".yaml");
    if(QFileInfo::exists(url) &&
       QMessageBox::question(this, caption, tr("%1 already exists. Do you want to replace it?").arg(url),
                             QMessageBox::Yes|QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return QString();
    return url;
}

void ndManager::slotFileOpen()
{
    slotStatusMsg(tr("Opening file…"));

    QSettings settings;
    const QString url=QFileDialog::getOpenFileName(this, tr("Open File…"),settings.value("CurrentDirectory").toString(),
                                                   tr("Parameter File (*.yaml *.yml);;All files (*)") );
    if(!url.isEmpty()) {
        QDir CurrentDir;
        settings.setValue("CurrentDirectory", CurrentDir.absoluteFilePath(url));
        openDocumentFile(url);
    }

    slotStatusMsg(tr("Ready."));
}

void ndManager::slotFileOpenRecent(const QString& url){
    slotStatusMsg(tr("Opening file…"));

    openDocumentFile(url);

    slotStatusMsg(tr("Ready."));
}

// The project template (templates/template.yaml in the sources, installed as
// <datadir>/ndmanager/templates/session-template.yaml).  $NEUROSUITE_SESSION_TEMPLATE
// names another file; next to the executable covers a relocated install.
static QString locateSessionTemplate()
{
    const QString env = QString::fromLocal8Bit(qgetenv("NEUROSUITE_SESSION_TEMPLATE"));
    if (!env.isEmpty() && QFileInfo(env).isFile()) return env;
    const QString rel = QStringLiteral("ndmanager/templates/session-template.yaml");
    const QString found = QStandardPaths::locate(QStandardPaths::GenericDataLocation, rel);
    if (!found.isEmpty()) return found;
    const QString beside = QDir::cleanPath(QCoreApplication::applicationDirPath()
                                           + QStringLiteral("/../share/") + rel);
    return QFileInfo(beside).isFile() ? beside : QString();
}

void ndManager::slotNewFromTemplate(){
    slotStatusMsg(tr("Creating a session from the project template…"));
    QSettings settings;

    QString templatePath = locateSessionTemplate();
    if (templatePath.isEmpty()) {
        QMessageBox::information(this, tr("Project template not found"),
            tr("The project template (session-template.yaml) is not installed.\n\n"
               "Choose the template to use, e.g. templates/template.yaml in the neurosuite-3 sources."));
        templatePath = QFileDialog::getOpenFileName(this, tr("Choose the Project Template"), QString(),
                                                    tr("YAML files (*.yaml *.yml);;All files (*.*)"));
        if (templatePath.isEmpty()) { slotStatusMsg(tr("Ready.")); return; }
    }

    // "CurrentDirectory" holds the last file opened; start next to it.
    const QFileInfo last(settings.value("CurrentDirectory").toString());
    const QString startDir = last.isDir() ? last.absoluteFilePath()
                           : (last.fileName().isEmpty() ? QDir::currentPath() : last.absolutePath());
    // A .yaml suffix is added when missing, and replacing an existing file
    // the dialog did not confirm is asked about.
    const QString target = askSaveFileName(tr("New Session Parameter File"),
                                           QDir(startDir).filePath(QStringLiteral("session.yaml")));
    if (target.isEmpty()) { slotStatusMsg(tr("Ready.")); return; }
    if (mainDock && QFileInfo(target) == QFileInfo(doc->url())) {
        QMessageBox::critical(this, tr("Error!"), tr("%1 is the parameter file open in this window; "
                                                     "choose another name.").arg(target));
        slotStatusMsg(tr("Ready."));
        return;
    }

    // The template as it is -- its comments document every parameter and keep
    // the optional ones commented out -- with today's date filled in.
    const std::string text = yamlformat::readText(templatePath.toStdString());
    std::string out;
    try {
        YAML::Node doc_ = YAML::Load(text);
        if (!doc_.IsMap()) throw std::runtime_error("the file is not a YAML mapping");
        YAML::Node gi = doc_["generalInfo"];
        if (gi.IsMap() && (!gi["date"] || gi["date"].IsNull()))
            gi["date"] = QDate::currentDate().toString(Qt::ISODate).toStdString();
        out = yamlformat::emitWithLayout(doc_, text);
    } catch (const std::exception& e) {
        QMessageBox::critical(this, tr("Error!"), tr("The project template %1 could not be read:\n\n%2")
                              .arg(templatePath, QString::fromLocal8Bit(e.what())));
        slotStatusMsg(tr("Ready."));
        return;
    }

    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(out.data(), static_cast<qint64>(out.size())) != static_cast<qint64>(out.size()) ||
        !file.commit()) {
        QMessageBox::critical(this, tr("Error!"), tr("The new parameter file %1 could not be written:\n\n%2")
                              .arg(target, file.errorString()));
        slotStatusMsg(tr("Ready."));
        return;
    }
    settings.setValue("CurrentDirectory", QFileInfo(target).absoluteFilePath());

    // Opens it here, or in a new window when a session is already open.
    openDocumentFile(target);
    slotStatusMsg(tr("Ready."));
}

void ndManager::slotNewFile(){
    slotStatusMsg(tr("Initializing new file…"));

    //If no document is open already, create a new parameter file.
    if(!mainDock){
        QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
        newFile = true;
        int returnStatus = doc->newDocument();
        if(returnStatus == ndManagerDoc::PARSE_ERROR){
            QApplication::restoreOverrideCursor();
            QMessageBox::critical (this, tr("Error!"),
                               tr("The new parameter file could not be initialized:\n\n%1")
                               .arg(doc->parseError()));
            resetState();
            return;
        }

        const QString url = QDir::currentPath()+QDir::separator() + "Untitled";
        doc->rename(url);
        filePath = url;
        setWindowTitle(url);
        QApplication::restoreOverrideCursor();
    }
    //Open a new instance of the application with a new document.
    else{
        startInstance(QStringList() << QStringLiteral("--new"));
    }
    slotStatusMsg(tr("Ready."));
}

void ndManager::newDocumentFile()
{
    slotNewFile();
}

bool ndManager::startInstance(const QStringList& arguments)
{
    // This executable, not whatever "ndmanager" is first on $PATH (an
    // installed copy, or nothing at all when run from the build tree).
    const QString program = QCoreApplication::applicationFilePath();
    if(QProcess::startDetached(program, arguments))
        return true;
    QMessageBox::critical(this, tr("Error!"),
                          tr("A new ndmanager window could not be started:\n\n%1 %2")
                          .arg(program, arguments.join(QLatin1Char(' '))));
    return false;
}

void ndManager::openDocumentFile(const QString& url)
{
    slotStatusMsg(tr("Opening file…"));

    // filePath names the document open in this window: it changes only when
    // url is opened here, never for a file handed to another instance.
    QFileInfo file(url);
    if(!file.exists()){
        QString title = tr("File not found: %1").arg(url);
        const int answer = QMessageBox::question(this,title, tr("The selected file no longer exists. Do you want to remove it from the list of recent opened files ?"), QMessageBox::Yes|QMessageBox::No);
        if(answer == QMessageBox::Yes){
            mFileOpenRecent->removeRecentFile(url);
        } else  {
            mFileOpenRecent->addRecentFile(url); //hack, unselect the item
        }
        slotStatusMsg(tr("Ready."));
        return;
    }
    //Check if the file exists
    if(!QFile::exists(url)){
        QMessageBox::critical (this, tr("Error!"),tr("The selected file does not exist."));
        mFileOpenRecent-> removeRecentFile(url);
        return;
    }
    if(rejectXmlFile(url)){
        slotStatusMsg(tr("Ready."));
        return;
    }

    QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));

    //If no document is open already, open the document asked.
    if(!mainDock){
        mFileOpenRecent->addRecentFile(url);

        //Open the file (that will also initialize the document)
        int returnStatus = doc->openDocument(url);
        if(returnStatus == ndManagerDoc::PARSE_ERROR){
            QApplication::restoreOverrideCursor();
            QMessageBox::critical (this, tr("Error!"),
                                   tr("The selected parameter file could not be initialized:\n\n%1\n\n%2")
                                   .arg(url, doc->parseError()));
            //close the document
            doc->closeDocument();
            filePath.clear();
            resetState();
            return;
        }

        filePath = url;
        setWindowTitle(url);
        QApplication::restoreOverrideCursor();
    }
    // check, if this document is already open. If yes, do not do anything
    else{
        QString path = doc->url();

        //A template opened as a model is not that file: open it for real
        //in a new instance.
        if(path == url && !importedFile){
            mFileOpenRecent->addRecentFile(url); //hack, unselect the item
            QApplication::restoreOverrideCursor();
            return;
        }
        //If the document asked is not the already open. Open a new instance of the application with it.
        else{
            mFileOpenRecent->addRecentFile(url);

            QApplication::restoreOverrideCursor();
            startInstance(QStringList() << url);
        }
    }

    slotStatusMsg(tr("Ready."));
}

void ndManager::createParameterView(QMap<int, QList<int> >& anatomicalGroups,QMap<QString, QMap<int,QString> >& attributes,
                                    QMap<int, QList<int> >& spikeGroups,QMap<int, QMap<QString,QString> >& spikeGroupsInformation,QMap<int, QStringList >& units,
                                    GeneralInformation& generalInformation,QMap<QString,double>& acquisitionSystemInfo,QMap<QString,double>& videoInformation,
                                    QList<FileInformation>& files,QList<ChannelColors>& channelColors,QMap<int,int>& channelOffsets,
                                    NeuroscopeVideoInfo& neuroscopeVideoInfo,QList<ProgramInformation>& programs,
                                    double lfpRate,float screenGain,int nbSamples,int peakSampleIndex,const QString& traceBackgroundImage){

    //Create the mainDock (parameter view)
    delete mainDock;
    mainDock = new QDockWidget(tr("Parameters"));

    parameterView = new ParameterView(this,*doc,mainDock,"ParameterView",mExpertMode->isChecked());

    connect(parameterView, &ParameterView::nbSpikeGroupsHasBeenModified, this, &ndManager::nbSpikeGroupsModified);
    connect(parameterView, &ParameterView::fileHasBeenModified, this, &ndManager::fileModification);
    //connect(parameterView,SIGNAL(scriptListHasBeenModified(QStringList)),this,SLOT(scriptModification(QStringList)));



    parameterView->initialize(anatomicalGroups,attributes,spikeGroups,spikeGroupsInformation,units,generalInformation,
                              acquisitionSystemInfo,videoInformation,files,channelColors,channelOffsets,neuroscopeVideoInfo,programs,lfpRate,screenGain,nbSamples,peakSampleIndex,traceBackgroundImage);

    mainDock->setWidget(parameterView);
    //allow dock on the Bottom side only
    setCentralWidget(parameterView); // central widget in a KDE mainwindow <=> setMainWidget
    //Enable some actions now that a document is open (see the klustersui.rc file)
    slotStateChanged("documentState");

}

void ndManager::slotImport(){
    slotStatusMsg(tr("importing file as model…"));

    QSettings settings;
    const QString url = QFileDialog::getOpenFileName(this, tr("Import file as model…"),settings.value("CurrentDirectory").toString(),
                                                     tr("Parameter File (*.yaml *.yml);;All files (*)") );
    if(url.isEmpty()) {
        slotStatusMsg(tr("Ready."));
        return;
    }
    QDir CurrentDir;
    settings.setValue("CurrentDirectory", CurrentDir.absoluteFilePath(url));
    openModelFile(url);
}

void ndManager::openModelFile(const QString& url){
    slotStatusMsg(tr("importing file as model…"));
    if(!QFileInfo(url).isFile()){
        QMessageBox::critical(this, tr("Error!"), tr("The template %1 does not exist.").arg(url));
        slotStatusMsg(tr("Ready."));
        return;
    }
    if(rejectXmlFile(url)){
        slotStatusMsg(tr("Ready."));
        return;
    }

    //A document is already open: the model goes to a new instance, this
    //document is left as it is.
    if(mainDock){
        startInstance(QStringList() << QStringLiteral("--model") << url);
        slotStatusMsg(tr("Ready."));
        return;
    }

    QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
    const int returnStatus = doc->openModel(url);
    if(returnStatus != ndManagerDoc::OK){
        QApplication::restoreOverrideCursor();
        QMessageBox::critical (this, tr("Error!"),
                               tr("The selected parameter file could not be initialized:\n\n%1\n\n%2")
                               .arg(url, doc->parseError()));
        doc->closeDocument();
        filePath.clear();
        resetState();
        slotStatusMsg(tr("Ready."));
        return;
    }

    //The model is never written back: Save asks for a new name.
    importedFile = true;
    importedFileUrl = url;
    filePath = url;
    setWindowTitle(tr("%1 [template, not saved]").arg(url));
    QApplication::restoreOverrideCursor();
    slotStatusMsg(tr("Ready."));
}

bool ndManager::confirmCloseDocument(){
    return askToSaveEdits(true);
}

bool ndManager::askToSaveEdits(bool includeSession){
    //check first if some scripts have been modified
    const QStringList scriptModified = parameterView->modifiedScripts();
    for (const QString& name : scriptModified) {
        switch(QMessageBox::question(this,tr("Plugin modification"),tr("The plugin %1 has been modified, do you want to save the it?").arg(name),QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel)){
        case QMessageBox::Save://<=> Save
            if(!parameterView->saveScript(name)){
                QMessageBox::critical(this, tr("IO Error!"),tr("The plugin %1 could not be saved.").arg(name));
                return false;
            }
            break;
        case QMessageBox::Discard://<=> Discard
            break;
        case QMessageBox::Cancel:
            return false;
        default: break;
        }
    }

    //check if some descriptions have been modified
    const QStringList programModified = parameterView->modifiedProgramDescription();
    for (const QString& name : programModified) {
        switch(QMessageBox::question(this,tr("Program description modification"),tr("The description of the program %1 has been modified, do you want to save the it?").arg(name),QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel)){
        case QMessageBox::Save://<=> Save
            parameterView->saveProgramDescription(name);
            break;
        case QMessageBox::Discard://<=> Discard
            break;
        case QMessageBox::Cancel:
            return false;
        default: break;
        }
    }

    //if at least one parameter has been modified, prompt the user to save the information
    if(includeSession && parameterView->isSessionModified()){
        switch(QMessageBox::question(this,tr("Parameters modification"),tr("Some parameters have changed, do you want to save the parameter file?"),QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel)){
        case QMessageBox::Save://<=> Save
            // A cancelled Save As dialog or a failed write keeps the document open.
            if(!slotSave())
                return false;
            break;
        case QMessageBox::Discard://<=> Discard
            break;
        case QMessageBox::Cancel:
            return false;
        default: break;
        }
    }

    // Pipeline designer edits live in <session>.ndm.default.pipeline, which a
    // session save does not write: ask about them separately.
    if(parameterView->isPipelineModified()){
        switch(QMessageBox::question(this,tr("Pipeline modification"),
                                     tr("The pipeline graph has changed, do you want to save it as the default pipeline?"),
                                     QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel)){
        case QMessageBox::Save:
            // Refuses (with a message) until the session has a file of its
            // own, and reports a failed write: either way keep the document.
            if(!parameterView->savePipelineDefault())
                return false;
            break;
        case QMessageBox::Discard:
            break;
        case QMessageBox::Cancel:
            return false;
        default: break;
        }
    }
    return true;
}

bool ndManager::closeCurrentDocument(){
    if(doc == 0 || mainDock == 0L)
        return true;
    if(!confirmCloseDocument())
        return false;
    discardCurrentDocument();
    return true;
}

void ndManager::discardCurrentDocument(){
    delete parameterView;
    parameterView = 0;
    //close the document
    doc->closeDocument();
    //Delete the main view
    delete mainDock;
    mainDock = 0L;
    resetState();
}

void ndManager::slotFileClose(){
    closeCurrentDocument();
}

bool ndManager::queryClose()
{
    if(doc == 0 || mainDock == 0L)
        return true;
    if(!confirmCloseDocument())
        return false;
    //close the document
    doc->closeDocument();
    return true;
}

bool ndManager::slotSave(){
    bool saved = false;
    slotStatusMsg(tr("Saving…"));
    //if  the current file is new or was initially imported, it has to be saved under a new name
    if(importedFile || newFile){
        QString initialPath;
        if(newFile)
            initialPath = QDir::currentPath();
        else{
            QString currentUrl =  doc->url();
            initialPath = QFileInfo(currentUrl).absolutePath();
        }

        const QString url = askSaveFileName(tr("Save as…"), initialPath);
        if(!url.isEmpty()){
            QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
            const int saveStatus = saveMovingGroups([&]{ return static_cast<int>(doc->saveAs(url)); });
            QApplication::restoreOverrideCursor();
            if(reportedByMoves(saveStatus)){
                // reported (or declined) in saveMovingGroups
            } else if(saveStatus != ndManagerDoc::OK){
                QMessageBox::critical(this, tr("IO Error!"),tr("The file %1 could not be saved possibly because of insufficient file access permissions."
                                                               " You may consider saving your session file to another location.").arg(url));
            } else {
                filePath = url;
                setWindowTitle(url);
                importedFile = false;
                newFile = false;
                mReloadAction->setEnabled(true);
                saved = true;
            }
        }
    }
    else{
        //Save the parameter file
        const int saveStatus = saveMovingGroups([&]{ return static_cast<int>(doc->save()); });
        if(reportedByMoves(saveStatus)){
            // reported (or declined) in saveMovingGroups
        } else if(saveStatus != ndManagerDoc::OK){
            QMessageBox::critical(this, tr("IO Error!"),tr("The current file could not be saved possibly because of insufficient file access permissions."
                                                           " You may consider saving your session file to another location using the Save As entry in the File menu."));
        } else {
            saved = true;
        }
    }
    slotStatusMsg(tr("Ready."));
    return saved;
}

bool ndManager::slotSaveAs(){
    bool saved = false;
    slotStatusMsg(tr("Saving as…"));

    //Save the parameter file
    const QString url = askSaveFileName(tr("Save as…"), doc->url());
    if(!url.isEmpty()){
        const int saveStatus = saveMovingGroups([&]{ return static_cast<int>(doc->saveAs(url)); });
        if(reportedByMoves(saveStatus)){
            // reported (or declined) in saveMovingGroups
        } else if(saveStatus != ndManagerDoc::OK){
            QMessageBox::critical(this, tr("IO Error!"), tr("The file %1 could not be saved possibly because of insufficient file access permissions.").arg(url));
        } else {
            filePath = url;
            setWindowTitle(url);

            importedFile = false;
            newFile = false;
            mReloadAction->setEnabled(true);
            saved = true;
        }
    }
    slotStatusMsg(tr("Ready."));
    return saved;
}
void ndManager::resetState(){
    //Disable some actions when no document is open (see the klustersui.rc file)
    slotStateChanged("initState");
    setWindowTitle("");
    importedFile = false;
    newFile = false;
    managerView = 0L;
}

void ndManager::slotSaveDefault(){
    slotStatusMsg(tr("Saving as default…"));
    const int saveStatus = doc->saveDefault();
    if(saveStatus != ndManagerDoc::OK){
        QMessageBox::critical(this, tr("IO Error!"),tr("The current file could not be saved as the default parameter file."));
    }
    slotStatusMsg(tr("Ready."));
}

// ── Session templates ───────────────────────────────────────────────────
//
// Both start from the session as Save would write it (ndManagerDoc::writeCopy),
// so unsaved edits are part of what is exported or kept.

namespace {

/** The open session as Save would write it, parsed, with its text (for the
 *  layout of what is written from it).  False with @p error on failure. */
bool sessionSnapshot(ndManagerDoc* doc, YAML::Node& node, std::string& text, QString& error)
{
    QTemporaryDir dir;
    if (!dir.isValid()) { error = QObject::tr("no temporary directory"); return false; }
    const QString path = dir.filePath(QStringLiteral("session.yaml"));
    if (doc->writeCopy(path) != ndManagerDoc::OK) {
        error = QObject::tr("the session could not be written to a temporary file");
        return false;
    }
    text = yamlformat::readText(path.toStdString());
    try {
        node = YAML::Load(text);
    } catch (const std::exception& e) {
        error = QString::fromLocal8Bit(e.what());
        return false;
    }
    if (!node.IsMap()) { error = QObject::tr("the session is not a YAML mapping"); return false; }
    return true;
}

} // namespace

void ndManager::slotExportTemplate(){
    if(mainDock == 0L || parameterView == 0)
        return;
    slotStatusMsg(tr("Exporting the session as a template…"));

    YAML::Node session;
    std::string text;
    QString error;
    if (!sessionSnapshot(doc, session, text, error)) {
        QMessageBox::critical(this, tr("Error!"), tr("The template could not be made:\n\n%1").arg(error));
        slotStatusMsg(tr("Ready."));
        return;
    }
    QStringList sections;
    for (const std::string& sec : sessiontemplate::sectionsOf(session))
        sections << QString::fromStdString(sec);

    ExportTemplateDialog dialog(sections, QFileInfo(doc->url()).completeBaseName(), this);
    if (dialog.exec() != QDialog::Accepted) {
        slotStatusMsg(tr("Ready."));
        return;
    }
    const QString target = dialog.path();
    if (QFileInfo(target) == QFileInfo(doc->url())) {
        QMessageBox::critical(this, tr("Error!"), tr("%1 is this session's parameter file; "
                                                     "choose another file for the template.").arg(target));
        slotStatusMsg(tr("Ready."));
        return;
    }
    if (QFileInfo::exists(target) &&
            QMessageBox::question(this, tr("Replace template?"), tr("%1 already exists. Replace it?").arg(target),
                                  QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes) {
        slotStatusMsg(tr("Ready."));
        return;
    }

    sessiontemplate::Meta meta;
    meta.name = dialog.name().toStdString();
    meta.description = dialog.description().toStdString();
    meta.createdFrom = QFileInfo(doc->url()).fileName().toStdString();
    meta.created = QDate::currentDate().toString(Qt::ISODate).toStdString();
    std::vector<std::string> chosen;
    for (const QString& sec : dialog.sections()) chosen.push_back(sec.toStdString());

    std::string out;
    try {
        // In the session's layout: its comments and inline lists carry over.
        out = yamlformat::emitWithLayout(sessiontemplate::makeTemplate(session, chosen, meta), text);
    } catch (const std::exception& e) {
        QMessageBox::critical(this, tr("Error!"), tr("The template could not be made:\n\n%1")
                              .arg(QString::fromLocal8Bit(e.what())));
        slotStatusMsg(tr("Ready."));
        return;
    }
    QDir().mkpath(QFileInfo(target).absolutePath());
    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(out.data(), static_cast<qint64>(out.size())) != static_cast<qint64>(out.size()) ||
        !file.commit()) {
        QMessageBox::critical(this, tr("Error!"), tr("The template %1 could not be written:\n\n%2")
                              .arg(target, file.errorString()));
        slotStatusMsg(tr("Ready."));
        return;
    }
    statusBar()->showMessage(tr("Template \"%1\" saved to %2").arg(dialog.name(), target), 6000);
}

void ndManager::slotApplyTemplate(){
    if(mainDock == 0L || parameterView == 0)
        return;
    slotStatusMsg(tr("Applying a template…"));

    // The channel count the session has now (unsaved edits included).
    YAML::Node session;
    std::string text;
    QString error;
    if (!sessionSnapshot(doc, session, text, error)) {
        QMessageBox::critical(this, tr("Error!"), tr("The template could not be applied:\n\n%1").arg(error));
        slotStatusMsg(tr("Ready."));
        return;
    }

    ApplyTemplateDialog dialog(sessiontemplate::channelCount(session), this);
    if (dialog.exec() != QDialog::Accepted) {
        slotStatusMsg(tr("Ready."));
        return;
    }

    // The pages are rebuilt: plugin scripts, descriptions and the pipeline
    // graph not yet saved would be lost.  The session's own unsaved
    // parameters are not: they are in the snapshot and stay unsaved.
    if (!askToSaveEdits(false)) {
        slotStatusMsg(tr("Ready."));
        return;
    }
    // A prompt may have saved something: start from the session as it is now.
    if (!sessionSnapshot(doc, session, text, error)) {
        QMessageBox::critical(this, tr("Error!"), tr("The template could not be applied:\n\n%1").arg(error));
        slotStatusMsg(tr("Ready."));
        return;
    }

    std::vector<std::string> chosen;
    for (const QString& sec : dialog.sections()) chosen.push_back(sec.toStdString());
    std::vector<std::string> skipped;
    std::string merged;
    try {
        const std::string templText = yamlformat::readText(dialog.templatePath().toStdString());
        const YAML::Node templ = YAML::Load(templText);
        // The applied sections in the template's layout (its comments), the
        // rest in the session's.
        merged = yamlformat::emitWithLayout(sessiontemplate::apply(session, templ, chosen, &skipped),
                                            sessiontemplate::layoutAfterApply(text, templText, chosen));
    } catch (const std::exception& e) {
        QMessageBox::critical(this, tr("Error!"), tr("The template %1 could not be read:\n\n%2")
                              .arg(dialog.templatePath(), QString::fromLocal8Bit(e.what())));
        slotStatusMsg(tr("Ready."));
        return;
    }

    const int currentPage = parameterView->currentPage();
    QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
    const int status = doc->applyMerged(merged);
    QApplication::restoreOverrideCursor();
    if (status != ndManagerDoc::OK) {
        QMessageBox::critical(this, tr("Error!"), tr("The template could not be applied:\n\n%1")
                              .arg(status == ndManagerDoc::PARSE_ERROR ? doc->parseError()
                                                                       : tr("it could not be staged")));
        slotStatusMsg(tr("Ready."));
        return;
    }
    // A new view: nothing on disk holds this yet.
    parameterView->markSessionModified();
    parameterView->setCurrentPage(currentPage);

    QStringList applied;
    for (const QString& sec : dialog.sections())
        if (std::find(skipped.begin(), skipped.end(), sec.toStdString()) == skipped.end())
            applied << QString::fromStdString(sessiontemplate::describe(sec.toStdString()).label);
    statusBar()->showMessage(tr("Applied \"%1\": %2. Save to keep it.")
                             .arg(dialog.templateName(), applied.join(QStringLiteral(", "))), 8000);
}

// ── Pipeline-file slots ─────────────────────────────────────────────────
//
// These delegate to ParameterView, which holds both the document URL
// (needed to derive the session base path) and the pipelineDesigner
// page (which carries the graph).  Guard against the no-document state
// since the actions are global and the user might trigger them via
// shortcut before opening anything.

void ndManager::slotSavePipeline(){
    if(!parameterView){
        QMessageBox::information(this, tr("Save Pipeline"),
            tr("Open a session document first."));
        return;
    }
    parameterView->savePipelineDefault();
}

void ndManager::slotSavePipelineAs(){
    if(!parameterView){
        QMessageBox::information(this, tr("Save Pipeline As"),
            tr("Open a session document first."));
        return;
    }
    parameterView->savePipelineAs();
}

void ndManager::slotLoadPipeline(){
    if(!parameterView){
        QMessageBox::information(this, tr("Load Pipeline"),
            tr("Open a session document first."));
        return;
    }
    parameterView->loadPipelineDialog();
}

void ndManager::slotReload(){
    //An Untitled document has no file to reload from (the action is disabled).
    if(mainDock == 0L || newFile)
        return;
    slotStatusMsg(tr("reloading…"));

    //Unsaved changes are lost by a reload: offer to save them, or cancel.
    if(!confirmCloseDocument()){
        slotStatusMsg(tr("Ready."));
        return;
    }

    //A template stays a model (Save keeps asking for a new name); asked
    //after the prompt, as saving a model makes it an ordinary document.
    const bool asModel = importedFile;
    const QString path = asModel ? importedFileUrl : filePath;
    if(!QFileInfo(path).isFile()){
        QMessageBox::critical (this, tr("Sorry!"),tr("The selected parameter file could not be reloaded as it appears to have been removed from disk."));
        slotStatusMsg(tr("Ready."));
        return;
    }

    //Get the current active page index
    const int currentPage = parameterView->currentPage();

    discardCurrentDocument();
    if(asModel)
        openModelFile(path);
    else
        openDocumentFile(path);

    //Raise the previously active page
    if(mainDock != 0L && parameterView != 0)
        parameterView->setCurrentPage(currentPage);

    slotStatusMsg(tr("Ready."));
}

// --- query evaluation (std + yaml-cpp only) ---
// Actions > Query: every node of a YAML document reached by a path of
// '/'-separated segments.  A segment is a map key, the index of a sequence
// element, or '*' for every key of a map / every element of a sequence.
// Each match is stored with its concrete path (e.g. "a/2/b").
static void queryYamlPath(const YAML::Node& node, const std::vector<std::string>& segments,
                          std::size_t index, const std::string& at,
                          std::vector<std::pair<std::string, YAML::Node> >& matches)
{
    if (index == segments.size()) {
        matches.emplace_back(at, node);
        return;
    }
    const std::string& segment = segments[index];
    const std::string prefix = at.empty() ? std::string() : at + "/";
    if (node.IsMap()) {
        for (YAML::const_iterator it = node.begin(); it != node.end(); ++it) {
            if (!it->first.IsScalar())
                continue;
            const std::string key = it->first.Scalar();
            if (segment == "*" || segment == key)
                queryYamlPath(it->second, segments, index + 1, prefix + key, matches);
        }
    } else if (node.IsSequence()) {
        for (std::size_t k = 0; k < node.size(); ++k) {
            const std::string key = std::to_string(k);
            if (segment == "*" || segment == key)
                queryYamlPath(node[k], segments, index + 1, prefix + key, matches);
        }
    }
}

// A matched node as one line of text: a scalar as it is written, anything
// else in YAML flow style.
static std::string queryValueText(const YAML::Node& node)
{
    if (node.IsScalar())
        return node.Scalar();
    if (node.IsNull())
        return std::string();
    YAML::Node copy = YAML::Clone(node);
    copy.SetStyle(YAML::EmitterStyle::Flow);
    YAML::Emitter out;
    out << copy;
    return out.c_str();
}
// --- end of query evaluation ---

void ndManager::slotRecordCuratedUnits(){
    const QString title = tr("Record Curated Units");
    if (!doc || !parameterView || !mainDock) return;
    if (newFile || doc->url().isEmpty()) {
        QMessageBox::information(this, title,
            tr("Save the session first: Klusters' cluster-information files are found next to it."));
        return;
    }
    const QFileInfo session(doc->url());
    QString base = session.fileName();
    for (const QString& suffix : {QStringLiteral(".yaml"), QStringLiteral(".yml")})
        if (base.endsWith(suffix, Qt::CaseInsensitive)) { base.chop(suffix.size()); break; }
    const QDir dir = session.absoluteDir();

    struct Found {
        QString name;
        int group = -1;
        std::vector<unitsidecar::Row> rows;
        QDateTime when;
        QString error;
    };
    QList<Found> found;
    // Newest first, so the default pick per group is the latest curation.
    const QFileInfoList entries =
        dir.entryInfoList(QStringList{base + QStringLiteral(".cli.*")}, QDir::Files, QDir::Time);
    for (const QFileInfo& fi : entries) {
        const QString n = fi.fileName();
        if (n.endsWith(QLatin1String(".saving")) || n.endsWith(QLatin1String(".rollback"))
            || n.endsWith(QLatin1String(".bak")) || n.endsWith(QLatin1String(".commit")))
            continue;
        Found f;
        f.name = n;
        f.when = fi.lastModified();
        std::ifstream in(QFile::encodeName(fi.absoluteFilePath()).toStdString(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::string err;
        if (!unitsidecar::parse(text, f.rows, &err)) f.error = QString::fromStdString(err);
        if (!f.rows.empty()) f.group = f.rows.front().group;
        else {
            // No units in it (cleared): the group is the first all-digit token
            // after ".cli." in the name.
            const QStringList parts = n.mid(base.size() + 5).split(QLatin1Char('.'));
            for (const QString& p : parts) {
                bool ok = false;
                const int g = p.toInt(&ok);
                if (ok) { f.group = g; break; }
            }
        }
        found.append(f);
    }
    if (found.isEmpty()) {
        QMessageBox::information(this, title,
            tr("There are no cluster-information files (%1.cli.*) next to the session.\n\n"
               "Klusters writes one beside each clustering when it saves cluster information "
               "(structure, type, quality, notes).").arg(base));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(tr(
        "Choose the clustering whose cluster information is the finished record for its "
        "group.  Each chosen file replaces that group's rows in the Units table; other "
        "groups are kept.  The session file is written when you save it."), &dialog));
    auto* list = new QListWidget(&dialog);
    QSet<int> picked;
    for (const Found& f : found) {
        QString text = f.error.isEmpty()
            ? tr("%1 — group %2, %n unit(s), saved %3", "", int(f.rows.size()))
                  .arg(f.name).arg(f.group).arg(QLocale().toString(f.when, QLocale::ShortFormat))
            : tr("%1 — unreadable (%2)").arg(f.name, f.error);
        auto* item = new QListWidgetItem(text, list);
        const bool usable = f.error.isEmpty() && f.group >= 0;
        item->setFlags(usable ? (Qt::ItemIsEnabled | Qt::ItemIsUserCheckable) : Qt::NoItemFlags);
        const bool newest = usable && !picked.contains(f.group);
        if (newest) picked.insert(f.group);
        item->setCheckState(newest ? Qt::Checked : Qt::Unchecked);
    }
    layout->addWidget(list);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(640, 360);
    if (dialog.exec() != QDialog::Accepted) return;

    QSet<int> groups;
    QList<QStringList> rows;
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->checkState() != Qt::Checked) continue;
        const Found& f = found.at(i);
        if (groups.contains(f.group)) {
            QMessageBox::warning(this, title,
                tr("Two files were chosen for group %1; choose one per group.").arg(f.group));
            return;
        }
        groups.insert(f.group);
        for (const unitsidecar::Row& r : f.rows)
            rows.append(QStringList{QString::number(r.group), QString::number(r.cluster),
                                    QString::fromStdString(r.structure), QString::fromStdString(r.type),
                                    QString::fromStdString(r.isolationDistance),
                                    QString::fromStdString(r.quality), QString::fromStdString(r.notes),
                                    QString::fromStdString(r.region), QString::fromStdString(r.division),
                                    QString::fromStdString(r.atlas), QString::fromStdString(r.regionId)});
    }
    if (groups.isEmpty()) return;
    parameterView->recordUnits(groups, rows);
    QList<int> sorted(groups.begin(), groups.end());
    std::sort(sorted.begin(), sorted.end());
    QStringList names;
    for (int g : sorted) names << QString::number(g);
    statusBar()->showMessage(tr("Recorded %n unit(s) for group(s) %1; save the session to keep them.",
                                "", int(rows.size())).arg(names.join(QStringLiteral(", "))), 8000);
}

void ndManager::slotQuery(){
    slotStatusMsg(tr("Processing query…"));
    const QString startDir = doc->url().isEmpty() ? QDir::currentPath()
                                                  : QFileInfo(doc->url()).absolutePath();
    QueryInputDialog queryInputDialog(this, tr("Query"), startDir);
    if(queryInputDialog.exec() != QDialog::Accepted){
        slotStatusMsg(tr("Ready."));
        return;
    }
    const QString query = queryInputDialog.getQuery().trimmed();
    const QString root = queryInputDialog.getPath();
    std::vector<std::string> segments;
    for (const QString& part : query.split(QLatin1Char('/'), Qt::SkipEmptyParts))
        segments.push_back(part.trimmed().toStdString());
    if(segments.empty() || !QFileInfo(root).isDir()){
        QMessageBox::warning(this, tr("Query"),
                             tr("Enter a path such as acquisitionSystem/samplingRate and an existing directory."));
        slotStatusMsg(tr("Ready."));
        return;
    }

    QApplication::setOverrideCursor(QCursor(Qt::WaitCursor));
    QStringList files;
    QDirIterator it(root, QStringList() << QStringLiteral("*.yaml") << QStringLiteral("*.yml"),
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext())
        files << it.next();
    files.sort();

    const QDir rootDir(root);
    QString rows;
    QString text = tr("File") + QLatin1Char('\t') + tr("Path") + QLatin1Char('\t') + tr("Value") + QLatin1Char('\n');
    int nbMatches = 0;
    QStringList unreadable;
    for (const QString& file : files) {
        std::vector<std::pair<std::string, YAML::Node> > matches;
        QList<QPair<QString, QString> > found;
        try {
            const YAML::Node document = YAML::LoadFile(file.toStdString());
            queryYamlPath(document, segments, 0, std::string(), matches);
            for (const auto& match : matches)
                found.append(qMakePair(QString::fromStdString(match.first),
                                       QString::fromStdString(queryValueText(match.second))));
        } catch (const std::exception&) {
            unreadable << rootDir.relativeFilePath(file);
            continue;
        }
        const QString shown = rootDir.relativeFilePath(file);
        for (const auto& match : found) {
            rows += QStringLiteral("<tr class=\"%1\"><td>%2</td><td>%3</td><td>%4</td></tr>\n")
                    .arg(nbMatches % 2 ? QStringLiteral("tr2") : QStringLiteral("tr1"),
                         shown.toHtmlEscaped(), match.first.toHtmlEscaped(), match.second.toHtmlEscaped());
            QString value = match.second;
            value.replace(QLatin1Char('\n'), QLatin1Char(' '));
            text += shown + QLatin1Char('\t') + match.first + QLatin1Char('\t') + value + QLatin1Char('\n');
            ++nbMatches;
        }
    }
    QApplication::restoreOverrideCursor();

    QString summary = tr("%n match(es) in %1 YAML file(s).", "", nbMatches).arg(files.size());
    if(!unreadable.isEmpty())
        summary += QLatin1Char(' ') + tr("Not readable as YAML: %1.").arg(unreadable.join(QLatin1String(", ")));
    rows = QStringLiteral("<tr><th>%1</th><th>%2</th><th>%3</th></tr>\n").arg(tr("File"), tr("Path"), tr("Value"))
         + rows
         + QStringLiteral("<tr><td colspan=\"3\">%1</td></tr>\n").arg(summary.toHtmlEscaped());

    // Read the HTML frame of the report
    QString html;
    QFile htmlFile(QStringLiteral(":/queryreport.html"));
    if(htmlFile.open(QIODevice::ReadOnly))
    {
        QTextStream stream(&htmlFile);
        html = stream.readAll();
        htmlFile.close();
    }
    if(html.isEmpty())
        html = QStringLiteral("<html><body><h2>Results for Query QUERY</h2><table>QUERY_RESULTS</table></body></html>");
    // The heading first: the rows may contain the word QUERY.
    html.replace(QLatin1String("Results for Query QUERY"),
                 tr("Results for %1 under %2").arg(query.toHtmlEscaped(), root.toHtmlEscaped()));
    html.replace(QLatin1String("QUERY_RESULTS"), rows);
    text += summary + QLatin1Char('\n');

    QueryOutputDialog queryOutputDialog(html, text, this);
    queryOutputDialog.exec();
    slotStatusMsg(tr("Ready."));
}

void ndManager::slotExpertMode(){
    //The action is already toggled: the view is rebuilt in the new mode.
    if(mainDock != 0L){
        if(!confirmCloseDocument()){
            //Cancelled (or the save failed): keep the document and the mode.
            mExpertMode->setChecked(!mExpertMode->isChecked());
            return;
        }
        //Read after the prompt: saving makes a new or template document an
        //ordinary one.
        const bool isNewFile = newFile;
        const bool isModel = importedFile;
        const QString path = isModel ? importedFileUrl : filePath;

        //close the file and reopen it in the new mode
        discardCurrentDocument();
        if(isNewFile)
            slotNewFile();
        else if(isModel)
            openModelFile(path);
        else
            openDocumentFile(path);
    }

    QSettings settings;
    settings.beginGroup("General");
    settings.setValue("expertMode",mExpertMode->isChecked());
    settings.endGroup();
}

void ndManager::nbSpikeGroupsModified(int /*nbGroups*/){
    if(managerView){
        //managerView->updateSpikeGroupList(nbGroups);
    }
}

void ndManager::fileModification(const QStringList& /*extensions*/){
    if(managerView){
        //managerView->updateFileList(extensions);
    }
}
void ndManager::checkBeforeLaunchingPrograms(){
    if(managerView){
        if(importedFile || newFile) {
            managerView->updateDocumentInformation(doc->url(),false);
        } else {
            if(parameterView->isModified()) {
                managerView->updateDocumentInformation(doc->url(),false);
            } else {
                const QStringList programModified = parameterView->modifiedProgramDescription();
                if(!programModified.isEmpty())
                    managerView->updateDocumentInformation(doc->url(),false);
                else
                    managerView->updateDocumentInformation(doc->url(),true);
            }
        }
    }
}

void ndManager::checkBeforeLaunchingScripts(){
    if(managerView){
        if(importedFile || newFile) {
            managerView->updateDocumentInformation(doc->url(),false);
        } else {
            if(parameterView->isModified()) {
                managerView->updateDocumentInformation(doc->url(),false);
            } else {
                const QStringList programModified = parameterView->modifiedProgramDescription();
                if(!programModified.isEmpty()) {
                    managerView->updateDocumentInformation(doc->url(),false);
                } else {
                    const QStringList scriptModified = parameterView->modifiedScripts();
                    if(!scriptModified.isEmpty())
                        managerView->updateDocumentInformation(doc->url(),false);
                    else
                        managerView->updateDocumentInformation(doc->url(),true);
                }
            }
        }
    }
}


void ndManager::slotStateChanged(const QString& state)
{
    if(state == QLatin1String("initState")) {
        mReloadAction->setEnabled(false);
        mSaveAsAction->setEnabled(false);
        mSaveAction->setEnabled(false);
        mCloseAction->setEnabled(false);
        mSaveAsDefaultAction->setEnabled(false);
        mExportTemplateAction->setEnabled(false);
        mApplyTemplateAction->setEnabled(false);
        mSavePipelineAction->setEnabled(false);
        mSavePipelineAsAction->setEnabled(false);
        mLoadPipelineAction->setEnabled(false);
        //mProcessingManager->setEnabled(false);
        mExpertMode->setEnabled(false);
        mDiscoverPluginsAction->setEnabled(false);
        if (mRecordUnitsAction) mRecordUnitsAction->setEnabled(false);
        mOpenAction->setEnabled(true);
        mNewAction->setEnabled(true);
        mNewFromTemplateAction->setEnabled(true);
        mFileOpenRecent->setEnabled(true);
        mUseTemplateAction->setEnabled(true);
        mQueryAction->setEnabled(true);
    } else if(state == QLatin1String("documentState")) {
        //An Untitled document has no file to reload from.
        mReloadAction->setEnabled(!newFile);
        mSaveAsAction->setEnabled(true);
        mSaveAction->setEnabled(true);
        mCloseAction->setEnabled(true);
        mSaveAsDefaultAction->setEnabled(true);
        mExportTemplateAction->setEnabled(true);
        mApplyTemplateAction->setEnabled(true);
        mSavePipelineAction->setEnabled(true);
        mSavePipelineAsAction->setEnabled(true);
        mLoadPipelineAction->setEnabled(true);
        //mProcessingManager->setEnabled(true);
        mExpertMode->setEnabled(true);
        mDiscoverPluginsAction->setEnabled(true);
        if (mRecordUnitsAction) mRecordUnitsAction->setEnabled(true);
    } else if(state == QLatin1String("showManager")) {
        //mProcessingManager->setEnabled(false);
    } else if(state == QLatin1String("hideManger")) {
        //mProcessingManager->setEnabled(false);
    } else {
        qDebug()<<" state unknown"<<state;
    }

}

void ndManager::slotDiscoverPlugins()
{
    if (parameterView)
        parameterView->discoverPlugins();
}

void ndManager::slotAbout()
{
    QMessageBox::about(this,tr("About - NdManager"),tr("Neurophysiological Data Processing Manager\n(C) 2004-2007 Lynn Hazan"));
}


void ndManager::slotHanbook()
{
    QHelpViewer *helpDialog = new QHelpViewer(this);
    helpDialog->setHtml(NDMANAGER_DOC_PATH + QLatin1String("README.md"));
    helpDialog->setAttribute( Qt::WA_DeleteOnClose );
    helpDialog->show();
}

void ndManager::slotSaveRecentFiles()
{
    QSettings settings;
    settings.setValue(QLatin1String("Recent Files"),mFileOpenRecent->recentFiles());
}

void ndManager::slotQuit()
{
    if (!queryClose())
        return;
    close();
}

void ndManager::readSettings()
{
    // Escape hatch for a pathological saved state — e.g. window geometry
    // captured on a different monitor, or a corrupted QSettings entry.
    // Set NDM_RESET_GEOMETRY=1 to skip restoration entirely; the
    // constructor's resize(800, 600) then governs the initial size.
    if (qEnvironmentVariableIntValue("NDM_RESET_GEOMETRY") != 0)
        return;

    QSettings settings;
    settings.beginGroup("geometry");
    const QByteArray geo   = settings.value("geometry").toByteArray();
    const QByteArray state = settings.value("windowState").toByteArray();
    settings.endGroup();

    // Defer the restore until after show() has run and the Wayland
    // compositor's initial xdg_surface configure event has been processed.
    //
    // Calling restoreGeometry() / restoreState() synchronously from the
    // constructor (i.e. before main() reaches manager->show()) is safe on
    // X11 but races on Wayland: when the saved state is "maximized", the
    // compositor sends a configure event sized to the current monitor
    // (e.g. 1920x1152), but Qt has already queued the saved interior
    // window dimensions (e.g. 1254x633).  The next commit then fails
    // xdg_surface's "buffer must match configured maximized state" check
    // and the compositor tears the connection down with:
    //
    //     xdg_wm_base@N: error 4: xdg_surface buffer (1254 x 633) does not
    //     match the configured maximized state (1920 x 1152)
    //
    // Posting through QTimer::singleShot(0, ...) sidesteps this entirely:
    // the lambda runs after the event loop has spun once, by which point
    // show() has established the surface and Qt has consumed the initial
    // configure.  restoreGeometry() then has a known-good baseline to
    // mutate, and the maximized state is honoured cleanly.
    //
    // X11 / XWayland users can also work around the issue by exporting
    // QT_QPA_PLATFORM=xcb at the shell level — but the deferred restore
    // is correct on native Wayland too, so we apply it unconditionally.
    QTimer::singleShot(0, this, [this, geo, state]() {
        if (!geo.isEmpty())   restoreGeometry(geo);
        if (!state.isEmpty()) restoreState(state);
    });
}

