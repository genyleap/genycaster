"""Portable tests for supervised OS update scripts and Qt resource wiring."""
from __future__ import annotations

import hashlib
import os
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parent.parent
LINUX = ROOT / "ui/app/update/scripts/appimage.sh"
MACOS = ROOT / "ui/app/update/scripts/macos.sh"


class UpdateInstallTests(unittest.TestCase):
    def test_native_resources_and_ui_contract(self) -> None:
        source = (ROOT / "ui/app/update/controller.cpp").read_text(encoding="utf-8")
        qt = (ROOT / "ui/CMakeLists.txt").read_text(encoding="utf-8")
        qml = (ROOT / "ui/components/settings/UpdateNoticeDrawer.qml").read_text(encoding="utf-8")
        self.assertIn("launchVerifiedUpdate(", source)
        self.assertIn("installDownloadedUpdate()", source)
        self.assertIn("checksum.addData(&installer)", source)
        self.assertIn("assetPreference(name)", source)
        self.assertIn("m_assetUrl + QStringLiteral(\".zsync\")", source)
        self.assertIn("startFullDownload();", source)
        workflow = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        self.assertIn("install -m 755 /usr/bin/zsync AppDir/usr/bin/zsync", workflow)
        self.assertIn('-android-") + arch + QStringLiteral(".apk")', source)
        self.assertIn("genycaster_update_scripts", qt)
        for name in ("appimage.sh", "macos.sh"):
            self.assertIn(name, qt)
            self.assertTrue((ROOT / "ui/app/update/scripts" / name).is_file())
        self.assertIn("updateController.installDownloadedUpdate()", qml)
        manifest = (ROOT / "properties/Android/AndroidManifest.xml").read_text(
            encoding="utf-8")
        provider = (ROOT / "properties/Android/res/xml/qtprovider_paths.xml").read_text(
            encoding="utf-8")
        self.assertIn("android.permission.REQUEST_INSTALL_PACKAGES", manifest)
        self.assertIn('android:authorities="${applicationId}.qtprovider"', manifest)
        self.assertIn('android:resource="@xml/qtprovider_paths"', manifest)
        self.assertIn('<files-path name="files" path="."', provider)


    @unittest.skipUnless(shutil.which("sh"), "Shell unavailable")
    def test_posix_install_scripts_parse(self) -> None:
        for script in (LINUX, MACOS):
            with self.subTest(script=script.name):
                subprocess.run(["sh", "-n", str(script)], check=True, timeout=4)

    @unittest.skipUnless(os.name == "posix" and Path("/usr/bin/sha256sum").exists(),
                         "Linux SHA-256 utilities unavailable")
    def test_appimage_supervised_success_and_digest_rejection(self) -> None:
        with TemporaryDirectory() as tmp:
            base = Path(tmp)
            target = base / "GenyCaster.AppImage"
            package = base / "NewRelease.AppImage"
            old = "#!/bin/sh\necho old\n"
            new = "#!/bin/sh\nsleep 5\n"
            target.write_text(old, encoding="utf-8")
            package.write_text(new, encoding="utf-8")
            target.chmod(0o755)
            package.chmod(0o755)
            digest = hashlib.sha256(package.read_bytes()).hexdigest()
            args = ["sh", str(LINUX), "99999999", str(package),
                    str(target), digest]
            wrong = subprocess.run(args[:-1] + ["0" * 64],
                                   capture_output=True, timeout=6, check=False)
            self.assertNotEqual(wrong.returncode, 0)
            self.assertEqual(target.read_text(), old)
            applied = subprocess.run(args, capture_output=True, timeout=12, check=False)
            self.assertEqual(applied.returncode, 0, applied.stderr.decode())
            self.assertEqual(target.read_text(), new)
            self.assertEqual(
                (base / "genycaster-native-update.status").read_text().strip(),
                "success")

    @unittest.skipUnless(os.name == "posix" and Path("/usr/bin/sha256sum").exists(),
                         "Linux SHA-256 utilities unavailable")
    def test_appimage_failed_launch_rolls_back(self) -> None:
        with TemporaryDirectory() as tmp:
            base = Path(tmp)
            target = base / "GenyCaster.AppImage"
            package = base / "Broken.AppImage"
            old = "#!/bin/sh\necho old\n"
            broken = "#!/bin/sh\nexit 17\n"
            target.write_text(old, encoding="utf-8")
            package.write_text(broken, encoding="utf-8")
            target.chmod(0o755)
            package.chmod(0o755)
            digest = hashlib.sha256(package.read_bytes()).hexdigest()
            result = subprocess.run(
                ["sh", str(LINUX), "99999999", str(package), str(target), digest],
                capture_output=True, timeout=12, check=False)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(target.read_text(), old)
            self.assertEqual(
                (base / "genycaster-native-update.status").read_text().strip(),
                "failed:10")

    @unittest.skipUnless(os.name == "posix" and Path("/usr/bin/sha256sum").exists(),
                         "Linux SHA-256 utilities unavailable")
    def test_appimage_waits_for_old_process_and_clears_runtime_environment(self) -> None:
        with TemporaryDirectory() as tmp:
            base = Path(tmp)
            target = base / "GenyCaster.AppImage"
            package = base / "New.AppImage"
            old = "#!/bin/sh\necho old\n"
            new = ("#!/bin/sh\n"
                   "[ -z \"${APPIMAGE:-}${APPDIR:-}${LD_LIBRARY_PATH:-}\" ] || exit 22\n"
                   "[ -z \"${QTWEBENGINEPROCESS_PATH:-}\" ] || exit 23\n"
                   "sleep 5\n")
            target.write_text(old, encoding="utf-8")
            package.write_text(new, encoding="utf-8")
            target.chmod(0o755)
            package.chmod(0o755)
            digest = hashlib.sha256(package.read_bytes()).hexdigest()
            process = subprocess.Popen(["sleep", "30"])
            self.addCleanup(lambda: process.poll() is None and process.kill())
            environment = {**os.environ, "APPIMAGE": "/obsolete.AppImage",
                           "APPDIR": "/old-mount", "LD_LIBRARY_PATH": "/old-mount/usr/lib",
                           "QTWEBENGINEPROCESS_PATH": "/old-mount/process"}
            helper = subprocess.Popen(
                ["sh", str(LINUX), str(process.pid), str(package), str(target), digest],
                env=environment, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            try:
                import time
                time.sleep(0.6)
                self.assertIsNone(helper.poll())
                self.assertEqual(target.read_text(), old)
                process.terminate()
                process.wait(timeout=3)
                _, errors = helper.communicate(timeout=10)
                self.assertEqual(helper.returncode, 0, errors.decode())
                self.assertEqual(target.read_text(), new)
                self.assertEqual((base / "genycaster-native-update.status").read_text().strip(),
                                 "success")
                self.assertFalse(list(base.glob(".genycaster-update.*")))
            finally:
                if helper.poll() is None:
                    helper.kill()
                    helper.wait(timeout=3)

    def test_macos_self_signed_asset_and_release_gate_contract(self) -> None:
        source = (ROOT / "ui/app/update/controller.cpp").read_text(encoding="utf-8")
        install = (ROOT / "ui/app/update/install.cpp").read_text(encoding="utf-8")
        workflow = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        helper = MACOS.read_text(encoding="utf-8")
        self.assertIn('prefix + QStringLiteral("-selfsigned-unnotarized.dmg")', source)
        self.assertIn('QStringLiteral("GenyCaster-v")', source)
        self.assertIn('if (selfSigned ||', install)
        self.assertIn('certificate leaf = H"7545ecaf068e733273640ef6b64dec2adbdbaae2"', helper)
        self.assertIn('manual_install', helper)
        self.assertIn('spctl --assess --type execute', helper)
        self.assertNotIn('xattr -d', helper)
        self.assertNotIn('add-trusted-cert', helper)
        self.assertIn('ci/test_updates.py ci/test_selfupdate_verification.py', workflow)
        self.assertIn('MACOS_SELF_SIGNED_CERT_SHA1', workflow)
        self.assertIn('QCoreApplication::quit();', source)


if __name__ == "__main__":
    unittest.main()
