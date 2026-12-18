#!/usr/bin/env python3
"""Generate the MAVLink protocol dictionary shipped with the Robot-UI MAVLink plugin.

The dictionary is data only: message names/ids, field types/array lengths/units/
descriptions, and MAV_CMD names/ids/parameter metadata.  It is generated from
the official MAVLink XML dialects, never hand-authored in mavlink.cpp.

Usage:
    python generate_protocol_dictionary.py
    python generate_protocol_dictionary.py --dialect-dir ../dialect --output ../generated/mavlink_dictionary.inc
"""
from __future__ import annotations

import argparse
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET


TYPE_MAP = {
    "char": "char",
    "uint8_t": "u8",
    "uint8_t_mavlink_version": "u8",
    "int8_t": "i8",
    "uint16_t": "u16",
    "int16_t": "i16",
    "uint32_t": "u32",
    "int32_t": "i32",
    "uint64_t": "u64",
    "int64_t": "i64",
    "float": "f32",
    "double": "f64",
}


def clean_text(text: str) -> str:
    return " ".join((text or "").split())


def node_text(node: ET.Element | None) -> str:
    if node is None:
        return ""
    return clean_text("".join(node.itertext()))


def c_string(value: str) -> str:
    value = value.replace("\\", "\\\\").replace('"', '\\"')
    value = value.replace("\r", "\\r").replace("\n", "\\n").replace("\t", "\\t")
    return '"' + value + '"'


def parse_type(type_text: str) -> tuple[str, int]:
    text = (type_text or "").strip()
    array_length = 0
    match = re.match(r"^([^\[]+)\[(\d+)\]$", text)
    if match:
        text = match.group(1)
        array_length = int(match.group(2))
    if text not in TYPE_MAP:
        raise ValueError("unsupported MAVLink field type: " + type_text)
    return TYPE_MAP[text], array_length


class Dialect:
    def __init__(self, root_file: Path, search_dir: Path):
        self.search_dir = search_dir
        self.messages: dict[str, dict] = {}
        self.commands: dict[str, dict] = {}
        self._seen_files: set[Path] = set()
        self._load(root_file)

    def _resolve_include(self, name: str) -> Path:
        candidates = [
            self.search_dir / (name if name.endswith(".xml") else name + ".xml"),
            self.search_dir / "v1.0" / (name if name.endswith(".xml") else name + ".xml"),
            self.search_dir.parent / name,
        ]
        for path in candidates:
            if path.is_file():
                return path
        raise FileNotFoundError("included MAVLink XML not found: " + name)

    def _load(self, path: Path) -> None:
        path = path.resolve()
        if path in self._seen_files:
            return
        self._seen_files.add(path)
        root = ET.parse(path).getroot()

        for include in root.findall("include"):
            self._load(self._resolve_include((include.text or "").strip()))

        for enum in root.findall("enums/enum"):
            if enum.attrib.get("name") != "MAV_CMD":
                continue
            for entry in enum.findall("entry"):
                name = entry.attrib.get("name", "")
                if not name or name == "MAV_CMD_ENUM_END":
                    continue
                try:
                    command_id = int(entry.attrib.get("value", ""))
                except ValueError:
                    continue
                params = {int(p.attrib.get("index", "0") or "0"): p
                          for p in entry.findall("param")}
                # COMMAND_LONG/COMMAND_INT always carry param1..param7.  XML
                # omits parameters a command does not use; keep slots for all
                # seven so every command parameter name is a valid dictionary
                # reference, with blank metadata where the dialect says none.
                param_list = []
                for index in range(1, 8):
                    p = params.get(index)
                    param_list.append({
                        "name": "param%d" % index,
                        "label": (p.attrib.get("label", "") if p is not None else ""),
                        "unit": (p.attrib.get("units", "") if p is not None else ""),
                        "description": node_text(p),
                    })
                self.commands[name] = {
                    "name": name,
                    "id": command_id,
                    "description": node_text(entry.find("description")),
                    "params": param_list,
                }

        for message in root.findall("messages/message"):
            name = message.attrib.get("name", "")
            if not name:
                continue
            try:
                message_id = int(message.attrib.get("id", ""))
            except ValueError:
                continue
            fields = []
            # Fields under <extensions> are sent on the wire as well; include
            # their metadata in the dictionary.
            for child in message:
                candidates = [child] if child.tag == "field" else child.findall("field")
                for field in candidates:
                    field_name = field.attrib.get("name", "")
                    if not field_name:
                        continue
                    field_type, array_length = parse_type(field.attrib.get("type", ""))
                    fields.append({
                        "name": field_name,
                        "type": field_type,
                        "array_length": array_length,
                        "unit": field.attrib.get("units", ""),
                        "description": node_text(field),
                    })
            self.messages[name] = {
                "name": name,
                "id": message_id,
                "fields": fields,
            }


def identifier(name: str) -> str:
    return re.sub(r"[^A-Za-z0-9_]", "_", name)


def emit(dialect: Dialect, output: Path, root_file: Path) -> None:
    lines: list[str] = []
    lines.append("// AUTO-GENERATED by tools/generate_protocol_dictionary.py — do not edit.")
    lines.append("// Source dialect: %s (includes resolved from the same XML directory)." % root_file.name)
    lines.append("// Data only: message fields and MAV_CMD parameter metadata from the official MAVLink XML.")
    lines.append("")

    messages = sorted(dialect.messages.values(), key=lambda m: (m["id"], m["name"]))
    for message in messages:
        symbol = identifier(message["name"])
        lines.append("static const RuiProtocolMessageFieldDesc kMavlinkFields_%s[] = {" % symbol)
        if not message["fields"]:
            lines.append("    { nullptr, nullptr, 0, nullptr, nullptr },")
        for field in message["fields"]:
            lines.append("    { %s, %s, %du, %s, %s }," % (
                c_string(field["name"]), c_string(field["type"]),
                field["array_length"], c_string(field["unit"]),
                c_string(field["description"])))
        lines.append("};")
        lines.append("")

    lines.append("static const RuiProtocolMessageDesc kMavlinkDictionaryMessages[] = {")
    for message in messages:
        symbol = identifier(message["name"])
        count = len(message["fields"])
        pointer = ("kMavlinkFields_%s" % symbol) if count else "nullptr"
        lines.append("    { %s, %uu, %s, %uu }," % (
            c_string(message["name"]), message["id"], pointer, count))
    lines.append("};")
    lines.append("static const uint32_t kMavlinkDictionaryMessageCount = %du;" % len(messages))
    lines.append("")

    commands = sorted(dialect.commands.values(), key=lambda c: (c["id"], c["name"]))
    for command in commands:
        symbol = identifier(command["name"])
        lines.append("static const RuiProtocolCommandParamDesc kMavlinkParams_%s[] = {" % symbol)
        for param in command["params"]:
            lines.append("    { %s, %s, %s, %s, %s }," % (
                c_string(param["name"]), c_string("f32"), c_string(param["label"]),
                c_string(param["unit"]), c_string(param["description"])))
        lines.append("};")
        lines.append("")

    lines.append("static const RuiProtocolCommandDesc kMavlinkDictionaryCommands[] = {")
    for command in commands:
        symbol = identifier(command["name"])
        lines.append("    { %s, %uu, %s, kMavlinkParams_%s, 7u }," % (
            c_string(command["name"]), command["id"],
            c_string(command["description"]), symbol))
    lines.append("};")
    lines.append("static const uint32_t kMavlinkDictionaryCommandCount = %du;" % len(commands))
    lines.append("")

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print("generated %s: %d messages, %d commands" % (
        output, len(messages), len(commands)))


def main(argv: list[str]) -> int:
    here = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dialect", default=str(here.parent / "dialect" / "common.xml"))
    parser.add_argument("--output", default=str(here.parent / "generated" / "mavlink_dictionary.inc"))
    parser.add_argument("--dialect-dir", default=None,
                        help="directory searched for XML includes (default: directory containing --dialect)")
    args = parser.parse_args(argv)
    root_file = Path(args.dialect).resolve()
    dialect_dir = Path(args.dialect_dir).resolve() if args.dialect_dir else root_file.parent
    dialect = Dialect(root_file, dialect_dir)
    emit(dialect, Path(args.output), root_file)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
