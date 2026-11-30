import json
from pathlib import Path
import tempfile
import unittest
import xml.etree.ElementTree as ET

from ci.generate_android_firebase_config import generate
from ci.audit_android_release_identity import validate_fcm


class FirebaseConfigurationTest(unittest.TestCase):
    def setUp(self):
        self.config = {"project_info": {"project_number": "123456789",
                                        "project_id": "fixture-push"},
                       "client": [{"client_info": {
                           "mobilesdk_app_id": "1:123456789:android:abcdef1234",
                           "android_client_info": {"package_name": "com.genyleap.genycaster"}},
                           "api_key": [{"current_key": "AIza" + "x" * 35}]}]}

    def generate_values(self, config):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "google-services.json"
            output = Path(directory) / "values.xml"
            source.write_text(json.dumps(config))
            generate(source, output)
            return {element.attrib["name"]: element.text for element in ET.parse(output).getroot()}

    def test_generate_exact_client_resources(self):
        values = self.generate_values(self.config)
        self.assertEqual(values, {
            "google_app_id": "1:123456789:android:abcdef1234",
            "gcm_defaultSenderId": "123456789", "google_api_key": "AIza" + "x" * 35,
            "project_id": "fixture-push"})

    def test_reject_credentials_and_wrong_identity(self):
        for bad in ({"type": "service_account", "private_key": "fixture"},
                    {"client": [], "project_info": self.config["project_info"]}):
            with self.assertRaises(ValueError):
                self.generate_values(bad)
        self.config["client"][0]["client_info"]["mobilesdk_app_id"] = "1:999:android:abcdef"
        with self.assertRaises(ValueError):
            self.generate_values(self.config)

    def test_reject_duplicate_matching_clients(self):
        self.config["client"] *= 2
        with self.assertRaises(ValueError):
            self.generate_values(self.config)

    def test_apk_audit_rejects_missing_receiver_and_manifest(self):
        manifest = '\n'.join(("com.genyleap.genycaster.GenyPushService",
            "com.google.firebase.MESSAGING_EVENT", "android.permission.POST_NOTIFICATIONS",
            "com.genyleap.genycaster.GenyPushPermissionActivity",
            "com.genyleap.genycaster.GenyPushOpenActivity"))
        resources = '\n'.join("string/" + key for key in
            ("google_app_id", "gcm_defaultSenderId", "google_api_key", "project_id"))
        libs = {"lib/arm64-v8a/libgenycaster_push_receiver.so"}
        validate_fcm(manifest, resources, libs)
        for missing in manifest.splitlines():
            with self.assertRaises(ValueError):
                validate_fcm(manifest.replace(missing, ""), resources, libs)
        with self.assertRaises(ValueError):
            validate_fcm(manifest, resources, set())
        with self.assertRaises(ValueError):
            validate_fcm(manifest, "", libs)

    def test_ci_requires_fcm_and_audits_package(self):
        root = Path(__file__).resolve().parents[1]
        workflow = (root / ".github/workflows/ci.yml").read_text()
        self.assertIn("secrets.ANDROID_FIREBASE_CLIENT_JSON", workflow)
        self.assertIn("-DGENYCASTER_REQUIRE_ANDROID_FCM=ON", workflow)
        self.assertIn("--require-fcm", workflow)
        cmake = (root / "properties/Android/Configure.cmake").read_text()
        self.assertIn('"${CMAKE_SOURCE_DIR}/google-services.json"', cmake)
        self.assertIn("generate_android_firebase_config.py", cmake)
        self.assertIn("GENYCASTER_ANDROID_FCM=1", cmake)

    def test_notification_brand_and_generic_localized_content(self):
        root = Path(__file__).resolve().parents[1] / "properties/Android"
        ns = "{http://schemas.android.com/apk/res/android}"
        status = ET.parse(root / "push-res/drawable/geny_push_status.xml").getroot()
        launcher = ET.parse(root / "res/drawable/ic_launcher_monochrome.xml").getroot()
        self.assertEqual(status.attrib[ns + "width"], "24dp")
        self.assertEqual(status.attrib[ns + "height"], "24dp")
        self.assertEqual(
            [p.attrib[ns + "pathData"] for p in status.iter("path")],
            [p.attrib[ns + "pathData"] for p in launcher.iter("path")])
        self.assertTrue(all(p.attrib[ns + "fillColor"] == "#FFFFFFFF"
                            for p in status.iter("path")))
        from ci.generate_notification_catalog import android_resources, load_catalogs, IDS
        from tempfile import TemporaryDirectory
        catalogs = load_catalogs(root.parents[1] / "ui/i18n")
        with TemporaryDirectory() as temporary:
            destination = Path(temporary)
            android_resources(catalogs, destination)
            self.assertEqual(len(list(destination.glob("values*/geny_push_strings.xml"))), len(catalogs))
            for language, messages in catalogs.items():
                folder = "values" if language == "en" else "values-" + language
                values = {p.attrib["name"]: p.text for p in ET.parse(
                    destination / folder / "geny_push_strings.xml").getroot()}
                self.assertEqual(set(values), {"geny_push_" + key for key in IDS})
                self.assertEqual(values["geny_push_title"], messages["title"])
                self.assertNotEqual(values["geny_push_title"].lower(), "genycaster")
        self.assertFalse(list((root / "push-res").glob("values*/geny_push_strings.xml")))
        java = (root / "push-src/com/genyleap/genycaster/GenyPush.java").read_text()
        self.assertIn("setSmallIcon(R.drawable.geny_push_status)", java)
        self.assertIn("setContentTitle(translated(c,R.string.geny_push_title))", java)
        self.assertIn("setCategory(Notification.CATEGORY_SOCIAL)", java)
        self.assertIn("setVisibility(Notification.VISIBILITY_PRIVATE)", java)
        self.assertIn("setContentIntent(openIntent(c,id,event))", java)
        self.assertNotIn('setContentTitle("Genycaster")', java)
        self.assertIn('config.setLocale(locale)', java)
        self.assertIn('Resources.getSystem().getConfiguration().getLocales()', java)
        self.assertIn('languagePrefs(c)', java)
        self.assertIn('generate_notification_catalog.py', (root / "Configure.cmake").read_text())
        main = (root.parents[1] / "ui/app/main.cpp").read_text()
        self.assertIn('localizationController.languageTag()', main)
        self.assertIn('AndroidPushBridge::setLanguage(tag)', main)


    def test_android_group_has_distinct_receipts_and_bounded_queue(self):
        root = Path(__file__).resolve().parents[1] / "properties/Android"
        java = (root / "push-src/com/genyleap/genycaster/GenyPush.java").read_text()
        self.assertIn('MAX_ALERTS=8', java)
        self.assertIn('intent.setAction("com.genyleap.genycaster.PUSH_EVENT."+id+"."+event)', java)
        self.assertIn('setContentIntent(openIntent(c,id,null))', java)
        self.assertIn('setGroupSummary(true)', java)
        self.assertIn('manager.notify(tag,ALERT,child.build())', java)
        self.assertIn('if(count==0){cancelAlerts(manager);return;}', java)
        self.assertIn('if(saved&&changed)cancelAlerts', java)
        self.assertIn('if(disposition!=2)return;', java)
        self.assertIn('setPublicVersion(publicAlert)', java)
        self.assertNotIn('setNumber(active.size()', java)


    def test_private_preview_fetch_and_binding_recheck(self):
        root = Path(__file__).resolve().parents[1] / "properties/Android"
        java = (root / "push-src/com/genyleap/genycaster/GenyPush.java").read_text()
        self.assertIn('connection.setInstanceFollowRedirects(false)', java)
        self.assertIn('connection.setRequestProperty("Authorization",(combined?"GenycasterPresentation ":"GenycasterPreview ")+capability)', java)
        self.assertIn('if(!capability.equals(prefs(c).getString("preview_capability","")))details=null;', java)
        self.assertIn('setPublicVersion(publicAlert)', java)
        self.assertNotIn('data.get("actor")', java)
        self.assertNotIn('data.get("text")', java)
        self.assertNotIn('data.get("category")', java)
