#!/usr/bin/env python3
"""Run real-libasound client tests with an intercepted control backend."""
import argparse
import datetime
import json
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

def evidence_path(suite):
    directory = ROOT / "out/audio-hda/qa/logs"
    directory.mkdir(parents=True, exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    return directory / f"{suite}-{stamp}.log"

def controls():
    qa = ROOT / "out/audio-hda/qa"
    qa.mkdir(parents=True, exist_ok=True)
    log = evidence_path("controls")
    with tempfile.TemporaryDirectory(prefix="controls-", dir=qa) as work, log.open("x") as output:
        common = ["cc", "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror",
                  "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                  "-I" + str(ROOT / "include"),
                  "-I" + str(ROOT / "kernel/reliefnt/include/uapi"),
                  "-I" + str(ROOT / "userland/apps/soundctl")]
        binary = str(Path(work) / "client")
        command = common + [str(ROOT / p) for p in ["tools/tests/audio_control_client_test.c",
                           "tools/tests/audio_control_fake_alsa.c", "userland/apps/soundctl/control.c"]]
        command += ["-lasound", "-pthread", "-o", binary]
        output.write("BUILD " + " ".join(command) + "\n"); output.flush()
        result = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT)
        failed = result.returncode != 0
        if not failed:
            for case in ["range", "shape", "errors", "events", "close"]:
                output.write("CASE " + case + "\n"); output.flush()
                result = subprocess.run([binary, case], stdout=output, stderr=subprocess.STDOUT,
                                        timeout=10, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=1"})
                failed |= result.returncode != 0
                output.write(f"EXIT {result.returncode}\n"); output.flush()
            cli_object = str(Path(work) / "soundctl.o")
            command = common + ["-Dmain=soundctl_main", "-c", str(ROOT / "userland/apps/soundctl/main.c"), "-o", cli_object]
            output.write("CLI BUILD " + " ".join(command) + "\n"); output.flush()
            result = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT)
            failed |= result.returncode != 0
            if result.returncode == 0:
                cli_binary = str(Path(work) / "cli-test")
                command = common + [cli_object] + [str(ROOT / p) for p in [
                    "tools/tests/soundctl_client_test.c", "tools/tests/audio_control_fake_alsa.c",
                    "userland/apps/soundctl/control.c", "userland/apps/soundctl/tone.c"]]
                command += ["-lasound", "-pthread", "-lm", "-o", cli_binary]
                result = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT)
                failed |= result.returncode != 0
                if result.returncode == 0:
                    result = subprocess.run([cli_binary], stdout=output, stderr=subprocess.STDOUT, timeout=10)
                    failed |= result.returncode != 0
                output.write(f"CLI EXIT {result.returncode}\n"); output.flush()
            tone_binary = str(Path(work) / "tone-test")
            command = common + [str(ROOT / p) for p in ["tools/tests/audio_tone_client_test.c", "userland/apps/soundctl/tone.c"]]
            command += ["-lasound", "-lm", "-o", tone_binary]
            output.write("TONE BUILD " + " ".join(command) + "\n"); output.flush()
            result = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT)
            failed |= result.returncode != 0
            if result.returncode == 0:
                result = subprocess.run([tone_binary], stdout=output, stderr=subprocess.STDOUT, timeout=10)
                failed |= result.returncode != 0
            output.write(f"TONE EXIT {result.returncode}\n"); output.flush()
        print(log.read_text())
        print(f"Evidence: {log}")
        return failed

def doom_suite(kind, opl_directory):
    """Run the host-only deterministic Doom transport or mixer contract."""
    qa = ROOT / "out/audio-hda/qa"
    qa.mkdir(parents=True, exist_ok=True)
    log = evidence_path(f"doom-{kind}")
    test = ROOT / "tools/tests" / ("doom_music_test.c" if kind == "music" else f"doom_audio_{kind}_test.c")
    source = ROOT / "userland/apps/doom" / ("music.c" if kind == "music" else
        "audio_output.c" if kind == "refill" else f"audio_{kind}.c")
    with tempfile.TemporaryDirectory(prefix=f"doom-{kind}-", dir=qa) as work, log.open("x") as output:
        binary = str(Path(work) / "test")
        command = ["cc", "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra",
                   "-Werror", "-g", "-fsanitize=address,undefined",
                   "-fno-omit-frame-pointer", "-I" + str(ROOT / "userland/apps/doom")]
        command += [str(test)] if kind == "native" else [str(test), str(source)]
        if kind == "refill":
            # Compile the actual port update function included by the fixture.
            # Dead sections omit unrelated WAD APIs; ASan heap/stack checks stay
            # enabled without retaining the unrelated global module tables.
            command += ["-O1", "-ffunction-sections", "-fdata-sections",
                        "--param", "asan-globals=0", "-Wl,--gc-sections"]
            command += ["-I" + str(ROOT / path) for path in (
                "include", "userland/runtime/include", "kernel/reliefnt/include/uapi",
                "third_party/doomgeneric/doomgeneric")]
            command += ["-I" + str(opl_directory)]
        if kind == "music":
            command += [str(ROOT / "userland/apps/doom/music_opl.c"), "-I" + str(opl_directory),
                        str(opl_directory / "opl3.c")]
        command += ["-o", binary]
        output.write("BUILD " + " ".join(command) + "\n")
        output.flush()
        result = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT)
        failed = result.returncode != 0
        if not failed:
            result = subprocess.run([binary], stdout=output, stderr=subprocess.STDOUT,
                                    timeout=30,
                                    env={**os.environ, "ASAN_OPTIONS": "detect_leaks=1"})
            failed = result.returncode != 0
        output.write(f"EXIT {result.returncode}\n")
        output.flush()
        print(log.read_text())
    print(f"Evidence: {log}")
    return failed

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--arch-output", type=Path, default=ROOT / "out/arch-root/x86_64/release",
                        help="output of make build containing the pinned Nuked OPL3 input")
    parser.add_argument("suites", nargs="+",
                        choices=["controls", "doom-output", "doom-mixer", "doom-music", "doom-refill", "doom-native"])
    args = parser.parse_args()
    opl_directory = None
    if {"doom-music", "doom-refill"}.intersection(args.suites):
        lock = json.loads((ROOT / "configs/application-sources.lock.json").read_text())
        digest = next(source["sha256"] for source in lock["dependencies"] if source["id"] == "nuked-opl3")
        opl_directory = args.arch_output.resolve() / "arch-package/inputs" / ("opl3-" + digest)
        if not all((opl_directory / name).is_file() for name in ("opl3.c", "opl3.h")):
            parser.error(f"run make build O={args.arch_output} to prepare the locked Nuked OPL3 input")
    runners = {"controls": controls,
               "doom-output": lambda: doom_suite("output", opl_directory),
               "doom-mixer": lambda: doom_suite("mixer", opl_directory),
               "doom-music": lambda: doom_suite("music", opl_directory),
               "doom-refill": lambda: doom_suite("refill", opl_directory),
               "doom-native": lambda: doom_suite("native", opl_directory)}
    raise SystemExit(any(runners[suite]() for suite in args.suites))
