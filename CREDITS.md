# Credits and third-party software / Авторы и сторонние компоненты

Everything this mod uses that was made by someone else, who made it, its license, and how the mod uses it.
Всё, что мод использует из чужих работ: автор, лицензия и как используется.

## Game / Игра

| | |
|---|---|
| **Grand Theft Auto III** | © Rockstar Games / Take-Two Interactive. The textures in the release package are derived from the game's own textures (upscaled, with generated PBR maps). You need your own copy of the game; no game files are included. This project is not affiliated with or endorsed by Rockstar Games or Take-Two Interactive. / Текстуры в релизе получены из текстур самой игры (апскейл и сгенерированные PBR-карты). Нужна своя копия игры; файлов игры в моде нет. Проект не связан с Rockstar Games и Take-Two Interactive. |

## Runtime (downloaded by the installer from the authors' GitHub releases) / Рантайм (установщик скачивает с GitHub авторов)

| Component | Author | License | Used for |
|---|---|---|---|
| [RTX Remix runtime 1.6.1](https://github.com/NVIDIAGameWorks/rtx-remix) ([dxvk-remix](https://github.com/NVIDIAGameWorks/dxvk-remix), [bridge-remix](https://github.com/NVIDIAGameWorks/bridge-remix)) | NVIDIA Corporation | MIT; bundled NVIDIA SDKs (DLSS, NRD, NRC, Reflex, RTX IO) under their own NVIDIA licenses, see `LICENSE.txt` and `ThirdPartyLicenses-*.txt` in the Remix package | path tracing, DLSS, the mod and API runtime |
| [Ultimate ASI Loader 10.1.2](https://github.com/ThirteenAG/Ultimate-ASI-Loader) | ThirteenAG | MIT | loads the plugin; its built-in d3d8to9 turns GTA III's Direct3D 8 into Direct3D 9 for Remix |
| [SilentPatch for GTA III](https://github.com/CookiePLMonster/SilentPatch), build 10.1, with SilentPatch DDraw | Adrian Zdanowicz (Silent, CookiePLMonster) | MIT | game fixes; the retail 1.1 game no longer asks for the disc |
| [d3d8to9](https://github.com/crosire/d3d8to9) (inside the ASI loader) | Patrick Mours (crosire) | BSD 2-Clause | Direct3D 8 to 9 translation |

## Included in this repository / Входит в репозиторий

| Component | Author | License | Where |
|---|---|---|---|
| RTX Remix API headers (`remix_c.h`, `bridge_remix_api.h`) | NVIDIA Corporation | MIT | `plugin/ext/remix` |
| [xxHash](https://github.com/Cyan4973/xxHash) (XXH3) | Yann Collet | BSD 2-Clause | `builder/native` (Remix texture hashes) |
| Plugin, installer, builder, configs | this project | MIT (`LICENSE`) | everything else |

## Used to make the textures / Использовано для создания текстур

| Component | Author | License | Used for |
|---|---|---|---|
| [PBRify_Remix 1.7.2](https://github.com/Kim2091/PBRify_Remix): `4x-PBRify-UpscalerV4`, `1x-PBRify_NormalV3`, `1x-PBRify_RoughnessV2`, `1x-PBRify_Height` | Kim2091 | CC0 1.0 | 4x albedo upscale, normal, roughness and height maps |
| [spandrel](https://github.com/chaiNNer-org/spandrel) 0.4.2 | chaiNNer-org | MIT | loading the PBRify models |
| [PyTorch](https://pytorch.org) 2.11 (CUDA 12.8) | PyTorch Foundation / Meta | BSD 3-Clause | running the models on the GPU |
| [Pillow](https://python-pillow.org) | Jeffrey A. Clark and contributors | MIT-CMU (HPND) | image I/O, DDS (BC1/BC3/BC5) encoding |
| [NumPy](https://numpy.org) | NumPy developers | BSD 3-Clause | image maths |
| [Python](https://www.python.org) 3.12 | Python Software Foundation | PSF License | the builder |

## Tools used during development / Инструменты разработки

| Tool | Author | Used for |
|---|---|---|
| Microsoft Visual C++ Build Tools 2022 | Microsoft | building `gta3_remix_sun.asi` |
| [FFmpeg](https://ffmpeg.org) | FFmpeg developers | recording and reviewing test runs |
| Claude (Claude Code) | Anthropic | the code of the plugin, builder and installer was written with AI assistance |

## Not used / Не используется

Earlier private test builds used the GTA III Xbox textures, NHDT and other texture packs. The release contains none
of them: every texture comes from the original PC game files.
Ранние закрытые тестовые сборки использовали Xbox-текстуры GTA III, NHDT и другие паки. В релизе их нет: все
текстуры сделаны из оригинальных файлов PC-версии.
