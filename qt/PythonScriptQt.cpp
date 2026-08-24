/*
 * PythonScript-qt, an independent Qt port by Jiang Liwei.
 * Qt port Copyright (C) 2026 Jiang Liwei.
 * Port: https://github.com/1193561652/PythonScript/tree/qt-port
 * Original: https://github.com/bruderstein/PythonScript
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "PluginInterface.h"
#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryFile>
#include <QVBoxLayout>
#include <cstddef>
#include <cstring>
namespace {
QString defaultPythonExecutable()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("python");
#else
    return QStringLiteral("python3");
#endif
}
const NppPluginHostInfo*host=nullptr;QString configPath,scriptsPath,pythonExecutable=defaultPythonExecutable();QString previousScript;QStringList scripts;QVector<NppPluginFuncItem>commands;QVector<QByteArray>names;QPointer<QDockWidget>dock;QPointer<QPlainTextEdit>console;QPointer<QProcess>running;
QMainWindow*window(){return qobject_cast<QMainWindow*>(QApplication::activeWindow());}
QString currentPath(){if(!host||!host->get_current_file_path)return{};size_t n=host->get_current_file_path(host->host_context,nullptr,0);QByteArray d(int(n)+1,'\0');host->get_current_file_path(host->host_context,d.data(),d.size());return QString::fromUtf8(d.constData());}
QByteArray document(){if(!host||!host->get_current_document)return{};size_t n=host->get_current_document(host->host_context,nullptr,0);QByteArray d(int(n),Qt::Uninitialized);if(n)host->get_current_document(host->host_context,reinterpret_cast<uint8_t*>(d.data()),n);return d;}
void createConsole(){if(dock)return;QMainWindow*p=window();if(!p)return;QDockWidget*d=new QDockWidget(QStringLiteral("PythonScript-qt Console"),p);d->setObjectName(QStringLiteral("PythonScriptQtConsole"));QPlainTextEdit*c=new QPlainTextEdit(d);c->setReadOnly(true);d->setWidget(c);p->addDockWidget(Qt::BottomDockWidgetArea,d);dock=d;console=c;QObject::connect(d,&QObject::destroyed,[]{dock=nullptr;console=nullptr;});d->hide();}
QString writeBootstrap(){QString path=configPath+QStringLiteral("/PythonScript-qt-bootstrap.py");QFile f(path);if(f.open(QIODevice::WriteOnly|QIODevice::Text)){f.write(R"PY(import json, os
class Editor:
    def __init__(self):
        with open(os.environ['NPP_INPUT'], 'rb') as f: self._text=f.read().decode('utf-8')
        self._start=int(os.environ.get('NPP_SEL_START','0')); self._end=int(os.environ.get('NPP_SEL_END','0'))
    def getText(self): return self._text
    def setText(self,value): self._text=str(value); self._start=self._end=0
    def appendText(self,value): self._text+=str(value); self._start=self._end=len(self._text.encode('utf-8'))
    def getLength(self): return len(self._text.encode('utf-8'))
    def getCurrentPos(self): return self._end
    def getSelectionStart(self): return self._start
    def getSelectionEnd(self): return self._end
    def setSel(self,start,end): self._start=max(0,int(start)); self._end=max(0,int(end))
    def gotoPos(self,pos): self._start=self._end=max(0,int(pos))
    def getSelText(self): return self._slice(self._start,self._end)
    def replaceSel(self,value): self._replace(self._start,self._end,str(value))
    def insertText(self,pos,value): self._replace(int(pos),int(pos),str(value))
    def deleteRange(self,pos,length): self._replace(int(pos),int(pos)+int(length),'')
    def getLineCount(self): return len(self._text.splitlines()) or 1
    def lineFromPosition(self,pos): return self._bytes()[:int(pos)].count(b'\n')
    def positionFromLine(self,line):
        parts=self._text.splitlines(True); return len(''.join(parts[:max(0,int(line))]).encode('utf-8'))
    def getLine(self,line):
        parts=self._text.splitlines(True); return parts[int(line)] if 0<=int(line)<len(parts) else ''
    def findText(self,flags,text,start=0,end=-1):
        data=self._bytes(); needle=str(text).encode('utf-8'); end=len(data) if int(end)<0 else int(end)
        pos=data.find(needle,int(start),end); return None if pos<0 else (pos,pos+len(needle))
    def _bytes(self): return self._text.encode('utf-8')
    def _slice(self,start,end): return self._bytes()[int(start):int(end)].decode('utf-8','replace')
    def _replace(self,start,end,value):
        data=self._bytes(); value=str(value).encode('utf-8'); self._text=(data[:start]+value+data[end:]).decode('utf-8','replace'); self._start=start; self._end=start+len(value)
class Notepad:
    def __init__(self): self.commands=[]
    def getCurrentFilename(self): return os.environ.get('NPP_FILE','')
    def open(self,path): self.commands.append(['open',str(path)])
    def new(self): self.commands.append(['new',''])
    def save(self): self.commands.append(['save',''])
editor=Editor(); notepad=Notepad(); scope={'editor':editor,'notepad':notepad}
with open(os.environ['NPP_SCRIPT'],'rb') as f: code=compile(f.read(),os.environ['NPP_SCRIPT'],'exec')
exec(code,scope,scope)
with open(os.environ['NPP_OUTPUT'],'wb') as f: f.write(editor.getText().encode('utf-8'))
with open(os.environ['NPP_META'],'w',encoding='utf-8') as f: json.dump({'start':editor._start,'end':editor._end,'commands':notepad.commands},f)
)PY");}return path;}
void applyScriptResult(const QString& outputPath, const QString& metaPath)
{
    QFile output(outputPath);
    if (output.open(QIODevice::ReadOnly) && host && host->replace_current_document) {
        const QByteArray data = output.readAll();
        host->replace_current_document(host->host_context,
            reinterpret_cast<const uint8_t*>(data.constData()), data.size());
    }
    QFile meta(metaPath);
    if (!meta.open(QIODevice::ReadOnly)) return;
    const QJsonObject root = QJsonDocument::fromJson(meta.readAll()).object();
    if (host && host->set_current_selection) {
        host->set_current_selection(host->host_context,
            root.value(QStringLiteral("start")).toInt(),
            root.value(QStringLiteral("end")).toInt());
    }
    for (const QJsonValue& value : root.value(QStringLiteral("commands")).toArray()) {
        const QJsonArray command = value.toArray();
        if (command.size() < 2) continue;
        const QString operation = command.at(0).toString();
        const QString argument = command.at(1).toString();
        if (operation == QStringLiteral("open") && host && host->open_file) {
            const QByteArray path = argument.toUtf8();
            host->open_file(host->host_context, path.constData());
        } else if (operation == QStringLiteral("new") && host && host->create_document) {
            host->create_document(host->host_context, nullptr, 0);
        } else if (operation == QStringLiteral("save") && host && host->save_current_file) {
            host->save_current_file(host->host_context);
        }
    }
}

void runFile(const QString& script)
{
    if (script.isEmpty() || !QFile::exists(script)) return;
    createConsole(); dock->show();
    if (running) { running->kill(); running->deleteLater(); }
    QTemporaryFile input(QDir::tempPath()+QStringLiteral("/npp-python-input-XXXXXX"));
    QTemporaryFile output(QDir::tempPath()+QStringLiteral("/npp-python-output-XXXXXX"));
    QTemporaryFile meta(QDir::tempPath()+QStringLiteral("/npp-python-meta-XXXXXX"));
    input.setAutoRemove(false); output.setAutoRemove(false); meta.setAutoRemove(false);
    input.open(); input.write(document()); output.open(); meta.open();
    const QString inputPath=input.fileName(), outputPath=output.fileName(), metaPath=meta.fileName();
    input.close(); output.close(); meta.close();
    int64_t selStart=0, selEnd=0;
    if (host && host->get_current_selection)
        host->get_current_selection(host->host_context,nullptr,0,&selStart,&selEnd);
    QProcess* process=new QProcess(dock); running=process;
    QProcessEnvironment environment=QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("NPP_INPUT"),inputPath);
    environment.insert(QStringLiteral("NPP_OUTPUT"),outputPath);
    environment.insert(QStringLiteral("NPP_META"),metaPath);
    environment.insert(QStringLiteral("NPP_SCRIPT"),script);
    environment.insert(QStringLiteral("NPP_FILE"),currentPath());
    environment.insert(QStringLiteral("NPP_SEL_START"),QString::number(selStart));
    environment.insert(QStringLiteral("NPP_SEL_END"),QString::number(selEnd));
    process->setProcessEnvironment(environment);
    process->setProcessChannelMode(QProcess::MergedChannels);
    QObject::connect(process,&QProcess::readyRead,[process]{
        if(console) console->appendPlainText(QString::fromLocal8Bit(process->readAll()));
    });
    QObject::connect(process,QOverload<int,QProcess::ExitStatus>::of(&QProcess::finished),
        [process,inputPath,outputPath,metaPath](int code,QProcess::ExitStatus){
            if(code==0) applyScriptResult(outputPath,metaPath);
            if(console) console->appendPlainText(
                QStringLiteral("Script finished with exit code %1").arg(code));
            QFile::remove(inputPath); QFile::remove(outputPath); QFile::remove(metaPath);
            process->deleteLater(); if(running==process) running=nullptr;
        });
    previousScript=script;
    process->start(pythonExecutable,{writeBootstrap()});
}
void newScript(void*){QDir().mkpath(scriptsPath);QString path=QFileDialog::getSaveFileName(window(),QStringLiteral("New Python Script"),scriptsPath+QStringLiteral("/new_script.py"),QStringLiteral("Python (*.py)"));if(path.isEmpty())return;QFile f(path);if(f.open(QIODevice::WriteOnly|QIODevice::Text))f.write("# PythonScript-qt\ntext = editor.getText()\neditor.setText(text)\n");if(host&&host->open_file){QByteArray p=path.toUtf8();host->open_file(host->host_context,p.constData());}}
void toggle(void*){createConsole();dock->setVisible(!dock->isVisible());}void stop(void*){if(running)running->kill();}void previous(void*){runFile(previousScript);}void runDynamic(void*value){int i=int(reinterpret_cast<uintptr_t>(value));if(i>=0&&i<scripts.size())runFile(scripts[i]);}
void configure(void*){QDialog d(window());d.setWindowTitle(QStringLiteral("PythonScript-qt Configuration"));QFormLayout l(&d);QLineEdit python(pythonExecutable),directory(scriptsPath);l.addRow(QStringLiteral("Python executable"),&python);l.addRow(QStringLiteral("Scripts directory"),&directory);QDialogButtonBox b(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);l.addRow(&b);QObject::connect(&b,&QDialogButtonBox::accepted,&d,&QDialog::accept);QObject::connect(&b,&QDialogButtonBox::rejected,&d,&QDialog::reject);if(d.exec()==QDialog::Accepted){pythonExecutable=python.text();scriptsPath=directory.text();QSettings s(configPath+QStringLiteral("/PythonScript.ini"),QSettings::IniFormat);s.setValue(QStringLiteral("Settings/PythonExecutable"),pythonExecutable);s.setValue(QStringLiteral("Settings/ScriptsDirectory"),scriptsPath);}}
void help(void*){QMessageBox::information(window(),QStringLiteral("PythonScript-qt"),QStringLiteral("Scripts receive editor.getText(), editor.setText(), editor.appendText(), editor.replaceSel(), editor.getLength(), and notepad.getCurrentFilename()."));}void about(void*){QMessageBox::about(window(),QStringLiteral("PythonScript-qt"),QStringLiteral("Independent Qt port of PythonScript 2.0.0 for Notepad++ for Qt.\nQt port: Jiang Liwei\nSource: https://github.com/1193561652/PythonScript/tree/qt-port\nOriginal: https://github.com/bruderstein/PythonScript\nLicense: GPL-2.0-or-later"));}
void add(const char*name,NppPluginCommandProc proc,void*data=nullptr){names.append(QByteArray(name));NppPluginFuncItem item{};item.struct_size=sizeof(item);item.item_name_utf8=names.last().constData();item.command=proc;item.user_data=data;commands.append(item);}
void buildCommands(){commands.reserve(12+scripts.size());names.reserve(12+scripts.size());add("New Script",newScript);add("Show Console",toggle);add("--",nullptr);add("Stop Script",stop);add("--",nullptr);add("Run Previous Script",previous);add("--",nullptr);for(int i=0;i<scripts.size();++i){names.append(QFileInfo(scripts[i]).completeBaseName().toUtf8());NppPluginFuncItem item{};item.struct_size=sizeof(item);item.item_name_utf8=names.last().constData();item.command=runDynamic;item.user_data=reinterpret_cast<void*>(uintptr_t(i));commands.append(item);}add("Configuration...",configure);add("--",nullptr);add("Context-Help",help);add("About",about);}
}
extern "C" {NPP_PLUGIN_EXPORT uint32_t NPP_PLUGIN_CALL nppGetPluginAbiVersion(){return 1;}NPP_PLUGIN_EXPORT const char*NPP_PLUGIN_CALL nppGetName(){return "PythonScript-qt";}NPP_PLUGIN_EXPORT int NPP_PLUGIN_CALL nppSetInfo(const NppPluginHostInfo*v){if(!v||v->abi_version!=1||v->struct_size<offsetof(NppPluginHostInfo,set_status_text)+sizeof(v->set_status_text))return 0;host=v;configPath=QString::fromUtf8(v->plugin_config_path_utf8?v->plugin_config_path_utf8:"");QSettings s(configPath+QStringLiteral("/PythonScript.ini"),QSettings::IniFormat);pythonExecutable=s.value(QStringLiteral("Settings/PythonExecutable"),defaultPythonExecutable()).toString();scriptsPath=s.value(QStringLiteral("Settings/ScriptsDirectory"),configPath+QStringLiteral("/PythonScript/scripts")).toString();QDir dir(scriptsPath);for(const QString&f:dir.entryList({QStringLiteral("*.py")},QDir::Files,QDir::Name))scripts.append(dir.absoluteFilePath(f));buildCommands();return v->get_current_document&&v->replace_current_document;}NPP_PLUGIN_EXPORT const NppPluginFuncItem*NPP_PLUGIN_CALL nppGetFuncsArray(uint32_t*c){if(c)*c=commands.size();return commands.constData();}NPP_PLUGIN_EXPORT void NPP_PLUGIN_CALL nppBeNotified(const NppPluginNotification*){}NPP_PLUGIN_EXPORT intptr_t NPP_PLUGIN_CALL nppMessageProc(uint32_t,uintptr_t,intptr_t){return 0;}
#if defined(_WIN32)
struct LegacyNppData{void*npp;void*main;void*sub;};NPP_PLUGIN_EXPORT void NPP_PLUGIN_CALL setInfo(LegacyNppData){}NPP_PLUGIN_EXPORT const wchar_t*NPP_PLUGIN_CALL getName(){return L"PythonScript-qt";}NPP_PLUGIN_EXPORT void*NPP_PLUGIN_CALL getFuncsArray(int*c){if(c)*c=0;return nullptr;}NPP_PLUGIN_EXPORT void NPP_PLUGIN_CALL beNotified(void*){}NPP_PLUGIN_EXPORT intptr_t NPP_PLUGIN_CALL messageProc(uint32_t,uintptr_t,intptr_t){return 0;}NPP_PLUGIN_EXPORT int NPP_PLUGIN_CALL isUnicode(){return 1;}
#endif
}
