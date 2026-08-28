// SPDX-License-Identifier: GPL-2.0-or-later

#include "PluginInterface.h"

#include <QApplication>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QLibrary>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QTemporaryDir>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace {

struct CharacterRange { intptr_t start; intptr_t end; };
struct TextRange { CharacterRange range; char* text; };
struct TextToFind {
    CharacterRange range;
    const char* text;
    CharacterRange result;
};

struct HostState {
    QByteArray views[2] = {QByteArray("initial"), QByteArray("second")};
    int currentView = 0;
    int targetStart[2]{};
    int targetEnd[2]{};
    int language = 22;
    int encoding = 4;
    bool notepadCallbackCalled = false;
};

void require(bool value, const char* message)
{
    if (!value) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

int32_t NPP_PLUGIN_CALL currentView(void* context)
{
    return static_cast<HostState*>(context)->currentView;
}

intptr_t NPP_PLUGIN_CALL sendScintilla(void* context, int32_t view,
                                      uint32_t message, uintptr_t wParam,
                                      intptr_t lParam)
{
    auto* state = static_cast<HostState*>(context);
    const int index = view < 0 ? state->currentView : view;
    QByteArray& text = state->views[std::clamp(index, 0, 1)];
    switch (message) {
    case 2003: { // SCI_INSERTTEXT
        const int position = std::clamp<int>(wParam, 0, text.size());
        text.insert(position, reinterpret_cast<const char*>(lParam));
        return 0;
    }
    case 2006: // SCI_GETLENGTH
        return text.size();
    case 2150: { // SCI_FINDTEXT
        auto* find = reinterpret_cast<TextToFind*>(lParam);
        const int start = std::clamp<int>(find->range.start, 0, text.size());
        const int end = find->range.end < 0
            ? text.size() : std::clamp<int>(find->range.end, 0, text.size());
        const int found = text.indexOf(find->text, start);
        if (found < 0 || found >= end)
            return -1;
        find->result = {found, found + static_cast<intptr_t>(std::strlen(find->text))};
        return found;
    }
    case 2162: { // SCI_GETTEXTRANGE
        auto* range = reinterpret_cast<TextRange*>(lParam);
        const int start = std::clamp<int>(range->range.start, 0, text.size());
        const int end = std::clamp<int>(range->range.end, start, text.size());
        const QByteArray result = text.mid(start, end - start);
        std::memcpy(range->text, result.constData(), result.size());
        range->text[result.size()] = '\0';
        return result.size();
    }
    case 2181: // SCI_SETTEXT
        text = reinterpret_cast<const char*>(lParam);
        return 0;
    case 2182: { // SCI_GETTEXT
        const int capacity = static_cast<int>(wParam);
        const int count = std::max(0, std::min(text.size(), capacity - 1));
        std::memcpy(reinterpret_cast<char*>(lParam), text.constData(), count);
        reinterpret_cast<char*>(lParam)[count] = '\0';
        return count;
    }
    case 2190: // SCI_SETTARGETSTART
        state->targetStart[index] = static_cast<int>(wParam);
        return 0;
    case 2192: // SCI_SETTARGETEND
        state->targetEnd[index] = static_cast<int>(wParam);
        return 0;
    case 2194: { // SCI_REPLACETARGET
        const QByteArray replacement(reinterpret_cast<const char*>(lParam),
                                     static_cast<int>(wParam));
        const int start = state->targetStart[index];
        const int end = state->targetEnd[index];
        text.replace(start, end - start, replacement);
        state->targetEnd[index] = start + replacement.size();
        return replacement.size();
    }
    case 2266: { // SCI_WORDSTARTPOSITION
        int position = std::clamp<int>(wParam, 0, text.size());
        while (position > 0 && std::isalnum(
                   static_cast<unsigned char>(text[position - 1])))
            --position;
        return position;
    }
    case 2267: { // SCI_WORDENDPOSITION
        int position = std::clamp<int>(wParam, 0, text.size());
        while (position < text.size() && std::isalnum(
                   static_cast<unsigned char>(text[position])))
            ++position;
        return position;
    }
    case 2282: // SCI_APPENDTEXT
        text.append(reinterpret_cast<const char*>(lParam), static_cast<int>(wParam));
        return 0;
    default:
        return 0;
    }
}

uint64_t NPP_PLUGIN_CALL currentBuffer(void*) { return 41; }
uint64_t NPP_PLUGIN_CALL bufferAt(void*, int32_t view, int32_t index)
{
    return index == 0 ? static_cast<uint64_t>(41 + view) : 0;
}
int32_t NPP_PLUGIN_CALL openFileCount(void*, int32_t scope)
{
    return scope == 0 ? 2 : 1;
}
size_t NPP_PLUGIN_CALL bufferPath(
    void*, uint64_t id, char* output, size_t capacity)
{
    const QByteArray path = id == 41 ? QByteArray("first.txt") : QByteArray("second.txt");
    if (output && capacity) {
        const size_t count = std::min(capacity - 1, static_cast<size_t>(path.size()));
        std::memcpy(output, path.constData(), count);
        output[count] = '\0';
    }
    return static_cast<size_t>(path.size());
}
int32_t NPP_PLUGIN_CALL getLanguage(void* context)
{
    return static_cast<HostState*>(context)->language;
}
int NPP_PLUGIN_CALL setLanguage(void* context, int32_t language)
{
    static_cast<HostState*>(context)->language = language;
    return 1;
}
int32_t NPP_PLUGIN_CALL getEncoding(void* context, uint64_t)
{
    return static_cast<HostState*>(context)->encoding;
}
int NPP_PLUGIN_CALL setEncoding(void* context, uint64_t, int32_t encoding)
{
    static_cast<HostState*>(context)->encoding = encoding;
    return 1;
}

} // namespace

int main(int argc, char** argv)
{
    QApplication application(argc, argv);
    QMainWindow mainWindow;
    QLibrary library(QString::fromUtf8(PYTHONSCRIPT_PLUGIN_PATH));
    require(library.load(), qPrintable(library.errorString()));
    auto name = reinterpret_cast<NppGetNameFn>(library.resolve("nppGetName"));
    auto setInfo = reinterpret_cast<NppSetInfoFn>(library.resolve("nppSetInfo"));
    auto getFunctions = reinterpret_cast<NppGetFuncsArrayFn>(
        library.resolve("nppGetFuncsArray"));
    auto notify = reinterpret_cast<NppBeNotifiedFn>(library.resolve("nppBeNotified"));
    require(name && setInfo && getFunctions && notify, "cross-platform ABI");

    QTemporaryDir temporary;
    require(temporary.isValid(), "temporary plugin directory");
    const QString scriptDirectory = QDir(temporary.path()).filePath(
        QStringLiteral("PythonScript/scripts"));
    require(QDir().mkpath(scriptDirectory), "script directory");
    QFile script(QDir(scriptDirectory).filePath(QStringLiteral("test_api.py")));
    require(script.open(QIODevice::WriteOnly | QIODevice::Text), "test script");
    script.write(R"PY(from Npp import (editor, editor1, editor2, notepad, console,
                 SCINTILLANOTIFICATION, SCINTILLAMESSAGE, FINDOPTION,
                 NOTIFICATION, LANGTYPE, BUFFERENCODING)

assert editor.getLength() == 7
editor.setText('alpha')
editor.appendText(' beta')
editor.insertText(5, '!')
assert editor.getText() == 'alpha! beta'
assert editor.getTextRange(0, 5) == 'alpha'
assert editor.getCharacterPointer() == 'alpha! beta'
assert editor.getRangePointer(7, 4) == 'beta'
assert editor.findText(FINDOPTION.NONE, 0, -1, 'beta') == (7, 11)
assert editor.getWord(8) == 'beta'
matches = []
editor.search('beta', lambda match: matches.append(match.span()))
assert matches == [(7, 11)]
editor.rereplace(r'b.ta', 'BETA')
assert editor.getText() == 'alpha! BETA'
assert editor1.getText() == 'alpha! BETA'
assert editor2.getText() == 'second'
assert SCINTILLAMESSAGE.SETTEXT == 2181

def modified(notification):
    editor2.setText(notification.text)

editor.callback(modified, [SCINTILLANOTIFICATION.MODIFIED])
assert notepad.getFiles() == [('first.txt', 41, 0, 0), ('second.txt', 42, 0, 1)]
assert notepad.getLangType() == LANGTYPE.PYTHON
assert notepad.setLangType(LANGTYPE.JSON)
assert notepad.getEncoding() == BUFFERENCODING.UTF8WITHOUTBOM
assert notepad.setEncoding(BUFFERENCODING.UTF8)
def saved(notification):
    assert notification['bufferID'] == 41
    editor2.setText('notepad callback received')
notepad.callback(saved, [NOTIFICATION.FILESAVED])
console.write('embedded api smoke passed\n')
)PY");
    script.close();

    HostState state;
    const QByteArray path = temporary.path().toUtf8();
    NppPluginHostInfo host{};
    host.struct_size = sizeof(host);
    host.abi_version = NPP_PLUGIN_ABI_VERSION;
    host.host_context = &state;
    host.application_version_utf8 = "8.8.4";
    host.plugin_config_path_utf8 = path.constData();
    host.plugin_home_path_utf8 = path.constData();
    host.get_current_view = currentView;
    host.get_current_buffer_id = currentBuffer;
    host.send_scintilla = sendScintilla;
    host.get_buffer_file_path = bufferPath;
    host.get_open_file_count = openFileCount;
    host.get_buffer_encoding = getEncoding;
    host.set_buffer_encoding = setEncoding;
    host.set_current_language = setLanguage;
    host.get_buffer_at = bufferAt;
    host.get_current_language = getLanguage;
    require(setInfo(&host), "embedded interpreter initialization");

    uint32_t count = 0;
    const NppPluginFuncItem* functions = getFunctions(&count);
    require(functions && count >= 12
                && QByteArray(name()) == QByteArray("PythonScript-qt"),
            "plugin identity");
    const NppPluginFuncItem* testCommand = nullptr;
    for (uint32_t index = 0; index < count; ++index) {
        if (QByteArray(functions[index].item_name_utf8) == QByteArray("test_api"))
            testCommand = &functions[index];
    }
    require(testCommand && testCommand->command, "discovered script command");
    testCommand->command(testCommand->user_data);
    require(state.views[0] == QByteArray("alpha! BETA"), "editor API mutations");

    NppPluginNotification modified{};
    modified.struct_size = sizeof(modified);
    modified.code = NPP_PLUGIN_NOTIFICATION_TEXT_MODIFIED;
    modified.source_view = 0;
    modified.text_utf8 = "callback received";
    notify(&modified);
    if (state.views[1] != QByteArray("callback received")) {
        if (auto* output = mainWindow.findChild<QPlainTextEdit*>())
            std::cerr << output->toPlainText().toStdString() << '\n';
    }
    require(state.views[1] == QByteArray("callback received"), "editor callback");

    NppPluginNotification saved{};
    saved.struct_size = sizeof(saved);
    saved.code = NPP_PLUGIN_NOTIFICATION_FILE_SAVED;
    saved.buffer_id = 41;
    notify(&saved);
    require(state.views[1] == QByteArray("notepad callback received"),
            "notepad callback");
    require(state.language == 57 && state.encoding == 1,
            "notepad language and encoding API");

    NppPluginNotification shutdown{};
    shutdown.struct_size = sizeof(shutdown);
    shutdown.code = NPP_PLUGIN_NOTIFICATION_SHUTDOWN;
    notify(&shutdown);

#if defined(_WIN32)
    auto legacyName = reinterpret_cast<const wchar_t* (*)()>(
        library.resolve("getName"));
    auto legacyFunctions = reinterpret_cast<void* (*)(int*)>(
        library.resolve("getFuncsArray"));
    require(legacyName && legacyFunctions, "legacy ABI");
    int legacyCount = -1;
    require(legacyFunctions(&legacyCount) == nullptr && legacyCount == 0
                && QString::fromWCharArray(legacyName())
                       == QStringLiteral("PythonScript-qt"),
            "empty legacy ABI");
#else
    require(!library.resolve("setInfo") && !library.resolve("getName")
                && !library.resolve("getFuncsArray"),
            "legacy ABI must remain Windows-only");
#endif
    return 0;
}
