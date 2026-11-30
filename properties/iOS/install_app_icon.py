"""Install actool output before the iOS bundle is signed."""
import argparse
from pathlib import Path
import plistlib
import shutil


def install_icons(stage: Path, bundle: Path) -> None:
    partial = plistlib.loads((stage / "asset-info.plist").read_bytes())
    keys = {k: v for k, v in partial.items()
            if k.startswith("CFBundleIcon")}
    if not any(k in keys for k in ("CFBundleIcons", "CFBundleIconName", "CFBundleIconFiles")):
        raise ValueError("actool did not produce primary app icon metadata")
    assets = stage / "Assets.car"
    if not assets.is_file() or assets.stat().st_size == 0:
        raise ValueError("actool did not produce Assets.car")
    info = bundle / "Info.plist"
    metadata = plistlib.loads(info.read_bytes())
    # Retain bundle identity, ATS, launch screen and other generated keys.
    for k in list(metadata):
        if k.startswith("CFBundleIcon"):
            del metadata[k]
    metadata.update(keys)
    shutil.copy2(assets, bundle / assets.name)
    for png in stage.glob("*.png"):
        shutil.copy2(png, bundle / png.name)
    info.write_bytes(plistlib.dumps(metadata, sort_keys=False))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", type=Path, required=True)
    parser.add_argument("--bundle", type=Path, required=True)
    args = parser.parse_args()
    install_icons(args.stage, args.bundle)
