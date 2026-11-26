#!/usr/bin/env python3
"""Build native GTK front end and bundled Rust engine. No Python runtime needed by users."""
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess

ROOT = Path(__file__).resolve().parent
OUT = ROOT / "build"
OUT.mkdir(exist_ok=True)
css = (ROOT / "assets/style.css").read_text()
(OUT / "style.h").write_text("static const char app_css[] =\n" + "\n".join(json.dumps(line + "\n") for line in css.splitlines()) + ";\n")
pc = os.environ.get("PKG_CONFIG", "pkg-config")
flags = shlex.split(subprocess.check_output([pc, "--cflags", "--libs", "gtk+-3.0"], text=True))
cc = os.environ.get("CC", "gcc")
common = [cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wformat=2", "-D_FORTIFY_SOURCE=2", "-DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_58", "-DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_58", "-DGTK_VERSION_MIN_REQUIRED=GTK_VERSION_3_22", "-DGTK_VERSION_MAX_ALLOWED=GTK_VERSION_3_22", "-fstack-protector-strong", "-Wl,-z,relro,-z,now", "-I" + str(OUT), "-I" + str(ROOT / "src")]
subprocess.run(common + [str(ROOT / "src/main.c"), str(ROOT / "src/converter.c"), "-o", str(OUT / "iso2god-desktop")] + flags, check=True)
subprocess.run(common + [str(ROOT / "tests/core_harness.c"), str(ROOT / "src/converter.c"), "-o", str(OUT / "core-harness")] + flags, check=True)
cargo = os.environ.get("CARGO", "cargo")
subprocess.run([cargo, "build", "--release", "--locked", "--bin", "iso2god"], cwd=ROOT / "engine", check=True)
target_dir = Path(os.environ.get("CARGO_TARGET_DIR", str(ROOT / "engine/target")))
if not target_dir.is_absolute():
    target_dir = ROOT / "engine" / target_dir
shutil.copy2(target_dir / "release/iso2god", OUT / "iso2god-engine")
shutil.copy2(ROOT / "assets/iso2god.png", OUT / "iso2god.png")
print("Built:", OUT / "iso2god-desktop")
