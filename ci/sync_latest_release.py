#!/usr/bin/env python3
"""Synchronize the public download portal with the latest stable GitHub Release.

Run once or as a supervised service. No build, no release mutation, no user
data, no credentials in the public manifest. GitHub's immutable asset digest
must match the release checksum inventory before any link is published.
"""
from __future__ import annotations
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time
import xml.etree.ElementTree as ET

if __package__:
    from .build_social_cards import ICON_PATHS, measure, png_dimensions
    from .deploy_social_previews import with_tags, META
else:
    from build_social_cards import ICON_PATHS, measure, png_dimensions
    from deploy_social_previews import with_tags, META

REPO = "genyleap/genycaster"
ORIGIN = "https://genycaster.xyz"
VERSION = re.compile(r"v[0-9]{1,8}\.[0-9]{1,8}\.[0-9]{1,8}")
HEX = re.compile(r"[0-9a-f]{64}")
ROOT = Path(__file__).resolve().parents[1]
SUFFIXES = {
    "windows": {"x64": "windows-x86_64.exe", "arm64": "windows-arm64.exe"},
    "macos": {"arm64": "macos-arm64.dmg", "x64": "macos-x86_64.dmg"},
    "linux": {"x64": "linux-x86_64.AppImage", "arm64": "linux-arm64.AppImage"},
    "android": {"arm64": "android-arm64-v8a.apk"},
}
LABELS = {
    "windows": {"x64": "Windows x86_64 installer", "arm64": "Windows ARM64 installer"},
    "macos": {"arm64": "macOS Apple Silicon", "x64": "macOS Intel"},
    "linux": {"x64": "Linux x86_64 AppImage", "arm64": "Linux ARM64 AppImage"},
    "android": {"arm64": "Android ARM64-v8a APK"},
}


def run(*args: str, timeout: int = 45) -> bytes:
    return subprocess.run(args, check=True, capture_output=True, timeout=timeout).stdout


def checked_assets(release: dict, checksums: bytes) -> tuple[dict, dict]:
    tag = release.get("tag_name", "")
    if not VERSION.fullmatch(tag) or release.get("draft") is not False or release.get("prerelease") is not False:
        raise ValueError("Latest release is not a stable public version")
    published = release["published_at"]
    when = datetime.fromisoformat(published.replace("Z", "+00:00"))
    if when.tzinfo is None or when > datetime.now(timezone.utc):
        raise ValueError("Invalid release timestamp")
    version = tag[1:]
    prefix = f"https://github.com/{REPO}/releases/download/{tag}/"
    assets = {}
    for asset in release["assets"]:
        name = asset["name"]
        if name in assets:
            raise ValueError("Ambiguous asset name")
        assets[name] = asset
    def record(name: str, digest: str) -> dict:
        a = assets[name]
        if (not HEX.fullmatch(digest) or a.get("digest") != "sha256:" + digest
                or a.get("state") != "uploaded" or a.get("browser_download_url") != prefix + name
                or type(a.get("size")) is not int or a["size"] <= 0):
            raise ValueError("Unverified release asset: " + name)
        return {"url": prefix+name, "sha256": digest, "size": a["size"], "version": version}
    if len(checksums) > 32768:
        raise ValueError("Oversized checksum inventory")
    sums_asset = record("SHA256SUMS", hashlib.sha256(checksums).hexdigest())
    if sums_asset["size"] != len(checksums):
        raise ValueError("Invalid checksum file length")
    sums = {}
    for line in checksums.decode("ascii").splitlines():
        digest, filename = line.split(maxsplit=1)
        if not HEX.fullmatch(digest) or filename in sums or not re.fullmatch(r"GenyCaster-[A-Za-z0-9._+-]+", filename):
            raise ValueError("Invalid release checksum entry")
        sums[filename] = digest
    meta = {"version": version, "publishedAt": published, "tag": tag, "url": f"https://github.com/{REPO}/releases/tag/{tag}"}
    native = {"schema": 1, "release": meta, "platforms": {}}
    landing = {"schemaVersion": 1, "release": meta, "platforms": {"ios": {"version": None, "assets": []}}}
    for os_name, arches in SUFFIXES.items():
        native["platforms"][os_name] = {}
        landing["platforms"][os_name] = {"version": version, "assets": []}
        for arch, suffix in arches.items():
            stem = f"GenyCaster-{tag}-" + suffix
            names = {stem: None}
            if os_name == "macos":
                names[stem] = "developer-id-notarized"
                names[stem[:-4]+"-selfsigned-UNNOTARIZED.dmg"] = "self-signed-unnotarized"
                names[stem[:-4]+"-adhoc-UNNOTARIZED.dmg"] = "ad-hoc-unnotarized"
            found = [name for name in names if name in assets]
            if len(found) != 1:
                raise ValueError("Missing or ambiguous installer: " + stem)
            name = found[0]
            item = record(name, sums[name])
            if names[name]:
                item["distribution"] = names[name]
            if os_name == "linux":
                deb = stem.removesuffix(".AppImage") + ".deb"
                item["deb"] = record(deb, sums[deb])
            native["platforms"][os_name][arch] = item
            landing["platforms"][os_name]["assets"].append({
                **{k:v for k,v in item.items() if k not in ("version", "deb")},
                "architecture": arch, "label": LABELS[os_name][arch],
            })
    return native, landing


def latest_release() -> tuple[dict, dict]:
    release = json.loads(run("gh", "api", f"repos/{REPO}/releases/latest"))
    tag = release.get("tag_name", "")
    if not VERSION.fullmatch(tag) or release.get("draft") or release.get("prerelease"):
        raise ValueError("No stable public release")
    with tempfile.TemporaryDirectory(prefix="genycaster-release-") as temp:
        run("gh", "release", "download", tag, "--repo", REPO,
            "--pattern", "SHA256SUMS", "--dir", temp)
        return checked_assets(release, (Path(temp)/"SHA256SUMS").read_bytes())


def squircle(x: int, y: int, w: int, h: int, r: int) -> str:
    # Same continuous cubic corner factor as the Qt Superellipse component.
    k = (8*(0.5**0.25)-4)/3
    a,b,c,d=x,y,x+w,y+h
    return (f"M{a+r},{b} H{c-r} C{c-r+k*r},{b} {c},{b+r-k*r} {c},{b+r} "
            f"V{d-r} C{c},{d-r+k*r} {c-r+k*r},{d} {c-r},{d} "
            f"H{a+r} C{a+r-k*r},{d} {a},{d-r+k*r} {a},{d-r} "
            f"V{b+r} C{a},{b+r-k*r} {a+r-k*r},{b} {a+r},{b} Z")


def render_card(tag: str) -> bytes:
    if not VERSION.fullmatch(tag):
        raise ValueError("Unsafe preview version")
    # Native dark palette, blue accent and continuous-corner surfaces.
    mark = "".join(f'<path fill="{color}" d="{path}"/>' for color,path in ICON_PATHS[1:])
    wordmark=ET.parse(ROOT/"ui/wasm/genycaster-wordmark-dark.svg").getroot()
    wordmark_paths="".join(ET.tostring(p,encoding="unicode") for p in wordmark if p.tag.endswith("}path"))
    surfaces = [
        (30,30,1140,570,34,"#111317","#2C3038"),
        (805,120,300,300,72,"#0B0D12","#0088FF"),
        (72,457,161,58,18,"#191D24","#303640"),
        (247,457,161,58,18,"#191D24","#303640"),
        (422,457,161,58,18,"#191D24","#303640"),
        (597,457,161,58,18,"#191D24","#303640"),
        (72,68,200,44,16,"#082840","#1269AC"),
    ]
    paths = "".join(f'<path d="{squircle(x,y,w,h,r)}" fill="{fill}" stroke="{stroke}" stroke-width="2"/>' for x,y,w,h,r,fill,stroke in surfaces)
    svg = f'''<svg xmlns="http://www.w3.org/2000/svg" width="1200" height="630" viewBox="0 0 1200 630">
    <rect width="1200" height="630" fill="#0B0C0F"/>
    {paths}
    <g transform="translate(72 140) scale(.46) translate(-525 -369)">{wordmark_paths}</g>
    <g transform="translate(806 121) scale(.582)">{mark}</g>
    <path d="M72 543 H1128" stroke="#30343B" stroke-width="1"/>
    </svg>'''
    layers = [
        ("STABLE RELEASE", "DejaVu-Sans-Bold", 12, "#5EBAFF", 91, 80, 180),
        (tag, "DejaVu-Sans-Bold", 80 if len(tag)<12 else 48, "#008BFF", 68, 198, 690),
        ("Download the native app.", "DejaVu-Sans-Bold", 30, "#F7F7F8", 72, 319, 700),
        ("Farcaster and HyperSnap. One client.", "DejaVu-Sans", 22, "#A8ADB8", 72, 374, 690),
        ("Windows", "DejaVu-Sans-Bold", 18, "#F7F7F8", 98, 473, 140),
        ("macOS", "DejaVu-Sans-Bold", 18, "#F7F7F8", 280, 473, 130),
        ("Linux", "DejaVu-Sans-Bold", 18, "#F7F7F8", 467, 473, 125),
        ("Android", "DejaVu-Sans-Bold", 18, "#F7F7F8", 628, 473, 125),
        ("genycaster.xyz/download", "DejaVu-Sans", 19, "#A8ADB8", 72, 554, 700),
    ]
    with tempfile.TemporaryDirectory(prefix="genycaster-og-") as temp:
        p=Path(temp); (p/"shapes.svg").write_text(svg,encoding="utf-8")
        command=["/usr/bin/convert","-background","none","-density","96",str(p/"shapes.svg"),"-gravity","NorthWest"]
        for label,font,size,color,x,y,limit in layers:
            width,height=measure(label,font,size)
            if width>limit or x+width>1140 or y+height>590:
                raise ValueError("Preview label exceeds safe geometry: "+label)
            command.extend(["-font",font,"-pointsize",str(size),"-fill",color,"-annotate",f"+{x}+{y}",label])
        command.extend(["-strip","-define","png:compression-level=9",str(p/"card.png")])
        run(*command,timeout=60)
        image=(p/"card.png").read_bytes()
        if png_dimensions(image)!=(1200,630) or len(image)>3_000_000:
            raise ValueError("Invalid preview image")
        return image


def atomic(path: Path, payload: bytes) -> None:
    if path.is_symlink() or path.parent.resolve()!=path.parent or not path.parent.is_dir():
        raise ValueError("Unsafe public destination")
    fd,tmp=tempfile.mkstemp(prefix=".release-sync-",dir=path.parent)
    try:
        with os.fdopen(fd,"wb") as f:
            f.write(payload)
            f.flush()
            os.fsync(f.fileno())
        os.chmod(tmp,0o644)
        os.replace(tmp,path)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)


def publish(site: Path, source: Path, native: dict, landing: dict) -> int:
    if site.resolve(strict=True)!=site:
        raise ValueError("Unsafe web root")
    tag=native["release"]["tag"]; version=native["release"]["version"]
    image_name=f"og-genycaster-download-v4-{tag}.png"
    image_path=site/image_name
    if image_path.is_symlink():
        raise ValueError("Unsafe image")
    image=image_path.read_bytes() if image_path.is_file() else render_card(tag)
    if png_dimensions(image)!=(1200,630):
        raise ValueError("Invalid existing card")
    META["downloads"]={
        "url":ORIGIN+"/download",
        "title":f"Download GenyCaster {version} — Windows, macOS, Linux & Android",
        "description":f"Download GenyCaster {version}, the latest stable release for Farcaster and HyperSnap. Choose your platform and architecture.",
        "image":ORIGIN+"/"+image_name,
        "alt":f"GenyCaster {version} — latest stable native release",
    }
    html=(source/"index.html").read_text(encoding="utf-8")
    html=with_tags(html,"downloads").replace("Latest stable release",f"{tag} · Stable")
    html=html.replace("/releases/latest/download/SHA256SUMS",f"/releases/download/{tag}/SHA256SUMS")
    html=html.replace("/releases/latest",f"/releases/tag/{tag}")
    about_path=site/"about/index.html"
    about=with_tags(about_path.read_text(encoding="utf-8"),"downloads")
    about=re.sub(r"<title>[^<]+</title>",f"<title>Download GenyCaster {version} — Official Apps</title>",about,count=1)
    # Keep the existing legacy redirect bootstrap compatible after deployment.
    about=re.sub(r'/download/about-forward\.js\?v=[0-9]+','/download/about-forward.js?v=9',about)
    def encoded(data): return (json.dumps(data,indent=2,sort_keys=True)+"\n").encode()
    changes={
        image_path:image, site/"og-genycaster-download-latest.png":image,
        site/"download/download.js":(source/"download.js").read_bytes(),
        site/"download/download.css":(source/"download.css").read_bytes(),
        site/"download/about-forward.js":(source/"about-forward.js").read_bytes(),
        site/"download/index.html":html.encode(),
        about_path:about.encode(),
        site/"releases.json":encoded(landing),
        site/"releases/native.json":encoded(native),
    }
    previous={}
    try:
        for path,data in changes.items():
            old=path.read_bytes() if path.is_file() else None
            if old==data: continue
            atomic(path,data)
            previous[path]=old
    except Exception:
        for path,old in reversed(list(previous.items())):
            if old is None: path.unlink(missing_ok=True)
            else: atomic(path,old)
        raise
    return len(previous)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--site",required=True,type=Path)
    parser.add_argument("--source",type=Path,default=ROOT/"ui/wasm/download")
    parser.add_argument("--watch",action="store_true")
    args=parser.parse_args()
    while True:
        try:
            native,landing=latest_release()
            count=publish(args.site,args.source,native,landing)
            print("Verified public release",native["release"]["tag"],"updated",count,"files",flush=True)
        except Exception as error:
            # The previous fully verified release remains visible on outage.
            print("Release sync failed:",type(error).__name__,str(error)[:200],flush=True)
            if not args.watch: raise
        if not args.watch: break
        time.sleep(300)

if __name__=="__main__":
    main()
