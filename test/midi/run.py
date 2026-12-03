from pathlib import Path
import os
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
configurations = {
    "zeptocore_transport": ["-DINCLUDE_ZEPTOCORE=1", "-DINCLUDE_MIDI=1", "-DCORE_MIDI_TRANSPORT=1", "-DEXPECT_NOTE_KEY=1"],
    "zeptocore": ["-DINCLUDE_ZEPTOCORE=1", "-DEXPECT_NOTE_KEY=1"],
    "zeptocore_midi_default": ["-DINCLUDE_ZEPTOCORE=1", "-DINCLUDE_MIDI=1", "-DEXPECT_NOTE_KEY=1"],
    "zeptocore_midi_off": ["-DINCLUDE_ZEPTOCORE=1", "-DINCLUDE_MIDI=1", "-DZEPTOCORE_VISUALIZER=0", "-DEXPECT_NOTE_KEY=1"],
    "zeptocore_telemetry": ["-DINCLUDE_ZEPTOCORE=1", "-DINCLUDE_MIDI=1", "-DZV_HOST_TEST=1", "-DZEPTOCORE_VISUALIZER=1", "-DEXPECT_NOTE_KEY=1"],
    "disabled": ["-DINCLUDE_ZEPTOCORE=1", "-DMIDI_NOTE_KEY=0", "-DEXPECT_NOTE_KEY=0"],
    "other_device": ["-DEXPECT_NOTE_KEY=0"],
}
devices = {
    "zeptocore": ["-DINCLUDE_ZEPTOCORE=1"],
    "ectocore": ["-DINCLUDE_ECTOCORE=1"],
    "ezeptocore": ["-DINCLUDE_ECTOCORE=1", "-DINCLUDE_EZEPTOCORE=1"],
}
for device in ("ectocore", "ezeptocore"):
    definitions = devices[device] + ["-DEXPECT_NOTE_KEY=0"]
    configurations[device] = definitions
    configurations[f"{device}_midi_default"] = definitions + ["-DINCLUDE_MIDI=1"]
    configurations[f"{device}_midi_off"] = definitions + ["-DINCLUDE_MIDI=1", "-DZEPTOCORE_VISUALIZER=0"]
    configurations[f"{device}_telemetry"] = definitions + ["-DINCLUDE_MIDI=1", "-DZV_HOST_TEST=1", "-DZEPTOCORE_VISUALIZER=1"]

with tempfile.TemporaryDirectory() as directory:
    init_source = (root / "lib/core_midi.c").read_text().split("bool core_midi_init(void)", 1)[1].split("#else", 1)[0]
    (Path(directory) / "transport_init_under_test.h").write_text("bool core_midi_init(void)"+init_source)
    init = str(Path(directory) / "transport-init")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", f"-I{directory}", "test/midi/test_transport_init.c", "-o", init],
                   cwd=root, check=True)
    subprocess.run([init], check=True)
    timing_source = (root / "lib/midicallback.h").read_text().split("// Comparator function for qsort", 1)[1].rsplit("#endif", 1)[0]
    (Path(directory) / "timing_under_test.h").write_text(timing_source)
    timing = str(Path(directory) / "timing")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", f"-I{directory}", "test/midi/test_timing.c", "-lm", "-o", timing],
                   cwd=root, check=True)
    subprocess.run([timing], check=True)
    transport = str(Path(directory) / "transport")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-Itest/midi", "-Ilib", "test/midi/test_transport.c", "-o", transport],
                   cwd=root, check=True)
    subprocess.run([transport], check=True)
    midi_out = str(Path(directory) / "midi-out")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-Itest/midi", "-Ilib", "test/midi/test_midi_out.c", "-o", midi_out],
                   cwd=root, check=True)
    subprocess.run([midi_out], check=True)
    foreground_source = (root / "lib/zeptocore.h").read_text().split("static bool midi_dispatch_ready;", 1)[1].split("\n#endif\n#ifdef INCLUDE_SSD1306", 1)[0]
    (Path(directory) / "foreground_under_test.h").write_text("static bool midi_dispatch_ready;" + foreground_source)
    foreground = str(Path(directory) / "foreground")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-Itest/midi", "-Ilib", f"-I{directory}",
                    "test/midi/test_foreground.c", "-o", foreground], cwd=root, check=True)
    subprocess.run([foreground], check=True)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    "-DSEEK_DIAGNOSTICS=1", "-fsanitize=address,undefined", "-Itest/midi", "-Ilib", f"-I{directory}",
                    "test/midi/test_foreground.c", "-o", foreground], cwd=root, check=True)
    subprocess.run([foreground], check=True)
    serial = (root / "lib/onewiremidi.h").read_text().split("typedef struct midi_message", 1)[1]
    (Path(directory) / "serial_decoder.h").write_text("typedef struct midi_message" + serial)
    for name in ("settings", "serial"):
        exe = str(Path(directory) / ("test-" + name))
        subprocess.run([
            os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined", "-DINCLUDE_ZEPTOCORE=1", "-Ilib", "-Itest/sample_cv",
            f"-I{directory}", f"test/midi/test_{name}.c", "-o", exe,
        ], cwd=root, check=True)
        subprocess.run([exe], cwd=directory, check=True, timeout=30)
    for name, defines in configurations.items():
        exe = str(Path(directory) / name)
        telemetry = ["lib/visualizer_telemetry.c"] if name.endswith("_telemetry") else []
        subprocess.run([
            os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
            "-Wno-unused-function", "-fsanitize=address,undefined", "-Ilib",
            *defines, "test/midi/test_midi.c", *telemetry, "-o", exe,
        ], cwd=root, check=True)
        subprocess.run([exe], cwd=root, check=True, timeout=30)
    for device, defines in devices.items():
        exe = str(Path(directory) / f"visualizer-{device}")
        subprocess.run([
            os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined", "-pthread", "-Ilib", *defines,
            "-DINCLUDE_MIDI=1", "-DZV_HOST_TEST=1", "-DZEPTOCORE_VISUALIZER=1", "test/midi/test_visualizer.c",
            "lib/visualizer_telemetry.c", "-o", exe,
        ], cwd=root, check=True)
        subprocess.run([exe], cwd=root, check=True, timeout=30)

    # Exercise the actual foreground service block, including its fallthrough to
    # physical controls, without stubbing the rest of the hardware input loop.
    source = (root / "lib/ectocore.h").read_text()
    service = source.split("  while (1) {\n", 1)[1].split("    int16_t val;", 1)[0]
    (Path(directory) / "ectocore_service.h").write_text(service)
    for enabled in (0, 1):
        exe = str(Path(directory) / f"ectocore-service-{enabled}")
        subprocess.run([
            os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined", "-Ilib", f"-I{directory}",
            "-DINCLUDE_ECTOCORE=1", "-DINCLUDE_MIDI=1", "-DZV_HOST_TEST=1",
            f"-DZEPTOCORE_VISUALIZER={enabled}", "test/midi/test_ectocore_service.c",
            *(["lib/visualizer_telemetry.c"] if enabled else []), "-o", exe,
        ], cwd=root, check=True)
        subprocess.run([exe], cwd=root, check=True, timeout=30)

    # Header-only users must also reject invalid opt-ins (outside CMake).
    for defines in [[], ["-DINCLUDE_ZEPTOCORE=1"], ["-DINCLUDE_MIDI=1"],
                    ["-DINCLUDE_ZEPTOCORE=1", "-DINCLUDE_MIDI=0"],
                    ["-DINCLUDE_ECTOCORE=1"], ["-DINCLUDE_ECTOCORE=1", "-DINCLUDE_MIDI=0"],
                    ["-DINCLUDE_ECTOCORE=0", "-DINCLUDE_MIDI=1"],
                    ["-DINCLUDE_BOARDCORE=1", "-DINCLUDE_MIDI=1"]]:
        result = subprocess.run([
            os.environ.get("CC", "cc"), "-x", "c", "-fsyntax-only", "-Ilib",
            "-DZEPTOCORE_VISUALIZER=1", *defines, "-",
        ], input='#include "visualizer_telemetry.h"\n', cwd=root, text=True, capture_output=True)
        assert result.returncode != 0 and "ZEPTOCORE_VISUALIZER requires" in result.stderr
    print("Visualizer default/OFF/ON and invalid-target checks passed")

subprocess.run([sys.executable, "test/midi/test_bootloader.py"], cwd=root, check=True)

subprocess.run([sys.executable, "test/midi/test_usb_overlay.py"], cwd=root, check=True)
subprocess.run([sys.executable, "test/midi/test_hardware_driver.py"], cwd=root, check=True)
