# SPDX-License-Identifier: MIT
"""Build a metadata-only multiplayer effect catalog from the retail Echoes disc."""

import argparse
from collections import Counter, defaultdict, deque
from dataclasses import asdict, dataclass
import hashlib
from importlib.metadata import version
import json
from pathlib import Path
import re

from echoes import PROFILE


ARENA_PACK = "metroid6.pak"
ROOT_PACKS = frozenset({
    ARENA_PACK, "samgunfxmulti.pak", "samgunfxlow.pak", "samgunfx.pak",
    "samusgunlow.pak", "samusgun.pak", "testanim.pak", "gguisys.pak",
    "noaram.pak", "miscdata.pak", "audiogrp.pak",
})
EFFECT_TYPES = frozenset({"PART", "WPSC", "CRSC", "DPSC", "ELSC", "SWHC", "SPSC", "SRSC"})
DEPENDENCY_TYPES = EFFECT_TYPES | {"CMDL", "ANCS", "DGRP", "FRME"}
EFFECT_NAMES = re.compile(r"visor|death.?ball|invisib|cloak|morph.?ball|power.?up|pickup|scoreboard|_mp_", re.I)


@dataclass(frozen=True)
class Location:
    pack: str
    offset: int
    size: int
    compressed: bool


def hex_id(asset_id: int) -> str:
    return f"{asset_id:08X}"


def location_of(properties) -> list[float]:
    position = properties.editor_properties.transform.position
    return [position.x, position.y, position.z]


class DiscAssets:
    def __init__(self, disc):
        from retro_data_structures.formats.pak_gc import PAKNoData
        from retro_data_structures.game_check import Game

        self.disc = disc
        self.target_game = Game.ECHOES
        self.types = {}
        self.names = defaultdict(set)
        self.locations = defaultdict(list)
        self.pack_counts = {}
        for pack in sorted(disc.files()):
            if Path(pack).suffix.lower() != ".pak":
                continue
            with disc.open_binary(pack) as source:
                header = PAKNoData.parse_stream(source)
                end = source.tell()
                source.seek(0, 2)
                size = source.tell()
            counts = Counter()
            for entry in header.resources:
                if not end <= entry.offset <= size - entry.size:
                    raise ValueError(f"Resource {hex_id(entry.asset_id)} extends outside {pack}")
                if self.types.setdefault(entry.asset_id, entry.asset_type) != entry.asset_type:
                    raise ValueError(f"Inconsistent types for {hex_id(entry.asset_id)}")
                self.locations[entry.asset_id].append(Location(pack, entry.offset, entry.size, bool(entry.compressed)))
                counts[entry.asset_type] += 1
            for entry in header.named_resources:
                self.names[entry.asset_id].add(entry.name)
            self.pack_counts[pack] = dict(sorted(counts.items()))

    def parse(self, asset_id: int):
        from retro_data_structures.formats import resource_type_for
        from retro_data_structures.formats.pak_common import CompressedGcPakResource

        locations = self.locations[asset_id]
        entry = next((location for location in locations if Path(location.pack).name.lower() in ROOT_PACKS), locations[0])
        with self.disc.open_binary(entry.pack) as source:
            source.seek(entry.offset)
            data = source.read(entry.size)
        if len(data) != entry.size:
            raise ValueError(f"Incomplete resource {hex_id(asset_id)} in {entry.pack}")
        if entry.compressed:
            data = CompressedGcPakResource.parse(data, target_game=self.target_game)
        return resource_type_for(self.types[asset_id]).parse(data, self.target_game, self)

    def get_dependencies_for_asset(self, asset_id, *, must_exist=True):
        # Parsers ask for recursive dependencies through an asset manager. Give
        # them one edge at a time so the catalog retains the original graph.
        from retro_data_structures.base_resource import Dependency

        if self.valid_id(asset_id):
            yield Dependency(self.types.get(asset_id, "unknown"), asset_id)

    def valid_id(self, asset_id) -> bool:
        return isinstance(asset_id, int) and self.target_game.is_valid_asset_id(asset_id)

    def in_pack(self, asset_id: int, packs: frozenset[str]) -> bool:
        return any(Path(entry.pack).name.lower() in packs for entry in self.locations[asset_id])


def randomizer_routes(instances: list, roots: set[int], assets: DiscAssets) -> list[dict]:
    by_id = {instance.id: instance for instance in instances}

    def targets(instance, kind):
        for connection in instance.connections:
            target = by_id.get(connection.target)
            if target is not None and target.type_name == kind:
                yield target

    routes = []
    for trigger in instances:
        if trigger.type_name != "TRGR" or trigger.name.casefold() != "_randomize_pickup":
            continue
        for selector in targets(trigger, "RRLY"):
            branches = []
            for relay in targets(selector, "SRLY"):
                grants = []
                for function in targets(relay, "SPFN"):
                    prop = function.get_properties()
                    if prop.function.name == "SetInventoryAmountAndCapacity":
                        grants.append({"id": hex_id(function.id), "item": prop.inventory_item_parm.name,
                                       "item_id": prop.inventory_item_parm.value})
                memos = [memo.get_properties().string for memo in targets(relay, "MEMO")]
                memos = [asset_id for asset_id in memos if assets.valid_id(asset_id)]
                roots.update(memos)
                sounds = [sound.get_properties().sound for generator in targets(relay, "GENR")
                          for sound in targets(generator, "SOND")]
                branches.append({"id": hex_id(relay.id), "name": relay.name, "grants": grants,
                                 "memo_assets": [hex_id(asset_id) for asset_id in memos], "sound_events": sounds})
            routes.append({"trigger_id": hex_id(trigger.id), "position": location_of(trigger.get_properties()),
                           "selector_id": hex_id(selector.id), "branches": branches})
    return routes


def describe_arenas(assets: DiscAssets) -> tuple[list[dict], set[int]]:
    result = []
    roots = set()
    for asset_id, kind in sorted(assets.types.items()):
        if kind != "MLVL" or not assets.in_pack(asset_id, frozenset({ARENA_PACK})):
            continue
        world = assets.parse(asset_id).raw
        rooms = []
        for area in world.areas:
            room_id = area.area_mrea_id
            room = assets.parse(room_id)
            pickups = []
            spawns = []
            instances = [instance for layer in (*room.script_layers, room.generated_objects_layer)
                         for instance in layer.instances]
            for instance in instances:
                if instance.type_name not in {"PCKP", "PKGN", "SPWN"}:
                    continue
                prop = instance.get_properties()
                binding = {"id": hex_id(instance.id), "name": instance.name, "position": location_of(prop)}
                if instance.type_name == "SPWN":
                    spawns.append(binding)
                    continue
                item = getattr(prop, "item_to_give", None)
                refs = {field: value for field in ("model", "pickup_effect", "rules")
                        if assets.valid_id(value := getattr(prop, field, None))}
                roots.update(refs.values())
                pickups.append({**binding, "item": item.name if item is not None else None,
                                "assets": {field: hex_id(value) for field, value in refs.items()}})
            rooms.append({"id": hex_id(room_id), "pickups": pickups, "spawn_points": spawns,
                          "randomizers": randomizer_routes(instances, roots, assets)})
        result.append({"id": hex_id(asset_id), "names": sorted(assets.names[asset_id]), "rooms": rooms})
    return result, roots


def render_properties(resource, kind: str) -> dict:
    if kind in EFFECT_TYPES:
        # Constant switches in effect scripts are useful prewarm inputs.
        # Preserve authored switches without guessing at omitted defaults.
        switches = {element.type: element.body.value for element in resource.raw.elements
                    if getattr(element.body, "magic", None) == "CNST"
                    and isinstance(getattr(element.body, "value", None), bool)}
        return {"constant_switches": switches} if switches else {}
    if kind == "CMDL":
        samples = {(material.flags, material.vertex_attribute_flags, material.blend_source_factor,
                    material.blend_destination_factor, len(material.tev_stages))
                   for group in resource.raw.material_sets for material in group.materials}
        fields = ("material_flags", "vertex_attribute_flags", "blend_source", "blend_destination", "tev_stages")
        return {"material_variants": [dict(zip(fields, values, strict=True)) for values in sorted(samples)]}
    return {}


def scan(assets: DiscAssets) -> dict:
    from contextlib import redirect_stdout
    from io import StringIO
    from construct import ConstructError
    from retro_data_structures.formats.ancs import legacy_dependencies as animation_dependencies

    arenas, arena_roots = describe_arenas(assets)
    roots = sorted(asset_id for asset_id, kind in assets.types.items()
                   if asset_id in arena_roots
                   or (kind in DEPENDENCY_TYPES and assets.in_pack(asset_id, ROOT_PACKS))
                   or any(EFFECT_NAMES.search(name) for name in assets.names.get(asset_id, ())))
    pending = deque(roots)
    seen = set()
    records = {}
    errors = {}
    missing = set()
    while pending:
        asset_id = pending.popleft()
        if asset_id in seen:
            continue
        seen.add(asset_id)
        kind = assets.types.get(asset_id)
        if kind is None:
            missing.add(hex_id(asset_id))
            continue
        asset_key = hex_id(asset_id)
        dependencies = set()
        display = {}
        if kind in DEPENDENCY_TYPES:
            try:
                # An unsupported particle opcode can print a parser probe.
                # Keep the report to the concise error and the affected asset.
                with redirect_stdout(StringIO()):
                    resource = assets.parse(asset_id)
                    if kind == "ANCS":
                        ids = (ref for _, ref in animation_dependencies(resource.raw, assets.target_game))
                    else:
                        edges = resource.direct_dependencies if kind == "DGRP" else resource.dependencies_for()
                        ids = (edge.id for edge in edges)
                    dependencies.update(ref for ref in ids if assets.valid_id(ref))
                    display = render_properties(resource, kind)
            except (ConstructError, NotImplementedError) as error:
                errors[asset_key] = f"{type(error).__name__}: {error}"
        pending.extend(sorted(dependencies))
        records[asset_key] = {
            "type": kind,
            "names": sorted(assets.names.get(asset_id, ())),
            "locations": [asdict(entry) for entry in assets.locations[asset_id]],
            "dependencies": [hex_id(dependency) for dependency in sorted(dependencies)],
            **display,
        }
    return {
        "archive_counts": assets.pack_counts,
        "root_types": dict(sorted(Counter(assets.types[asset_id] for asset_id in roots).items())),
        "root_ids": [hex_id(asset_id) for asset_id in roots],
        "resources": records,
        "missing_dependencies": sorted(missing),
        "parse_errors": errors,
        "arenas": arenas,
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disc", type=Path, required=True, help="Original G2ME01 revision 0 ISO")
    parser.add_argument("--output", type=Path, required=True, help="Metadata JSON path in the work directory")
    args = parser.parse_args()
    try:
        from retro_data_structures.disc.game_disc import GameDisc
    except ModuleNotFoundError as error:
        parser.error(f"Install the scan dependency with 'python -m pip install retro-data-structures==0.44.0' ({error})")
    with args.disc.open("rb") as source:
        disc_sha256 = hashlib.file_digest(source, "sha256").hexdigest()
    if disc_sha256 != PROFILE["disc_sha256"]:
        parser.error("Expected an unmodified G2ME01 revision 0 disc")
    assets = DiscAssets(GameDisc.parse(args.disc))
    print(f"Indexed {len(assets.pack_counts)} archives and {len(assets.types)} unique assets", flush=True)
    result = scan(assets)
    result.update(disc_sha256=disc_sha256, parser_version=version("retro-data-structures"))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("x", encoding="utf-8") as output:
        json.dump(result, output, indent=2)
        output.write("\n")
    print(f"Wrote {len(result['resources'])} resource records and {len(result['arenas'])} arena records to {args.output}")
    print(f"Dependency gaps: {len(result['parse_errors'])} parser failures and {len(result['missing_dependencies'])} absent IDs")


if __name__ == "__main__":
    main()
