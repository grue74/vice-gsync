#!/usr/bin/env python3
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
SHADER = {
    "Curved": (0, 1), "Curvature": (0, 70), "Corner": (0, 80),
    "Scanlines": (0, 90), "BeamWidth": (0, 80), "BeamGrow": (0, 100),
    "MaskType": (0, 3), "Mask": (0, 80), "MaskSize": (0, 6),
    "Bloom": (0, 90), "Halation": (0, 60), "Vignette": (0, 80),
    "Convergence": (0, 60), "Afterglow": (0, 60),
    "AfterglowColour": (0, 80), "Monitor": (0, 3), "PALEmulation": (0, 1),
}
VISUAL = {
    "renderer": (["-VICIIfilter", "1"],
        "Exploratory run, not a quantitative capture: before enabling the shader, use "
        "Display > Host display > Synchronization to toggle VSync, pacing and doubling live, "
        "and try warp on/off. Nothing should hang or require restart. Restore Renderer default. "
        "On macOS the log must not say 'Metal initialization failed' (that line names the failure "
        "and the OpenGL backend used instead). "
        "In Settings > Display > GPU CRT shader, enable GPU CRT shader without restarting. "
        "The picture must gain curvature/scanlines; on macOS Metal stays in use with the shader. "
        "Repeat while paused or in the monitor: the current picture must remain visible and gain the shader "
        "without resuming. Toggle it off/on repeatedly; the emulator must continue running."),
    "shader": (["-VICIIfilter", "3"],
        "In Settings > Display > GPU CRT shader, toggle the shader off/on. Move curvature, scanlines, mask, "
        "halation, afterglow and monitor-type controls. Each must change the picture immediately. "
        "Try the Settings menu > GPU CRT shader controls... too; Reset to defaults must restore the default look. "
        "Afterglow needs moving content; supply --program with a scrolling demo."),
    "pacing": (["-VICIIvsync", "-VICIIframepacing", "-VICIIframedoubling", "0"],
        "Use the renderer step for exploratory live toggles and warp. For these quantitative "
        "arrival and steady captures, leave all controls unchanged while a scrolling program runs. "
        "PASS: dropped 0, late 0; steady new-frame interval sd and mean interval/nominal no worse than arrival. "
        "On Metal require actual presentation coverage of every row and compare actual interval sd."),
    "doubling": (["-VICIIvsync", "-VICIIframepacing", "-VICIIframedoubling", "1"],
        "Use the renderer step to try live changes first. Leave controls unchanged in these captures. "
        "Automatic repeats only above 2.2 times the emulated rate; Forced requests repeats regardless. "
        "Measure each mode unchanged for at least 30 seconds; each gets its own capture. "
        "PASS in the analyzer: Metal Renderer default and Off repeat 0; "
        "Automatic (and OpenGL Renderer default) repeat approximately equals new on a display at least "
        "2.2 times the emulated rate (PAL: at least 110 Hz); dropped 0 and late 0; "
        "new-frame interval sd and mean interval/nominal no worse than Off. "
        "Metal must report every row presented with full actual coverage; compare actual interval sd. "
        "Renderer default keeps Metal doubling off until Automatic or Forced is explicitly selected. "
        "Repeat with the GPU shader selected to check Metal pacing with CRT passes active."),
    "vrr": (["-VICIIvsync", "-VICIIframepacing", "-VICIIframedoubling", "1"],
        "Enable Variable refresh rate in macOS Displays on an Adaptive-Sync monitor. "
        "Focus the emulator, compare windowed/fullscreen scrolling, then repeat at fixed refresh. "
        "Use the monitor's refresh-rate OSD if available. CPU OpenGL timestamps cannot prove scanout or G-Sync. "
        "Metal presented_ms is actual presentation feedback when available. "
        "PASS: dropped 0 and late 0; full actual coverage on Metal; Variable interval sd and mean "
        "interval/nominal no worse than Fixed. Physical VRR also needs the monitor OSD or a visual judgment."),
}


def run(command, log, env=None, timeout=30, expected_exit=0):
    print("  " + shlex.join(map(str, command)), flush=True)
    result = subprocess.run(command, env=env, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=timeout)
    log.write_text(result.stdout)
    if result.returncode != expected_exit:
        raise RuntimeError(f"exit {result.returncode}: see {log}")
    return result.stdout


def bundle_resources(binary):
    resources = binary.parent.parent
    if binary.parent.name == "bin" and resources.name == "Resources" and resources.parent.name == "Contents":
        return resources
    return None


def launcher(binary):
    resources = bundle_resources(binary)
    if resources is None:
        return [str(binary)], {}
    return [str(resources / "VICE.sh")], {"PROGRAM": binary.name, "VICE_INITIAL_CWD": os.getcwd()}


def read_resources(path):
    return dict(re.findall(r"^(\w+)=([^\r\n]*)", path.read_text(), re.M))


def automatic(binary, data, output):
    command, extra_env = launcher(binary)
    env = dict(os.environ, **extra_env)
    base = command + ["-default", "--console", "-directory", str(data)]
    print("STEP version and option registration")
    version = run(base + ["--version"], output / "version.log", env)
    if "VICE" not in version:
        raise RuntimeError("version output does not identify VICE")
    help_text = run(base + ["--help"], output / "help.log", env)
    for option in ("-VICIIfilter", "-VICIIcrtshaderscanlines", "-VICIIvsync",
                   "-VICIIframepacing", "-VICIIframedoubling"):
        if option not in help_text:
            raise RuntimeError(f"missing option {option}")
    print("STEP shader, pacing and doubling command-line resource round trips")
    profiles = [
        ("defaults", [], {"VICIIFramePacing": 1, "VICIIFrameDoubling": 3}),
        ("arrival", ["+VICIIframepacing", "+VICIIvsync", "-VICIIfilter", "0"],
            {"VICIIFramePacing": 0, "VICIIVSync": 0, "VICIIFilter": 0}),
        ("paced", ["-VICIIframepacing", "-VICIIvsync", "-VICIIframedoubling", "0"],
            {"VICIIFramePacing": 1, "VICIIVSync": 1, "VICIIFrameDoubling": 0}),
        ("automatic", ["-VICIIframedoubling", "1"], {"VICIIFrameDoubling": 1}),
        ("forced", ["-VICIIframedoubling", "2"], {"VICIIFrameDoubling": 2}),
        ("shader", ["-VICIIfilter", "3", "-VICIIcrtshaderscanlines", "90",
                    "-VICIIcrtshadermasktype", "2", "+VICIIcrtshadercurved"],
            {"VICIIFilter": 3, "VICIICRTShaderScanlines": 90,
             "VICIICRTShaderMaskType": 2, "VICIICRTShaderCurved": 0}),
    ]
    for name, options, expected in profiles:
        dump = output / f"{name}.ini"
        text = run(base + ["-sounddev", "dummy", "-limitcycles", "1000"] + options
                   + ["-dumpconfig", str(dump)], output / f"{name}.log", env, expected_exit=1)
        if "cycle limit reached" not in text:
            raise RuntimeError(f"{name}: CPU did not reach the requested cycle limit")
        actual = read_resources(dump)
        for resource, value in expected.items():
            if actual.get(resource) != str(value):
                raise RuntimeError(f"{name}: {resource}: expected {value}, got {actual.get(resource)}")
    print("STEP saved configuration reload")
    for profile in ("arrival", "forced"):
        saved = output / f"{profile}.ini"
        reloaded = output / f"reloaded-{profile}.ini"
        run(base + ["-config", str(saved), "-sounddev", "dummy", "-limitcycles", "1000",
                    "-dumpconfig", str(reloaded)], output / f"reload-{profile}.log", env, expected_exit=1)
        loaded = read_resources(reloaded)
        for resource, value in read_resources(saved).items():
            if resource.startswith("VICII") and loaded.get(resource) != value:
                raise RuntimeError(f"saved resource {resource} did not survive reload")
    print("STEP live resource callbacks in one console session (no renderer)")
    commands, expected = [], []
    values = {"VICIIFilter": (3, 0, 3, 1), "VICIIVSync": (0, 1),
              "VICIIFramePacing": (0, 1, 0, 1), "VICIIFrameDoubling": (0, 2, 1, 3, 0)}
    values.update({"VICIICRTShader" + name: pair for name, pair in SHADER.items()})
    for resource, choices in values.items():
        for value in choices:
            commands += [f'resourceset "{resource}" "{value}"', f'resourceget "{resource}"']
            expected.append(f"{resource}={value}")
    for resource in ("VICIIFramePacing", "VICIIFrameDoubling", "VICIICRTShaderScanlines"):
        commands += [f'resourceset "{resource}" "999"', f'resourceget "{resource}"']
        expected.append(f"{resource}={values[resource][-1]}")
    commands += ["quit"]
    playback = output / "live.mon"
    playback.write_text("\n".join(commands) + "\n")
    monitor_log = output / "live-resources.log"
    monitor_log.write_text("")
    run(base + ["-sounddev", "dummy", "-initbreak", "reset", "-monlogname",
                str(monitor_log), "-monlog", "-moncommands", str(playback)], output / "live.log", env)
    observed = re.findall(r"^VICII\w+=\d+$", monitor_log.read_text(), re.M)
    if observed != expected:
        raise RuntimeError(f"live callbacks did not match expected sequence: see {monitor_log}")
    print("PASS: console resource registration, persistence, runtime setters and invalid-value rejection")
    print("Renderer pixels, presentation and live backend replacement require the visual steps.")


def visual(binary, data, output, program, step, dry_run):
    variants = {
        "pacing": [("arrival", ["+VICIIframepacing"]), ("steady", ["-VICIIframepacing"])],
        "doubling": [("default", ["-VICIIframedoubling", "3"]),
                     ("off", ["-VICIIframedoubling", "0"]),
                     ("automatic", ["-VICIIframedoubling", "1"]),
                     ("forced", ["-VICIIframedoubling", "2"])],
        "vrr": [("fixed", []), ("variable", [])],
    }
    launch, launch_env = launcher(binary)
    failed = []
    for name, (options, instructions) in VISUAL.items():
        if step and name != step:
            continue
        scored = name != "renderer"
        for variant, extra in variants.get(name, [("", [])]):
            capture = f"{name}-{variant}" if variant else name
            stats = output / f"visual-{capture}.csv"
            command = launch + ["-default", "-directory", str(data)] + options + extra
            if program:
                command += ["-autostart", str(program)]
            print(f"\nSTEP {capture}: {instructions}")
            if name == "vrr":
                print(f"Set macOS Displays to {variant} refresh before launching this capture.")
            print("Keep the window focused for at least 30 seconds; close the emulator to finish.")
            shown_env = dict(launch_env, VICE_PRESENT_STATS=str(stats)) if scored else launch_env
            print(" ".join(f"{key}={shlex.quote(value)}" for key, value in shown_env.items())
                  + " " + shlex.join(command))
            if dry_run:
                continue
            input("Press Enter to launch this visual step, or Ctrl-C to stop: ")
            env = dict(os.environ, **shown_env)
            try:
                with (output / f"visual-{capture}.log").open("w") as log:
                    subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
                if not scored:
                    continue
                files = sorted(output.glob(stats.name + "*"))
                if not files:
                    raise RuntimeError(f"no present statistics produced for {capture}")
                print(run([sys.executable, str(ROOT / "vice/src/arch/gtk3/present_stats.py")]
                    + list(map(str, files)), output / f"visual-{capture}-analysis.log"))
            except (RuntimeError, subprocess.SubprocessError) as error:
                print(f"FAIL {capture}: {error}")
                failed.append(capture)
    if failed:
        raise RuntimeError("visual captures failed: " + ", ".join(failed))


def main():
    parser = argparse.ArgumentParser(description="Test this fork's x64sc video resources without a GUI; "
        "--visual launches guided Mac display checks. No system-installed VICE is selected implicitly.")
    parser.add_argument("--binary", type=Path, default=ROOT / "vice/src/x64sc", help="built x64sc path")
    parser.add_argument("--data", type=Path,
                        help="VICE data root (default: the app bundle's share/vice, else vice/data)")
    parser.add_argument("--build", action="store_true", help="run make in vice first (configure beforehand)")
    parser.add_argument("--output", type=Path, help="evidence directory (default: a new temporary directory)")
    parser.add_argument("--visual", action="store_true", help="launch interactive visual checks instead of console tests")
    parser.add_argument("--step", choices=VISUAL, help="one visual step")
    parser.add_argument("--dry-run", action="store_true", help="print visual instructions and commands without launching")
    parser.add_argument("--program", type=Path, help="scrolling PRG/D64 to autostart in visual steps")
    parser.add_argument("--stats", type=Path, nargs="+", help="analyze existing present stats instead of running tests")
    args = parser.parse_args()
    if (args.step or args.dry_run) and not args.visual:
        parser.error("--step and --dry-run require --visual")
    output = args.output.resolve() if args.output else Path(tempfile.mkdtemp(prefix="vice-gsync-test-"))
    output.mkdir(parents=True, exist_ok=True)
    print(f"Evidence: {output}", flush=True)
    if args.stats:
        print(run([sys.executable, str(ROOT / "vice/src/arch/gtk3/present_stats.py")]
                  + [str(path.resolve()) for path in args.stats], output / "stats-analysis.log"))
        return
    if args.build:
        run(["make", "-C", str(ROOT / "vice"), "-j", "8"], output / "build.log", timeout=600)
    binary = args.binary.resolve()
    resources = bundle_resources(binary)
    data = (args.data or (resources / "share/vice" if resources else ROOT / "vice/data")).resolve()
    if args.visual:
        visual(binary, data, output, args.program.resolve() if args.program else None, args.step, args.dry_run)
    else:
        automatic(binary, data, output)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError, subprocess.SubprocessError) as error:
        sys.exit(f"FAIL: {error}")
