#!/usr/bin/env python3
"""Project reviewed Qt translation IDs into background notification resources.

No platform owns translations. Android uses generated resources; the desktop
helper and classic Web Push worker use the same bounded catalog without QML.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import xml.etree.ElementTree as ET

PREFIX = "genycaster.notifications.system_"
IDS = {key: PREFIX + key for key in (
    "channel", "title", "activity", "reply", "mention", "reaction", "recast",
    "follow", "quote", "buzz", "verification", "unread",
)}
IDS.update({"actor_" + key: PREFIX + "actor_" + key for key in ("reply", "mention", "reaction", "recast", "follow", "quote", "buzz")})
IDS.update(open="genycaster.desktop.open", quit="genycaster.desktop.quit")
MARKER = "/* notification-catalog:begin */"
END = "/* notification-catalog:end */"


def load_catalogs(directory: Path) -> dict[str, dict[str, str]]:
    catalogs = {}
    for path in sorted(directory.glob("qml_*.ts")):
        root = ET.parse(path).getroot()
        locale = root.get("language", "")
        if not re.fullmatch(r"[a-z]{2,3}_[A-Z]{2}", locale):
            raise ValueError(f"Unsupported catalog locale: {path}")
        language = locale.split("_")[0]
        if language in catalogs:
            raise ValueError(f"Ambiguous UI language: {locale}")
        messages = {}
        for message in root.findall(".//message"):
            identifier = message.get("id")
            if identifier not in IDS.values():
                continue
            translation = message.find("translation")
            if identifier in messages or translation is None or translation.get("type"):
                raise ValueError(f"Missing/duplicate/unfinished {locale}: {identifier}")
            text = "".join(translation.itertext()).strip()
            if not text or len(text) > 256 or re.search(r"[\x00-\x1f\x7f]", text):
                raise ValueError(f"Invalid notification text {locale}: {identifier}")
            if sorted(re.findall(r"%[1-9n]", text)) != (["%1"] if identifier == IDS["unread"] or identifier.startswith(PREFIX + "actor_") else []):
                raise ValueError(f"Invalid notification placeholders {locale}: {identifier}")
            messages[identifier] = text
        if set(messages) != set(IDS.values()):
            raise ValueError(f"Incomplete notification catalog: {locale}")
        catalogs[language] = {key: messages[identifier] for key, identifier in IDS.items()}
    if "en" not in catalogs:
        raise ValueError("Missing default English notification catalog")
    return catalogs


def write_if_changed(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.is_file() or path.read_text(encoding="utf-8") != text:
        path.write_text(text, encoding="utf-8")


def android_resources(catalogs: dict, destination: Path) -> None:
    # Remove only our generated files, including obsolete locale variants.
    expected = {"values" if language == "en" else f"values-{language}" for language in catalogs}
    for path in destination.glob("values*/geny_push_strings.xml"):
        if path.parent.name not in expected:
            path.unlink()
    for language, values in catalogs.items():
        folder = "values" if language == "en" else f"values-{language}"
        root = ET.Element("resources")
        for key, text in values.items():
            # Android quoting escapes are distinct from XML escaping.
            value = text.replace("\\", "\\\\").replace("'", "\\'").replace('"', '\\"')
            node = ET.SubElement(root, "string", name="geny_push_" + key, formatted="false")
            node.text = value
        ET.indent(root)
        write_if_changed(destination / folder / "geny_push_strings.xml",
                         ET.tostring(root, encoding="unicode") + "\n")


def apple_resources(catalogs: dict, destination: Path) -> None:
    """Project fixed APNs alert keys into native localized bundle resources."""
    for language, values in catalogs.items():
        # The shipped Chinese catalog is Simplified Chinese.
        locale = "zh-Hans" if language == "zh" else language
        keys = ("title", "activity", "verification")
        lines = [
            f'{json.dumps(IDS[key])} = {json.dumps(values[key], ensure_ascii=False)};'
            for key in keys
        ]
        write_if_changed(destination / f"{locale}.lproj" / "Localizable.strings",
                         "\n".join(lines) + "\n")


def render_worker(source: str, catalogs: dict) -> str:
    if source.count(MARKER) != 1 or source.count(END) != 1:
        raise ValueError("Notification worker must have one catalog slot")
    start = source.index(MARKER) + len(MARKER)
    end = source.index(END)
    if end < start:
        raise ValueError("Invalid notification worker catalog slot")
    return source[:start] + json.dumps(catalogs, ensure_ascii=True, separators=(",", ":")) + source[end:]


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--catalogs", type=Path, required=True)
    parser.add_argument("--android", type=Path)
    parser.add_argument("--apple", type=Path)
    parser.add_argument("--json", type=Path)
    parser.add_argument("--worker", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    catalogs = load_catalogs(args.catalogs)
    if args.android:
        android_resources(catalogs, args.android)
    if args.apple:
        apple_resources(catalogs, args.apple)
    if args.json:
        write_if_changed(args.json, json.dumps(catalogs, ensure_ascii=False, separators=(",", ":")) + "\n")
    if args.worker:
        if not args.output:
            parser.error("--worker requires --output")
        write_if_changed(args.output, render_worker(args.worker.read_text(encoding="utf-8"), catalogs))


if __name__ == "__main__":
    main()
