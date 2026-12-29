<div align="center">
  <img src="https://badges4noxy.vercel.app/badges/bestclient/bc_logo.webp" alt="BestClient" width="600" />

  <p>An open-source DDNet client focused on everyday play, practice, customization and map creation.<br>Now out of beta.</p>

  <p><strong>100K+ GitHub Release Downloads</strong> · <strong>1K+ Peak Online</strong></p>

  <p>
    <a href="https://github.com/BestProjectTeam/BestClient/releases/latest"><img src="https://img.shields.io/badge/Download-latest_release-238636?style=for-the-badge" alt="Download the latest release" /></a>
  </p>

  <p>
    <a href="https://bestclient.fun"><img src="https://badges4noxy.vercel.app/badges/bestclient/website.svg" alt="Website" /></a>
    <a href="https://discord.gg/bestclient"><img src="https://badges4noxy.vercel.app/badges/bestclient/discord.svg" alt="Discord" /></a>
    <a href="https://t.me/bestddnet"><img src="https://badges4noxy.vercel.app/badges/bestclient/telegram.svg" alt="Telegram" /></a>
  </p>

  <p>Before using BestClient, please review our <a href="PRIVACY.md">Privacy Policy</a> · <a href="docs/PRIVACY.ru.md">Русская версия</a></p>

  <img src="docs/screenshots/v4/mainmenu.webp" alt="BestClient 4 main menu" width="100%" />
</div>

## Highlights

<table>
<tr>
<td width="50%" valign="top">
  <h3>MultiMapping</h3>
  <img src="docs/screenshots/v4/multimapping.webp" alt="Two mappers editing Linear together in real time" width="100%" />
  <p>Edit a map together in real time. See each other's cursors, work on tiles, layers and quads, and keep the map synchronized.</p>
</td>
<td width="50%" valign="top">
  <h3>Fast Practice</h3>
  <img src="docs/screenshots/v4/fast_practice.webp" alt="Fast Practice with a ghost tee showing the original server position" width="100%" />
  <p>Enter a local practice world from the in-game menu. Try a jump or hook sequence, then leave practice to return to the live game.</p>
</td>
</tr>
<tr>
<td width="50%" valign="top">
  <h3>Training Hub</h3>
  <img src="docs/screenshots/v4/training_hub.webp" alt="Training Hub setup with player, dummy and finish positions" width="100%" />
  <p>Select a map area, place the player, dummy and finish, then build a repeatable training scenario. Save setups and retry runs with a timer.</p>
</td>
<td width="50%" valign="top">
  <h3>HUD Editor</h3>
  <img src="docs/screenshots/v4/hud_editor.webp" alt="In-game HUD Editor with resizable input and movement modules" width="100%" />
  <p>Move and resize HUD modules in real time. Arrange your chat, key display, music player, movement info, voice indicators and more.</p>
</td>
</tr>
</table>

## More features

BestClient extends DDNet with optional quality-of-life tools for regular gameplay, visual customization and the map editor.

| Area | What’s included |
| --- | --- |
| **Visuals** | Animated skins and titles, skin folders, weapon and skin enchantments, gradients, shared gunpacks, customizable effects and animations. |
| **Gameplay** | Input prediction options, personal checkpoints, finish prediction, Focus Mode, kill protection, Hold Kill and other quality-of-life settings. |
| **Communication** | Integrated voice chat with push-to-talk or voice activation, per-player volume and mute controls, chat translation, Client Indicator and Discord RPC. |
| **Maps & assets** | Viewer (watch a run from your current position on 0.6), map previews, asset catalog, asset editor and collaborative map editing. |
| **Interface** | Modern Music Player with five layouts, keystrokes, configurable HUD, searchable settings and multiple UI options. |

<details>
<summary><strong>Explore the settings</strong></summary>

<table>
<tr>
<td width="50%" valign="top"><strong>Visual settings</strong><br /><img src="docs/screenshots/v4/visuals.webp" alt="Visual settings settings in BestClient 4" width="100%" /></td>
<td width="50%" valign="top"><strong>Modern Music Player</strong><br /><img src="docs/screenshots/v4/music.webp" alt="Modern Music Player settings in BestClient 4" width="100%" /></td>
</tr>
<tr>
<td width="50%" valign="top"><strong>Gameplay</strong><br /><img src="docs/screenshots/v4/gameplay.webp" alt="Gameplay settings in BestClient 4" width="100%" /></td>
<td width="50%" valign="top"><strong>Visual effects</strong><br /><img src="docs/screenshots/v4/visuals-more.webp" alt="Visual effects settings in BestClient 4" width="100%" /></td>
</tr>
<tr>
<td width="50%" valign="top"><strong>Other tools</strong><br /><img src="docs/screenshots/v4/others.webp" alt="Other tools settings in BestClient 4" width="100%" /></td>
<td width="50%" valign="top"><strong>Viewer and Discord RPC</strong><br /><img src="docs/screenshots/v4/others-clean.webp" alt="Viewer and Discord RPC settings in BestClient 4" width="100%" /></td>
</tr>
<tr>
<td width="50%" valign="top"><strong>Training Hub</strong><br /><img src="docs/screenshots/v4/training.webp" alt="Training Hub settings in BestClient 4" width="100%" /></td>
<td width="50%" valign="top"><strong>Info</strong><br /><img src="docs/screenshots/v4/info.webp" alt="Info settings in BestClient 4" width="100%" /></td>
</tr>
</table>

</details>

## Downloads

Get the latest release for your platform from [GitHub Releases](https://github.com/BestProjectTeam/BestClient/releases/latest) or [bestclient.fun](https://bestclient.fun).

| Platform | Package |
| --- | --- |
| Windows | `BestClient-windows.zip` |
| Linux | `BestClient-linux.tar.xz` |
| macOS | `BestClient-macos.dmg` |
| Android | `BestClient-android.apk` |

Available packages may vary between releases.

## Build from source

See the [build instructions](docs/BUILDING.md), [Android build guide](docs/BUILDING-android.md) and [contributing guide](docs/CONTRIBUTING.md).

<details>
<summary>Quick build and test commands</summary>

Initialize submodules:

```bash
git submodule update --init --recursive
```

Quick build:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DDEV=ON -DVULKAN=ON
cmake --build build --target everything
```

Enable and run unit tests:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DDOWNLOAD_GTEST=ON -DDEV=ON
cmake --build build --target run_tests
```

Headless test build:

```bash
cmake -S . -B headless -G Ninja -DHEADLESS_CLIENT=ON -DCMAKE_BUILD_TYPE=Debug -DDOWNLOAD_GTEST=ON -DDEV=ON
cmake --build headless --target run_tests
```

</details>

For console variables and defaults, see [config_variables_bestclient.h](src/engine/shared/config_variables_bestclient.h). For server-side name styling, see [Name Styles documentation](docs/NICKSTYLE.md).

## Credits

BestClient builds on [DDNet](https://github.com/ddnet/ddnet) and its upstream Teeworlds community. Some features were adapted from other clients and projects:

- [Entity-Client](https://github.com/FoxNet-DDNet/Entity-Client-DDNet): Physic Balls, Better Spectate and Chat Bubbles.
- [RushieClient](https://github.com/RushieClient/RushieClient-ddnet): Chat Filter, Edge Info, Find Teleport and Find Finish.
- [DDFile Viewer](https://github.com/ddfile/ddfile-viewer): the original map-run Viewer project and DDFile archive integration.

Thanks to our contributors, translators, testers and everyone who helps improve BestClient.

## License

BestClient-authored code is released under the [MIT License](LICENSE).

Upstream DDNet/Teeworlds code, third-party libraries and assets under `data/` remain under their original licenses. See [license.txt](license.txt) and per-directory license files.
