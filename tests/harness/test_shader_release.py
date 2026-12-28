#!/usr/bin/env python3
"""tools/shader_release.py in a scratch repository: what it writes for a tag, and what it refuses.

A stand-in for the printer gives the hashes, so no build is needed."""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parents[2] / "tools/shader_release.py"
TABLE = "core/mods/mod_shader_released.h"
RECORD = "core/mods/sdk/shader_releases/{}.txt"


class Release(unittest.TestCase):
    """One release per test."""

    def setUp(self):
        """Tag v9.0.0 on a repository with one SDK shader, and stage that shader."""
        self.root = Path(tempfile.mkdtemp(prefix="shader_release."))
        self.addCleanup(shutil.rmtree, self.root)
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        self.write("tools/shader_release.py", TOOL.read_text())
        self.write("cmake/openpete_mod_sdk.cmake", "set(OPENPETE_MOD_SDK_SHADERS\n    ${CMAKE_SOURCE_DIR}/core/include/api.glsl)\n")
        self.write("core/include/api.glsl", "layout(set = 0) uniform a;\n")
        self.write("sdk/shaders/api.glsl", "layout(set = 0) uniform a;\n")
        self.write(TABLE, "static const struct { int a; } k_released[] = {\n};\n\n#endif\n")
        (self.root / RECORD.format("x")).parent.mkdir(parents=True)
        self.printer("a")
        self.git("init", "-q")
        self.git("add", "cmake/openpete_mod_sdk.cmake", "core/include/api.glsl")
        self.git("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "t")
        self.git("tag", "v9.0.0")
        self.git("tag", "v9.0.1")

    def write(self, path, text):
        """Write a file of the repository."""
        (self.root / path).parent.mkdir(parents=True, exist_ok=True)
        (self.root / path).write_text(text)

    def printer(self, digit):
        """Make the printer give every interface a hash of one digit."""
        lines = [f"sidecar {i} {digit * 64}" for i in ("post-process", "material", "decal")] + ["material layout ( set = 0 ) uniform a ;"]
        self.write("printer", "#!/bin/sh\ncat <<'EOF'\n" + "\n".join(lines) + "\nEOF\n")
        (self.root / "printer").chmod(0o755)

    def git(self, *args):
        """Run git in the repository."""
        subprocess.run(["git", "-C", str(self.root), *args], check=True, env=self.env)

    def run_tool(self, tag):
        """Run the tool for a tag; return its exit code and output."""
        run = subprocess.run([sys.executable, str(self.root / "tools/shader_release.py"), tag, "--sdk", str(self.root / "sdk"),
                              "--printer", str(self.root / "printer")], capture_output=True, text=True, check=False, env=self.env)
        return run.returncode, run.stdout + run.stderr

    def recorded(self, tag):
        """Return whether a tag has a record, and its rows in the table."""
        return (self.root / RECORD.format(tag)).exists(), (self.root / TABLE).read_text().count(f'"{tag}"')

    def test_writes(self):
        """A release gets a record and a row per interface inside the table; the next one with the same hashes gets nothing."""
        self.assertEqual(self.run_tool("v9.0.0")[0], 0)
        self.assertEqual(self.recorded("v9.0.0"), (True, 3))
        self.assertTrue((self.root / TABLE).read_text().endswith('" },\n};\n\n#endif\n'))
        code, out = self.run_tool("v9.0.1")
        self.assertEqual((code, self.recorded("v9.0.1")), (0, (False, 0)))
        self.assertIn("nothing to record", out)

    def test_other_hashes(self):
        """A recorded release is not written again with other hashes; a later one with them is."""
        self.run_tool("v9.0.0")
        self.printer("b")
        self.assertEqual(self.run_tool("v9.0.0")[0], 1)
        self.assertEqual(self.recorded("v9.0.0"), (True, 3))
        self.assertEqual(self.run_tool("v9.0.1")[0], 0)
        self.assertEqual(self.recorded("v9.0.1"), (True, 3))

    def refused(self, why):
        """Check that nothing is written and the reason is named."""
        code, out = self.run_tool("v9.0.0")
        self.assertEqual((code, self.recorded("v9.0.0")), (1, (False, 0)))
        self.assertIn(why, out)

    def test_staged_differs(self):
        """An SDK that is not the tag's is refused: another content, a file more, a file less."""
        self.write("sdk/shaders/api.glsl", "layout(set = 1) uniform a;\n")
        self.refused("api.glsl: another content")
        self.write("sdk/shaders/api.glsl", "layout(set = 0) uniform a;\n")
        self.write("sdk/shaders/more.glsl", "\n")
        self.refused("more.glsl: not in v9.0.0")
        (self.root / "sdk/shaders/more.glsl").unlink()
        (self.root / "sdk/shaders/api.glsl").unlink()
        self.refused("api.glsl: not staged")

    def test_printer_fails(self):
        """A printer without the hashes is refused."""
        self.write("printer", "#!/bin/sh\nexit 1\n")
        self.refused("--record failed")


if __name__ == "__main__":
    unittest.main()
