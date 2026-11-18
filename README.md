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

The producer verifies the original disc and DOL hashes, recompiles the DOL
and builds the mixed native discovery runner through the engine's real IPL
bootstrap. A compatible GameCube native GX service can be supplied with
`--gx-library`. The reference build uses the software renderer and DSP LLE.
The runner keeps each session's memory card and SRAM in a new private directory.
Use the engine's loopback probe for screenshots, input and shutdown. The runtime
records interpreter fallback and code-page misses during discovery.

The pinned Echoes decompilation configuration identifies this DOL by its
matching SHA-1 and lists the GameCube RELs and symbol files. Native REL
coverage and multiplayer qualification are still in progress.
