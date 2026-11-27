# Metroid Prime 2: Echoes Recomp

GameCube development project for the original USA revision 0 disc. The
gameplay target is four-player local split-screen. The gcnllr submodule supplies
the compiler and GameCube runtime.

Initialize the engine and its shared cores with
`git submodule update --init --recursive`. Use your original disc and GameCube
firmware. Keep extracted content, generated code, saves and logs outside Git.

## Launcher

Build the native GX runner using the steps below, then build the recomp-ui
launcher with your SDL3 CMake package.

```powershell
cmake -S . -B build/launcher -DECHOES_WORK_ROOT=$work -DSDL3_DIR=$sdl3
cmake --build build/launcher --config Release --parallel 2
```

Open **Metroid Prime 2 Echoes.exe** from the launcher build directory. Choose the
original USA revision 0 disc image and the verified GameCube `ipl.bin`. Keep
`dsp_rom.bin` and `dsp_coef.bin` beside the IPL. The launcher remembers the paths
and keeps GameCube memory cards and SRAM in the title's player profile.
The dashboard starts with a blank 251-block card in each slot on a fresh
profile. Use **New** to make another blank card, or **Import** to copy a
`.raw` or `.gcp` card image into the profile. Importing a `.gci` save creates
a card containing that save. The enabled slots are attached when you choose
**Play**. Recomp Net peers start with a common clean game state.
The **Controllers** page on builds with controller profiles assigns a keyboard
or gamepad to each port. Choose a port to change its bindings or restore its
defaults. Port 1 starts on keyboard. The launcher saves assignments and bindings
in `controllers.cfg` in the same profile.
**Gameplay Diagnostics** on the Mods page is enabled by default. Discovery
builds save a per-session CPU fallback manifest. RecompCore builds record frame
times and capture unresolved native dispatches. In supported delay-sync
Recomp Net builds, this mod also saves `netplay-inputs.bin` with the inputs
admitted for all seats. Keep the accompanying `session.json` for the exact
build, disc and firmware identities. Turning the mod off stops new recordings.

To replay a recording, use the same `tools/echoes.py play` build, disc, and seat
map with `--netplay-play-input PATH`. Choose the seat to view with the existing
`--netplay SESSION SEAT DELAY PORTS BIND PEER` arguments. Playback is local
and consumes the recorded inputs through the ordinary game input boundary.
Add `--netplay-blank-card-a` when replaying a recording made with Play Echoes
Netplay Test to reproduce its formatted volatile memory card.

### Keyboard and mouse

The **Mouse + Keyboard** mod is on by default for the keyboard-assigned player.
Open **Mods → Mouse + Keyboard** to rebind actions, set mouse sensitivity, or
invert vertical aim. Press **Esc** during gameplay to adjust aim sensitivity
immediately. Both settings screens use the same player profile. In netplay,
the match keeps running while the settings menu has your input.

| Action | Default |
| --- | --- |
| Move and strafe | W, A, S, D |
| Aim | Mouse movement |
| Capture the mouse | Left click in gameplay |
| Open or close aim settings | Esc |
| Fire beam or lay a Morph Ball bomb | Left click |
| Fire a missile | Right click in first person |
| Jump | Space |
| Enter or exit Morph Ball | Ctrl |
| Charge Boost Ball | Hold Shift, then release to boost |
| Hold Spider Ball | Hold right click in Morph Ball |
| Lay a Power Bomb | E in Morph Ball |
| Lock on, scan, or use the Grapple Beam | F or Shift in first person. Hold when the grapple icon lights up. |
| Select Power, Dark, Light, or Annihilator Beam | 1, 2, 3, 4 |
| Previous or next unlocked visor | Mouse 4 or Mouse 5 (Q or R also works) |
| Open the map | Tab |
| Pause | Enter |
| Navigate game menus | W, A, S, D |
| Confirm the highlighted menu item | Space or left click |
| Go back in game menus | Backspace or right click |

### RecompCore development launcher

Use a separate `ECHOES_WORK_ROOT` for a RecompCore host with `--play` support.
Staged runtimes can include `initial_pipeline_cache.db` next to the native
executable. On first use, Play copies it into a cache directory for that seed
in the current profile. Subsequent sessions reuse and extend that cache.

The Windows HLE runtime ZIP in Releases updates an existing launcher work
directory. Extract it to a permanent location and run its
`Install-EchoesRuntime.ps1 -WorkRoot PATH`. Continue to use the launcher and
your verified original disc and BIOS. The work directory needs its existing
locally built BIOS-only HLE module or an explicit `-BiosModuleReceipt PATH`.

Place its original firmware receipt at `reference/ipl.json` and save the
following as `echoes-build.json`, with absolute paths to the build receipts.

```json
{
  "runtime": "recompcore",
  "native_host": "D:/builds/echoes/host/native-build.json",
  "native_module": "D:/builds/echoes/module/built.json",
  "controller_profiles": true
}
```

Use a native G2ME01 module and matching hardware GX host. Play verifies the
module, host, renderer libraries, disc and firmware against their hashes before
startup. The launcher uses its standard controller settings and memory card.

For the function-native host, prepare the disc with `--rels` and run
`python tools/echoes.py prepare-function-native --work-root WORK --compiler COMPILER --annotations CHECKOUT`.
Pass the returned manifest to `gcnllr/tools/recompcore_build.py` with
`--function-native-sources`. For the 2× HLE configuration use
`--function-stack-spans --sdk hle --dsp hle --firmware-cpu module
--memory-cache visible --gx-copies gpu-owned --gx-frame-packets --gx-one-copy
--persistent-geometry --service-stack native-memory`. Set `native_host` to
the host build receipt and `native_module` to the BIOS-only module receipt
built from your verified IPL.

For a host with integer EFB scaling, add `"efb_supersampling": true` to
`echoes-build.json` before building the launcher. Enable **2× supersampling**
in Mods to render at 1280×960. The display copy averages four samples for
each original output pixel. The launcher remembers the choice in the player
profile. The `play` command also accepts `--efb-scale N` for other positive
integer scales supported by the GPU.

Supported Windows builds default to 60 fps presentation. Under **Mods →
Frame interpolation → Presentation rate**, choose native 30 fps or interpolated
60 or 120 fps. The game clock and controls keep their original cadence.
Generated frames can add presentation latency, and the renderer drops them
when it falls behind. The command-line `play --interpolation-fps` override
still accepts higher targets for benchmarking.

The rev 0 geometry bindings cover the box and frustum visibility predicates,
title and SDK affine matrix products, and the current-material path in
`CCubeModel::DrawSurface`. Run `python tools/echoes.py prepare-geometry-shard
--dol <main.dol> --source <generated.c> --output <native.c>` on the generated
shards containing the desired entries. Compile the resulting files into the HLE
module. The original shards build the reference module.

Pass `--skinning` to prepare the model-space skinning candidate in the shard
containing `CSkinRules::BuildAccumulatedTransforms`. The candidate combines
bind-pose adjustment and virtual-bone blending and can reuse its transforms for
draws with the same pose and bindings. Compile the original shard for the
reference skinning provider.

Build the Aurora retail renderer with `-DGCNLLR_COMPILED_SURFACES=ON` to test
prepared geometry. Each supported display list owns its vertex data, triangle
indices and vertex-array extents. GPU uploads can serve multiple views in one
frame packet. A RAM rewrite or a changed vertex layout triggers recompilation.
Stateful display lists use the GX command processor.

### Multiplayer effect catalog

To index multiplayer effects from the original disc for prewarming and QA,
run this developer tool in an environment with its optional parser installed.

```powershell
python -m pip install retro-data-structures==0.44.0
python tools/scan_multiplayer_effects.py --disc $disc --output $work/multiplayer-effects.json
```

The catalog records archive locations, particle properties, model material
variants, static resource dependencies, and pickup, spawn and Randomizer
routes for all six arenas. It reads the ISO directly and writes metadata only.
Keep the catalog in the work directory. For a host pipeline seed, validate
the runtime graphics state used by each effect, including variants selected
by the current visor and viewport.

## Build the game runtime

```powershell
$disc = '\\SERVER\GAMES\gcn\Metroid Prime 2 - Echoes (USA).iso'
$work = 'G:/Temp/Codex/MetroidPrime2Echoes/discovery-native-gx'
$gx = 'G:/Temp/Codex/MetroidPrime2Echoes/gx-build/gcnllr-services/gcnllr-native-gx.dll'
python tools/echoes.py prepare --disc $disc --work-root $work --rels
python tools/echoes.py build --discovery --work-root $work --bios F:/Projects/gcnrecomp/bios --gx-library $gx
python tools/echoes.py run --disc $disc --work-root $work --bios F:/Projects/gcnrecomp/bios --session first-boot
```

The producer verifies the original disc, apploader and DOL hashes. The
discovery build compiles selected boot code from the verified IPL, interprets
the other guest code and records native dispatch misses. The full build also
compiles the retail apploader, DOL, and any prepared retail RELs. Both builds
use the GameCube native GX service and default to DSP LLE. Add
`--controller-profiles` with a GX build that supports four-port GameCube input.

```powershell
python tools/echoes.py build --work-root $work --bios F:/Projects/gcnrecomp/bios --gx-library $gx
```

To qualify a native route, add `--strict`. Supply `--title-vectors` with an
original-game 4 KiB low-memory vector capture and `--dsp-captures` with the
DSP IRAM images collected during discovery. The strict build disables CPU
fallback and selects the DSP AOT catalog when captures are supplied.
Use `--direct-title --stopwatch-wait` to build the measured CPU candidate.
The build receipt records both options and points to its separate runner.
The runner keeps each session's memory card and SRAM in a new private directory.
Use the engine's loopback probe for screenshots, input and shutdown. The runtime
records interpreter fallback and code-page misses during discovery.
Add `--muted-audio` to `run` to exercise host audio silently during hidden QA.
Summarize a run with the engine's `misses` command. It writes
`native-misses-summary.json` beside the journal and references each captured
guest code page by its address and checksum.

```powershell
python gcnllr/tools/gcnllr.py misses --work-root $work --session first-boot | Out-Null
```

## Recomp Net multiplayer

Build the function-native runtime with `recompcore_build.py --netplay` and the
queued Aurora renderer. The launcher reads the runtime receipt and adds
**Netplay** when that runtime supports it. **Online** connects to Recomp Net
and uses its account sign-in and waiting rooms. LAN and Direct IP use the
same launch menu without an online account. For an offline dependency
checkout, pass `--recomp-net-root` to the runtime builder and
`-DGCNLLR_RECOMP_NET_ROOT` to CMake when configuring the launcher.

Join the room, ready up, then choose Multiplayer in the original Echoes menu.
Use controller 1 on each PC. Each peer's input goes to its GameCube seat in
the same synchronized match. The launcher requires matching builds and the
verified disc. Network play boots with isolated console settings and no
memory card attached.

On this experimental branch, build with `--netplay --game-state` for the
function-native local rollback adapter. Select delay comparison or local mode
before the match. Windows online launches retain the connected ICE agents in
the launcher and carry datagrams through private inherited pipes to the Python
consumer and runtime. The runtime owns synchronization and snapshots; the
launcher retains player/seat routing. This uses the existing service contract
and contains no relay-server changes.

Before the first input tick, peers compare the complete 256-bit compatibility
identity, including verified runtime libraries, executable/module, disc,
firmware, seat map, card mode and simulation mods. Local file paths and display
preferences do not change that identity. The original Single Player menu option
remains available by default.

The bounded HLE evidence includes a 6,722-tick two-process Sidehopper run with
180 ms one-way packet impairment and real replay, plus actual local-ICE
launcher-process/Python/runtime checks for verified state agreement, normal
exit and explicit transport failure. This is not complete online or game
qualification. The launch-path checks also reject a mismatched manifest before
the first input tick. Deployed-service sign-in/direct/TURN checks, measured
budgets, broader gameplay and packaging remain open.

For a clean-boot LAN playtest, pass `--netplay-blank-card-a` to every
function-native lockstep peer. This mounts a freshly formatted, 251-block Slot A in
each peer's memory for the session. The card mode is checked during startup.

During a match each peer sees its own camera with a proportional HUD. The
shared timer appears beneath the center of the health bar. Player 1 and
Player 2 scores stack to its left. Player 3 and Player 4 scores stack to its
right. In **Mods → Widescreen**, set
**Independent multiplayer aspect** to 4:3, 16:9, 21:9, or 32:9. The default is
16:9. Choose the aspect separately on each PC. Menus, full-screen cinematics
and results use the shared view.

The function-native title enables all six maps in the multiplayer selector
by default, including Pipeline and Spires. This hidden mod applies only
to the game's map eligibility check.

## Adaptive widescreen

The launcher's **Fit to screen** mod is enabled by default. It fills the game
window and changes the perspective of each local player's view as the window
resizes. Two players use stacked views. Three and four players use the same
quadrants, with the original game logo in the unused three-player quadrant.
Disable the mod in **Mods** to use the original aspect behavior on the next
launch.

The verified G2ME01 revision uses `CGraphics::mPixelAspectRatio` at
`0x80418AF8`. The native host derives the value from the window's pixel
aspect relative to the current scanout. Echoes uses it when preparing each
player's camera and visibility frustum. [Viewport setup](https://github.com/Phononenom/echoes/blob/d385ffc3b75768fb09d787281bd14677e544e4a5/src/MetroidPrime/CStateManager.cpp#L325)

## G2ME01 revision 0 checkpoints

Use these addresses as loopback `checkpoint_arm` targets, or set
`GCN_CHECKPOINT_PC` for the first stop. The decompilation also identifies the
original RELs and their hashes. [Disc configuration](https://github.com/Phononenom/echoes/blob/d385ffc3b75768fb09d787281bd14677e544e4a5/config/G2ME01/config.yml) · [CC0 symbol map](https://github.com/Phononenom/echoes/blob/d385ffc3b75768fb09d787281bd14677e544e4a5/config/G2ME01/symbols.txt) · [License](https://github.com/Phononenom/echoes/blob/d385ffc3b75768fb09d787281bd14677e544e4a5/LICENSE)

| Address | Function or event |
| --- | --- |
| `0x81200258` | Retail disc apploader entry |
| `0x812FFF80` | Cache-flush callback copied from retail apploader file offset `0x228` |
| `0x8000328C` | DOL entry, `__start` |
| `0x801EFB00` | Game `main` |
| `0x8037748C` | `PADRead`, GameCube SDK controller polling |
| `0x80013530` | `CPlayer::ProcessInput`, including the `CFinalInput` port index |
| `0x8003E25C` | `CStateManager::ApplyDamage`, where both player IDs and the hit damage are available |
| `0x800B4C8C` | `CScriptPickup::Think`, including dropped Bounty coins |
| `0x80142464` | `CGameState::GetGameMode` |
| `0x80195FB8` | `CGMCoin::GetItemAmount`, which queries the Bounty item in each player's state |
| `0x80226CE0` | `CFrontEndGameMode` constructor |
| `0x80143884` | `StartGameFromFrontEnd` |
| `0x8001E070` | `CMFGame::ActivateMultiplayerGui` |
| `0x802226F0` | `CMultiplayerGui::Draw` |

The front end loads two relocatable modules from `RelProd`. Their SHA-1
hashes match the G2ME01 decompilation configuration above. For these
checkpoints, add the offset to the module's current guest `.text` base.
Once the module is linked, read the guest word at `0x80419520` for module 59
or `0x804194D8` for module 60 to get its loader table pointer. Read the first
word of that table and subtract `0x03F4` for module 59 or `0x6FF0` for module
60 to get the `.text` base.

| Module ID | `.text` offset | Function |
| --- | --- | --- |
| 59 | `0x18DC` | `CScriptFrontEndDataNetwork::HandleButtons` |
| 60 | `0x0328` | `CScriptGuiPlayerJoinManager::SendControllerStates` |
| 60 | `0x334C` | `CScriptGuiFrontEndScreen::StartMultiplayerGame` |
| 60 | `0x7F54` | `CScriptGuiMenu::ProcessMenuInput` |

[Module 59 symbol map](https://github.com/Phononenom/echoes/blob/d385ffc3b75768fb09d787281bd14677e544e4a5/config/G2ME01/rels/ScriptFrontEndDataNetwork/symbols.txt) · [Module 60 symbol map](https://github.com/Phononenom/echoes/blob/d385ffc3b75768fb09d787281bd14677e544e4a5/config/G2ME01/rels/ScriptGui/symbols.txt)

The retail front end's arena records pair the multiplayer world and starting
area IDs. The world names come from the original `Metroid6.pak` resource map.

| Selector slot | Arena | World ID | Area ID |
| --- | --- | --- | --- |
| 0 | Sidehopper Station | `0xA50A80CC` | `0x02690DE1` |
| 1 | Pipeline | `0x233E42BE` | `0x845DCF93` |
| 2 | Spider Complex | `0x406ADD7F` | `0xE7095052` |
| 3 | Crossfire Chaos | `0xE3B0C703` | `0x44D34A2E` |
| 4 | Shooting Gallery | `0x7E19ED26` | `0xD97A600B` |
| 5 | Spires | `0xAE171602` | `0x09749B2F` |

Multiplayer qualification requires a rendered local match and independent
input from all four players. The checkpoints help locate each stage of bring-up.
For a Bounty replay, the original drop is an ordinary `CScriptPickup` with
item ID `0x50`. The pickup handler updates the player state when it touches a
player. The game mode is available from the live `gpGameState` at `0x80418EB8`
via the pointer at offset `0x19C`. Read that pointer when native code inlines
the timer call.
For controlled input through the debug interface, controller ports are numbered
0 through 3. Connect a neutral second controller with this command.

```powershell
python gcnllr/tools/gcnllr.py probe set_controller --port 38977 --field port=1 --field connected=1
```
