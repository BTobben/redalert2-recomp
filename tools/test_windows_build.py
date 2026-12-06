from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import windows_build


class WindowsBuildTests(unittest.TestCase):
    def test_repair_cache_from_moved_installation(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            build = root / "build-game"
            toolkit = root / "pcrecomp"
            (build / "CMakeFiles").mkdir(parents=True)
            (build / "CMakeFiles" / "VerifyGlobs.cmake").touch()
            (build / "CMakeCache.txt").write_text(
                f"CMAKE_CACHEFILE_DIR:INTERNAL={root / 'old' / 'build-game'}\n"
                f"CMAKE_HOME_DIRECTORY:INTERNAL={root / 'old'}\nPCRECOMP:PATH={toolkit}\n",
                encoding="utf-8",
            )
            (build / "build.ninja").touch()
            (build / "ra2.ini").write_bytes(b"keep display settings")
            (build / "save.sav").write_bytes(b"keep save")

            windows_build.repair_cache(build, root, toolkit)

            self.assertFalse((build / "CMakeFiles").exists())
            self.assertFalse((build / "CMakeCache.txt").exists())
            self.assertFalse((build / "build.ninja").exists())
            self.assertEqual((build / "ra2.ini").read_bytes(), b"keep display settings")
            self.assertEqual((build / "save.sav").read_bytes(), b"keep save")

    def test_valid_cache_is_kept(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            build = root / "build-game"
            build.mkdir()
            toolkit = root / "pcrecomp"
            cache = build / "CMakeCache.txt"
            cache.write_text(
                f"CMAKE_CACHEFILE_DIR:INTERNAL={build}\n"
                f"CMAKE_HOME_DIRECTORY:INTERNAL={root}\nPCRECOMP:PATH={toolkit}\n",
                encoding="utf-8",
            )

            windows_build.repair_cache(build, root, toolkit)

            self.assertTrue(cache.exists())

    def test_heap_error_reduces_parallelism_then_optimisation_of_named_file(self):
        output = rb"C:\Game\src\recomp\gen_game\recomp_0012.c(83142) : fatal error C1002: compiler is out of heap space in pass 2"
        match = windows_build.HEAP_CHUNK.search(output)
        self.assertIsNotNone(match)
        self.assertIsNotNone(windows_build.HEAP_ERROR.search(output))
        chunks = {match.group(1).decode("ascii")}
        calls = []

        def compile_once(jobs, env):
            calls.append((jobs, env["CMAKE_ARGS"]))
            return (0, False, set()) if len(calls) == 3 else (1, True, chunks)

        with patch.object(windows_build, "repair_cache", return_value={}), \
                patch.object(windows_build, "build_jobs", return_value=3), \
                patch.object(windows_build, "compile_once", side_effect=compile_once):
            self.assertEqual(windows_build.build_host(Path("build-game"), "game", Path("toolkit")), 0)

        self.assertEqual([jobs for jobs, _ in calls], [3, 1, 1])
        self.assertNotIn("recomp_0012.c", calls[1][1])
        self.assertIn("GEN_LOW_MEMORY_CHUNKS=recomp_0012.c", calls[2][1])
        self.assertIn("RA2_TARGET=game", calls[2][1])


if __name__ == "__main__":
    unittest.main()
