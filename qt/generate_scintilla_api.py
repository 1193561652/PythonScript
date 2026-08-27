#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate the compact runtime dispatch table used by the Qt Python bridge."""

from __future__ import annotations

import argparse
import re
from pathlib import Path


FEATURE = re.compile(
    r"^(?:fun|get|set)\s+(\w+)\s+(\w+)=(\d+)\((.*),(.*)\)$"
)
VALUE = re.compile(r"^val\s+(\w+)=(-?(?:0x[0-9A-Fa-f]+|\d+))$")
ENUM = re.compile(r"^enu\s+(\w+)=(\w*)$")
EVENT = re.compile(r"^evt\s+\w+\s+(\w+)=(\d+)\(")


def parameter(value: str) -> tuple[str, str]:
    value = value.strip()
    if not value:
        return "void", ""
    type_name, name = value.split(None, 1)
    return type_name, name


def cpp(value: str) -> str:
    return value.replace("\\", "\\\\").replace('"', '\\"')


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true",
                        help="fail if output is not already up to date")
    parser.add_argument("iface", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()

    methods: list[tuple[str, int, str, str, str, str, str]] = []
    values: list[tuple[str, int]] = []
    enums: list[tuple[str, str]] = []
    events: list[tuple[str, int]] = []
    for raw in args.iface.read_text(encoding="utf-8-sig").splitlines():
        line = raw.strip()
        if match := FEATURE.match(line):
            result_type, name, message, w_raw, l_raw = match.groups()
            w_type, w_name = parameter(w_raw)
            l_type, l_name = parameter(l_raw)
            python_name = name[0].lower() + name[1:]
            methods.append(
                (python_name, int(message), result_type,
                 w_type, w_name, l_type, l_name)
            )
        elif match := VALUE.match(line):
            name, value = match.groups()
            values.append((name, int(value, 0)))
        elif match := ENUM.match(line):
            enums.append(match.groups())
        elif match := EVENT.match(line):
            name, value = match.groups()
            events.append((name.upper(), int(value)))

    def enum_for(name: str) -> tuple[str, str]:
        candidates = [(enum, prefix) for enum, prefix in enums
                      if prefix and name.startswith(prefix)]
        if not candidates:
            return "", ""
        enum, prefix = max(candidates, key=lambda item: len(item[1]))
        return enum.upper(), name[len(prefix):]

    lines = [
        "// Generated from the upstream Scintilla.iface. Do not edit.",
        "// SPDX-License-Identifier: GPL-2.0-or-later",
        "#pragma once",
        "#include <cstddef>",
        "#include <cstdint>",
        "namespace PythonScriptQt {",
        "struct ScintillaApiMethod {",
        "    const char* name; uint32_t message; const char* resultType;",
        "    const char* wType; const char* wName;",
        "    const char* lType; const char* lName;",
        "};",
        "struct ScintillaApiConstant {",
        "    const char* name; int64_t value;",
        "    const char* enumName; const char* memberName;",
        "};",
        "inline constexpr ScintillaApiMethod scintillaApiMethods[] = {",
    ]
    for method in methods:
        name, message, result, w_type, w_name, l_type, l_name = method
        lines.append(
            f'    {{"{cpp(name)}", {message}u, "{cpp(result)}", '
            f'"{cpp(w_type)}", "{cpp(w_name)}", '
            f'"{cpp(l_type)}", "{cpp(l_name)}"}},'
        )
    lines.extend([
        "};",
        "inline constexpr ScintillaApiConstant scintillaApiConstants[] = {",
    ])
    for name, value in values:
        enum, member = enum_for(name)
        lines.append(
            f'    {{"{cpp(name)}", {value}LL, "{cpp(enum)}", '
            f'"{cpp(member)}"}},'
        )
    for name, value in events:
        lines.append(
            f'    {{"SCN_{cpp(name)}", {value}LL, '
            f'"SCINTILLANOTIFICATION", "{cpp(name)}"}},'
        )
    for method in methods:
        name, message, *_ = method
        lines.append(
            f'    {{"SCI_{name.upper()}", {message}LL, '
            f'"SCINTILLAMESSAGE", "{name.upper()}"}},'
        )
    lines.extend([
        "};",
        "inline constexpr std::size_t scintillaApiMethodCount =",
        "    sizeof(scintillaApiMethods) / sizeof(scintillaApiMethods[0]);",
        "inline constexpr std::size_t scintillaApiConstantCount =",
        "    sizeof(scintillaApiConstants) / sizeof(scintillaApiConstants[0]);",
        "} // namespace PythonScriptQt",
        "",
    ])
    generated = "\n".join(lines)
    if args.check:
        if not args.output.exists() or args.output.read_text(encoding="utf-8") != generated:
            parser.error(f"{args.output} is out of date")
    else:
        args.output.write_text(generated, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
