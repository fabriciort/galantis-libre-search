<h1 align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/logo-dark.svg">
    <img src="docs/images/logo-light.svg" width="420" alt="Galantis Libre Search">
  </picture>
</h1>

<p align="center">Native desktop search for CutefishOS.</p>

<p align="center"><b>English</b> · <a href="README.pt-BR.md">Português (Brasil)</a></p>

Press a shortcut, type, and open apps, files, system actions and clipboard items. Written in C++20 with the Cutefish toolkit.

| Elegant (default) | Modern |
|---|---|
| ![App grid in the Elegant style](docs/images/elegant.png) | ![Search field, four mode buttons and app grid in the Modern style](docs/images/modern.png) |

## Features

- **Apps:** system, Flatpak, Snap and Reef. macOS applications installed by Reef show their own icon and version.
- **AppImages:** the ones left in a folder appear with their name, version and icon. `Enter` opens them, after you allow each one, and `Ctrl+Enter` shows the folder. The preferences list the allowed ones, and the permission of each can be removed.
- **Files:** search by name and text content, with thumbnails and preview.
- **Actions:** lock the screen, take a screenshot, empty the trash and more.
- **Clipboard:** find and reuse what you copied.
- **Calculator:** math, unit conversion and dictionary.
- **Updates:** new versions are downloaded and presented in a window with what changed. They can also be installed automatically, or not at all.

<p align="center">
  <img src="docs/images/reef.png" width="527" alt="Ghostty and Rex, two macOS applications installed by Reef, in the search results">
</p>

<p align="center">
  <img src="docs/images/appimage.png" width="527" alt="Three AppImages left in a folder, with their icons and versions, in the search results">
</p>

<p align="center">
  <img src="updates/0.6.5/wave.webp" width="620" alt="The window that asks whether an AppImage may open: a wave of light with the colors of the wallpaper brings its content from top to bottom">
</p>

<p align="center">
  <img src="docs/images/preferences-appimages.png" width="620" alt="The list of allowed AppImages in the preferences, each with its icon, its place and a button to remove it">
</p>

<p align="center">
  <img src="docs/images/news-window.png" width="600" alt="The window that presents a new version, with a picture, what changed and the button to update">
</p>

The index and history stay on your computer. The online dictionary and web search use the internet only when you request them, and Search looks for a new version once a day. All of them can be turned off. See [Security and privacy](docs/SECURITY.md).

## Requirements

Built for CutefishOS. It also runs on Debian 13 (amd64) in a Cutefish Wayland session, with `cutefish-toolkit`, `cutefish-compositor` and `cutefish-core` installed from the [Cutefish repository](https://download.cutefish.org/).

## Install

Download the `.deb` from [Releases](https://github.com/fabriciort/galantis-libre-search/releases) and, in the same folder, run:

```bash
sudo apt install ./galantis-libre-search_0.6.5_amd64.deb
```

Log out and back in, then press `Super+Space`. The next versions arrive in Search itself.

## Shortcuts

| Key | Action |
|---|---|
| `Super+Space` | Open or close (`Alt+Space` if already in use) |
| `Ctrl+1` to `Ctrl+4` | Apps, files, actions, clipboard |
| `Ctrl+0` | Search everything |
| `Enter` | Open |
| `Ctrl+Enter` | Show in folder |
| `Ctrl+Y` | Preview |
| `Tab` | Accept the suggestion |
| `/` | Filter by type |
| `Ctrl+K` | Assign a quick key to an action |
| `?` | Help |
| `Esc` | Go back or close |

Style, language, folders and the global shortcut can be changed in **Search Preferences**.

<p align="center">
  <img src="updates/0.6.4/preferences.webp" width="620" alt="The Appearance section of the preferences: a small desktop where the search opens, finds and starts an application, and pictures to choose the style and the theme">
</p>

## Build

```bash
sudo apt install cutefish-toolkit cutefish-core cmake g++ gettext pkg-config \
  libsqlite3-dev libsquashfs-dev libpipewire-0.3-dev libssl-dev liblzma-dev libegl-dev libgles-dev fonts-inter media-types
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
./build/build_deb
```

The package is written to `dist/`. The tests require the `en_US.UTF-8` locale.

## Documentation

[Architecture](docs/ARCHITECTURE.md) · [Security and privacy](docs/SECURITY.md) · [Visual design](docs/VISUAL.md) · [Compositor](docs/COMPOSITOR.md) · [Changelog](CHANGELOG.md)

Bug reports, code and translations are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

[BSD-3-Clause](LICENSE). Galantis is an independent project, not affiliated with Cutefish.
