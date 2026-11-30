#!/usr/bin/env python3
"""Generate Android client-only Firebase values from a registered app config."""
import argparse
import json
from pathlib import Path
import re
import xml.etree.ElementTree as ET

PACKAGE = "com.genyleap.genycaster"


def generate(source: Path, output: Path) -> None:
    if source.stat().st_size > 65536:
        raise ValueError("Firebase client configuration exceeds size limit")
    config = json.loads(source.read_text(encoding="utf-8"))
    if not isinstance(config, dict) or config.get("type") == "service_account" or "private_key" in config:
        raise ValueError("Expected Firebase Android client config, not server credentials")
    project = config["project_info"]
    number, project_id = project["project_number"], project["project_id"]
    matches = [client for client in config["client"]
               if client["client_info"].get("android_client_info", {}).get("package_name") == PACKAGE]
    if len(matches) != 1:
        raise ValueError("Expected exactly one matching Genycaster Android client")
    client = matches[0]
    app_id = client["client_info"]["mobilesdk_app_id"]
    keys = client["api_key"]
    if len(keys) != 1:
        raise ValueError("Expected exactly one Firebase client API key")
    key = keys[0]["current_key"]
    if not re.fullmatch(r"[0-9]{1,20}", number) or not re.fullmatch(r"[a-z][a-z0-9-]{4,62}", project_id):
        raise ValueError("Invalid Firebase project identifiers")
    if not re.fullmatch(r"1:" + number + r":android:[a-f0-9]+", app_id):
        raise ValueError("Firebase App ID does not match sender project")
    if not re.fullmatch(r"AIza[A-Za-z0-9_-]{35}", key):
        raise ValueError("Invalid Firebase client API key format")
    resources = ET.Element("resources")
    for name, value in (("google_app_id", app_id), ("gcm_defaultSenderId", number),
                        ("google_api_key", key), ("project_id", project_id)):
        ET.SubElement(resources, "string", name=name, translatable="false").text = value
    ET.indent(resources)
    data = ET.tostring(resources, encoding="utf-8", xml_declaration=True) + b"\n"
    output.parent.mkdir(parents=True, exist_ok=True)
    if not output.exists() or output.read_bytes() != data:
        output.write_bytes(data)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        generate(args.source, args.output)
    except (OSError, ValueError, TypeError, KeyError, AttributeError):
        # Never print input values or JSON decoder context into build logs.
        parser.exit(1, "Invalid Firebase Android client configuration or output path\n")


if __name__ == "__main__":
    main()
