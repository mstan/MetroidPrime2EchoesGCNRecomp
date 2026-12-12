# Metroid Prime 2: Echoes

This title uses the pinned **gcnllr** engine, its recomp-ui launcher, build entry
and packager. This repository supplies the original disc identity, title data,
art and game-specific hook bodies. Native execution is the default; counted
instruction fallback continues when compiled code is unavailable.

Supply your original G2ME01 USA revision 0 disc and GameCube firmware directory containing
`ipl.bin`. Native HLE sound needs no additional firmware. Original files
are read-only inputs.
Generated code and build output stay outside the source tree.

```powershell
git submodule update --init --recursive
python gcnllr/tools/title.py --title title.json build --disc ORIGINAL.iso --bios FIRMWARE --work-root WORK --cache SHARED_CACHE --jobs 2
```

The engine fetches pinned annotation/compiler source and derives its inputs.
Windows uses MinGW-w64. Local builds use the quick configuration; add
`--quality release` for an optimized package build. `--development` explicitly
adds development diagnostics; player builds have rings/listeners off.

Open the title executable in `WORK/launcher`. Choose the original disc and IPL,
then **Play**. The launcher remembers player settings and preserves native
memory-card progress. Its **Mods** page offers the features supported by the
prepared runtime. Widescreen, where supported, defaults to Fit to screen.

```powershell
python gcnllr/tools/title.py --title title.json package --work-root WORK --output OUTPUT
```

Packages contain compiled code and launcher resources. Players supply their own
disc and firmware; native saves and settings are separate from build output.
Build success does not establish a gameplay or performance Pass.

### Shader preparation

The engine prepares known graphics pipelines at startup and remembers new
ones in the player profile. Gameplay Diagnostics records sessions for replay
and can be turned off under Mods.

`runtime/pipeline-recipes.json` contains the 197 graphics configurations
collected for the original Echoes shader cache. It identifies the disc revision
and renderer format. The packager converts it to a startup database. Drivers
compile the pipelines locally. To extend the list with compatible recipes
from your own play session, run the shared command and review the change.

```powershell
python gcnllr/tools/pipeline_cache.py merge-profile runtime/pipeline-recipes.json PROFILE --title title.json
```

### Keyboard and mouse

The **Mouse + Keyboard** mod is on by default for the keyboard-assigned player.
Open **Mods â†’ Mouse + Keyboard** to rebind actions, set mouse sensitivity, or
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
