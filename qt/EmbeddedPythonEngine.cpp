// SPDX-License-Identifier: GPL-2.0-or-later

#include <Python.h>

#include "EmbeddedPythonEngine.h"
#include "GeneratedScintillaApi.h"

#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QHash>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace PythonScriptQt {
namespace {

struct SciCharacterRange {
    intptr_t cpMin;
    intptr_t cpMax;
};

struct SciTextRange {
    SciCharacterRange chrg;
    char* lpstrText;
};

struct SciTextToFind {
    SciCharacterRange chrg;
    const char* lpstrText;
    SciCharacterRange chrgText;
};

constexpr uint32_t SciGetLength = 2006;
constexpr uint32_t SciGetCurrentPosition = 2008;
constexpr uint32_t SciLineFromPosition = 2166;
constexpr uint32_t SciGetTextRange = 2162;
constexpr uint32_t SciLineLength = 2350;

QString pythonText(PyObject* value)
{
    if (!value)
        return {};
    PyObject* text = PyObject_Str(value);
    if (!text)
        return {};
    const char* utf8 = PyUnicode_AsUTF8(text);
    const QString result = QString::fromUtf8(utf8 ? utf8 : "");
    Py_DECREF(text);
    return result;
}

QString takePythonError()
{
    PyObject* type = nullptr;
    PyObject* value = nullptr;
    PyObject* trace = nullptr;
    PyErr_Fetch(&type, &value, &trace);
    PyErr_NormalizeException(&type, &value, &trace);
    QString message = pythonText(value);
    if (message.isEmpty())
        message = pythonText(type);
    Py_XDECREF(type);
    Py_XDECREF(value);
    Py_XDECREF(trace);
    return message;
}

QByteArray objectBytes(PyObject* object)
{
    if (PyBytes_Check(object))
        return QByteArray(PyBytes_AS_STRING(object), PyBytes_GET_SIZE(object));
    if (PyByteArray_Check(object)) {
        return QByteArray(PyByteArray_AS_STRING(object),
                          PyByteArray_GET_SIZE(object));
    }
    PyObject* text = PyObject_Str(object);
    if (!text)
        return {};
    Py_ssize_t length = 0;
    const char* utf8 = PyUnicode_AsUTF8AndSize(text, &length);
    QByteArray result(utf8 ? utf8 : "", static_cast<int>(length));
    Py_DECREF(text);
    return result;
}

bool isLengthParameter(const ScintillaApiMethod& method)
{
    return (std::strcmp(method.lType, "string") == 0
            || std::strcmp(method.lType, "cells") == 0)
        && (std::strcmp(method.wName, "length") == 0
            || std::strcmp(method.wName, "lengthWrite") == 0);
}

intptr_t numericValue(PyObject* object, const char* type, bool* ok)
{
    *ok = true;
    if (std::strcmp(type, "colour") == 0
        && (PyTuple_Check(object) || PyList_Check(object))) {
        const Py_ssize_t size = PySequence_Size(object);
        if (size < 3) {
            *ok = false;
            return 0;
        }
        intptr_t rgb[3]{};
        for (int index = 0; index < 3; ++index) {
            PyObject* item = PySequence_GetItem(object, index);
            rgb[index] = item ? PyLong_AsLongLong(item) : 0;
            Py_XDECREF(item);
            if (PyErr_Occurred()) {
                PyErr_Clear();
                *ok = false;
                return 0;
            }
        }
        return (rgb[0] & 0xff) | ((rgb[1] & 0xff) << 8)
            | ((rgb[2] & 0xff) << 16);
    }
    if (object == Py_None)
        return 0;
    const long long value = PyLong_AsLongLong(object);
    if (PyErr_Occurred()) {
        PyErr_Clear();
        *ok = false;
        return 0;
    }
    return static_cast<intptr_t>(value);
}

QByteArray cellsBytes(PyObject* object, bool* ok)
{
    if (PyBytes_Check(object) || PyByteArray_Check(object)) {
        *ok = true;
        return objectBytes(object);
    }
    *ok = false;
    if (!PySequence_Check(object))
        return {};
    QByteArray result;
    const Py_ssize_t count = PySequence_Size(object);
    result.reserve(static_cast<int>(count * 2));
    for (Py_ssize_t index = 0; index < count; ++index) {
        PyObject* cell = PySequence_GetItem(object, index);
        if (!cell || !PySequence_Check(cell) || PySequence_Size(cell) < 2) {
            Py_XDECREF(cell);
            return {};
        }
        PyObject* character = PySequence_GetItem(cell, 0);
        PyObject* style = PySequence_GetItem(cell, 1);
        const long ch = PyLong_AsLong(character);
        const long st = PyLong_AsLong(style);
        Py_DECREF(character);
        Py_DECREF(style);
        Py_DECREF(cell);
        if (PyErr_Occurred()) {
            PyErr_Clear();
            return {};
        }
        result.append(static_cast<char>(ch));
        result.append(static_cast<char>(st));
    }
    *ok = true;
    return result;
}

PyObject* unicodeResult(const char* data, Py_ssize_t length)
{
    while (length > 0 && data[length - 1] == '\0')
        --length;
    return PyUnicode_DecodeUTF8(data, length, "replace");
}

} // namespace

class EmbeddedPythonEngine::Private
{
public:
    struct Callback {
        int view = -1;
        bool synchronous = false;
        QVector<int> events;
        PyObject* callable = nullptr;
    };

    const NppPluginHostInfo* host = nullptr;
    ConsoleWriter writer;
    ConsoleControl consoleControl;
    QHash<QByteArray, const ScintillaApiMethod*> methods;
    QVector<Callback> callbacks;
    PyObject* mainDictionary = nullptr;
    bool ownsInterpreter = false;
    bool initialized = false;
    bool running = false;
    bool stopRequested = false;
    int traceCounter = 0;

    static Private* active;

    int currentView(int requested) const
    {
        if (requested >= 0)
            return requested;
        return host && host->get_current_view
            ? host->get_current_view(host->host_context) : 0;
    }

    intptr_t send(int view, uint32_t message,
                  uintptr_t wParam = 0, intptr_t lParam = 0) const
    {
        if (!host || !host->send_scintilla)
            return 0;
        return host->send_scintilla(host->host_context, currentView(view),
                                    message, wParam, lParam);
    }

    static PyObject* dispatch(PyObject*, PyObject* args)
    {
        if (!active || PyTuple_Size(args) < 2) {
            PyErr_SetString(PyExc_RuntimeError, "PythonScript host is unavailable");
            return nullptr;
        }
        const int view = static_cast<int>(PyLong_AsLong(PyTuple_GetItem(args, 0)));
        const char* name = PyUnicode_AsUTF8(PyTuple_GetItem(args, 1));
        if (PyErr_Occurred() || !name)
            return nullptr;
        const auto iterator = active->methods.constFind(QByteArray(name));
        if (iterator == active->methods.cend()) {
            PyErr_Format(PyExc_AttributeError, "unknown Scintilla method: %s", name);
            return nullptr;
        }
        return active->dispatchMethod(view, **iterator, args, 2);
    }

    static PyObject* hasMethod(PyObject*, PyObject* args)
    {
        const char* name = nullptr;
        if (!PyArg_ParseTuple(args, "s", &name))
            return nullptr;
        return PyBool_FromLong(active && active->methods.contains(name));
    }

    static PyObject* consoleWrite(PyObject*, PyObject* args)
    {
        PyObject* value = nullptr;
        if (!PyArg_ParseTuple(args, "O", &value))
            return nullptr;
        if (active && active->writer)
            active->writer(pythonText(value));
        Py_RETURN_NONE;
    }

    static PyObject* controlConsole(PyObject*, PyObject* args)
    {
        const char* operation = nullptr;
        if (!PyArg_ParseTuple(args, "s", &operation))
            return nullptr;
        if (active && active->consoleControl)
            active->consoleControl(QString::fromUtf8(operation));
        Py_RETURN_NONE;
    }

    static PyObject* registerCallback(PyObject*, PyObject* args)
    {
        int view = -1;
        PyObject* callable = nullptr;
        PyObject* events = nullptr;
        int synchronous = 0;
        if (!PyArg_ParseTuple(args, "iOOp", &view, &callable, &events,
                              &synchronous))
            return nullptr;
        if (!active || !PyCallable_Check(callable)
            || !PySequence_Check(events)) {
            PyErr_SetString(PyExc_TypeError,
                            "callback requires a callable and event sequence");
            return nullptr;
        }
        Callback callback;
        callback.view = view;
        callback.synchronous = synchronous != 0;
        callback.callable = callable;
        Py_INCREF(callable);
        const Py_ssize_t count = PySequence_Size(events);
        for (Py_ssize_t index = 0; index < count; ++index) {
            PyObject* item = PySequence_GetItem(events, index);
            callback.events.append(static_cast<int>(PyLong_AsLong(item)));
            Py_XDECREF(item);
            if (PyErr_Occurred()) {
                PyErr_Clear();
                Py_DECREF(callback.callable);
                PyErr_SetString(PyExc_TypeError, "event IDs must be integers");
                return nullptr;
            }
        }
        active->callbacks.append(callback);
        Py_RETURN_TRUE;
    }

    static PyObject* clearCallbacks(PyObject*, PyObject* args)
    {
        if (!active)
            Py_RETURN_NONE;
        const int view = static_cast<int>(PyLong_AsLong(PyTuple_GetItem(args, 0)));
        PyObject* callable = PyTuple_Size(args) > 1 ? PyTuple_GetItem(args, 1) : Py_None;
        PyObject* events = PyTuple_Size(args) > 2 ? PyTuple_GetItem(args, 2) : Py_None;
        QVector<int> eventIds;
        if (events != Py_None && PySequence_Check(events)) {
            for (Py_ssize_t index = 0; index < PySequence_Size(events); ++index) {
                PyObject* item = PySequence_GetItem(events, index);
                eventIds.append(static_cast<int>(PyLong_AsLong(item)));
                Py_XDECREF(item);
            }
        }
        for (int index = active->callbacks.size() - 1; index >= 0; --index) {
            const Callback& callback = active->callbacks.at(index);
            const bool viewMatches = callback.view == view;
            const bool callableMatches = callable == Py_None
                || callback.callable == callable;
            bool eventMatches = eventIds.isEmpty();
            for (int event : eventIds)
                eventMatches = eventMatches || callback.events.contains(event);
            if (viewMatches && callableMatches && eventMatches) {
                Py_DECREF(callback.callable);
                active->callbacks.removeAt(index);
            }
        }
        Py_RETURN_NONE;
    }

    static PyObject* notepadDispatch(PyObject*, PyObject* args)
    {
        if (!active || !active->host || PyTuple_Size(args) < 1) {
            PyErr_SetString(PyExc_RuntimeError, "Notepad++ host is unavailable");
            return nullptr;
        }
        const char* operation = PyUnicode_AsUTF8(PyTuple_GetItem(args, 0));
        const NppPluginHostInfo* host = active->host;
        if (!operation)
            return nullptr;
#define HOST_HAS(field) \
        (host->struct_size >= offsetof(NppPluginHostInfo, field) \
             + sizeof(host->field) && host->field)
        if (std::strcmp(operation, "getCurrentFilename") == 0) {
            if (!host->get_current_file_path)
                return PyUnicode_FromString("");
            const size_t size = host->get_current_file_path(
                host->host_context, nullptr, 0);
            QByteArray data(static_cast<int>(size) + 1, '\0');
            host->get_current_file_path(host->host_context, data.data(), data.size());
            return PyUnicode_DecodeUTF8(data.constData(), size, "replace");
        }
        if (std::strcmp(operation, "getCurrentBufferID") == 0) {
            const uint64_t id = host->get_current_buffer_id
                ? host->get_current_buffer_id(host->host_context) : 0;
            return PyLong_FromUnsignedLongLong(id);
        }
        if (std::strcmp(operation, "getCurrentView") == 0) {
            const int view = host->get_current_view
                ? host->get_current_view(host->host_context) : 0;
            return PyLong_FromLong(view);
        }
        if (std::strcmp(operation, "getPluginConfigDir") == 0)
            return PyUnicode_FromString(host->plugin_config_path_utf8
                                       ? host->plugin_config_path_utf8 : "");
        if (std::strcmp(operation, "getPluginHomePath") == 0)
            return PyUnicode_FromString(host->plugin_home_path_utf8
                                       ? host->plugin_home_path_utf8 : "");
        if (std::strcmp(operation, "getVersion") == 0) {
            const QStringList parts = QString::fromUtf8(
                host->application_version_utf8 ? host->application_version_utf8 : "")
                .split(QLatin1Char('.'));
            PyObject* tuple = PyTuple_New(parts.size());
            for (int index = 0; index < parts.size(); ++index)
                PyTuple_SET_ITEM(tuple, index, PyLong_FromLong(parts[index].toInt()));
            return tuple;
        }
        if (std::strcmp(operation, "open") == 0 && PyTuple_Size(args) >= 2) {
            const QByteArray path = objectBytes(PyTuple_GetItem(args, 1));
            return PyBool_FromLong(host->open_file
                && host->open_file(host->host_context, path.constData()));
        }
        if (std::strcmp(operation, "new") == 0) {
            const bool created = host->create_document
                && host->create_document(host->host_context, nullptr, 0);
            if (!created || PyTuple_Size(args) < 2)
                return PyBool_FromLong(created);
            const QByteArray path = objectBytes(PyTuple_GetItem(args, 1));
            return PyBool_FromLong(HOST_HAS(save_file_as)
                && host->save_file_as(host->host_context, path.constData(), 0));
        }
        if (std::strcmp(operation, "save") == 0) {
            return PyBool_FromLong(host->save_current_file
                && host->save_current_file(host->host_context));
        }
        if ((std::strcmp(operation, "saveAs") == 0
             || std::strcmp(operation, "saveAsCopy") == 0)
            && PyTuple_Size(args) >= 2) {
            const QByteArray path = objectBytes(PyTuple_GetItem(args, 1));
            return PyBool_FromLong(HOST_HAS(save_file_as)
                && host->save_file_as(host->host_context, path.constData(),
                    std::strcmp(operation, "saveAsCopy") == 0));
        }
        if ((std::strcmp(operation, "saveSession") == 0
             || std::strcmp(operation, "saveCurrentSession") == 0)
            && PyTuple_Size(args) >= 2) {
            const QByteArray path = objectBytes(PyTuple_GetItem(args, 1));
            return PyBool_FromLong(HOST_HAS(save_session)
                && host->save_session(host->host_context, path.constData()));
        }
        if (std::strcmp(operation, "loadSession") == 0
            && PyTuple_Size(args) >= 2) {
            const QByteArray path = objectBytes(PyTuple_GetItem(args, 1));
            return PyBool_FromLong(HOST_HAS(load_session)
                && host->load_session(host->host_context, path.constData()));
        }
        if (std::strcmp(operation, "menuCommand") == 0
            && PyTuple_Size(args) >= 2) {
            const int command = static_cast<int>(
                PyLong_AsLong(PyTuple_GetItem(args, 1)));
            return PyBool_FromLong(host->execute_menu_command
                && host->execute_menu_command(host->host_context, command));
        }
        const struct FileCommand { const char* operation; int command; } fileCommands[] = {
            {"close", 41003}, {"closeAll", 41004},
            {"closeAllButCurrent", 41005}, {"saveAllFiles", 41007},
            {"reloadCurrentDocument", 41014},
        };
        for (const FileCommand& item : fileCommands) {
            if (std::strcmp(operation, item.operation) == 0)
                return PyBool_FromLong(host->execute_menu_command
                    && host->execute_menu_command(host->host_context, item.command));
        }
        if ((std::strcmp(operation, "activateFile") == 0
             || std::strcmp(operation, "reloadFile") == 0
             || std::strcmp(operation, "saveFile") == 0)
            && PyTuple_Size(args) >= 2) {
            const QByteArray path = objectBytes(PyTuple_GetItem(args, 1));
            const bool activated = host->open_file
                && host->open_file(host->host_context, path.constData());
            if (!activated || std::strcmp(operation, "activateFile") == 0)
                return PyBool_FromLong(activated);
            const int command = std::strcmp(operation, "reloadFile") == 0
                ? 41014 : 41006;
            return PyBool_FromLong(host->execute_menu_command
                && host->execute_menu_command(host->host_context, command));
        }
        if (std::strcmp(operation, "setStatusBar") == 0
            && PyTuple_Size(args) >= 3) {
            const QByteArray text = objectBytes(PyTuple_GetItem(args, 2));
            const int section = static_cast<int>(
                PyLong_AsLong(PyTuple_GetItem(args, 1)));
            if (HOST_HAS(set_status_bar_text))
                host->set_status_bar_text(host->host_context, section,
                                          text.constData());
            else if (host->set_status_text)
                host->set_status_text(host->host_context, text.constData());
            Py_RETURN_NONE;
        }
        if (std::strcmp(operation, "getCurrentDocIndex") == 0
            && PyTuple_Size(args) >= 2) {
            const int view = static_cast<int>(PyLong_AsLong(PyTuple_GetItem(args, 1)));
            return PyLong_FromLong(HOST_HAS(get_current_document_index)
                ? host->get_current_document_index(host->host_context, view) : -1);
        }
        if (std::strcmp(operation, "activateIndex") == 0
            && PyTuple_Size(args) >= 3) {
            const int view = static_cast<int>(PyLong_AsLong(PyTuple_GetItem(args, 1)));
            const int index = static_cast<int>(PyLong_AsLong(PyTuple_GetItem(args, 2)));
            return PyBool_FromLong(HOST_HAS(activate_document)
                && host->activate_document(host->host_context, view, index));
        }
        if (std::strcmp(operation, "activateBufferID") == 0
            && PyTuple_Size(args) >= 2) {
            const uint64_t id = PyLong_AsUnsignedLongLong(PyTuple_GetItem(args, 1));
            const int packed = HOST_HAS(get_buffer_position)
                ? host->get_buffer_position(host->host_context, id, active->currentView(-1))
                : -1;
            return PyBool_FromLong(packed >= 0 && HOST_HAS(activate_document)
                && host->activate_document(host->host_context,
                    (packed >> 30) & 1, packed & 0x3fffffff));
        }
        if (std::strcmp(operation, "getFiles") == 0) {
            PyObject* result = PyList_New(0);
            if (!HOST_HAS(get_open_file_count) || !HOST_HAS(get_buffer_at))
                return result;
            for (int view = 0; view < 2; ++view) {
                const int count = host->get_open_file_count(
                    host->host_context, view + 1);
                for (int index = 0; index < count; ++index) {
                    const uint64_t id = host->get_buffer_at(
                        host->host_context, view, index);
                    QByteArray path;
                    if (id && host->get_buffer_file_path) {
                        const size_t size = host->get_buffer_file_path(
                            host->host_context, id, nullptr, 0);
                        path.resize(static_cast<int>(size) + 1);
                        host->get_buffer_file_path(host->host_context, id,
                                                   path.data(), path.size());
                    }
                    PyObject* tuple = Py_BuildValue("(sKii)", path.constData(),
                        static_cast<unsigned long long>(id), index, view);
                    PyList_Append(result, tuple);
                    Py_DECREF(tuple);
                }
            }
            return result;
        }
        if (std::strcmp(operation, "getCurrentLine") == 0)
            return PyLong_FromLong(HOST_HAS(get_current_line)
                ? host->get_current_line(host->host_context) : -1);
        if (std::strcmp(operation, "getLangType") == 0
            || std::strcmp(operation, "getCurrentLang") == 0)
            return PyLong_FromLong(HOST_HAS(get_current_language)
                ? host->get_current_language(host->host_context) : 0);
        if (std::strcmp(operation, "setLangType") == 0
            && PyTuple_Size(args) >= 2) {
            const int language = static_cast<int>(
                PyLong_AsLong(PyTuple_GetItem(args, 1)));
            return PyBool_FromLong(HOST_HAS(set_current_language)
                && host->set_current_language(host->host_context, language));
        }
        if ((std::strcmp(operation, "getEncoding") == 0
             || std::strcmp(operation, "getBufferEncoding") == 0)) {
            const uint64_t id = PyTuple_Size(args) >= 2
                ? PyLong_AsUnsignedLongLong(PyTuple_GetItem(args, 1))
                : (host->get_current_buffer_id
                    ? host->get_current_buffer_id(host->host_context) : 0);
            return PyLong_FromLong(HOST_HAS(get_buffer_encoding)
                ? host->get_buffer_encoding(host->host_context, id) : -1);
        }
        if ((std::strcmp(operation, "setEncoding") == 0
             || std::strcmp(operation, "setBufferEncoding") == 0)
            && PyTuple_Size(args) >= 2) {
            const int encoding = static_cast<int>(
                PyLong_AsLong(PyTuple_GetItem(args, 1)));
            const uint64_t id = PyTuple_Size(args) >= 3
                ? PyLong_AsUnsignedLongLong(PyTuple_GetItem(args, 2))
                : (host->get_current_buffer_id
                    ? host->get_current_buffer_id(host->host_context) : 0);
            return PyBool_FromLong(HOST_HAS(set_buffer_encoding)
                && host->set_buffer_encoding(host->host_context, id, encoding));
        }
        if (std::strcmp(operation, "getNppDir") == 0)
            return PyUnicode_FromString(
                QCoreApplication::applicationDirPath().toUtf8().constData());
        if (std::strcmp(operation, "getCommandLine") == 0)
            return PyUnicode_FromString(
                QCoreApplication::arguments().join(QLatin1Char(' ')).toUtf8().constData());
        if (std::strcmp(operation, "getPluginVersion") == 0)
            return PyUnicode_FromString("2.0.0-qt");
        if (std::strcmp(operation, "outputDebugString") == 0
            && PyTuple_Size(args) >= 2) {
            if (active->writer)
                active->writer(pythonText(PyTuple_GetItem(args, 1)));
            Py_RETURN_NONE;
        }
        if (std::strcmp(operation, "getBufferFilename") == 0
            && PyTuple_Size(args) >= 2 && host->get_buffer_file_path) {
            const uint64_t id = PyLong_AsUnsignedLongLong(PyTuple_GetItem(args, 1));
            const size_t size = host->get_buffer_file_path(
                host->host_context, id, nullptr, 0);
            QByteArray data(static_cast<int>(size) + 1, '\0');
            host->get_buffer_file_path(host->host_context, id,
                                       data.data(), data.size());
            return PyUnicode_DecodeUTF8(data.constData(), size, "replace");
        }
        if (std::strcmp(operation, "messageBox") == 0
            && PyTuple_Size(args) >= 2) {
            const QString message = pythonText(PyTuple_GetItem(args, 1));
            const QString title = PyTuple_Size(args) >= 3
                ? pythonText(PyTuple_GetItem(args, 2))
                : QStringLiteral("PythonScript");
            QMessageBox::information(QApplication::activeWindow(), title, message);
            return PyLong_FromLong(0);
        }
        if (std::strcmp(operation, "prompt") == 0
            && PyTuple_Size(args) >= 3) {
            const QString prompt = pythonText(PyTuple_GetItem(args, 1));
            const QString title = pythonText(PyTuple_GetItem(args, 2));
            const QString initial = PyTuple_Size(args) >= 4
                ? pythonText(PyTuple_GetItem(args, 3)) : QString();
            bool accepted = false;
            const QString result = QInputDialog::getText(
                QApplication::activeWindow(), title, prompt,
                QLineEdit::Normal, initial, &accepted);
            if (!accepted)
                Py_RETURN_NONE;
            return PyUnicode_FromString(result.toUtf8().constData());
        }
        PyErr_Format(PyExc_NotImplementedError,
                     "notepad.%s is not available through host ABI v1", operation);
#undef HOST_HAS
        return nullptr;
    }

    static int trace(PyObject*, PyFrameObject*, int, PyObject*)
    {
        if (!active)
            return 0;
        if ((++active->traceCounter & 0x3f) == 0)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
        if (active->stopRequested) {
            PyErr_SetNone(PyExc_KeyboardInterrupt);
            return -1;
        }
        return 0;
    }

    PyObject* dispatchMethod(int view, const ScintillaApiMethod& method,
                             PyObject* args, int offset)
    {
        if (!host || !host->send_scintilla) {
            PyErr_SetString(PyExc_RuntimeError,
                            "the host does not provide Scintilla messaging");
            return nullptr;
        }
        const Py_ssize_t supplied = PyTuple_Size(args) - offset;
        if (std::strcmp(method.lType, "formatrange") == 0) {
            PyErr_SetString(PyExc_NotImplementedError,
                "formatRange contains native drawing handles and is not portable");
            return nullptr;
        }
        if (std::strcmp(method.lType, "textrange") == 0)
            return dispatchTextRange(view, method, args, offset);
        if (std::strcmp(method.lType, "findtext") == 0)
            return dispatchFindText(view, method, args, offset);
        if (std::strcmp(method.name, "getCurLine") == 0) {
            if (supplied != 0)
                return argumentError(method, supplied);
            const intptr_t position = send(view, SciGetCurrentPosition);
            const intptr_t line = send(view, SciLineFromPosition,
                                       static_cast<uintptr_t>(position));
            const intptr_t length = send(view, SciLineLength,
                                         static_cast<uintptr_t>(line));
            QByteArray buffer(static_cast<int>(std::max<intptr_t>(length + 1, 1)),
                              '\0');
            send(view, method.message, static_cast<uintptr_t>(buffer.size()),
                 reinterpret_cast<intptr_t>(buffer.data()));
            return unicodeResult(buffer.constData(), buffer.size());
        }
        if (std::strcmp(method.name, "getCharacterPointer") == 0
            || std::strcmp(method.name, "getRangePointer") == 0) {
            intptr_t start = 0;
            intptr_t length = send(view, SciGetLength);
            if (std::strcmp(method.name, "getRangePointer") == 0) {
                if (supplied != 2)
                    return argumentError(method, supplied);
                start = PyLong_AsLongLong(PyTuple_GetItem(args, offset));
                length = PyLong_AsLongLong(PyTuple_GetItem(args, offset + 1));
                if (PyErr_Occurred())
                    return nullptr;
            } else if (supplied != 0) {
                return argumentError(method, supplied);
            }
            length = std::max<intptr_t>(0, length);
            QByteArray buffer(static_cast<int>(length + 1), '\0');
            SciTextRange range{{start, start + length}, buffer.data()};
            send(view, SciGetTextRange, 0, reinterpret_cast<intptr_t>(&range));
            return unicodeResult(buffer.constData(), length);
        }

        uintptr_t wParam = 0;
        intptr_t lParam = 0;
        QByteArray wBytes;
        QByteArray lBytes;
        int argument = offset;
        const bool inferredLength = isLengthParameter(method);
        const bool automaticGetText = std::strcmp(method.name, "getText") == 0;

        if (!inferredLength && !automaticGetText
            && std::strcmp(method.wType, "void") != 0
            && std::strcmp(method.wType, "stringresult") != 0) {
            if (argument >= PyTuple_Size(args))
                return argumentError(method, supplied);
            PyObject* object = PyTuple_GetItem(args, argument++);
            if (std::strcmp(method.wType, "string") == 0) {
                wBytes = objectBytes(object);
                wBytes.append('\0');
                wParam = reinterpret_cast<uintptr_t>(wBytes.constData());
            } else {
                bool ok = false;
                wParam = static_cast<uintptr_t>(numericValue(
                    object, method.wType, &ok));
                if (!ok)
                    return typeError(method, method.wName);
            }
        }

        if (std::strcmp(method.lType, "stringresult") == 0) {
            if (argument != PyTuple_Size(args))
                return argumentError(method, supplied);
            return dispatchStringResult(view, method, wParam);
        }
        if (std::strcmp(method.lType, "void") != 0) {
            if (argument >= PyTuple_Size(args))
                return argumentError(method, supplied);
            PyObject* object = PyTuple_GetItem(args, argument++);
            if (std::strcmp(method.lType, "string") == 0) {
                lBytes = objectBytes(object);
                if (inferredLength)
                    wParam = static_cast<uintptr_t>(lBytes.size());
                lBytes.append('\0');
                lParam = reinterpret_cast<intptr_t>(lBytes.constData());
            } else if (std::strcmp(method.lType, "cells") == 0) {
                bool ok = false;
                lBytes = cellsBytes(object, &ok);
                if (!ok)
                    return typeError(method, method.lName);
                if (inferredLength)
                    wParam = static_cast<uintptr_t>(lBytes.size());
                lParam = reinterpret_cast<intptr_t>(lBytes.constData());
            } else {
                bool ok = false;
                lParam = numericValue(object, method.lType, &ok);
                if (!ok)
                    return typeError(method, method.lName);
            }
        }
        if (argument != PyTuple_Size(args))
            return argumentError(method, supplied);
        const intptr_t result = send(view, method.message, wParam, lParam);
        return convertResult(method.resultType, result);
    }

    PyObject* dispatchStringResult(int view, const ScintillaApiMethod& method,
                                   uintptr_t input)
    {
        intptr_t required = 0;
        uintptr_t outputSize = input;
        if (std::strcmp(method.name, "getText") == 0) {
            required = send(view, SciGetLength);
            outputSize = static_cast<uintptr_t>(std::max<intptr_t>(0, required) + 1);
        } else {
            required = send(view, method.message, input, 0);
        }
        QByteArray buffer(static_cast<int>(std::max<intptr_t>(required + 2, 2)), '\0');
        if (std::strcmp(method.name, "getText") != 0
            && std::strcmp(method.wType, "void") == 0)
            outputSize = static_cast<uintptr_t>(buffer.size());
        send(view, method.message, outputSize,
             reinterpret_cast<intptr_t>(buffer.data()));
        return unicodeResult(buffer.constData(), buffer.size());
    }

    PyObject* dispatchTextRange(int view, const ScintillaApiMethod& method,
                                PyObject* args, int offset)
    {
        if (PyTuple_Size(args) - offset != 2)
            return argumentError(method, PyTuple_Size(args) - offset);
        intptr_t start = PyLong_AsLongLong(PyTuple_GetItem(args, offset));
        intptr_t end = PyLong_AsLongLong(PyTuple_GetItem(args, offset + 1));
        if (PyErr_Occurred())
            return nullptr;
        if (end == -1)
            end = send(view, SciGetLength);
        if (end < start)
            std::swap(start, end);
        const intptr_t length = std::max<intptr_t>(0, end - start);
        const bool styled = std::strcmp(method.name, "getStyledText") == 0;
        QByteArray buffer(static_cast<int>((styled ? length * 2 : length) + 2), '\0');
        SciTextRange range{{start, end}, buffer.data()};
        send(view, method.message, 0, reinterpret_cast<intptr_t>(&range));
        if (!styled)
            return unicodeResult(buffer.constData(), length);
        QByteArray text;
        PyObject* styles = PyList_New(length);
        text.reserve(static_cast<int>(length));
        for (intptr_t index = 0; index < length; ++index) {
            text.append(buffer[static_cast<int>(index * 2)]);
            PyList_SET_ITEM(styles, index, PyLong_FromLong(
                static_cast<unsigned char>(buffer[static_cast<int>(index * 2 + 1)])));
        }
        PyObject* tuple = PyTuple_New(2);
        PyTuple_SET_ITEM(tuple, 0, unicodeResult(text.constData(), text.size()));
        PyTuple_SET_ITEM(tuple, 1, styles);
        return tuple;
    }

    PyObject* dispatchFindText(int view, const ScintillaApiMethod& method,
                               PyObject* args, int offset)
    {
        if (PyTuple_Size(args) - offset != 4)
            return argumentError(method, PyTuple_Size(args) - offset);
        const intptr_t flags = PyLong_AsLongLong(PyTuple_GetItem(args, offset));
        const intptr_t start = PyLong_AsLongLong(PyTuple_GetItem(args, offset + 1));
        const intptr_t end = PyLong_AsLongLong(PyTuple_GetItem(args, offset + 2));
        const QByteArray text = objectBytes(PyTuple_GetItem(args, offset + 3));
        if (PyErr_Occurred())
            return nullptr;
        QByteArray terminated = text;
        terminated.append('\0');
        SciTextToFind find{{start, end}, terminated.constData(), {-1, -1}};
        const intptr_t result = send(view, method.message,
            static_cast<uintptr_t>(flags), reinterpret_cast<intptr_t>(&find));
        if (result < 0)
            Py_RETURN_NONE;
        PyObject* tuple = PyTuple_New(2);
        PyTuple_SET_ITEM(tuple, 0, PyLong_FromLongLong(find.chrgText.cpMin));
        PyTuple_SET_ITEM(tuple, 1, PyLong_FromLongLong(find.chrgText.cpMax));
        return tuple;
    }

    static PyObject* convertResult(const char* type, intptr_t result)
    {
        if (std::strcmp(type, "void") == 0)
            Py_RETURN_NONE;
        if (std::strcmp(type, "bool") == 0)
            return PyBool_FromLong(result != 0);
        if (std::strcmp(type, "colour") == 0) {
            PyObject* tuple = PyTuple_New(3);
            PyTuple_SET_ITEM(tuple, 0, PyLong_FromLong(result & 0xff));
            PyTuple_SET_ITEM(tuple, 1, PyLong_FromLong((result >> 8) & 0xff));
            PyTuple_SET_ITEM(tuple, 2, PyLong_FromLong((result >> 16) & 0xff));
            return tuple;
        }
        return PyLong_FromLongLong(result);
    }

    static PyObject* argumentError(const ScintillaApiMethod& method,
                                   Py_ssize_t supplied)
    {
        PyErr_Format(PyExc_TypeError,
                     "editor.%s received an invalid argument count (%zd)",
                     method.name, supplied);
        return nullptr;
    }

    static PyObject* typeError(const ScintillaApiMethod& method,
                               const char* parameter)
    {
        PyErr_Format(PyExc_TypeError, "editor.%s: invalid %s",
                     method.name, parameter);
        return nullptr;
    }

    bool installRuntime(const QString& pluginHome,
                        const QString& configDirectory,
                        QString* errorMessage)
    {
        static PyMethodDef dispatchDefinition = {
            "_npp_dispatch", &Private::dispatch, METH_VARARGS, nullptr};
        static PyMethodDef hasDefinition = {
            "_npp_has_method", &Private::hasMethod, METH_VARARGS, nullptr};
        static PyMethodDef consoleDefinition = {
            "_npp_console_write", &Private::consoleWrite, METH_VARARGS, nullptr};
        static PyMethodDef consoleControlDefinition = {
            "_npp_console_control", &Private::controlConsole, METH_VARARGS, nullptr};
        static PyMethodDef callbackDefinition = {
            "_npp_register_callback", &Private::registerCallback, METH_VARARGS, nullptr};
        static PyMethodDef clearDefinition = {
            "_npp_clear_callbacks", &Private::clearCallbacks, METH_VARARGS, nullptr};
        static PyMethodDef notepadDefinition = {
            "_npp_notepad_dispatch", &Private::notepadDispatch, METH_VARARGS, nullptr};
        mainDictionary = PyModule_GetDict(PyImport_AddModule("__main__"));
        const struct Entry { const char* name; PyMethodDef* definition; } entries[] = {
            {"_npp_dispatch", &dispatchDefinition},
            {"_npp_has_method", &hasDefinition},
            {"_npp_console_write", &consoleDefinition},
            {"_npp_console_control", &consoleControlDefinition},
            {"_npp_register_callback", &callbackDefinition},
            {"_npp_clear_callbacks", &clearDefinition},
            {"_npp_notepad_dispatch", &notepadDefinition},
        };
        for (const Entry& entry : entries) {
            PyObject* function = PyCFunction_New(entry.definition, nullptr);
            PyDict_SetItemString(mainDictionary, entry.name, function);
            Py_DECREF(function);
        }

        const char* bootstrap = R"PY(
import functools, re, sys, time, types

class _EditorMatch:
    def __init__(self, match, base, source):
        self._match, self._base, self._source = match, base, source
    def __getattr__(self, name): return getattr(self._match, name)
    def _byte(self, character):
        if character < 0: return character
        return self._base + len(self._source[:character].encode('utf-8'))
    def start(self, group=0): return self._byte(self._match.start(group))
    def end(self, group=0): return self._byte(self._match.end(group))
    def span(self, group=0): return (self.start(group), self.end(group))

class _ScintillaEditor:
    WHOLEDOC = 0x10000000
    def __init__(self, view=-1): self._view = view
    def __getattr__(self, name):
        if _npp_has_method(name):
            return functools.partial(_npp_dispatch, self._view, name)
        raise AttributeError(name)
    def __len__(self): return self.getLength()
    def __getitem__(self, line): return self.getLine(line)
    def write(self, text): return self.addText(text)
    def callback(self, callable, events):
        return _npp_register_callback(self._view, callable, events, False)
    def callbackSync(self, callable, events):
        return _npp_register_callback(self._view, callable, events, True)
    def clearCallbacks(self, callable=None, events=None):
        if events is None and isinstance(callable, (list, tuple)):
            callable, events = None, callable
        return _npp_clear_callbacks(self._view, callable, events)
    def setTarget(self, start, end):
        self.setTargetStart(start); self.setTargetEnd(end)
    def getUserCharSelection(self):
        start, end = self.getSelectionStart(), self.getSelectionEnd()
        return (start, end) if start != end else (0, self.getLength())
    def getUserLineSelection(self):
        start, end = self.getUserCharSelection()
        return self.lineFromPosition(start), self.lineFromPosition(end)
    def deleteLine(self, line):
        start = self.positionFromLine(line)
        return self.deleteRange(start, self.positionFromLine(line + 1) - start)
    def replaceWholeLine(self, line, text):
        start = self.positionFromLine(line)
        self.setTarget(start, self.positionFromLine(line + 1))
        return self.replaceTarget(text)
    def replaceLine(self, line, text):
        start = self.positionFromLine(line)
        end = self.getLineEndPosition(line)
        self.setTarget(start, end)
        return self.replaceTarget(text)
    def forEachLine(self, function):
        line = 0
        while line < self.getLineCount():
            step = function(self.getLine(line), line, self.getLineCount())
            line += 1 if step is None else int(step)
    def getWord(self, position=None, useOnlyWordChars=True):
        if position is None: position = self.getCurrentPos()
        start = self.wordStartPosition(position, bool(useOnlyWordChars))
        end = self.wordEndPosition(position, bool(useOnlyWordChars))
        return self.getTextRange(start, end)
    def getCurrentWord(self): return self.getWord()
    def flash(self, milliseconds=50):
        colours = [(self.styleGetFore(style), self.styleGetBack(style))
                   for style in range(256)]
        try:
            for style, (fore, back) in enumerate(colours):
                self.styleSetFore(style, back)
                self.styleSetBack(style, fore)
            time.sleep(max(0, int(milliseconds)) / 1000.0)
        finally:
            for style, (fore, back) in enumerate(colours):
                self.styleSetFore(style, fore)
                self.styleSetBack(style, back)
    def _search_range(self, start, end):
        start = max(0, int(start))
        end = self.getLength() if int(end) < 0 else int(end)
        return start, end, self.getTextRange(start, end)
    def _regex_flags(self, flags):
        return int(flags) & ~self.WHOLEDOC
    def _iterate_matches(self, pattern, handler, flags=0, startPosition=0,
                         endPosition=-1, maxCount=0):
        start, end, source = self._search_range(startPosition, endPosition)
        count = 0
        for match in re.finditer(pattern, source, self._regex_flags(flags)):
            handler(_EditorMatch(match, start, source))
            count += 1
            if maxCount and count >= int(maxCount): break
    def search(self, search, handlerFunction, flags=0, startPosition=0,
               endPosition=-1, maxCount=0):
        return self._iterate_matches(re.escape(str(search)), handlerFunction,
                                     flags, startPosition, endPosition, maxCount)
    def research(self, search, handlerFunction, flags=0, startPosition=0,
                 endPosition=-1, maxCount=0):
        return self._iterate_matches(str(search), handlerFunction, flags,
                                     startPosition, endPosition, maxCount)
    def _replace_matches(self, pattern, replacement, flags=0, startPosition=0,
                         endPosition=-1, maxCount=0):
        start, end, source = self._search_range(startPosition, endPosition)
        value = replacement
        if callable(replacement):
            value = lambda match: str(replacement(_EditorMatch(match, start, source)))
        result, count = re.subn(pattern, value, source,
                                count=max(0, int(maxCount)),
                                flags=self._regex_flags(flags))
        if count:
            self.setTarget(start, end)
            self.replaceTarget(result)
    def replace(self, search, replacement, flags=0, startPosition=0,
                endPosition=-1, maxCount=0):
        return self._replace_matches(re.escape(str(search)), replacement, flags,
                                     startPosition, endPosition, maxCount)
    def rereplace(self, search, replacement, flags=0, startPosition=0,
                  endPosition=-1, maxCount=0):
        return self._replace_matches(str(search), replacement, flags,
                                     startPosition, endPosition, maxCount)

class _Notepad:
    def callback(self, callable, events):
        return _npp_register_callback(-2, callable, events, False)
    def clearCallbacks(self, callable=None, events=None):
        if events is None and isinstance(callable, (list, tuple)):
            callable, events = None, callable
        return _npp_clear_callbacks(-2, callable, events)

def _notepad_method(name):
    return lambda self, *args: _npp_notepad_dispatch(name, *args)

for _name in ('getCurrentFilename', 'getCurrentBufferID', 'getCurrentView',
              'getPluginConfigDir', 'getPluginHomePath', 'getVersion', 'open',
              'new', 'save', 'saveAs', 'saveAsCopy', 'saveSession',
              'saveCurrentSession', 'loadSession', 'menuCommand', 'setStatusBar',
              'close', 'closeAll', 'closeAllButCurrent', 'saveAllFiles',
              'reloadCurrentDocument', 'activateFile', 'reloadFile', 'saveFile',
              'getBufferFilename', 'getCurrentDocIndex', 'activateIndex',
              'activateBufferID', 'getFiles', 'getCurrentLine', 'getLangType',
              'getCurrentLang', 'setLangType', 'getEncoding',
              'getBufferEncoding', 'setEncoding', 'setBufferEncoding',
              'getNppDir', 'getCommandLine', 'getPluginVersion',
              'outputDebugString', 'messageBox', 'prompt'):
    setattr(_Notepad, _name, _notepad_method(_name))

class _Console:
    def write(self, value): _npp_console_write(value)
    def flush(self): pass
    def show(self): _npp_console_control('show')
    def hide(self): _npp_console_control('hide')
    def clear(self): _npp_console_control('clear')

editor = _ScintillaEditor(-1)
editor1 = _ScintillaEditor(0)
editor2 = _ScintillaEditor(1)
notepad = _Notepad()
console = _Console()
Npp = types.ModuleType('Npp')
for _name in ('editor', 'editor1', 'editor2', 'notepad', 'console'):
    setattr(Npp, _name, globals()[_name])
NOTIFICATION = types.SimpleNamespace(
    READY=1001, FILEBEFORECLOSE=1003, FILEOPENED=1004, FILECLOSED=1005,
    FILEBEFOREOPEN=1006, FILEBEFORESAVE=1007, FILESAVED=1008,
    SHUTDOWN=1009, BUFFERACTIVATED=1010, LANGCHANGED=1011,
    FILEBEFORELOAD=1014, FILELOADFAILED=1015, DARKMODECHANGED=1027)
LANGTYPE = types.SimpleNamespace(TXT=0, PHP=1, C=2, CPP=3, CS=4, JAVA=6,
                                HTML=8, XML=9, JAVASCRIPT=19, PYTHON=22,
                                JSON=57)
BUFFERENCODING = types.SimpleNamespace(ANSI=0, UTF8=1, UCS2BE=2, UCS2LE=3,
                                       UTF8WITHOUTBOM=4)
STATUSBARSECTION = types.SimpleNamespace(DOCTYPE=0, DOCSIZE=1, CURPOS=2,
                                         EOFFORMAT=3, UNICODETYPE=4,
                                         TYPINGMODE=5)
MENUCOMMAND = types.SimpleNamespace(
    FILE_NEW=41001, FILE_OPEN=41002, FILE_CLOSE=41003, FILE_CLOSEALL=41004,
    FILE_CLOSEALL_BUT_CURRENT=41005, FILE_SAVE=41006, FILE_SAVEALL=41007,
    FILE_SAVEAS=41008, FILE_CLOSEALL_TOLEFT=41009, FILE_PRINT=41010,
    FILE_EXIT=41011, FILE_LOADSESSION=41012, FILE_SAVESESSION=41013,
    FILE_RELOAD=41014, FILE_SAVECOPYAS=41015, FILE_CLOSEALL_TORIGHT=41018)
for _name in ('NOTIFICATION', 'LANGTYPE', 'BUFFERENCODING', 'STATUSBARSECTION',
              'MENUCOMMAND'):
    setattr(Npp, _name, globals()[_name])
sys.modules['Npp'] = Npp
sys.stdout = console
sys.stderr = console
)PY";
        if (PyRun_SimpleString(bootstrap) != 0) {
            if (errorMessage)
                *errorMessage = takePythonError();
            return false;
        }

        PyObject* module = PyDict_GetItemString(mainDictionary, "Npp");
        QHash<QByteArray, PyObject*> namespaces;
        for (const ScintillaApiConstant& constant : scintillaApiConstants) {
            PyObject* value = PyLong_FromLongLong(constant.value);
            PyObject_SetAttrString(module, constant.name, value);
            if (constant.enumName[0] && constant.memberName[0]) {
                PyObject* space = namespaces.value(constant.enumName, nullptr);
                if (!space) {
                    space = PyModule_New(constant.enumName);
                    namespaces.insert(constant.enumName, space);
                    PyObject_SetAttrString(module, constant.enumName, space);
                }
                PyObject_SetAttrString(space, constant.memberName, value);
            }
            Py_DECREF(value);
        }
        for (PyObject* space : namespaces)
            Py_DECREF(space);

        PyObject* sysPath = PySys_GetObject("path");
        const QStringList paths = {
            QDir(pluginHome).filePath(QStringLiteral("PythonScript/lib")),
            QDir(pluginHome).filePath(QStringLiteral("PythonScript/scripts")),
            QDir(configDirectory).filePath(QStringLiteral("PythonScript/lib")),
            QDir(configDirectory).filePath(QStringLiteral("PythonScript/scripts")),
        };
        for (auto iterator = paths.crbegin(); iterator != paths.crend(); ++iterator) {
            PyObject* path = PyUnicode_FromString(iterator->toUtf8().constData());
            PyList_Insert(sysPath, 0, path);
            Py_DECREF(path);
        }
        return true;
    }

    void clearPythonCallbacks()
    {
        for (const Callback& callback : callbacks)
            Py_XDECREF(callback.callable);
        callbacks.clear();
    }
};

EmbeddedPythonEngine::Private* EmbeddedPythonEngine::Private::active = nullptr;

EmbeddedPythonEngine::EmbeddedPythonEngine()
    : _private(std::make_unique<Private>())
{
}

EmbeddedPythonEngine::~EmbeddedPythonEngine()
{
    shutdown();
}

bool EmbeddedPythonEngine::initialize(const NppPluginHostInfo* host,
                                      const QString& pluginHome,
                                      const QString& configDirectory,
                                      ConsoleWriter writer,
                                      ConsoleControl consoleControl,
                                      QString* errorMessage)
{
    if (_private->initialized)
        return true;
    if (!host || !host->send_scintilla) {
        if (errorMessage)
            *errorMessage = QStringLiteral("The host does not expose Scintilla messaging");
        return false;
    }
    _private->host = host;
    _private->writer = std::move(writer);
    _private->consoleControl = std::move(consoleControl);
    for (const ScintillaApiMethod& method : scintillaApiMethods)
        _private->methods.insert(method.name, &method);
    _private->ownsInterpreter = !Py_IsInitialized();
    if (_private->ownsInterpreter)
        Py_Initialize();
    if (!Py_IsInitialized()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("Python initialization failed");
        return false;
    }
    Private::active = _private.get();
    if (!_private->installRuntime(pluginHome, configDirectory, errorMessage)) {
        shutdown();
        return false;
    }
    _private->initialized = true;
    return true;
}

bool EmbeddedPythonEngine::executeFile(const QString& path, QString* errorMessage)
{
    if (!_private->initialized) {
        if (errorMessage)
            *errorMessage = QStringLiteral("Embedded Python is not initialized");
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorMessage)
            *errorMessage = file.errorString();
        return false;
    }
    const QByteArray source = file.readAll();
    const QByteArray filename = QFileInfo(path).absoluteFilePath().toUtf8();
    PyObject* code = Py_CompileString(source.constData(), filename.constData(),
                                      Py_file_input);
    if (!code) {
        const QString failure = takePythonError();
        if (_private->writer)
            _private->writer(failure + QLatin1Char('\n'));
        if (errorMessage)
            *errorMessage = failure;
        return false;
    }
    PyObject* pythonPath = PyUnicode_FromString(filename.constData());
    PyDict_SetItemString(_private->mainDictionary, "__file__", pythonPath);
    Py_DECREF(pythonPath);
    _private->running = true;
    _private->stopRequested = false;
    _private->traceCounter = 0;
    PyEval_SetTrace(&Private::trace, nullptr);
    PyObject* result = PyEval_EvalCode(code, _private->mainDictionary,
                                      _private->mainDictionary);
    PyEval_SetTrace(nullptr, nullptr);
    Py_DECREF(code);
    _private->running = false;
    if (!result) {
        const QString failure = takePythonError();
        if (_private->writer)
            _private->writer(failure + QLatin1Char('\n'));
        if (errorMessage)
            *errorMessage = failure;
        return false;
    }
    Py_DECREF(result);
    return true;
}

void EmbeddedPythonEngine::requestStop()
{
    _private->stopRequested = true;
}

void EmbeddedPythonEngine::notify(const NppPluginNotification& notification)
{
    if (!_private->initialized)
        return;
    int editorEvent = 0;
    if (notification.code == NPP_PLUGIN_NOTIFICATION_TEXT_MODIFIED)
        editorEvent = 2008; // SCN_MODIFIED
    else if (notification.code == NPP_PLUGIN_NOTIFICATION_UPDATE_UI)
        editorEvent = 2007; // SCN_UPDATEUI
    static const int notepadEvents[] = {
        0, 1001, 1009, 1014, 1006, 1004, 1015, 1003,
        1005, 1007, 1008, 1010, 1011, 0, 0, 1027};
    const int notepadEvent = notification.code < sizeof(notepadEvents) / sizeof(int)
        ? notepadEvents[notification.code] : 0;
    if (!editorEvent && !notepadEvent)
        return;
    PyObject* editorArguments = editorEvent
        ? PyModule_New("ScintillaNotification") : nullptr;
    const auto setAttribute = [editorArguments](const char* name, PyObject* value) {
        if (!value)
            return;
        PyObject_SetAttrString(editorArguments, name, value);
        Py_DECREF(value);
    };
    if (editorArguments) {
        setAttribute("code", PyLong_FromLong(editorEvent));
        setAttribute("position", PyLong_FromLongLong(notification.position));
        setAttribute("length", PyLong_FromLongLong(notification.length));
        setAttribute("modificationType",
                     PyLong_FromUnsignedLong(notification.modification_type));
        setAttribute("updated", PyLong_FromUnsignedLong(notification.updated));
        if (notification.text_utf8)
            setAttribute("text", PyUnicode_FromString(notification.text_utf8));
    }
    PyObject* notepadArguments = nullptr;
    if (notepadEvent) {
        notepadArguments = PyDict_New();
        PyObject* code = PyLong_FromLong(notepadEvent);
        PyObject* buffer = PyLong_FromUnsignedLongLong(notification.buffer_id);
        PyDict_SetItemString(notepadArguments, "code", code);
        PyDict_SetItemString(notepadArguments, "bufferID", buffer);
        Py_DECREF(code);
        Py_DECREF(buffer);
    }
    QVector<Private::Callback> callbacks = _private->callbacks;
    for (Private::Callback& callback : callbacks)
        Py_INCREF(callback.callable);
    for (const Private::Callback& callback : callbacks) {
        const bool isNotepad = callback.view == -2;
        const int event = isNotepad ? notepadEvent : editorEvent;
        PyObject* arguments = isNotepad ? notepadArguments : editorArguments;
        if (!event || !arguments || !callback.events.contains(event))
            continue;
        if (!isNotepad && callback.view >= 0
            && callback.view != notification.source_view)
            continue;
        PyObject* result = PyObject_CallFunctionObjArgs(
            callback.callable, arguments, nullptr);
        if (!result) {
            const QString failure = takePythonError();
            if (_private->writer)
                _private->writer(failure + QLatin1Char('\n'));
        } else {
            Py_DECREF(result);
        }
    }
    for (Private::Callback& callback : callbacks)
        Py_DECREF(callback.callable);
    Py_XDECREF(editorArguments);
    Py_XDECREF(notepadArguments);
}

void EmbeddedPythonEngine::shutdown()
{
    if (!_private || (!_private->initialized && !Private::active))
        return;
    _private->clearPythonCallbacks();
    _private->mainDictionary = nullptr;
    _private->initialized = false;
    if (Private::active == _private.get())
        Private::active = nullptr;
    if (_private->ownsInterpreter && Py_IsInitialized())
        Py_FinalizeEx();
    _private->ownsInterpreter = false;
}

bool EmbeddedPythonEngine::isInitialized() const
{
    return _private->initialized;
}

bool EmbeddedPythonEngine::isRunning() const
{
    return _private->running;
}

} // namespace PythonScriptQt
