# PythonScript Qt port

This is Jiang Liwei's independent Qt port of the original PythonScript plugin
for [Notepad++ for Qt](https://github.com/1193561652/notepad-plus-plus/tree/qt-port).
Port source: <https://github.com/1193561652/PythonScript/tree/qt-port>.
Original source: <https://github.com/bruderstein/PythonScript>. The port is
GPL-2.0-or-later; see [../license.txt](../license.txt) and
[../QT_PORT_NOTICE.md](../QT_PORT_NOTICE.md).

The `v2.0.0` menu manager, script-directory and console structure remains the design
reference. The Qt port uses a configurable platform Python executable and a small
document bridge instead of embedding the Windows Python 2 build. Scripts are exposed
as dynamic commands and receive `editor` and `notepad` compatibility objects.

The module is `PythonScript-qt`; legacy ABI exports intentionally register no commands.

The default external runtime is `python` on Windows and `python3` on Unix-like
systems. The configured executable remains authoritative on every platform.

The state bridge covers text, selection, byte positions, lines, basic search,
insert/delete, and deferred `notepad.open/new/save` requests. The external runtime
keeps the plugin cross-platform but is not the original embedded Python 2 runtime.
