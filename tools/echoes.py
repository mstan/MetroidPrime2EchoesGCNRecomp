# SPDX-License-Identifier: MIT
"""Prepare the verified original Echoes disc and build mixed-native discovery."""

import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]
PROFILE = json.loads((ROOT / "title.json").read_text(encoding="utf-8"))
sys.path.insert(0, str(ROOT / "gcnllr/tools"))


def prepare(disc: Path, work: Path) -> Path:
    with disc.open("rb") as image:
        header = image.read(0x440)
        if (len(header) != 0x440 or header[:6].decode("ascii", errors="replace") != PROFILE["disc_id"]
                or tuple(header[6:8]) != (PROFILE["disc_number"], PROFILE["revision"])
                or header[0x1c:0x20] != bytes.fromhex("c2339f3d")
                or disc.stat().st_size != PROFILE["disc_size"]):
            raise ValueError("Expected the original G2ME01 revision 0 disc")
        offset = struct.unpack_from(">I", header, 0x420)[0]
        if not 0x440 <= offset <= PROFILE["disc_size"] - 0x100:
            raise ValueError("DOL header lies outside the disc")
        image.seek(offset)
        dol_header = image.read(0x100)
        offsets = struct.unpack_from(">18I", dol_header)
        lengths = struct.unpack_from(">18I", dol_header, 0x90)
        sections = [(start, size) for start, size in zip(offsets, lengths) if size]
        if not sections or any(start < 0x100 for start, _ in sections):
            raise ValueError("Invalid DOL section offsets")
        length = max(start + size for start, size in sections)
        if length > 16 * 1024 * 1024 or offset + length > PROFILE["disc_size"]:
            raise ValueError("DOL extends outside the accepted bounds")
        image.seek(offset)
        payload = image.read(length)
        if hashlib.sha256(payload).hexdigest() != PROFILE["dol_sha256"]:
            raise ValueError("DOL differs from the verified revision")
        image.seek(0)
        if hashlib.file_digest(image, "sha256").hexdigest() != PROFILE["disc_sha256"]:
            raise ValueError("Disc differs from the verified original")
    work.mkdir(parents=True, exist_ok=True)
    dol = work / "main.dol"
    if dol.exists() and dol.read_bytes() != payload:
        raise FileExistsError(f"Choose a fresh work root. Existing DOL differs: {dol}")
    if not dol.exists():
        with dol.open("xb") as output:
            output.write(payload)
    return dol


def build(work: Path, bios: Path, library: Path | None, jobs: int) -> None:
    from common import digest, write_json
    from reference_build import ReferenceBuild

    dol = work / "main.dol"
    if digest(dol) != PROFILE["dol_sha256"]:
        raise ValueError("Prepare the verified original DOL first")
    if library is not None and not library.is_file():
        raise FileNotFoundError(library)
    machine = ReferenceBuild(work, jobs, vulkan=False, coverage=True, native_gx=library)
    machine.configure()
    machine.compile()
    machine.firmware(bios, link=False)
    stamp = json.loads((machine.base / "ipl.json").read_text())
    compiler = machine.build / "reference/compiler" / ("dolrecomp" + machine.suffix)
    output = work / "native-dol"
    machine.command("generate-echoes", [compiler, "--gamecube", dol, output,
                                     "--chunk-instructions", "1024", "-j", jobs])
    generated = output / "generated"
    if not (generated / "generated.h").is_file():
        raise RuntimeError("The compiler produced no Echoes DOL module")
    machine.configure(Path(stamp["generated"]), generated, dol)
    machine.compile("gcn_boot")
    write_json(work / "echoes-build.json", {
        "disc_sha256": PROFILE["disc_sha256"],
        "dol_sha256": PROFILE["dol_sha256"],
        "compiler_sha256": digest(compiler),
        "runner": str(machine.runner),
        "runner_sha256": digest(machine.runner),
        "gx_library": str(library) if library else None,
        "gx_library_sha256": digest(library) if library else None,
        "generated": str(generated),
        "boot_route": "real-ipl-di-apploader-title",
        "execution": "native-first-fallback",
    })


def run(work: Path, bios: Path, disc: Path, session: str, port: int, blocks: int) -> int:
    from common import digest, environment, write_json

    if Path(session).name != session or session in ("", ".", ".."):
        raise ValueError("Session must be a single new directory name")
    receipt = json.loads((work / "echoes-build.json").read_text(encoding="utf-8"))
    if digest(disc) != PROFILE["disc_sha256"]:
        raise ValueError("Disc differs from the verified original")
    runner = Path(receipt["runner"])
    if digest(runner) != receipt["runner_sha256"]:
        raise ValueError("Runner changed after build")
    library = receipt["gx_library"]
    if library and digest(Path(library)) != receipt["gx_library_sha256"]:
        raise ValueError("GX service changed after build")
    stamp = json.loads((work / "reference/ipl.json").read_text(encoding="utf-8"))
    for name, expected in stamp["identity"]["firmware"].items():
        if digest(bios / name) != expected:
            raise ValueError(f"Firmware differs from the compiled input: {name}")
    out = work / "sessions" / session
    (out / "pages").mkdir(parents=True, exist_ok=False)
    (out / "display-cache").mkdir()
    env = environment(out)
    env.update(GCN_BOOT_BS1="1",
               GCN_BS1_REFERENCE=str(Path(stamp["generated"]).parents[1] / "descr.bin"),
               GCN_DSP_ROM=str(bios / "dsp_rom.bin"), GCN_DSP_COEF=str(bios / "dsp_coef.bin"),
               GCN_SRAM_FILE=str(out / "SRAM.raw"), GCN_MEMCARD_A=str(out / "MemoryCardA.raw"),
               GCN_DISC=str(disc), GCN_DEBUG_PORT=str(port), GCN_DEBUG_HISTORY="0",
               GCN_AUDIO="0", GCN_AUDIO_MUTE="1", GCN_RTC_FIXED="803433600",
               GCN_WINDOW="1" if library else "0", GCNLLR_BACKGROUND="1",
               SDL_WINDOW_ACTIVATE_WHEN_SHOWN="0", GCN_GX_BACKEND="software",
               GCNLLR_DISPLAY_DATA=str(out), GCNLLR_DISPLAY_CACHE=str(out / "display-cache"),
               GCN_INTERP_JOURNAL=str(out / "native-misses.jsonl"),
               GCN_INTERP_BLOB_DIR=str(out / "pages"))
    if library:
        import os
        env["PATH"] = str(Path(library).parent) + os.pathsep + env["PATH"]
    command = [str(runner), str(bios / "ipl.bin"), str(blocks)]
    write_json(out / "session.json", {"build": receipt, "command": command, "disc": str(disc),
                                     "debug_port": port, "accepted": False})
    print(f"Session log: {out / 'run.log'}", flush=True)
    with (out / "run.log").open("xb") as log:
        return subprocess.run(command, cwd=out, env=env, stdout=log,
                              stderr=subprocess.STDOUT).returncode


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="command", required=True)
    prep = subparsers.add_parser("prepare")
    prep.add_argument("--disc", type=Path, required=True)
    prep.add_argument("--work-root", type=Path, required=True)
    producer = subparsers.add_parser("build")
    producer.add_argument("--work-root", type=Path, required=True)
    producer.add_argument("--bios", type=Path, required=True)
    producer.add_argument("--gx-library", type=Path)
    producer.add_argument("--jobs", type=int, default=2)
    runner = subparsers.add_parser("run")
    runner.add_argument("--work-root", type=Path, required=True)
    runner.add_argument("--bios", type=Path, required=True)
    runner.add_argument("--disc", type=Path, required=True)
    runner.add_argument("--session", required=True)
    runner.add_argument("--port", type=int, default=38977)
    runner.add_argument("--blocks", type=int, default=0, help="Guest block budget. Zero runs until quit.")
    args = parser.parse_args()
    work = args.work_root.resolve()
    if args.command == "prepare":
        print(prepare(args.disc.resolve(), work))
    elif args.command == "build":
        if args.jobs < 1:
            parser.error("--jobs must be positive")
        build(work, args.bios.resolve(), args.gx_library and args.gx_library.resolve(), args.jobs)
    else:
        if not 1024 <= args.port <= 65535 or not 0 <= args.blocks <= 0xffffffff:
            parser.error("Invalid debug port or guest block budget")
        raise SystemExit(run(work, args.bios.resolve(), args.disc.resolve(), args.session,
                             args.port, args.blocks))


if __name__ == "__main__":
    main()
