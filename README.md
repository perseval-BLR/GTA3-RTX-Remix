# GTA III (3) RTX Remix

Path-traced GTA III (PC, 2002) on NVIDIA RTX Remix 1.6.1: a real sun, moon and sky, street lamps and car headlights as
real lights, reflections, PBR materials and 4x textures. One installer, no extra tools.

[![GTA III RTX Remix 0.1.0 - Path Tracing Mod, RTX 5080 4K DLSS](https://img.youtube.com/vi/Q1jC7G2vRVs/maxresdefault.jpg)](https://www.youtube.com/watch?v=Q1jC7G2vRVs)

Video: [GTA III RTX Remix 0.1.0 - Path Tracing Mod, RTX 5080 4K DLSS](https://www.youtube.com/watch?v=Q1jC7G2vRVs)

<p>
<img src="docs/screenshots/night-windows.jpg" width="49%"> <img src="docs/screenshots/fires.jpg" width="49%">
<img src="docs/screenshots/police-car.jpg" width="49%"> <img src="docs/screenshots/explosion.jpg" width="49%">
</p>

[Русская версия](README.ru.md)

## Requirements

| | |
|---|---|
| Game | GTA III for PC, `gta3.exe` version **1.1** (the retail game with the official 1.1 patch), unmodded. Steam and Rockstar Launcher builds have a different exe: Remix runs, but the plugin (sun, lights, fog, first person) turns itself off. |
| GPU | NVIDIA GeForce RTX (20 series or newer), driver **616.92** or newer. Tested on RTX 5080. |
| OS | Windows 10 or 11, 64-bit |
| Disk | about 7 GB: the release zip and its folder 2.7 GB, the RTX Remix download 1.7 GB, the game folder grows by 2.8 GB |
| Internet | the installer downloads RTX Remix 1.6.1 (824 MB), Ultimate ASI Loader (1 MB) and SilentPatch III (0.2 MB) from their GitHub releases |

Nothing else to install: no Python, no tools.

## Install

1. Download `GTA3-RTX-Remix-0.1.0.zip` (930 MB) from [Releases](../../releases) and unpack it anywhere (not into the game).
2. Run `install.bat` and pick the GTA III folder.
3. Start `gta3.exe` as usual. The first start compiles shaders for a few minutes.

The installer:

- checks the exe version, the GPU, the driver and the free space;
- downloads [RTX Remix 1.6.1](https://github.com/NVIDIAGameWorks/rtx-remix/releases/tag/remix-1.6.1),
  [Ultimate ASI Loader 10.1.2](https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/tag/v10.1.2) and
  [SilentPatch III](https://github.com/CookiePLMonster/SilentPatch/releases/tag/1.1-BUILD34.1-SA) and checks their SHA-256;
- installs SilentPatch III unless you already have it: besides its fixes, the retail 1.1 game stops asking for the
  disc;
- backs up every file it replaces into `<game>\gta3rtx-backup`;
- copies the plugin, the settings and the mod (materials and textures) into the game;
- lifts the graffiti in `models\gta3.img` off the walls (only if the file is the original one).

`uninstall.bat` restores the backup.

## Controls

| Key | |
|---|---|
| Alt+X | RTX Remix menu: graphics presets, DLSS, Frame Generation |
| F7 | first-person view, on foot and in vehicles |
| F6 | free camera: numpad 8/2/4/6 move, 9/3 up/down, Shift x4, mouse to look (NumLock on) |

Plugin settings: `<game>\scripts\gta3_remix_sun.ini`.

## What is in it

| Part | What it does |
|---|---|
| RTX Remix 1.6.1 | Path tracing, DLSS Ray Reconstruction, DLSS Frame Generation, NRC indirect light, volumetric fog. GTA III is Direct3D 8: Ultimate ASI Loader translates it to Direct3D 9 (built-in d3d8to9). |
| ASI plugin `gta3_remix_sun.asi` | Drives Remix through its API from the game's own state:<br>- sun and moon as a distant light, from the game's clock and timecycle;<br>- the game's sky, clouds and fog;<br>- street lamps from the map's 2dfx data as spot lights, up to 350 m;<br>- headlights and tail lights for every car within 320 m;<br>- the game's point lights: fires, explosions, sirens;<br>- wet surfaces in rain;<br>- coronas drawn over the traced frame;<br>- draw distance x5, with less LOD pop-in;<br>- traffic x2.4 and pedestrians x2.8;<br>- first-person view and a free camera. |
| Materials (`mod.usda`) | One material per game texture, chosen by the texture's name. About 3,600 materials. Categories: car paint, glass, chrome, metal, rust, stone, road, wood, plants, wheels, neon. Each has its own roughness and metalness. |
| Textures | PBRify_Remix 1.7.2 (CC0):<br>- UpscalerV4 x4 for 8-256 px textures, up to 1024 px;<br>- NormalV3 normal maps and RoughnessV2 roughness maps;<br>- Height maps for parallax on stone and roads.<br>Smooth surfaces (paint, glass, chrome) get no relief. |
| Night | Neon signs glow. Windows painted on wall textures are detected and lit at night: about 32 % of them, warm, some TV-blue. |
| Water | Translucent volume with reflections, refraction and a ripple normal map. |
| Fixes | Graffiti and road cracks lifted 2 cm off their walls in `models\gta3.img`, so they stop flickering (34 models, 540 vertices, original kept in the backup). The game's painted fake shadows and light cards are hidden. Tyres get a tread. |

## How it was made

GTA III has no RTX Remix compatibility mod, so everything here was built from scratch on one PC over a few days:

- **About 65 builds**, each checked in a recorded play session (4K, DLSS). Lighting was tuned against the original game at the same in-game hour.
- **Light sources.** The plugin reads the game's own data: the timecycle, the 2dfx lights, the vehicle pool and the coronas. The game's own directional D3D lights are ignored.
- **Texture hashes.** The Remix hash of each texture is computed offline from the game's TXD files (XXH3 of mip 0, the same way the runtime does it). This is what makes the textures match every unmodded copy of the game.
- **Performance.** On an RTX 5080 at 3840x2160 with DLSS Balanced, a 7-minute drive gave a median of 52 game fps (1 % low 31), before Frame Generation.

## Known issues

- Only `gta3.exe` 1.1 is supported by the plugin.
- Texture mods that replace the game's TXD files (HD packs, Xbox textures) change the texture hashes: those textures stay as they are, without the new materials.
- Some tree foliage flickers, and some noise remains in dark places.
- First-person view while running was reworked in 0.1.0 and has had little testing.
- NVIDIA's newer DLSS 310.9.16 DLLs (not included) were used in testing. The DLLs that ship with Remix 1.6.1 also work.

## Rebuild it yourself

The textures in the release were built by `builder/build_mod.py` from an unmodded GTA III 1.1. To build them again
(NVIDIA GPU, Python 3.10-3.13, about 30 minutes):

```
python -m venv .venv
.venv\Scripts\pip install torch --index-url https://download.pytorch.org/whl/cu128
.venv\Scripts\pip install spandrel==0.4.2 safetensors pillow numpy
.venv\Scripts\python builder\build_mod.py --game "<GTA III folder>" --models <PBRify_Remix-1.7.2\Models> --out mod\gta3rtx --conf-out game\rtx.conf
```

PBRify models: [PBRify_Remix 1.7.2](https://github.com/Kim2091/PBRify_Remix/releases/tag/v1.7.2). The plugin
builds with `plugin\build.cmd` (Visual C++ Build Tools 2022, x86). `builder\patch_models.py` makes
`game\graffiti_patch.json`.

## Credits

Every third-party tool and component, its author and license: [CREDITS.md](CREDITS.md). In short: NVIDIA RTX Remix,
Ultimate ASI Loader (ThirteenAG), SilentPatch (CookiePLMonster), PBRify_Remix (Kim2091), xxHash (Yann Collet), spandrel, PyTorch, Pillow, NumPy.

The textures are derived from GTA III's own textures. The code, plugin and installer were written with the help of
Claude (Anthropic). GTA III is a trademark of Take-Two Interactive and Rockstar Games; this project is not
affiliated with them.

License: MIT (`LICENSE`), except the third-party parts listed above.
