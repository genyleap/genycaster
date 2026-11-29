from pathlib import Path
import unittest

from ci.audit_android_release_identity import RELEASE_CERT, validate


class AndroidReleaseIdentityTest(unittest.TestCase):
    def setUp(self):
        self.badging = (
            "package: name='com.genyleap.genycaster' versionCode='1001000' "
            "versionName='1.1.0' compileSdkVersionCodename='16'\n"
            "sdkVersion:'28'\nnative-code: 'arm64-v8a'\n"
        )
        self.signature = f"Signer #1 certificate SHA-256 digest: {RELEASE_CERT}\n"

    def test_valid_release_and_diagnostic(self):
        validate(self.badging, self.signature, "1.1.0", True)
        validate(self.badging, self.signature.replace(RELEASE_CERT, "a" * 64), "1.1.0", False)

    def test_identity_regressions_rejected(self):
        for badging in (
            self.badging.replace("com.genyleap.genycaster", "com.example.other"),
            self.badging.replace("1001000", "1"),
            self.badging.replace("1.1.0", "1.0"),
            self.badging.replace("sdkVersion:'28'", "sdkVersion:'29'"),
            self.badging.replace("'arm64-v8a'", "'arm64-v8a' 'x86_64'"),
        ):
            with self.subTest(badging=badging), self.assertRaises(ValueError):
                validate(badging, self.signature, "1.1.0", True)

    def test_signer_regressions_rejected(self):
        for signing, official in (
            (self.signature.replace(RELEASE_CERT, "a" * 64), True),
            (self.signature, False),
            (self.signature + self.signature.replace("#1", "#2"), True),
            ("", True),
        ):
            with self.subTest(signing=signing), self.assertRaises(ValueError):
                validate(self.badging, signing, "1.1.0", official)

    def test_android_background_uses_typed_jni_boolean(self):
        root = Path(__file__).resolve().parent.parent
        source = (root / "ui/app/main.cpp").read_text(encoding="utf-8")
        self.assertRegex(source, r'callMethod<jboolean>\(\s*"moveTaskToBack",\s*jboolean\{JNI_TRUE\}\s*\)')
        self.assertNotRegex(source, r'callMethod<jboolean>\(\s*"moveTaskToBack",\s*"\(Z\)Z"')

    def test_legacy_repair_retains_manifest_identity(self):
        legacy = self.badging.replace("1001000", "1").replace("1.1.0", "1.0")
        validate(legacy, self.signature, "1.0.512", True)


if __name__ == "__main__":
    unittest.main()
