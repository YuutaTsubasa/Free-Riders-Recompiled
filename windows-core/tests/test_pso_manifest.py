"""Gate-only subprocess tests. No compiler/build invocation or external packages."""
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest

TOOL = None


def key(number):
    return struct.pack("<QQ26I", number, 2, 9, 9, 3, 0, 0, 0,
                       *([0] * 4), 87, 0, 0, 0, 15, 0, 0, 0,
                       0, 0, 1, *([0] * 4), 0).hex()


class ManifestToolTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not TOOL:
            raise unittest.SkipTest("pso_manifest executable supplied by CTest after build")

    def run_tool(self, *args, success=True):
        result = subprocess.run([TOOL, *map(str, args)], capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0 if success else 1, result.stdout + result.stderr)
        return result.stdout.splitlines()

    def test_merge_diff_list_v3_logs_and_gaps(self):
        with tempfile.TemporaryDirectory(prefix="pso-tool-") as name:
            root = pathlib.Path(name)
            log, gaps, a, b = [root / n for n in ("record", "gaps", "a", "b")]
            log.write_text(f"frame=1 key={key(1)} id=a source=draw\n" * 2)
            gaps.write_text("# sfr pso gaps v1 translator=9 manifest_generation=8 adapter=10de:1234\n"
                            f"frame=2 key={key(2)} id=b source=draw\n")
            self.run_tool("merge", a, log)
            self.assertEqual(self.run_tool("list", a), [key(1)])
            v3 = a.read_bytes()
            self.assertEqual(v3[:8], b"SFRL3PSO")
            self.assertEqual(struct.unpack_from("<6I", v3, 8), (3, 9, 120, 1, 0, 1))
            self.assertEqual(struct.unpack_from("<I", v3, 160)[0], 1)
            self.run_tool("merge", b, a, gaps, log)
            self.assertEqual(struct.unpack_from("<I", b.read_bytes(), 28)[0], 9)
            self.assertEqual(self.run_tool("list", b), [key(1), key(2)])
            self.assertEqual(self.run_tool("diff", a, b), [f"phase=boot key={key(2)}"])
            self.assertEqual(self.run_tool("diff", b, a), [])
            before = b.read_bytes()
            self.run_tool("merge", b, root / "unreadable", success=False)
            self.assertEqual(b.read_bytes(), before)

    def test_phase_union_and_membership_diff(self):
        with tempfile.TemporaryDirectory(prefix="pso-phases-") as name:
            root = pathlib.Path(name)
            log, a, b = [root / n for n in ("log", "a", "b")]
            log.write_text(f"frame=1 key={key(1)} id=a phase=course:4n source=draw\n")
            self.run_tool("merge", a, log)
            log.write_text(f"frame=2 key={key(1)} id=a phase=boot,course:4d source=draw\n")
            self.run_tool("merge", b, a, log)
            self.assertEqual(self.run_tool("phases", b), [f"phase={p} key={key(1)}" for p in ("boot", "course:4d", "course:4n")])
            self.assertEqual(self.run_tool("diff", a, b), [f"phase={p} key={key(1)}" for p in ("boot", "course:4d")])
            self.assertEqual(self.run_tool("diff", b, a), [])
            log.write_text(f"frame=2 key={key(1)} id=a phase=course:9n source=draw\n")
            self.run_tool("merge", b, log, success=False)

    def test_synthetic_legacy_compatibility_and_v3_upgrade(self):
        # XXH3 checksums of these invented bodies, calculated with the bundled xxhash.h.
        # Fixed wire fixtures keep the old-format reader independent of the current encoder.
        with tempfile.TemporaryDirectory(prefix="pso-legacy-") as name:
            root = pathlib.Path(name)
            legacy, upgraded, roundtrip = (root / n for n in ("legacy", "upgraded", "roundtrip"))
            for version, checksum in ((1, 0x4DC1542603157B46), (2, 0x0187360C5760B14D)):
                with self.subTest(version=version):
                    keys = [key(13), key(29)]
                    body = bytes.fromhex("".join(keys))
                    header = f"SFRL{version}PSO".encode() + struct.pack("<4I", version, 9, 120, 2)
                    if version == 2:
                        body += struct.pack("<II", 28, 0)
                        header += struct.pack("<II", 1, 23)
                        keys.append("copy-28-0")
                    legacy.write_bytes(header + struct.pack("<Q", checksum) + body)
                    phases = [f"phase=boot key={k}" for k in keys]
                    self.assertEqual(self.run_tool("list", legacy), keys)
                    self.assertEqual(self.run_tool("phases", legacy), phases)
                    self.run_tool("merge", upgraded, legacy)
                    self.assertEqual(upgraded.read_bytes()[:8], b"SFRL3PSO")
                    self.assertEqual(struct.unpack_from("<I", upgraded.read_bytes(), 28)[0], 1 if version == 1 else 24)
                    self.assertEqual(self.run_tool("list", upgraded), keys)
                    self.assertEqual(self.run_tool("phases", upgraded), phases)
                    self.assertEqual(self.run_tool("diff", legacy, upgraded), [])
                    self.assertEqual(self.run_tool("diff", upgraded, legacy), [])
                    self.run_tool("merge", roundtrip, upgraded)
                    self.assertEqual(self.run_tool("phases", roundtrip), phases)
                    # A body changed without updating its checksum must fail in both legacy readers.
                    damaged = bytearray(legacy.read_bytes())
                    damaged[-1] ^= 1
                    legacy.write_bytes(damaged)
                    self.run_tool("list", legacy, success=False)

    def test_bad_header_checksum_truncation_and_copy_log(self):
        with tempfile.TemporaryDirectory(prefix="pso-invalid-") as name:
            root = pathlib.Path(name)
            log, binary = root / "log", root / "manifest"
            copy = bytearray(120)
            struct.pack_into("<I", copy, 56, 87)  # formats[0]
            struct.pack_into("<I", copy, 72, 15)  # write_mask[0]
            struct.pack_into("<I", copy, 96, 1)  # samples
            log.write_text(f"frame=1 key={copy.hex()} id=copy-87-0 source=blit\n")
            self.run_tool("merge", binary, log)
            self.assertEqual(self.run_tool("list", binary), ["copy-87-0"])
            good = binary.read_bytes()
            for offset in (0, 8, 12, 16, 20, 24, 32, len(good) - 1):
                damaged = bytearray(good)
                damaged[offset] ^= 1
                binary.write_bytes(damaged)
                self.run_tool("list", binary, success=False)
            for length in (0, 8, 20, len(good) - 1):
                binary.write_bytes(good[:length])
                # An empty recorder log is valid; nonempty binary prefixes are not.
                self.run_tool("list", binary, success=length == 0)


def warp_gate(executable):
    with tempfile.TemporaryDirectory(prefix="live-l4b-warp-") as name:
        root = pathlib.Path(name)

        signatures = {}
        cache_paths = {}

        def run(mode):
            result = subprocess.run([executable, "--warp", str(root), mode], capture_output=True, text=True, timeout=60)
            print(result.stdout, end="")
            print(result.stderr, end="", file=sys.stderr)
            if mode == "probe" and result.returncode == 77:
                return 77
            if result.returncode:
                raise AssertionError(f"WARP {mode} failed: {result.returncode}")
            if mode == "probe":
                for line in result.stdout.splitlines():
                    if line.startswith("cache "):
                        name, path = line.removeprefix("cache ").split("=", 1)
                        cache_paths[name] = pathlib.Path(path)
            for line in result.stderr.splitlines():
                if line.startswith("LIVE pso name="):
                    fields = dict(word.split("=", 1) for word in line.split()[2:])
                    name, digest = fields["name"], fields["hash"]
                    assert signatures.setdefault(name, digest) == digest, f"unstable PSO descriptor {name}"
            if mode not in ("probe", "blit_skip") and (root / "seed.image").exists():
                assert (root / f"{mode}.image").read_bytes() == (root / "seed.image").read_bytes(), mode
            return 0

        if run("probe") == 77:
            return 77
        library, shader_cache = cache_paths["live.psolib"], cache_paths["shader.cache"]
        run("seed")
        assert library.is_file() and shader_cache.is_file(), cache_paths
        run("warm")
        run("delta")
        for damage in (b"corrupt", library.read_bytes()[:60]):
            library.write_bytes(damage)
            run("rebuild")
            run("warm")
        run("gap")
        run("gap")
        assert sum(line.startswith("frame=") for line in (root / "gaps.txt").read_text().splitlines()) == 1
        run("skip")
        run("wait")
        run("blit_skip")
        run("timeout")
        # Fresh cache forces in-process translation of only manifest shader keys.
        shader_cache.unlink()
        library.unlink()
        run("translate")
        shader_cache.unlink()
        run("missing")
    return 0


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--warp":
        sys.exit(warp_gate(sys.argv[2]))
    if len(sys.argv) == 2 and not sys.argv[1].startswith("-"):
        TOOL = sys.argv.pop()
    unittest.main()
