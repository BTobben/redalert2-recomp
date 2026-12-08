from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

from build_progress import remaining_time


class BuildProgressTests(unittest.TestCase):
    def test_current_compile_rate_adjusts_cached_timings(self):
        names = [f"recomp_{i:04}.c.o" for i in range(4)]
        history = dict.fromkeys(names, 1)
        history[names[2]] = 20
        history[names[3]] = 50
        history["ra2.exe"] = 2
        observed = {names[0]: 30, names[1]: 32}
        self.assertEqual(remaining_time(names[2:] + ["ra2.exe"], history, observed, 2), 52)

    def test_long_tasks_finish_at_different_times_on_worker_slots(self):
        names = [f"recomp_{i:04}.c.o" for i in range(4)]
        history = dict(zip(names + ["ra2.exe"], [40, 40, 40, 60, 30]))
        self.assertEqual(remaining_time(names + ["ra2.exe"], history, {}, 2), 130)

    def test_first_link_does_not_get_an_estimate_from_unrelated_tasks(self):
        history = {"recomp_0000.c.o": 70, "other.dll": 2, "helper.exe": 1}
        self.assertIsNone(remaining_time(["recomp_0000.c.o", "ra2.exe"], history, {}, 1))

    @unittest.skipUnless(shutil.which("cmake") and shutil.which("ninja"), "requires CMake and Ninja")
    def test_changed_source_list_is_counted_and_an_up_to_date_build_is_empty(self):
        with tempfile.TemporaryDirectory(prefix="recomp progress ") as tmp:
            root = Path(tmp)
            build = root / "build"
            (root / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.16)\nproject(sample NONE)\n'
                'file(GLOB inputs CONFIGURE_DEPENDS "*.input")\n'
                'foreach(input IN LISTS inputs)\n'
                '  get_filename_component(name "${input}" NAME)\n'
                '  add_custom_command(OUTPUT "${name}.made" COMMAND "${CMAKE_COMMAND}" '
                '-E touch "${name}.made" DEPENDS "${input}")\n'
                '  list(APPEND outputs "${name}.made")\n'
                'endforeach()\nadd_custom_target(sample ALL DEPENDS ${outputs})\n',
                encoding="utf-8",
            )
            (root / "first.input").touch()
            subprocess.run(["cmake", "-G", "Ninja", "-S", root, "-B", build], capture_output=True, check=True)
            (root / "second.input").touch()
            command = [sys.executable, Path(__file__).with_name("build_progress.py"), build, "--parallel", "2"]
            first = subprocess.run(command, capture_output=True, text=True, check=True).stdout
            self.assertIn("Build progress 0/2 ", first)
            self.assertIn("Build progress 2/2 ", first)
            self.assertTrue((build / "second.input.made").exists())
            second = subprocess.run(command, capture_output=True, text=True, check=True).stdout
            self.assertNotIn("Build progress ", second)


if __name__ == "__main__":
    unittest.main()
