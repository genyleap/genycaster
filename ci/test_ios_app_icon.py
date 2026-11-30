"""Test icon metadata installation without requiring the Apple SDK."""
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "properties/iOS/install_app_icon.py"


class IOSIconTest(unittest.TestCase):
    def test_install_preserves_bundle_security_and_launch_metadata(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            stage, bundle = root / "stage", root / "Genycaster.app"
            stage.mkdir()
            bundle.mkdir()
            (stage / "Assets.car").write_bytes(b"fixture")
            (stage / "AppIcon60x60@2x.png").write_bytes(b"fixture")
            icons = {"CFBundleIcons": {"CFBundlePrimaryIcon": {"CFBundleIconName": "AppIcon"}},
                     "CFBundleIcons~ipad": {"CFBundlePrimaryIcon": {"CFBundleIconName": "AppIcon"}}}
            (stage / "asset-info.plist").write_bytes(plistlib.dumps(icons))
            original = {"CFBundleIdentifier": "com.genyleap.genycaster",
                        "UILaunchScreen": {}, "NSAppTransportSecurity": {"NSExceptionDomains": {}},
                        "CFBundleIconFile": "obsolete"}
            info = bundle / "Info.plist"
            info.write_bytes(plistlib.dumps(original))
            subprocess.run([sys.executable, str(SCRIPT), "--stage", str(stage),
                            "--bundle", str(bundle)], check=True)
            result = plistlib.loads(info.read_bytes())
            self.assertEqual(result["CFBundleIdentifier"], original["CFBundleIdentifier"])
            self.assertEqual(result["NSAppTransportSecurity"], original["NSAppTransportSecurity"])
            self.assertEqual(result["UILaunchScreen"], {})
            self.assertNotIn("CFBundleIconFile", result)
            self.assertEqual(result["CFBundleIcons"], icons["CFBundleIcons"])
            self.assertEqual(result["CFBundleIcons~ipad"], icons["CFBundleIcons~ipad"])
            self.assertTrue((bundle / "Assets.car").is_file())
            self.assertTrue((bundle / "AppIcon60x60@2x.png").is_file())


if __name__ == "__main__":
    unittest.main()
