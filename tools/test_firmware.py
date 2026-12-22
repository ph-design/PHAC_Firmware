"""Run the PH-AC firmware tests with a native C11 compiler."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent
ENCODER = ROOT / "modules/encoder"
REMAP = ROOT / "modules/remap"
CONTACT = ENCODER / "contact.c"
OUTPUT = ENCODER / "knob_output.c"
VERIFY = ENCODER / "knob_verify.c"
COMMON = (CONTACT, OUTPUT, VERIFY, ENCODER / "knob_store.c")
TESTS = {
    "board_io": (),
    "start_macro": (OUTPUT,),
    "remap": (REMAP / "config_store.c", REMAP / "remap.c"),
    "contact": (CONTACT,),
    "knob_output": (OUTPUT,),
    "knob_verify": (CONTACT, VERIFY),
    "knobs": (*COMMON, ENCODER / "knobs.c"),
    "knob_diagnostics": COMMON,  # Includes knobs.c for fault injection
}


def section(source, start, end=None):
    begin = source.index(start)
    return source[begin:source.index(end, begin) if end else None]


def prepare_headers(work):
    # Compile the production functions with simulated board I/O.
    app = (ROOT / "main.c").read_text(encoding="utf-8")
    usb = (ROOT / "modules/usb/usb_descriptors.c").read_text(encoding="utf-8")
    rgb = (ROOT / "modules/rgb/ws2812.c").read_text(encoding="utf-8")

    start = section(app, "static PhacKeyboardReport last_keyboard", "static bool release_keyboard")
    start += section(app, "static SystemMode current_mode =", "static AnimationState anim_state")
    start += section(app, "static void cancel_start_macro(void)\n{",
                     "static void handle_rawhid_response(void)\n{")
    (work / "start_impl.h").write_text(start, encoding="utf-8")

    board = section(usb, "uint8_t const desc_hid_keyboard[] =", "uint8_t const desc_hid_mouse[]")
    board += section(usb, "char const *string_desc_arr[]")
    board += section(rgb, "static PIO pio;", "void ws2812_init(void)")
    board += section(rgb, "void ws2812_service(void)")
    board += section(app, "typedef struct\n{\n\tuint t;", "// USB interface IDs")
    board += section(app, "static AnimationState anim_state", "void hid_task(void);")
    board += section(app, "void init_animation(void)\n{")
    (work / "board_impl.h").write_text(board, encoding="utf-8")


def run_test(cc, work, name, recordings):
    exe = work / (name + (".exe" if os.name == "nt" else ""))
    sources = [TOOLS / f"test_{name}.c", *TESTS[name]]
    includes = [ROOT, work]
    if name == "remap":
        includes.append(TOOLS / "test_remap_stubs")
    if Path(cc).stem.lower() in ("cl", "clang-cl"):
        cmd = [cc, "/nologo", "/utf-8", "/std:c11", "/W4", "/O2", "/D_CRT_SECURE_NO_WARNINGS",
               *(f"/I{path}" for path in includes), *sources, f"/Fe:{exe}"]
    else:
        cmd = [cc, "-std=c11", "-Wall", "-Wextra", "-O2",
               *(f"-I{path}" for path in includes), *sources, "-o", exe]
    print(f"\n--- {name} ---", flush=True)
    subprocess.run(cmd, check=True, cwd=work)
    args = recordings if name == "contact" else []
    subprocess.run([exe, *args], check=True, cwd=work)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--recordings", nargs=2, type=Path, default=[],
                        metavar=("UNIFORM_CSV", "VALIDATION_Y_CSV"),
                        help="also replay the two reference captures in test_contact")
    args = parser.parse_args()
    for path in args.recordings:
        if not path.is_file():
            parser.error(f"Recording not found: {path}")
    recordings = [path.resolve() for path in args.recordings]
    cc = os.environ.get("CC") or ("cl" if shutil.which("cl") else "cc")
    if not shutil.which(cc):
        parser.error("Set CC to a native C11 compiler or use an MSVC developer prompt.")
    failed = []
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        prepare_headers(work)
        for name in TESTS:
            try:
                run_test(cc, work, name, recordings)
            except subprocess.CalledProcessError as error:
                print(error, flush=True)
                failed.append(name)
    if failed:
        raise SystemExit("Failed: " + ", ".join(failed))
    print(f"Passed {len(TESTS)} firmware tests" + (" with recordings" if recordings else ""))


if __name__ == "__main__":
    main()
