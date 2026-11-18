# SPDX-License-Identifier: MIT
"""Prepare the verified original Echoes disc and build mixed-native discovery."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]
PROFILE = json.loads((ROOT / "title.json").read_text(encoding="utf-8"))
DISCOVERY_IPL_SHA256 = "d32721f136943f8d8a5e6e38de6e9cc216492d4e21dee111176b8f13c9d85866"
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
        image.seek(0x2440)
        app_header = image.read(0x20)
        entry, code_size, trailer_size = struct.unpack_from(">3I", app_header, 0x10)
        if not (0 < code_size <= code_size + trailer_size <= 0x200000
                and 0x81200000 <= entry < 0x81200000 + code_size):
            raise ValueError("Invalid apploader layout")
        apploader = app_header + image.read(code_size + trailer_size)
        if hashlib.sha256(apploader).hexdigest() != PROFILE["apploader_sha256"]:
            raise ValueError("Apploader differs from the verified revision")
        image.seek(0)
        disc_hash = hashlib.sha256()
        for block in iter(lambda: image.read(1024 * 1024), b""):
            disc_hash.update(block)
        if disc_hash.hexdigest() != PROFILE["disc_sha256"]:
            raise ValueError("Disc differs from the verified original")
    work.mkdir(parents=True, exist_ok=True)
    inputs = {work / "main.dol": payload, work / "apploader.img": apploader}
    for path, content in inputs.items():
        if path.exists() and path.read_bytes() != content:
            raise FileExistsError(f"Choose a fresh work root. Existing input differs: {path}")
    for path, content in inputs.items():
        if not path.exists():
            with path.open("xb") as output:
                output.write(content)
    return work / "main.dol"


def discovery_firmware(machine, stamp: dict) -> Path:
    from common import write_json

    firmware = Path(stamp["generated"]).parents[1]
    output = firmware / "echoes-discovery"
    identity = {"firmware": stamp["identity"], "layout": 1}
    receipt = output / "identity.json"
    generated = output / "generated"
    if (receipt.is_file() and json.loads(receipt.read_text()) == identity
            and (generated / "generated.h").is_file()):
        return generated

    output.mkdir(parents=True, exist_ok=True)
    segments = [("0x80000000", firmware / "lowmem.bin")]
    with (firmware / "postdma.bin").open("rb") as capture:
        # The handoff page keeps executing while the IPL erases its RAM.
        # The delay page accounts for most interpreted IPL boot instructions.
        for address in (0x81300000, 0x81338000):
            capture.seek(address - 0x81200000)
            data = capture.read(4096)
            if len(data) != 4096:
                raise ValueError(f"Missing captured IPL page 0x{address:08X}")
            page = output / f"{address:08x}.bin"
            page.write_bytes(data)
            segments.append((hex(address), page))
    generated = machine.generate(firmware / "bs1.bin", output, "0xFFF00100", "0xFFF00100", segments)
    write_json(receipt, identity)
    return generated


def build(work: Path, bios: Path, library: Path, jobs: int, discovery: bool) -> None:
    from common import digest, write_json
    from prepare_apploader import prepare as prepare_apploader
    from reference_build import ReferenceBuild

    dol = work / "main.dol"
    app = work / "apploader.img"
    for path, expected in ((dol, PROFILE["dol_sha256"]), (app, PROFILE["apploader_sha256"])):
        if not path.is_file() or digest(path) != expected:
            raise ValueError(f"Prepare the verified original input first: {path}")
    if discovery and digest(bios / "ipl.bin") != DISCOVERY_IPL_SHA256:
        raise ValueError("The small discovery build requires the verified IPL revision")
    if not library.is_file():
        raise FileNotFoundError(library)
    machine = ReferenceBuild(work, jobs, vulkan=False, coverage=True, native_gx=library)
    display_cache = machine.base / "display-cache"
    display_cache.mkdir(parents=True, exist_ok=True)
    machine.env.update(GCNLLR_BACKGROUND="1", GCN_AUDIO_MUTE="1",
                       SDL_WINDOW_ACTIVATE_WHEN_SHOWN="0", GCNLLR_DISPLAY_DATA=str(machine.base),
                       GCNLLR_DISPLAY_CACHE=str(display_cache))
    machine.configure()
    machine.compile("dolrecomp")
    machine.compile("ipl_descramble")
    machine.firmware(bios, link=False)
    stamp = json.loads((machine.base / "ipl.json").read_text())
    compiler = machine.build / "reference/compiler" / ("dolrecomp" + machine.suffix)
    compiler_sha256 = digest(compiler)
    if discovery:
        generated = discovery_firmware(machine, stamp)
        machine.configure(generated, bootstrap=True)
    else:
        prepare_apploader(work, compiler, app, jobs)
        output = work / "native-dol"
        generated = output / "generated"
        generation_stamp = output / "identity.json"
        chunk_instructions = "1024"
        identity = {"dol": PROFILE["dol_sha256"], "compiler": compiler_sha256,
                    "chunk_instructions": chunk_instructions}
        previous = json.loads(generation_stamp.read_text()) if generation_stamp.is_file() else None
        if previous != identity or not (generated / "generated.h").is_file():
            machine.command("generate-echoes", [compiler, "--gamecube", dol, output,
                                               "--chunk-instructions", chunk_instructions, "-j", jobs])
            if not (generated / "generated.h").is_file():
                raise RuntimeError("The compiler produced no Echoes DOL module")
            write_json(generation_stamp, identity)
        machine.configure(Path(stamp["generated"]), generated, dol)
    machine.compile("gcn_boot")
    write_json(work / "echoes-build.json", {
        "disc_sha256": PROFILE["disc_sha256"],
        "dol_sha256": PROFILE["dol_sha256"],
        "apploader_sha256": PROFILE["apploader_sha256"],
        "compiler_sha256": compiler_sha256,
        "runner": str(machine.runner),
        "runner_sha256": digest(machine.runner),
        "gx_library": str(library),
        "gx_library_sha256": digest(library),
        "generated": str(generated),
        "native_title": not discovery,
        "boot_route": "real-ipl-di-apploader-title",
        "execution": "native-first-fallback",
    })


def run(work: Path, bios: Path, disc: Path, session: str, port: int, blocks: int) -> int:
    from common import digest, environment, write_json

    if Path(session).name != session or session in ("", ".", ".."):
        raise ValueError("Session must be a single new directory name")
    receipt = json.loads((work / "echoes-build.json").read_text(encoding="utf-8"))
    library = receipt.get("gx_library")
    if not library:
        raise ValueError("Build the Echoes runner with its native GX service first")
    runner = Path(receipt["runner"])
    if digest(runner) != receipt["runner_sha256"]:
        raise ValueError("Runner changed after build")
    if digest(Path(library)) != receipt["gx_library_sha256"]:
        raise ValueError("GX service changed after build")
    if digest(disc) != PROFILE["disc_sha256"]:
        raise ValueError("Disc differs from the verified original")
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
               GCN_PRESENT_STATS="1",
               GCN_AUDIO="0", GCN_AUDIO_MUTE="1", GCN_RTC_FIXED="803433600",
               GCN_WINDOW="1", GCNLLR_BACKGROUND="1", GCN_WINDOW_TITLE=PROFILE["name"],
               SDL_WINDOW_ACTIVATE_WHEN_SHOWN="0",
               GCNLLR_DISPLAY_DATA=str(out), GCNLLR_DISPLAY_CACHE=str(out / "display-cache"),
               GCN_INTERP_JOURNAL=str(out / "native-misses.jsonl"),
               GCN_INTERP_BLOB_DIR=str(out / "pages"))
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
    producer.add_argument("--gx-library", type=Path, required=True)
    producer.add_argument("--jobs", type=int, default=2)
    producer.add_argument("--discovery", action="store_true",
                          help="Compile the verified IPL boot pages and interpret the game during bring-up.")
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
        build(work, args.bios.resolve(), args.gx_library.resolve(), args.jobs,
              args.discovery)
    else:
        if not 1024 <= args.port <= 65535 or not 0 <= args.blocks <= 0xffffffff:
            parser.error("Invalid debug port or guest block budget")
        raise SystemExit(run(work, args.bios.resolve(), args.disc.resolve(), args.session,
                             args.port, args.blocks))


if __name__ == "__main__":
    main()
