# SPDX-License-Identifier: MIT
"""The full startup identity binds verified content and simulation choices."""
import copy
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location("echoes", Path(__file__).parents[1] / "tools/echoes.py")
echoes = importlib.util.module_from_spec(spec)
spec.loader.exec_module(echoes)


class IdentityTests(unittest.TestCase):
    def setUp(self):
        self.inputs = {
            "executable": {"path": "local/game.exe", "sha256": "a" * 64},
            "runtime_libraries": {"gpu.dll": "b" * 64, "SDL3.dll": "c" * 64},
            "disc": {"path": "local/game.iso", "sha256": "d" * 64},
            "bios": {"ipl.bin": {"path": "local/ipl.bin", "sha256": "e" * 64}},
            "module": {"path": "local/bios.dll", "sha256": "f" * 64},
        }

    def identity(self, inputs=None, **changes):
        options = dict(ports="01", blank_card=True, mode="local",
                       semantic_mods={"unlock_multiplayer_arenas": True, "hide_single_player": False})
        options.update(changes)
        return echoes.netplay_compatibility(inputs or self.inputs, **options)[0]

    def test_all_verified_content_and_simulation_choices_are_bound(self):
        baseline = self.identity()
        for key in ("executable", "disc", "module"):
            changed = copy.deepcopy(self.inputs)
            changed[key]["sha256"] = "0" * 64
            self.assertNotEqual(baseline, self.identity(changed), key)
        for name in self.inputs["runtime_libraries"]:
            changed = copy.deepcopy(self.inputs)
            changed["runtime_libraries"][name] = "0" * 64
            self.assertNotEqual(baseline, self.identity(changed), name)
        changed = copy.deepcopy(self.inputs)
        changed["bios"]["ipl.bin"]["sha256"] = "0" * 64
        self.assertNotEqual(baseline, self.identity(changed))
        for change in ({"ports": "10"}, {"blank_card": False}, {"mode": "delay"},
                       {"semantic_mods": {"unlock_multiplayer_arenas": False, "hide_single_player": False}}):
            self.assertNotEqual(baseline, self.identity(**change))

    def test_relocation_and_dictionary_order_do_not_change_identity(self):
        relocated = copy.deepcopy(self.inputs)
        for key in ("executable", "disc", "module"):
            relocated[key]["path"] = "different/location"
        relocated["bios"]["ipl.bin"]["path"] = "elsewhere/ipl.bin"
        relocated["runtime_libraries"] = dict(reversed(list(relocated["runtime_libraries"].items())))
        self.assertEqual(self.identity(), self.identity(relocated))


if __name__ == "__main__":
    unittest.main()
