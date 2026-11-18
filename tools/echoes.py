# SPDX-License-Identifier: MIT
"""Prepare the verified original Echoes disc and build mixed-native discovery."""

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
from uuid import uuid4


ROOT = Path(__file__).resolve().parents[1]
PROFILE = json.loads((ROOT / "title.json").read_text(encoding="utf-8"))
DISCOVERY_IPL_SHA256 = "d32721f136943f8d8a5e6e38de6e9cc216492d4e21dee111176b8f13c9d85866"
sys.path.insert(0, str(ROOT / "gcnllr/tools"))


def retail_rels(image, header: bytes) -> dict[str, bytes]:
    from rel_format import executable_sections

    fst_start, fst_size = struct.unpack_from(">II", header, 0x424)
    if not (0 < fst_size <= 1 << 20 and 0x440 <= fst_start <= PROFILE["disc_size"] - fst_size):
        raise ValueError("Invalid GameCube file table")
    image.seek(fst_start)
    table = image.read(fst_size)
    if len(table) != fst_size or len(table) < 12:
        raise ValueError("Incomplete GameCube file table")
    count = struct.unpack_from(">I", table, 8)[0]
    if not 1 <= count <= len(table) // 12:
        raise ValueError("Invalid GameCube file count")
    names = table[12 * count:]
    modules = {}
    ids = set()
    for index in range(1, count):
        flags, offset, size = struct.unpack_from(">III", table, 12 * index)
        name_start = flags & 0xffffff
        name_end = names.find(b"\0", name_start)
        if name_end < 0:
            raise ValueError("Invalid GameCube filename")
        name = names[name_start:name_end].decode("ascii")
        if flags >> 24 or not name.endswith(".rel"):
            continue
        if (not re.fullmatch(r"[A-Za-z0-9_]+\.rel", name) or name in modules or
                not 0 < size <= 1 << 20 or not 0x440 <= offset <= PROFILE["disc_size"] - size):
            raise ValueError(f"Invalid REL file table entry: {name}")
        image.seek(offset)
        payload = image.read(size)
        if len(payload) != size:
            raise ValueError(f"Incomplete retail REL: {name}")
        module_id, sections = executable_sections(payload)
        if not sections or module_id in ids:
            raise ValueError(f"Invalid executable REL catalog entry: {name}")
        ids.add(module_id)
        modules[name] = payload
    if ids != set(range(1, PROFILE["rel_count"] + 1)):
        raise ValueError("Expected the complete G2ME01 REL module inventory")
    return modules


def prepare(disc: Path, work: Path, *, include_rels: bool = False) -> Path:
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
        modules = retail_rels(image, header) if include_rels else {}
    work.mkdir(parents=True, exist_ok=True)
    inputs = {work / "main.dol": payload, work / "apploader.img": apploader}
    rel_root = work / "retail-rels"
    if include_rels:
        rel_root.mkdir(exist_ok=True)
        inputs.update({rel_root / name: data for name, data in modules.items()})
    for path, content in inputs.items():
        if path.exists() and path.read_bytes() != content:
            raise FileExistsError(f"Choose a fresh work root. Existing input differs: {path}")
    for path, content in inputs.items():
        if not path.exists():
            with path.open("xb") as output:
                output.write(content)
    if include_rels:
        from common import write_json
        write_json(rel_root / "identity.json", {
            "disc_sha256": PROFILE["disc_sha256"],
            "modules": {name: hashlib.sha256(data).hexdigest() for name, data in modules.items()},
        })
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


def build(work: Path, bios: Path, library: Path, jobs: int, discovery: bool, *,
          strict: bool = False, dsp_captures: Path | None = None,
          title_vectors: Path | None = None, controller_profiles: bool = False,
          stopwatch_wait: bool = False, direct_title: bool = False) -> None:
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
    dsp_catalog = None
    if dsp_captures:
        from prepare_dsp import prepare as prepare_dsp
        dsp_catalog = prepare_dsp(work, bios, jobs=jobs, captures=dsp_captures)
    hook = ROOT / "runtime/stopwatch_wait.inc" if stopwatch_wait else None
    machine = ReferenceBuild(work, jobs, vulkan=False, coverage=not strict, native_gx=library,
                             dsp="aot" if dsp_catalog else "lle", dsp_aot_dir=dsp_catalog,
                             title_hook=hook, direct_title=direct_title)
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
        callbacks = tuple((int(callback["address"], 0), int(callback["file_offset"], 0),
                           int(callback["size"], 0)) for callback in PROFILE["apploader_callbacks"])
        prepare_apploader(work, compiler, app, jobs,
                          text_size=int(PROFILE["apploader_text_size"], 0), callbacks=callbacks)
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
        rel_root = work / "retail-rels"
        if (rel_root / "identity.json").is_file():
            from prepare_rels import prepare_modules
            rels = json.loads((rel_root / "identity.json").read_text())
            if (rels["disc_sha256"] != PROFILE["disc_sha256"] or
                    len(rels["modules"]) != PROFILE["rel_count"]):
                raise ValueError("Invalid Echoes REL input receipt")
            modules = {}
            for name, checksum in rels["modules"].items():
                if not re.fullmatch(r"[A-Za-z0-9_]+\.rel", name):
                    raise ValueError("Invalid Echoes REL input name")
                data = (rel_root / name).read_bytes()
                if hashlib.sha256(data).hexdigest() != checksum:
                    raise ValueError(f"Prepared REL changed: {name}")
                modules[name] = data
            prepare_modules(work, compiler, modules, jobs)
        if title_vectors:
            from prepare_vectors import prepare as prepare_vectors
            lowmem = Path(stamp["generated"]).parents[1] / "lowmem.bin"
            prepare_vectors(work, compiler, lowmem, jobs, title_vectors)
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
        "execution": "strict-native" if strict else "native-first-fallback",
        "dsp_execution": "aot" if dsp_catalog else "lle",
        "controller_profiles": controller_profiles,
        "stopwatch_wait": stopwatch_wait,
        "direct_title_dispatch": direct_title,
    })


def run(work: Path, bios: Path, disc: Path, session: str, port: int, blocks: int, *,
        profile: Path | None = None, background: bool = True, diagnostics: bool = True,
        muted_audio: bool = False) -> int:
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
    out = (profile or work) / "sessions" / session
    out.mkdir(parents=True, exist_ok=False)
    storage = profile or out
    (out / "display-cache").mkdir()
    env = environment(out, playback=not background or muted_audio)
    env.update(GCN_BOOT_BS1="1",
               GCN_BS1_REFERENCE=str(Path(stamp["generated"]).parents[1] / "descr.bin"),
               GCN_DSP_ROM=str(bios / "dsp_rom.bin"), GCN_DSP_COEF=str(bios / "dsp_coef.bin"),
               GCN_SRAM_FILE=str(storage / "SRAM.raw"), GCN_MEMCARD_A=str(storage / "MemoryCardA.raw"),
               GCN_DISC=str(disc), GCN_DEBUG_PORT=str(port), GCN_DEBUG_HISTORY="0",
               GCN_PRESENT_STATS="1",
               GCN_AUDIO_MUTE="1" if background else "0",
               GCNLLR_BACKGROUND="1" if background else "0",
               GCN_WINDOW="1", GCN_WINDOW_TITLE=PROFILE["name"],
               SDL_WINDOW_ACTIVATE_WHEN_SHOWN="0" if background else "1",
               GCNLLR_DISPLAY_DATA=str(storage), GCNLLR_DISPLAY_CACHE=str(out / "display-cache"))
    if background:
        env["GCN_RTC_FIXED"] = "803433600"
    else:
        env.pop("GCN_RTC_FIXED", None)
        if profile and receipt.get("controller_profiles"):
            controller_file = storage / "controllers.cfg"
            if controller_file.is_file():
                env["GCNLLR_CONTROLLER_PROFILE"] = str(controller_file)
    journal = out / "native-misses.jsonl"
    if diagnostics:
        (out / "pages").mkdir()
        env.update(GCN_INTERP_JOURNAL=str(journal), GCN_INTERP_BLOB_DIR=str(out / "pages"))
    else:
        for key in ("GCN_INTERP_JOURNAL", "GCN_INTERP_BLOB_DIR", "GCN_INTERP_LOG_NATIVE_MISSES"):
            env.pop(key, None)
    env["PATH"] = str(Path(library).parent) + os.pathsep + env["PATH"]
    command = [str(runner), str(bios / "ipl.bin"), str(blocks)]
    write_json(out / "session.json", {"build": receipt, "command": command, "disc": str(disc),
                                     "debug_port": port, "accepted": False})
    if sys.stdout is not None:
        print(f"Session log: {out / 'run.log'}", flush=True)
    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0) if profile else 0
    with (out / "run.log").open("xb") as log:
        code = subprocess.run(command, cwd=out, env=env, stdout=log,
                              stderr=subprocess.STDOUT, creationflags=flags).returncode
    if profile is not None and diagnostics and journal.is_file():
        from cpu_coverage import summarize_journal
        write_json(out / "native-misses-summary.json", summarize_journal(journal))
    return code


@contextmanager
def lock_profile(profile: Path):
    # Keep the lock until the runtime has flushed its shared SRAM and card.
    with (profile / "game.lock").open("a+b") as lock:
        if os.name == "nt":
            import msvcrt
            lock.seek(0)
            try:
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            except OSError as error:
                raise RuntimeError("This Echoes profile is already in use.") from error
        else:
            import fcntl
            try:
                fcntl.flock(lock.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError as error:
                raise RuntimeError("This Echoes profile is already in use.") from error
        yield


def play_recompcore(work: Path, receipt: dict, bios: Path, disc: Path, profile: Path,
                    session: str, port: int, *, background: bool, diagnostics: bool,
                    fit_to_screen: bool) -> int:
    from common import environment, write_json
    from native_title import closure

    inputs = closure(Path(receipt["native_host"]), Path(receipt["native_module"]), bios, disc)
    if inputs["disc"]["sha256"] != PROFILE["disc_sha256"]:
        raise ValueError("Disc differs from the verified original")
    stamp = json.loads((work / "reference/ipl.json").read_text(encoding="utf-8"))
    for name, identity in inputs["bios"].items():
        if identity["sha256"] != stamp["identity"]["firmware"][name]:
            raise ValueError(f"Firmware differs from the compiled input: {name}")

    out = profile / "sessions" / session
    out.mkdir(parents=True, exist_ok=False)
    display = out / "display-cache"
    display.mkdir()
    card = profile / "MemoryCardA.raw"
    if not card.exists():
        with card.open("xb") as new_card:
            new_card.write(b"\xff" * 0x1000000)
    command = [inputs["executable"]["path"], str(bios / "ipl.bin"), "--play",
               "--module", inputs["module"]["path"], "--disc", str(disc),
               "--graphics", str(profile), str(display), "--card-a", str(card),
               "--sram", str(profile / "SRAM.raw")]
    if port:
        command.extend(("--debug-port", str(port)))
    if background:
        command.extend(("--hidden", "--mute"))
    env = environment(out, playback=not background)
    env.update(GCN_WINDOW_TITLE=PROFILE["name"], GCNLLR_NATIVE_CAPTURE="1" if diagnostics else "0",
               SDL_WINDOW_ACTIVATE_WHEN_SHOWN="0" if background else "1")
    env.pop("GCNLLR_CONTROLLER_PROFILE", None)
    env.pop("GCNLLR_FRAME_TIMES", None)
    env.pop("GCNLLR_DISPLAY_PIXEL_ASPECT", None)
    if fit_to_screen:
        env["GCNLLR_DISPLAY_PIXEL_ASPECT"] = PROFILE["display_pixel_aspect_address"]
    controllers = profile / "controllers.cfg"
    if controllers.is_file() and receipt.get("controller_profiles"):
        env["GCNLLR_CONTROLLER_PROFILE"] = str(controllers)
    if diagnostics:
        env["GCNLLR_FRAME_TIMES"] = str(out / "frame-times.csv")
    write_json(out / "session.json", {"build": inputs, "command": command,
                                     "debug_port": port, "fit_to_screen": fit_to_screen, "accepted": False})
    with (out / "run.log").open("xb") as log:
        flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        return subprocess.run(command, cwd=out, env=env, stdout=log,
                              stderr=subprocess.STDOUT, creationflags=flags).returncode


def play(work: Path, bios: Path, disc: Path, profile: Path, port: int, *,
         background: bool, diagnostics: bool, fit_to_screen: bool) -> int:
    profile.mkdir(parents=True, exist_ok=True)
    session = f"play-{uuid4().hex}"
    try:
        with lock_profile(profile):
            receipt = json.loads((work / "echoes-build.json").read_text(encoding="utf-8"))
            if receipt.get("runtime") == "recompcore":
                code = play_recompcore(work, receipt, bios, disc, profile, session, port,
                                       background=background, diagnostics=diagnostics,
                                       fit_to_screen=fit_to_screen)
            else:
                code = run(work, bios, disc, session, port, 0, profile=profile,
                           background=background, diagnostics=diagnostics)
            if code:
                raise RuntimeError(f"Runtime exited with code {code}. See sessions/{session}/run.log.")
        return 0
    except (OSError, ValueError, RuntimeError, KeyError) as error:
        (profile / "play-error.log").write_text(f"{error}\n", encoding="utf-8")
        return 1


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="command", required=True)
    prep = subparsers.add_parser("prepare")
    prep.add_argument("--disc", type=Path, required=True)
    prep.add_argument("--work-root", type=Path, required=True)
    prep.add_argument("--rels", action="store_true", help="Extract verified relocatable modules.")
    producer = subparsers.add_parser("build")
    producer.add_argument("--work-root", type=Path, required=True)
    producer.add_argument("--bios", type=Path, required=True)
    producer.add_argument("--gx-library", type=Path, required=True)
    producer.add_argument("--jobs", type=int, default=2)
    producer.add_argument("--discovery", action="store_true",
                          help="Compile the verified IPL boot pages and interpret the game during bring-up.")
    producer.add_argument("--strict", action="store_true", help="Build a native-only CPU runner.")
    producer.add_argument("--dsp-captures", type=Path, help="Compile captured retail DSP uploads.")
    producer.add_argument("--title-vectors", type=Path, help="Compile the live title's exception vectors.")
    producer.add_argument("--controller-profiles", action="store_true",
                          help="Enable controller settings with a matching four-port native GX library.")
    producer.add_argument("--stopwatch-wait", action="store_true",
                          help="Build the candidate Echoes native stopwatch wait.")
    producer.add_argument("--direct-title", action="store_true",
                          help="Build the candidate verified direct DOL dispatch.")
    runner = subparsers.add_parser("run")
    runner.add_argument("--work-root", type=Path, required=True)
    runner.add_argument("--bios", type=Path, required=True)
    runner.add_argument("--disc", type=Path, required=True)
    runner.add_argument("--session", required=True)
    runner.add_argument("--port", type=int, default=38977)
    runner.add_argument("--blocks", type=int, default=0, help="Guest block budget. Zero runs until quit.")
    runner.add_argument("--muted-audio", action="store_true",
                        help="Exercise host audio with silent output in the hidden QA window.")
    player = subparsers.add_parser("play", help="Launch with persistent player data.")
    player.add_argument("--work-root", type=Path, required=True)
    player.add_argument("--bios", type=Path, required=True)
    player.add_argument("--disc", type=Path, required=True)
    player.add_argument("--profile", type=Path, required=True)
    player.add_argument("--port", type=int, default=0, help="Optional loopback debug port.")
    player.add_argument("--background", action="store_true", help="Hide and mute unattended QA.")
    player.add_argument("--no-diagnostics", action="store_true")
    player.add_argument("--no-fit-to-screen", action="store_true")
    args = parser.parse_args()
    work = args.work_root.resolve()
    if args.command == "prepare":
        print(prepare(args.disc.resolve(), work, include_rels=args.rels))
    elif args.command == "build":
        if args.jobs < 1:
            parser.error("--jobs must be positive")
        if args.discovery and (args.strict or args.title_vectors or args.stopwatch_wait or args.direct_title):
            parser.error("Strict CPU, title vectors and title execution candidates require a full title build")
        build(work, args.bios.resolve(), args.gx_library.resolve(), args.jobs,
              args.discovery, strict=args.strict, dsp_captures=args.dsp_captures,
              title_vectors=args.title_vectors, controller_profiles=args.controller_profiles,
              stopwatch_wait=args.stopwatch_wait, direct_title=args.direct_title)
    elif args.command == "run":
        if not 1024 <= args.port <= 65535 or not 0 <= args.blocks <= 0xffffffff:
            parser.error("Invalid debug port or guest block budget")
        raise SystemExit(run(work, args.bios.resolve(), args.disc.resolve(), args.session,
                             args.port, args.blocks, muted_audio=args.muted_audio))
    else:
        if args.port and not 1024 <= args.port <= 65535:
            parser.error("Invalid debug port")
        raise SystemExit(play(work, args.bios.resolve(), args.disc.resolve(), args.profile.resolve(),
                              args.port, background=args.background,
                              diagnostics=not args.no_diagnostics,
                              fit_to_screen=not args.no_fit_to_screen))


if __name__ == "__main__":
    main()
