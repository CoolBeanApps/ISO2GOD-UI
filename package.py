#!/usr/bin/env python3
"""Package already-built binaries; leave user data and original source archives untouched."""
from pathlib import Path
import gzip
import hashlib
import os
import platform
import shutil
import subprocess
import tarfile
import zipfile

ROOT = Path(__file__).resolve().parent
DIST = ROOT / "dist"
DIST.mkdir(exist_ok=True)
STAGING = ROOT / "packaging"
STAGING.mkdir(exist_ok=True)
VERSION = "1.0.1"
ARCH = {"x86_64": "amd64", "aarch64": "arm64"}.get(platform.machine())
if not ARCH:
    raise SystemExit("Unsupported packaging architecture")


def populate(target):
    target.mkdir(parents=True, exist_ok=True)
    for name in ["iso2god-desktop", "iso2god-engine", "iso2god.png"]:
        shutil.copy2(ROOT / "build" / name, target / name)
    for name in ["README.md", "LICENSE", "THIRD-PARTY-NOTICES.txt"]:
        shutil.copy2(ROOT / name, target / name)
    shutil.copy2(ROOT / "engine/LICENSE", target / "LICENSE-iso2god-rs")
    shutil.copytree(ROOT / "licenses", target / "licenses", dirs_exist_ok=True)
    for name in ["iso2god-desktop", "iso2god-engine"]:
        (target / name).chmod(0o755)


portable = STAGING / "ISO2GOD-Desktop"
populate(portable)
archive = DIST / f"ISO2GOD-Desktop_{VERSION}_Linux-{platform.machine()}.tar.gz"
with tarfile.open(archive, "w:gz") as tf:
    tf.add(portable, arcname=portable.name)

deb = STAGING / "deb"
populate(deb / "opt/iso2god-desktop")
(deb / "DEBIAN").mkdir(parents=True, exist_ok=True)
installed_size = sum(p.stat().st_size for p in (deb / "opt").rglob("*") if p.is_file()) // 1024
(deb / "DEBIAN/control").write_text(f"""Package: iso2god-desktop
Version: {VERSION}
Section: utils
Priority: optional
Architecture: {ARCH}
Maintainer: ISO2GOD Desktop contributors <noreply@example.invalid>
Installed-Size: {installed_size}
Depends: libc6 (>= 2.34), libgtk-3-0 (>= 3.22), libglib2.0-0 (>= 2.58), libgcc-s1
Description: Graphical ISO to Games on Demand converter
 Native dark GTK desktop interface for the iso2god-rs conversion engine.
 Select a game ISO and output folder, follow progress, and cancel safely.
""")
(deb / "usr/bin").mkdir(parents=True, exist_ok=True)
launcher = deb / "usr/bin/iso2god-desktop"
if not launcher.is_symlink():
    launcher.symlink_to("/opt/iso2god-desktop/iso2god-desktop")
applications = deb / "usr/share/applications"
applications.mkdir(parents=True, exist_ok=True)
(applications / "iso2god-desktop.desktop").write_text("""[Desktop Entry]
Version=1.0
Type=Application
Name=ISO2GOD Desktop
Comment=Convert game ISOs to Games on Demand
Exec=/opt/iso2god-desktop/iso2god-desktop %f
Icon=iso2god-desktop
Terminal=false
Categories=Utility;Game;
Keywords=Xbox;360;ISO;GOD;Converter;
StartupWMClass=iso2god-desktop
""")
icons = deb / "usr/share/icons/hicolor/512x512/apps"
icons.mkdir(parents=True, exist_ok=True)
shutil.copy2(ROOT / "assets/iso2god.png", icons / "iso2god-desktop.png")
doc = deb / "usr/share/doc/iso2god-desktop"
doc.mkdir(parents=True, exist_ok=True)
(doc / "copyright").write_text((ROOT / "LICENSE").read_text() + "\nBundled engine:\n" + (ROOT / "engine/LICENSE").read_text())
subprocess.run(["dpkg-deb", "--root-owner-group", "--build", str(deb),
                str(DIST / f"ISO2GOD-Desktop_{VERSION}_{ARCH}.deb")], check=True)

source = DIST / f"ISO2GOD-Desktop_{VERSION}_Source.zip"
with zipfile.ZipFile(source, "w", zipfile.ZIP_DEFLATED, strict_timestamps=False) as z:
    for p in sorted(ROOT.rglob("*")):
        relative = p.relative_to(ROOT)
        if set(relative.parts) & {"target", "build", "dist", "packaging", "__pycache__", ".git"}:
            continue
        if p.is_file():
            z.write(p, "ISO2GOD-Desktop-Source/" + str(relative))

with (DIST / "SHA256SUMS.txt").open("w") as sums:
    for p in [DIST / f"ISO2GOD-Desktop_{VERSION}_{ARCH}.deb", archive, source]:
        digest = hashlib.sha256(p.read_bytes()).hexdigest()
        sums.write(digest + "  " + p.name + "\n")
        print(p.name, p.stat().st_size, "bytes")
