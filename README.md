# Metroid Prime 2: Echoes Recomp

GameCube development project for the original USA revision 0 disc. The first
gameplay target is a local split-screen match with two independently controlled
players. The gcnllr submodule supplies the compiler and GameCube runtime.

Initialize the engine and its shared cores with
`git submodule update --init --recursive`. Use your original disc and GameCube
firmware. Keep extracted content, generated code, saves and logs outside Git.

```powershell
$disc = '\\SERVER\GAMES\gcn\Metroid Prime 2 - Echoes (USA).iso'
$work = 'G:/Temp/Codex/MetroidPrime2Echoes'
python tools/echoes.py prepare --disc $disc --work-root $work
python tools/echoes.py build --work-root $work --bios F:/Projects/gcnrecomp/bios
python tools/echoes.py run --disc $disc --work-root $work --bios F:/Projects/gcnrecomp/bios --session first-boot
```

The producer verifies the original disc, apploader and DOL hashes. It
recompiles the apploader and DOL and links them into the mixed native discovery
runner through the engine's real IPL bootstrap. Supply a compatible GameCube
native GX service with `--gx-library`. The reference build uses the software
renderer and DSP LLE.
The runner keeps each session's memory card and SRAM in a new private directory.
Use the engine's loopback probe for screenshots, input and shutdown. The runtime
records interpreter fallback and code-page misses during discovery.

## G2ME01 revision 0 checkpoints

Use these addresses as loopback `checkpoint_arm` targets, or set
`GCN_CHECKPOINT_PC` for the first stop. The decompilation also identifies the
original RELs and their hashes. [Disc configuration](https://github.com/Phononenom/echoes/blob/d385ffc3b75768fb09d787281bd14677e544e4a5/config/G2ME01/config.yml) · [CC0 symbol map](https://github.com/Phononenom/echoes/blob/d385ffc3b75768fb09d787281bd14677e544e4a5/config/G2ME01/symbols.txt) · [License](https://github.com/Phononenom/echoes/blob/d385ffc3b75768fb09d787281bd14677e544e4a5/LICENSE)

| Address | Function or event |
| --- | --- |
| `0x81200258` | Retail disc apploader entry |
| `0x8000328C` | DOL entry, `__start` |
| `0x801EFB00` | Game `main` |
| `0x8037748C` | `PADRead`, GameCube SDK controller polling |
| `0x80143884` | `StartGameFromFrontEnd` |
| `0x8001E070` | `CMFGame::ActivateMultiplayerGui` |
| `0x802226F0` | `CMultiplayerGui::Draw` |

Multiplayer qualification requires a rendered local match and independent
input from both players. The checkpoints help locate each stage of bring-up.
