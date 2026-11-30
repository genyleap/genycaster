"""Cross-platform notification catalog projections, including future locales."""
from pathlib import Path
from tempfile import TemporaryDirectory
import json
import unittest
import xml.etree.ElementTree as ET
from ci.generate_notification_catalog import android_resources, apple_resources, load_catalogs, render_worker, IDS, MARKER, END

ROOT = Path(__file__).resolve().parents[1]


class NotificationCatalogTests(unittest.TestCase):
    def test_every_qt_locale_is_exported(self):
        files = list((ROOT / "ui/i18n").glob("qml_*.ts"))
        catalogs = load_catalogs(ROOT / "ui/i18n")
        self.assertEqual(len(catalogs), len(files))
        self.assertGreaterEqual(len(catalogs), 12)
        for path in files:
            root = ET.parse(path).getroot()
            language = root.get("language").split("_")[0]
            messages = {m.get("id"): m.findtext("translation") for m in root.findall(".//message")}
            self.assertEqual(catalogs[language], {key: messages[identifier] for key, identifier in IDS.items()})

    def test_worker_embedding_is_deterministic_and_offline(self):
        catalogs = load_catalogs(ROOT / "ui/i18n")
        source = (ROOT / "ui/wasm/genycaster-sw.js").read_text()
        rendered = render_worker(source, catalogs)
        self.assertEqual(render_worker(rendered, catalogs), rendered)
        self.assertEqual(json.loads(rendered.split(MARKER)[1].split(END)[0]), catalogs)
        self.assertNotIn("New reply", source)

    def test_apple_projection_covers_every_catalog_and_fixed_alert_key(self):
        catalogs = load_catalogs(ROOT / "ui/i18n")
        with TemporaryDirectory() as temporary:
            root = Path(temporary)
            apple_resources(catalogs, root)
            self.assertEqual(len(list(root.glob("*.lproj/Localizable.strings"))), len(catalogs))
            for language, values in catalogs.items():
                locale = "zh-Hans" if language == "zh" else language
                lines = (root / f"{locale}.lproj/Localizable.strings").read_text().splitlines()
                entries = {}
                for line in lines:
                    key, value = line.removesuffix(";").split(" = ", 1)
                    entries[json.loads(key)] = json.loads(value)
                self.assertEqual(entries, {IDS[key]: values[key] for key in ("title", "activity", "verification")})

    def test_native_windows_cold_receiver_reads_generated_catalog(self):
        bridge = (ROOT / "ui/app/platform/push/windows_push_bridge.cpp").read_text()
        cmake = (ROOT / "properties/Windows/Push.cmake").read_text()
        app = (ROOT / "ui/app/main.cpp").read_text()
        self.assertIn('qt_add_resources(genycaster "notification_catalog"', cmake)
        self.assertIn(':/notify/notification_catalog.json', bridge)
        self.assertIn('notificationText(QStringLiteral("activity"),store)', bridge)
        self.assertIn('WindowsPushBridge::setLanguage(tag)', app)
        self.assertNotIn('You have new activity.', bridge)
        self.assertNotIn('store.remove(QString::fromLatin1(languageKey))', bridge)

    def test_missing_translation_fails_generation(self):
        with TemporaryDirectory() as temporary:
            path = Path(temporary) / "qml_en_US.ts"
            root = ET.parse(ROOT / "ui/i18n/qml_en_US.ts").getroot()
            message = root.find(".//message[@id='" + IDS["reply"] + "']/translation")
            message.set("type", "unfinished")
            ET.ElementTree(root).write(path)
            with self.assertRaises(ValueError):
                load_catalogs(Path(temporary))

    def test_android_projection_removes_only_obsolete_generated_files(self):
        catalogs = load_catalogs(ROOT / "ui/i18n")
        with TemporaryDirectory() as temporary:
            root = Path(temporary)
            old = root / "values-xx"
            old.mkdir()
            (old / "geny_push_strings.xml").write_text("old")
            unrelated = old / "other.xml"
            unrelated.write_text("keep")
            android_resources(catalogs, root)
            self.assertFalse((old / "geny_push_strings.xml").exists())
            self.assertEqual(unrelated.read_text(), "keep")
