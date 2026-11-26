#!/usr/bin/env python3
"""Synthetic disc images only. Verify package hashes, source preservation and job isolation."""
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
ENGINE = ROOT / "build/iso2god-engine"
HARNESS = ROOT / "build/core-harness"
TITLE = "F00D1234"
MEDIA = "A1B2C3D4"
BLOCK = 4096
SUBPART = 204 * BLOCK
PART = 0xA1C4 * BLOCK


def make_iso(path, original=False, volume_offset=0, large=False):
    """Minimal XDVDFS image containing a synthetic, non-runnable executable."""
    executable_size = (PART + 65536 - 44 * 2048) if large else 16384
    total = PART + 65536 if large else 64 * 2048
    with path.open("wb") as f:
        f.truncate(volume_offset + total)
        f.seek(volume_offset + 32 * 2048)
        f.write(b"MICROSOFT*XBOX*MEDIA" + struct.pack("<II", 40, 2048) + bytes(8))
        name = b"default.xbe" if original else b"default.xex"
        f.seek(volume_offset + 40 * 2048)
        entry = struct.pack("<HHIIBB", 0, 0, 44, executable_size, 0x20, len(name)) + name
        f.write(entry + bytes((-len(entry)) % 4) + bytes(16))
        exe = bytearray(1024)
        if original:
            exe[:4] = b"XBEH"
            struct.pack_into("<I", exe, 0x104, 0x10000)
            struct.pack_into("<I", exe, 0x118, 0x10180)
            struct.pack_into("<I", exe, 0x188, int(TITLE, 16))
            struct.pack_into("<I", exe, 0x180 + 176, 1)
        else:
            exe[:24] = b"XEX2" + struct.pack(">IIIII", 1, 0, 0, 0, 1)
            struct.pack_into(">II", exe, 24, 0x40006, 0x40)
            struct.pack_into(">IIIIBBBB", exe, 0x40, int(MEDIA, 16), 1, 0, int(TITLE, 16), 2, 1, 1, 1)
        f.seek(volume_offset + 44 * 2048)
        f.write(exe)
        f.seek(volume_offset + total - 1024)
        f.write(bytes(range(256)) * 4)
    return volume_offset


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def run_job(iso, output, title="Fixture game", trim=True, threads=1, cancel_ms=None, engine=ENGINE):
    command = [str(HARNESS), str(engine), str(iso), str(output), title, str(int(trim)), str(threads)]
    if cancel_ms is not None:
        command.append(str(cancel_ms))
    return subprocess.run(command, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)


class ConversionTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="iso2god-test-")
        self.path = Path(self.tmp.name)
        self.output = self.path / "output space"
        self.output.mkdir()
        self.iso = self.path / "Test game ; $literal 日本語.ISO"
        make_iso(self.iso)

    def tearDown(self):
        self.tmp.cleanup()

    def result(self, run):
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("COMMITTED=1", run.stdout)
        self.assertIn("PROGRESS=1.000", run.stdout)
        return Path(run.stdout.split("RESULT=", 1)[1].splitlines()[0])

    def verify_package(self, folder, iso=None, original=False, volume_offset=0):
        iso = iso or self.iso
        media = TITLE if original else MEDIA
        content = folder / TITLE / ("00005000" if original else "00007000")
        header = (content / media).read_bytes()
        self.assertEqual(len(header), 45056)
        self.assertEqual(header[:4], b"LIVE")
        self.assertEqual(header[0x360:0x364], bytes.fromhex(TITLE))
        self.assertEqual(header[0x344:0x348], bytes.fromhex("00005000" if original else "00007000"))
        self.assertEqual(header[0x32C:0x340], hashlib.sha1(header[0x344:0xB000]).digest())
        files = sorted((content / (media + ".data")).glob("Data*"))
        self.assertEqual(struct.unpack_from("<I", header, 0x3A0)[0], len(files))
        masters = []
        for part in files:
            with part.open("rb") as f:
                masters.append(f.read(BLOCK))
        self.assertEqual(header[0x37D:0x391], hashlib.sha1(masters[0]).digest())
        with iso.open("rb") as source:
            source.seek(volume_offset)
            for part_index, part in enumerate(files):
                data = part.read_bytes()
                master = data[:BLOCK]
                offset, subindex = BLOCK, 0
                while offset < len(data):
                    subhash = data[offset:offset + BLOCK]
                    payload = data[offset + BLOCK:offset + BLOCK + SUBPART]
                    self.assertEqual(master[subindex * 20:(subindex + 1) * 20], hashlib.sha1(subhash).digest())
                    for blockindex, start in enumerate(range(0, len(payload), BLOCK)):
                        self.assertEqual(subhash[blockindex * 20:(blockindex + 1) * 20], hashlib.sha1(payload[start:start + BLOCK]).digest())
                    self.assertEqual(source.read(len(payload)), payload)
                    offset += BLOCK + len(payload)
                    subindex += 1
                if part_index + 1 < len(files):
                    self.assertEqual(master[subindex * 20:(subindex + 1) * 20], hashlib.sha1(masters[part_index + 1]).digest())

    def test_xbox360_hashes_and_source_preserved(self):
        before = sha(self.iso)
        folder = self.result(run_job(self.iso, self.output))
        self.verify_package(folder)
        self.assertEqual(sha(self.iso), before)
        self.assertFalse(list(self.output.glob(".iso2god-*")))

    def test_original_xbox(self):
        make_iso(self.iso, original=True)
        folder = self.result(run_job(self.iso, self.output))
        self.verify_package(folder, original=True)

    def test_xgd2_offset(self):
        offset = make_iso(self.iso, volume_offset=0xFD90000)
        folder = self.result(run_job(self.iso, self.output))
        self.verify_package(folder, volume_offset=offset)

    def test_multiple_parts_parallel_threads(self):
        make_iso(self.iso, large=True)
        folder = self.result(run_job(self.iso, self.output, threads=2))
        self.verify_package(folder)
        self.assertEqual(len(list(folder.rglob("Data*"))), 2)

    def test_repeated_conversion_keeps_existing_result(self):
        first = self.result(run_job(self.iso, self.output))
        sentinel = first / "keep me.txt"
        sentinel.write_text("keep this")
        digest = sha(first / TITLE / "00007000" / MEDIA)
        second = self.result(run_job(self.iso, self.output))
        self.assertNotEqual(first, second)
        self.assertTrue(second.name.endswith(" (2)"))
        self.assertEqual(sentinel.read_text(), "keep this")
        self.assertEqual(sha(first / TITLE / "00007000" / MEDIA), digest)

    def test_output_matches_original_engine(self):
        baseline = os.environ.get("ISO2GOD_ORIGINAL_ENGINE")
        if not baseline:
            self.skipTest("original upstream build not provided")
        actual = self.result(run_job(self.iso, self.output))
        expected = self.path / "upstream"
        subprocess.run([baseline, "--game-title", "Fixture game", str(self.iso), str(expected)], check=True, capture_output=True)
        actual_files = {str(p.relative_to(actual)): sha(p) for p in actual.rglob("*") if p.is_file()}
        expected_files = {str(p.relative_to(expected)): sha(p) for p in expected.rglob("*") if p.is_file()}
        self.assertEqual(actual_files, expected_files)

    def test_no_trim_and_custom_unicode_title(self):
        folder = self.result(run_job(self.iso, self.output, title="Test 日本語", trim=False))
        self.verify_package(folder)
        header = (folder / TITLE / "00007000" / MEDIA).read_bytes()
        self.assertTrue(header[0x411:].startswith("Test 日本語".encode("utf-16-be") + b"\0\0"))

    def test_invalid_iso_creates_no_output(self):
        self.iso.write_bytes(b"not an xbox ISO")
        run = run_job(self.iso, self.output)
        self.assertEqual(run.returncode, 1)
        self.assertIn("could not be read", run.stdout)
        self.assertEqual(list(self.output.iterdir()), [])

    def test_unused_directory_bytes_are_not_file_entries(self):
        # These bytes are outside the root node's tree. The old linear reader
        # treats them as a directory and seeks 30 GiB beyond this small image.
        with self.iso.open("r+b") as f:
            f.seek(40 * 2048 + 28)
            f.write(struct.pack("<HHIIBB", 0, 0, 0xF00000, 2048, 0x10, 4) + b"junk")
        folder = self.result(run_job(self.iso, self.output))
        self.verify_package(folder)

    def test_zero_length_file_before_executable(self):
        with self.iso.open("r+b") as f:
            f.seek(40 * 2048)
            executable = f.read(28)
            f.seek(40 * 2048)
            f.write(struct.pack("<HHIIBB", 32, 64, 0xFFFFFFFF, 0, 0x20, 5) + b"empty")
            f.write(b"\xA5" * (128 - 19))
            f.write(executable)
            f.seek(40 * 2048 + 256)
            f.write(struct.pack("<HHIIBB", 0, 0, 0xFFFFFFFF, 0, 0x10, 9) + b"empty_dir")
        folder = self.result(run_job(self.iso, self.output))
        self.verify_package(folder)
        header = (folder / TITLE / "00007000" / MEDIA).read_bytes()
        self.assertEqual(int.from_bytes(header[0x392:0x395], "big"), 26)

    def test_directory_fills_final_sector_without_terminator(self):
        with self.iso.open("r+b") as f:
            f.seek(40 * 2048)
            executable = bytearray(f.read(28))
            struct.pack_into("<H", executable, 2, 2024 // 4)
            f.seek(32 * 2048 + 20)
            f.write(struct.pack("<II", 63, 2048))
            table = bytearray(b"\xA5" * 2048)
            table[:28] = executable
            table[2024:] = struct.pack("<HHIIBB", 0, 0, 0, 0, 0x20, 10) + b"empty.data"
            f.seek(63 * 2048)
            f.write(table)
        folder = self.result(run_job(self.iso, self.output))
        self.verify_package(folder)
        header = (folder / TITLE / "00007000" / MEDIA).read_bytes()
        self.assertEqual(int.from_bytes(header[0x392:0x395], "big"), 32)

    def test_directory_child_in_another_sector(self):
        with self.iso.open("r+b") as f:
            f.seek(32 * 2048 + 24)
            f.write(struct.pack("<I", 4096))
            f.seek(40 * 2048 + 2)
            f.write(struct.pack("<H", 512))
            f.seek(41 * 2048)
            f.write(struct.pack("<HHIIBB", 0, 0, 0, 0, 0x20, 5) + b"empty")
        folder = self.result(run_job(self.iso, self.output))
        self.verify_package(folder)

    def test_invalid_directory_pointer_is_reported(self):
        with self.iso.open("r+b") as f:
            f.seek(40 * 2048 + 2)
            f.write(struct.pack("<H", 512))
        run = run_job(self.iso, self.output)
        self.assertEqual(run.returncode, 1)
        self.assertIn("outside its 2048-byte table", run.stdout)
        self.assertEqual(list(self.output.iterdir()), [])

    def test_truncated_referenced_data_is_reported(self):
        with self.iso.open("r+b") as f:
            f.seek(40 * 2048 + 8)
            f.write(struct.pack("<I", 131072))
        run = run_job(self.iso, self.output)
        self.assertEqual(run.returncode, 1)
        self.assertIn('entry "default.xex" extends beyond the ISO', run.stdout)
        self.assertEqual(list(self.output.iterdir()), [])

    def test_directory_entry_cycle_is_reported(self):
        with self.iso.open("r+b") as f:
            f.seek(40 * 2048)
            executable = bytearray(f.read(28))
            struct.pack_into("<H", executable, 2, 32)
            f.seek(40 * 2048)
            f.write(executable)
            f.seek(40 * 2048 + 128)
            f.write(executable)
        run = run_job(self.iso, self.output)
        self.assertEqual(run.returncode, 1)
        self.assertIn("cyclic directory entry", run.stdout)
        self.assertEqual(list(self.output.iterdir()), [])

    def test_subdirectory_cycle_is_reported(self):
        with self.iso.open("r+b") as f:
            f.seek(40 * 2048 + 2)
            f.write(struct.pack("<H", 32))
            f.seek(40 * 2048 + 128)
            f.write(struct.pack("<HHIIBB", 0, 0, 40, 2048, 0x10, 4) + b"loop")
        run = run_job(self.iso, self.output)
        self.assertEqual(run.returncode, 1)
        self.assertIn("directory cycle", run.stdout)
        self.assertEqual(list(self.output.iterdir()), [])

    def test_missing_iso_and_missing_engine(self):
        run = run_job(self.path / "missing.iso", self.output)
        self.assertEqual(run.returncode, 1)
        self.assertIn("cannot be read", run.stdout)
        run = run_job(self.iso, self.output, engine=self.path / "missing-engine")
        self.assertEqual(run.returncode, 1)
        self.assertIn("bundled converter is missing", run.stdout)

    def test_title_utf16_bounds(self):
        self.result(run_job(self.iso, self.output, title="x" * 63))
        run = run_job(self.iso, self.output, title="😀" * 32)
        self.assertEqual(run.returncode, 1)
        self.assertIn("too long", run.stdout)

    def fake_engine(self, mode):
        fake = self.path / "fake-engine"
        fake.write_text("#!/usr/bin/env python3\nimport sys,time,pathlib\n"
            "print('Title ID: F00D1234',flush=True)\n"
            "if '--dry-run' in sys.argv: sys.exit(0)\n"
            "out=pathlib.Path(sys.argv[-1]); (out/'partial.data').write_bytes(b'partial')\n"
            + ("print('failure injected',flush=True); sys.exit(1)\n" if mode == "fail" else "time.sleep(10)\n"))
        fake.chmod(0o755)
        return fake

    def test_cancel_removes_only_private_partial_files(self):
        sentinel = self.output / "keep.txt"
        sentinel.write_text("keep")
        run = run_job(self.iso, self.output, engine=self.fake_engine("wait"), cancel_ms=200)
        self.assertEqual(run.returncode, 2, run.stdout)
        self.assertIn("CANCELLED=1", run.stdout)
        self.assertEqual(list(self.output.iterdir()), [sentinel])
        self.assertEqual(sentinel.read_text(), "keep")

    def test_failed_conversion_removes_partial_files(self):
        run = run_job(self.iso, self.output, engine=self.fake_engine("fail"))
        self.assertEqual(run.returncode, 1)
        self.assertEqual(list(self.output.iterdir()), [])

    def test_disk_space_preflight(self):
        fake = self.path / "fake-engine"
        fake.write_text("#!/bin/sh\nprintf 'Title ID: F00D1234\\nRequired bytes: 999999999999999999\\n'\n")
        fake.chmod(0o755)
        run = run_job(self.iso, self.output, engine=fake)
        self.assertEqual(run.returncode, 1)
        self.assertIn("Not enough free space", run.stdout)
        self.assertEqual(list(self.output.iterdir()), [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
