# PythonScript Qt port

This is Jiang Liwei's independent Qt port of the original PythonScript plugin
for [Notepad++ for Qt](https://github.com/1193561652/notepad-plus-plus/tree/qt-port).
Port source: <https://github.com/1193561652/PythonScript/tree/qt-port>.
Original source: <https://github.com/bruderstein/PythonScript>. The port is
GPL-2.0-or-later; see [../license.txt](../license.txt) and
[../QT_PORT_NOTICE.md](../QT_PORT_NOTICE.md).

The `v2.0.0` menu manager, script-directory and console structure remains the design
reference. The Qt port embeds the platform's Python 3 runtime in the plugin process;
scripts no longer run through an external executable or temporary document files.
Scripts are exposed as dynamic commands and can import the compatibility objects from
the `Npp` module.

The module is `PythonScript-qt`; legacy ABI exports intentionally register no commands.

## Editor API

`editor`, `editor1`, and `editor2` dispatch directly to the host's Scintilla views.
The 743 methods, 2,306 upstream values, and 775 generated SCI/SCN identifiers come
from `PythonScript/src/Scintilla.iface`; strings, colours, cells, text ranges, styled
text, search ranges, and string results have portable adapters. `formatRange` is the
sole deliberate exception because its contract contains native printer/drawing handles.

The callback API is available, but the current host ABI can forward only modified and
update-UI notifications. Expanding the notification payload belongs in the shared host
ABI rather than in platform-specific plugin code.

The `notepad` object currently implements the operations exposed by host ABI v1:
current file/buffer/view queries, paths/version, open/new/save, menu commands, status
text, buffer filenames, message boxes, and prompts. Other original Notepad++ commands
raise `NotImplementedError` until the host ABI provides them.

## Build and test

The build requires Qt Widgets and Python 3 development files. A normal CMake build
links `PythonScript-qt` to the embedded Python library. CTest runs an in-process ABI
test that executes a real script against two simulated editor views, plus a generated
API consistency check.
