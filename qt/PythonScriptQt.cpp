/*
 * PythonScript-qt, an independent Qt port by Jiang Liwei.
 * Qt port Copyright (C) 2026 Jiang Liwei.
 * Port: https://github.com/1193561652/PythonScript/tree/qt-port
 * Original: https://github.com/bruderstein/PythonScript
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <Python.h>

#include "EmbeddedPythonEngine.h"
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
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QSettings>
#include <QTextCursor>
#include <QVector>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

namespace {

const NppPluginHostInfo* host = nullptr;
QString configPath;
QString pluginHomePath;
QString scriptsPath;
QString previousScript;
QStringList scripts;
QVector<NppPluginFuncItem> commands;
QVector<QByteArray> names;
QPointer<QDockWidget> dock;
QPointer<QPlainTextEdit> console;
std::unique_ptr<PythonScriptQt::EmbeddedPythonEngine> engine;

QMainWindow* mainWindow()
{
    if (auto* active = qobject_cast<QMainWindow*>(QApplication::activeWindow()))
        return active;
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (auto* window = qobject_cast<QMainWindow*>(widget))
            return window;
    }
    return nullptr;
}

void createConsole()
{
    if (dock)
        return;
    QMainWindow* parent = mainWindow();
    if (!parent)
        return;
    auto* newDock = new QDockWidget(QStringLiteral("PythonScript-qt Console"), parent);
    newDock->setObjectName(QStringLiteral("PythonScriptQtConsole"));
    auto* output = new QPlainTextEdit(newDock);
    output->setReadOnly(true);
    newDock->setWidget(output);
    parent->addDockWidget(Qt::BottomDockWidgetArea, newDock);
    dock = newDock;
    console = output;
    QObject::connect(newDock, &QObject::destroyed, [] {
        dock = nullptr;
        console = nullptr;
    });
    newDock->hide();
}

void appendConsole(const QString& text)
{
    createConsole();
    if (!console)
        return;
    QTextCursor cursor = console->textCursor();
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(text);
    console->setTextCursor(cursor);
    console->ensureCursorVisible();
}

void runFile(const QString& script)
{
    if (!engine || !engine->isInitialized() || script.isEmpty()
        || !QFileInfo::exists(script))
        return;
    createConsole();
    if (dock)
        dock->show();
    previousScript = script;
    appendConsole(QStringLiteral(">>> %1\n").arg(QDir::toNativeSeparators(script)));
    QString error;
    if (!engine->executeFile(script, &error) && !error.isEmpty())
        appendConsole(QStringLiteral("%1\n").arg(error));
}

void newScript(void*)
{
    QDir().mkpath(scriptsPath);
    const QString path = QFileDialog::getSaveFileName(
        mainWindow(), QStringLiteral("New Python Script"),
        QDir(scriptsPath).filePath(QStringLiteral("new_script.py")),
        QStringLiteral("Python (*.py)"));
    if (path.isEmpty())
        return;
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        file.write("from Npp import editor, notepad\n\n"
                   "# The editor object exposes the Scintilla API.\n"
                   "editor.write('Hello from PythonScript-qt!')\n");
    }
    if (host && host->open_file) {
        const QByteArray encoded = path.toUtf8();
        host->open_file(host->host_context, encoded.constData());
    }
}

void toggleConsole(void*)
{
    createConsole();
    if (dock)
        dock->setVisible(!dock->isVisible());
}

void stopScript(void*)
{
    if (engine)
        engine->requestStop();
}

void runPrevious(void*)
{
    runFile(previousScript);
}

void runDynamic(void* value)
{
    const int index = static_cast<int>(reinterpret_cast<uintptr_t>(value));
    if (index >= 0 && index < scripts.size())
        runFile(scripts[index]);
}

void configure(void*)
{
    QDialog dialog(mainWindow());
    dialog.setWindowTitle(QStringLiteral("PythonScript-qt Configuration"));
    QFormLayout layout(&dialog);
    QLineEdit directory(scriptsPath);
    QLabel runtime(QString::fromLatin1(Py_GetVersion()).section(QLatin1Char(' '), 0, 0));
    layout.addRow(QStringLiteral("Embedded Python"), &runtime);
    layout.addRow(QStringLiteral("Scripts directory"), &directory);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout.addRow(&buttons);
    QObject::connect(&buttons, &QDialogButtonBox::accepted,
                     &dialog, &QDialog::accept);
    QObject::connect(&buttons, &QDialogButtonBox::rejected,
                     &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;
    scriptsPath = directory.text();
    QSettings settings(QDir(configPath).filePath(QStringLiteral("PythonScript.ini")),
                       QSettings::IniFormat);
    settings.setValue(QStringLiteral("Settings/ScriptsDirectory"), scriptsPath);
}

void contextHelp(void*)
{
    QMessageBox::information(
        mainWindow(), QStringLiteral("PythonScript-qt API"),
        QStringLiteral("Use `from Npp import editor, editor1, editor2, notepad, console`.\n\n"
                       "The editor objects expose the Scintilla methods and constants "
                       "generated from the original Scintilla.iface definition."));
}

void about(void*)
{
    QMessageBox::about(
        mainWindow(), QStringLiteral("PythonScript-qt"),
        QStringLiteral("Embedded Python 3 scripting for the Qt port of Notepad++.\n\n"
                       "Qt port: Jiang Liwei\n"
                       "https://github.com/1193561652/PythonScript/tree/qt-port\n\n"
                       "Original PythonScript: Dave Brotherstone\n"
                       "https://github.com/bruderstein/PythonScript\n\n"
                       "License: GPL-2.0-or-later"));
}

void addCommand(const QByteArray& name, NppPluginCommandProc command,
                void* userData = nullptr)
{
    names.append(name);
    NppPluginFuncItem item{};
    item.struct_size = sizeof(item);
    item.item_name_utf8 = names.constLast().constData();
    item.command = command;
    item.user_data = userData;
    commands.append(item);
}

void discoverScripts()
{
    scripts.clear();
    const QStringList directories = {
        QDir(pluginHomePath).filePath(QStringLiteral("PythonScript/scripts")),
        scriptsPath,
    };
    for (const QString& directory : directories) {
        QDir dir(directory);
        for (const QString& file : dir.entryList(
                 {QStringLiteral("*.py")}, QDir::Files, QDir::Name)) {
            const QString absolute = dir.absoluteFilePath(file);
            if (!scripts.contains(absolute))
                scripts.append(absolute);
        }
    }
}

void buildCommands()
{
    commands.clear();
    names.clear();
    discoverScripts();
    commands.reserve(12 + scripts.size());
    names.reserve(12 + scripts.size());
    addCommand("New Script", newScript);
    addCommand("Show Console", toggleConsole);
    addCommand("--", nullptr);
    addCommand("Stop Script", stopScript);
    addCommand("--", nullptr);
    addCommand("Run Previous Script", runPrevious);
    addCommand("--", nullptr);
    for (int index = 0; index < scripts.size(); ++index) {
        addCommand(QFileInfo(scripts[index]).completeBaseName().toUtf8(),
                   runDynamic, reinterpret_cast<void*>(static_cast<uintptr_t>(index)));
    }
    addCommand("Configuration...", configure);
    addCommand("--", nullptr);
    addCommand("Context-Help", contextHelp);
    addCommand("About", about);
}

} // namespace

extern "C" {

NPP_PLUGIN_EXPORT uint32_t NPP_PLUGIN_CALL nppGetPluginAbiVersion()
{
    return NPP_PLUGIN_ABI_VERSION;
}

NPP_PLUGIN_EXPORT const char* NPP_PLUGIN_CALL nppGetName()
{
    return "PythonScript-qt";
}

NPP_PLUGIN_EXPORT int NPP_PLUGIN_CALL nppSetInfo(const NppPluginHostInfo* value)
{
    if (!value || value->abi_version != NPP_PLUGIN_ABI_VERSION
        || value->struct_size < offsetof(NppPluginHostInfo, send_scintilla)
                                  + sizeof(value->send_scintilla)
        || !value->send_scintilla)
        return 0;
    host = value;
    configPath = QString::fromUtf8(value->plugin_config_path_utf8
                                       ? value->plugin_config_path_utf8 : "");
    pluginHomePath = QString::fromUtf8(value->plugin_home_path_utf8
                                           ? value->plugin_home_path_utf8 : "");
    QSettings settings(QDir(configPath).filePath(QStringLiteral("PythonScript.ini")),
                       QSettings::IniFormat);
    scriptsPath = settings.value(
        QStringLiteral("Settings/ScriptsDirectory"),
        QDir(configPath).filePath(QStringLiteral("PythonScript/scripts"))).toString();
    engine = std::make_unique<PythonScriptQt::EmbeddedPythonEngine>();
    QString error;
    if (!engine->initialize(host, pluginHomePath, configPath, appendConsole,
            [](const QString& operation) {
                createConsole();
                if (!console)
                    return;
                if (operation == QStringLiteral("show") && dock)
                    dock->show();
                else if (operation == QStringLiteral("hide") && dock)
                    dock->hide();
                else if (operation == QStringLiteral("clear"))
                    console->clear();
            }, &error)) {
        if (host->log) {
            const QByteArray encoded = error.toUtf8();
            host->log(host->host_context, NPP_PLUGIN_LOG_ERROR, encoded.constData());
        }
        engine.reset();
        return 0;
    }
    buildCommands();
    return 1;
}

NPP_PLUGIN_EXPORT const NppPluginFuncItem* NPP_PLUGIN_CALL
nppGetFuncsArray(uint32_t* count)
{
    if (count)
        *count = static_cast<uint32_t>(commands.size());
    return commands.constData();
}

NPP_PLUGIN_EXPORT void NPP_PLUGIN_CALL
nppBeNotified(const NppPluginNotification* notification)
{
    if (!notification || !engine)
        return;
    if (notification->code == NPP_PLUGIN_NOTIFICATION_SHUTDOWN) {
        engine->notify(*notification);
        engine->shutdown();
        engine.reset();
        return;
    }
    engine->notify(*notification);
}

NPP_PLUGIN_EXPORT intptr_t NPP_PLUGIN_CALL
nppMessageProc(uint32_t, uintptr_t, intptr_t)
{
    return 0;
}

#if defined(_WIN32)
struct LegacyNppData { void* npp; void* main; void* sub; };
NPP_PLUGIN_EXPORT void NPP_PLUGIN_CALL setInfo(LegacyNppData) {}
NPP_PLUGIN_EXPORT const wchar_t* NPP_PLUGIN_CALL getName()
{
    return L"PythonScript-qt";
}
NPP_PLUGIN_EXPORT void* NPP_PLUGIN_CALL getFuncsArray(int* count)
{
    if (count)
        *count = 0;
    return nullptr;
}
NPP_PLUGIN_EXPORT void NPP_PLUGIN_CALL beNotified(void*) {}
NPP_PLUGIN_EXPORT intptr_t NPP_PLUGIN_CALL
messageProc(uint32_t, uintptr_t, intptr_t) { return 0; }
NPP_PLUGIN_EXPORT int NPP_PLUGIN_CALL isUnicode() { return 1; }
#endif

} // extern "C"
