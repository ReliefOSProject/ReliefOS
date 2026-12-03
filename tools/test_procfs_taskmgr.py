"""Regression checks for the procfs-backed task manager data path."""
from pathlib import Path
import subprocess
import tempfile
import unittest



ROOT = Path(__file__).resolve().parents[1]


class ProcfsTaskmgrTests(unittest.TestCase):
    def test_status_snapshot_consumer(self):
        with tempfile.TemporaryDirectory(prefix="reliefos-procsys-") as directory:
            executable = str(Path(directory) / "procsys")
            subprocess.run(["cc", "-std=c11", "-O1", "-g", "-fsanitize=address,undefined",
                            "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                            "-Ikernel/reliefnt/include", "-Iinclude", "-Ikernel/reliefnt/include/uapi", "-idirafter", "userland/runtime/include",
                            "tools/tests/procsys_status_test.c", "-o", executable],
                           cwd=ROOT, check=True)
            subprocess.run([executable], check=True, timeout=10)




    def test_procfs_cpu_runtime_consumer(self):
        libc = (ROOT / "userland/runtime/src/procsys.c").read_text()
        self.assertIn('ps_read_file("/proc/stat"', libc)

    def test_taskmgr_presents_initial_snapshot(self):
        source = (ROOT / "userland/apps/taskmgr/main.cpp").read_text()
        init = source.index("int main(int argc, char **argv)")
        main = source[init:]
        steps = (
            "reliefos_fltk::init();",
            "taskmgr_perf_history_init(&history);",
            "build_ui();",
            "shell->show(argc, argv);",
            "refresh_performance();",
            "refresh_tasks();",
            "refresh_startup();",
            "update_controls();",
            "Fl::add_timeout(0.5, timer_callback);",
            "return Fl::run();",
        )
        positions = [main.index(step) for step in steps]
        self.assertEqual(positions, sorted(positions))

    def test_taskmgr_service_manager_entry_uses_systemd_controller(self):
        source = (ROOT / "userland/apps/taskmgr/main.cpp").read_text()
        self.assertIn('T("Service Manager")', source)
        self.assertIn('/usr/bin/service-controller', source)
        self.assertIn('reliefos_launch_argv(args)', source)
        self.assertNotIn('T("Startup Apps")', source)



if __name__ == "__main__":
    unittest.main()
