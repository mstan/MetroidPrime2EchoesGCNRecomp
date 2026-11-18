# SPDX-License-Identifier: MIT
"""Prepare the verified original Echoes disc and build mixed-native discovery."""

import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys


ROOT = Path(__file__).resolve().parents[1]
PROFILE = json.loads((ROOT / "title.json").read_text(encoding="utf-8"))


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
    sys.path.insert(0, str(ROOT / "gcnllr/tools"))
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
        "generated": str(generated),
        "boot_route": "real-ipl-di-apploader-title",
        "execution": "native-first-fallback",
    })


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
    args = parser.parse_args()
    work = args.work_root.resolve()
    if args.command == "prepare":
        print(prepare(args.disc.resolve(), work))
    else:
        if args.jobs < 1:
            parser.error("--jobs must be positive")
        build(work, args.bios.resolve(), args.gx_library and args.gx_library.resolve(), args.jobs)


if __name__ == "__main__":
    main()
