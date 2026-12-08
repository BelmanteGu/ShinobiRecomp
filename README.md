<div align="center">

<img src="games/shinobi/res/mipmap-xxxhdpi/ic_launcher.png" width="128" alt="Shinobi icon">

# ShinobiRecomp

**SHINOBI: Art of Vengeance running natively on Android, from your own Switch copy.**

Static recompilation of the Nintendo Switch build: the game's ARM64 code runs on the phone's CPU, and Nintendo's<br>
graphics API (NVN) is implemented on Vulkan. Ultrawide, touch controls, Station-Z achievements and cloud saves. No emulator.

<a href="../../releases/latest"><img src="https://img.shields.io/badge/android-11%2B%20%7C%20ARM64-D62A2A?style=for-the-badge&logo=android&logoColor=white&labelColor=3a3540" alt="Android 11+ ARM64"></a>
<img src="https://img.shields.io/badge/graphics-vulkan-D62A2A?style=for-the-badge&logo=vulkan&logoColor=white&labelColor=3a3540" alt="Vulkan">
<img src="https://img.shields.io/badge/engine-unity%20IL2CPP-8A79C5?style=for-the-badge&logo=unity&logoColor=white&labelColor=3a3540" alt="Unity IL2CPP">
<img src="https://img.shields.io/badge/no-emulator-6DC8E4?style=for-the-badge&labelColor=3a3540" alt="No emulator">

<a href="../../releases/latest"><img src="https://img.shields.io/badge/download-.APK-D62A2A?style=for-the-badge&labelColor=1e1a26" alt="Download the APK"></a>
<a href="#%EF%B8%8F-how-it-works"><img src="https://img.shields.io/badge/how%20it-works-1e1a26?style=for-the-badge&labelColor=3a3540" alt="How it works"></a>
<a href="#%EF%B8%8F-building-from-source"><img src="https://img.shields.io/badge/build-from%20source-1e1a26?style=for-the-badge&labelColor=3a3540" alt="Build from source"></a>
<a href="../../releases"><img src="https://img.shields.io/github/downloads/BelmanteGu/ShinobiRecomp/total?style=for-the-badge&label=downloads&color=D62A2A&labelColor=3a3540" alt="Downloads"></a>
<a href="https://www.youtube.com/@belmante"><img src="https://img.shields.io/badge/youtube-Projeto%20Belmante-FF8A1F?style=for-the-badge&logo=youtube&logoColor=white&labelColor=3a3540" alt="Projeto Belmante on YouTube"></a>

</div>

---

> [!IMPORTANT]
> **No game files are included.** This repository contains no game code, assets, keys or firmware. You need your own
> legally dumped copy of the game (base game + update) and your own keys. The app imports them on your phone; nothing
> is sent anywhere.

## ✨ Features

| | |
|---|---|
| 🚀 **Native ARM64** | The game's own AArch64 code runs on the phone's CPU (recompiled C++ is the fallback). Unity, IL2CPP and the game's audio run as they do on the Switch. |
| 🖥️ **Ultrawide** | The camera keeps the 16:9 vertical view and shows more to the sides (Hor+); the 16:9 UI is stretched to the screen. |
| 🎮 **Controls** | On-screen controls (translucent white buttons with sharp letters) or a Bluetooth/USB controller. |
| 🏆 **Station-Z achievements** | 31 achievements in English, Spanish and Brazilian Portuguese, with icons, and an "achievement unlocked" notice over the game. |
| ☁️ **Station-Z cloud saves** | Before the game opens, the save is checked against the Station-Z cloud when the app is installed. Restoring an older save never locks an achievement again. |
| 🎬 **Cutscenes** | The story videos play with their music and voices, decoded by the phone's hardware. |
| 📦 **Import on the phone** | Pick the base game, the update and `prod.keys` on one page and tap **Importar**. The shaders come inside the APK. |
| ⚙️ **Options** | Render resolution, FSR, FXAA, FPS limit and counter, frame skip and more, in a launcher made for touch and gamepad. |

## 📋 Requirements

| | |
|---|---|
| **Device** | Android 11+, **ARM64** (arm64-v8a), a GPU with Vulkan |
| **Storage** | ~8 GB free (the imported game is ~7 GB; the NSPs can be deleted afterwards) |
| **Game** | Base game NSP `010046701B488000` **v0** (~2.8 GB) and update NSP `010046701B488800` **v262144** (~6.0 GB) |
| **Keys** | `prod.keys` from your console |
| **Input** | On-screen touch controls, or a controller |

> [!NOTE]
> **The update must be v262144.** Every address the port hooks belongs to that build. With another update, or none,
> the import stops and says which version is needed.

## 📲 Installing

1. Download the APK from [**Releases**](../../releases/latest) and install it.
2. Copy the two NSPs and `prod.keys` to your phone, for example to `Download/`.
3. Open **Shinobi**, tap **Arquivos do jogo** and pick each file (base game, update, `prod.keys`).
4. Tap **Importar** and wait a few minutes. An interrupted import continues where it stopped.
5. Tap **Jogar**.

**Updating?** Install the new APK over the old one. Uninstalling deletes the imported game and the save.

## ⚙️ How it works

```
Launcher (Java)                          Game (libshinobi.so in GameActivity)
 ├─ import: keys + NSPs ──► libnximport   ├─ the Switch modules (main, sdk) loaded as on the console
 │   analysis/*.bin, extract/romfs/        ├─ native ARM64 mode: the game's code runs in place,
 ├─ shaders from the APK ──► spirv/        │   hooked functions answered by the runtime
 ├─ Station-Z: cloud save check            ├─ Horizon runtime: kernel, IPC, nn::* services, file system
 └─ options ──► config.txt                 ├─ NVN on Vulkan (Maxwell shaders translated ahead to SPIR-V)
                                           └─ overlay window: achievement notices
```

The port's own fixes live in `games/shinobi/`: the display size and the Hor+ camera for ultrawide, achievements,
videos, the garbage collector hooks. The whole story is in [docs/PROGRESS.md](docs/PROGRESS.md).

## 🛠️ Building from source

You need your own dump and keys in `private/` (gitignored), the Android SDK with NDK 28.2, and Python 3.

```sh
tools/shinobi_setup.sh import nso gen        # keys + NSPs -> analysis/, romfs; recompilation (heavy: ~5 GB of RAM)
tools/shinobi_achievements.py <steam page>   # the achievement list; --icons downloads their icons
tools/build_apk.sh                           # -> private/apk/shinobi.apk
```

The shaders are translated ahead into `private/shinobi/spirv` ([docs/SHADERS.md](docs/SHADERS.md)).

| Doc | Content |
|-----|---------|
| [docs/PROGRESS.md](docs/PROGRESS.md) | Running log |
| [docs/SHINOBI-DUMP.md](docs/SHINOBI-DUMP.md) | The dump: titles, engine, modules |
| [docs/ULTRAWIDE.md](docs/ULTRAWIDE.md) | Ultrawide: camera and UI |
| [docs/STATIONZ.md](docs/STATIONZ.md) | Achievements and cloud saves |
| [docs/SHADERS.md](docs/SHADERS.md) | Maxwell to SPIR-V |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Pipeline and layout |
| [docs/RULES.md](docs/RULES.md) | Project rules |

## 📊 Status

| | |
|:---:|---|
| ✅ | Plays with touch or a controller (Galaxy A32: Helio G80, Mali-G52) |
| ✅ | Native ARM64, 30 fps at 540p on the A32 |
| ✅ | Ultrawide in gameplay and dialogues |
| ✅ | Station-Z achievements with icons and in-game notices, cloud saves |
| ✅ | Import from NSPs and keys on the phone |
| 🚧 | The opening video may stutter on some phones |
| 🚧 | Some menus keep their 16:9 layout on wide screens |

Tested on one device so far. Reports from other phones are very welcome: open an [issue](../../issues).

## ⚖️ Legal

- SHINOBI: Art of Vengeance © SEGA. This project is **not affiliated with or endorsed by** SEGA, Lizardcube or
  Nintendo.
- This repository contains **no** game code or assets. Everything derived from the game stays in `private/`
  (gitignored). The game is loaded from the user's own copy.
- The NVN API is reverse engineered from binaries; no leaked headers are used.

## 💜 Credits

- Runtime and framework from [CastlevaniaRecomp](https://github.com/BelmanteGu/CastlevaniaRecomp) and
  [SuperMarioWonderRecomp](https://github.com/BelmanteGu/SuperMarioWonderRecomp)
- [Ryujinx](https://github.com/Ryubing/Ryujinx)'s shader translator (MIT), used offline to translate the Maxwell
  shaders to SPIR-V; Ryujinx and yuzu were studied as references only
- [Il2CppDumper](https://github.com/Perfare/Il2CppDumper), [UnityPy](https://github.com/K0lb3/UnityPy),
  [Switchbrew](https://switchbrew.org) and the Switch homebrew community's documentation
- [libopus](https://opus-codec.org) (BSD) and the Vulkan headers (Apache 2.0 / MIT)
- [Station-Z](https://github.com/BelmanteGu/stationz-app) for achievements and cloud saves
- And SHINOBI: Art of Vengeance by Lizardcube and SEGA. Go buy it if you haven't.

<div align="center">

**Made by [Projeto Belmante](https://www.youtube.com/@belmante)**

</div>
