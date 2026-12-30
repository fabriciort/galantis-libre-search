# Changes

What is new in each version. The packages are in the [releases](https://github.com/fabriciort/galantis-libre-search/releases).

## 0.6.7 · 2026-12-30

**A quiet search.**

- The search makes no sound when it opens, changes and closes, as before 0.6.6. The window that asks about an AppImage keeps its own, which can be turned off in Preferences, Search.
- It can be installed with one command. The script downloads the latest version, confirms its signature, shows what will change and asks before installing.

<p align="center">
  <img src="docs/images/install.webp" width="620" alt="The installation in a terminal: the logo of Galantis Libre Search, what the script does, each check done and the first steps after installing">
</p>

## [0.6.6](https://github.com/fabriciort/galantis-libre-search/releases/tag/v0.6.6) · 2026-12-30

**The search where you want it.**

<p align="center">
  <img src="updates/0.6.6/position.webp" width="620" alt="The bar of the search being dragged over a desktop: the points of the grid appear, and the closest one is outlined">
</p>

- The search opens a little lower, at about a quarter of the height of the screen.
- It opens where it was left, in both styles, also after the computer restarts. Preferences, Appearance, Position: this can be turned off, and a button takes it back to the default place.
- Two ways of moving it. With the magnetic grid, the points of the screen appear while it is held, the closest one pulls it, and it glides there when it is dropped. In the free mode, it stays exactly where it is dropped.
- In the preferences, the place can also be chosen on a picture of the screen, with the pointer or the arrow keys.
- When it is near the bottom of the screen, the search moves up just enough to show the results, and goes back when it closes.
- The search has sounds when it expands, collapses and changes. They can be turned off in Preferences, Appearance.
- The window that asks about an AppImage has a new sound.
- The light of that window follows the wallpaper when it changes while the window is open. The wallpaper is asked to the system, and no longer depends on its settings file.

## [0.6.5](https://github.com/fabriciort/galantis-libre-search/releases/tag/v0.6.5) · 2026-12-30

**A wave of light for the AppImages.**

<p align="center">
  <img src="updates/0.6.5/wave.webp" width="620" alt="The window that asks whether an AppImage may open: a wave of light with the colors of the wallpaper brings its content from top to bottom">
</p>

- The AppImage permission window opens with a wave of light that brings its content from top to bottom. Each line is dragged by the wave, blurs with the movement and swings back to its place like a spring.
- The light of the wave has the colors of the wallpaper. Preferences, Search, AppImages: it can also be white, or have no light and keep only the movement and the blur.
- That window has a sound, which comes with its first frame. It can be turned off in the same place.
- The primary button of that window lights up under the pointer with the same colors, and the light follows it.
- In the Elegant style, that window has rounder corners. In the Modern style, they are still those of the system.
- The buttons to close, minimize and maximize the preferences are where the other windows of the system have them.
- Fixed: the preferences closed when they were opened again while already open. Now the open window comes to the front.

## [0.6.4](https://github.com/fabriciort/galantis-libre-search/releases/tag/v0.6.4) · 2026-12-29

**Preferences that look like the rest of the system.**

<p align="center">
  <img src="updates/0.6.4/preferences.webp" width="620" alt="The Appearance section of the preferences: a small desktop where the search opens, finds and starts an application, and pictures to choose the style and the theme">
</p>

- The preferences follow the settings of the system: colored icons in the sidebar, options in groups with one line each, the title in the header with the arrows to go back and forward, and the page scrolling under it. The glass of the search is still in the sidebar.
- The preview of the search moves: on a small desktop, it opens, finds an application and starts it, with the shapes and the movement of the chosen style. It follows the theme, the blur and the tint as they change, plays when the page opens, when the style changes and under the pointer, and rests the other times.
- The style and the theme are chosen by pictures.
- The allowed AppImages, the ignored folders and types, and the quick keys have pages of their own.
- Ignored folders and types: what was added is in a list, and each item can be removed.
- Every option that is not at its default has a button beside it to take it back. What was saved, and the button to undo it, are in the header.
- Shortcuts: the usual combinations are in a list, and another one is recorded in the same place.
- Keyboard: `Ctrl+F` goes to the field that finds an option, and `Alt` with the left and right arrows goes back and forward.
- New icon, from the new visual identity of Galantis.
- Fixed: `Ctrl+Z` only worked while a control had the focus, so a second undo in a row did nothing.
- Fixed: the files of a downloaded update could be read by the group of the user. Their folder was already closed to everyone else.

## [0.6.3](https://github.com/fabriciort/galantis-libre-search/releases/tag/v0.6.3) · 2026-12-29

**Updates without leaving Search.**

<p align="center">
  <img src="docs/images/update-window.png" width="600" alt="The window that presents a new version, with a picture, what changed and the button to update">
</p>

<p align="center">
  <img src="docs/images/update-preferences.png" width="620" alt="The Updates section of the preferences, with the installed version and the three choices for new versions">
</p>

- Search looks for a new version once a day, downloads it and presents it in a window, with pictures and text about each change. The window installs it, leaves it for later or skips that version.
- Preferences: the new Updates section chooses between installing automatically, downloading and asking, and not looking for updates. It shows the state and checks when asked.
- A version is only installed when it has the signature of the project. The installation is tried first without changing anything, never removes other packages, and puts the previous version back if the new one does not open.
- Who is using the computer installs a signed update without a password. Nobody else can, and nothing but a newer version of this package is accepted.
- After the package is updated, Search is running again right away, instead of only in the next session.
- `galantis-libre-search --version` shows the installed version.
- The package depends on `libssl3t64`, which checks the signatures, and recommends `curl` and `pkexec`, which download and install the updates.

## [0.6.2](https://github.com/fabriciort/galantis-libre-search/releases/tag/v0.6.2) · 2026-12-29

**AppImages open from the search, with your permission.**

<p align="center">
  <img src="docs/images/appimage-open.png" width="527" alt="The window that asks whether an AppImage may open, with the name of the file, its folder and where it was downloaded from">
</p>

<p align="center">
  <img src="docs/images/appimage-list.png" width="620" alt="The list of allowed AppImages in the preferences, each with its icon, its place and a button to remove it">
</p>

- `Enter` on an AppImage opens it. The first time, a window asks for permission. It shows the name of the file, its folder and, when the browser wrote it down, the site it was downloaded from. The answers are to allow and open it, to show it in its folder, or not to open it.
- Allowing an AppImage gives its owner the permission to run it, if the file did not have it. A file that changes, or that loses the permission, has to be allowed again, and the window says that it changed.
- `Ctrl+Enter` shows the folder of an AppImage.
- Preferences: the allowed AppImages are in a list, with their icon, name and place. The permission of each one can be removed, and the removal undone, or all of them at once. The list says when a file changed or is no longer there.
- Preferences: a choice between opening the allowed AppImages and always asking what to do.
- When an AppImage cannot be opened, the window or a notification says why and what to do. Without FUSE, Search asks it to unpack itself instead of mounting its contents.
- This list has the date, the headline and the pictures of each version.

## [0.6.0](https://github.com/fabriciort/galantis-libre-search/releases/tag/v0.6.0) · 2026-12-29

**AppImages in the search.**

<p align="center">
  <img src="docs/images/appimage.png" width="527" alt="Three AppImages left in a folder, with their icons and versions, in the search results">
</p>

- AppImages left in a folder appear as applications, with the name, version and icon that they carry, and are found by the keywords they declare. The ones that already have a shortcut are not repeated.
- AppImages are looked for in the indexed folders, in the personal folder, in `~/Applications` and in `~/AppImages`.
- `Enter` on an AppImage shows the folder where it is. Search does not run it.
- Updating the package, or restarting the search, no longer closes the applications opened from it.
- The package depends on `libsquashfs1`, which reads the contents of an AppImage without running it.

## [0.5.4](https://github.com/fabriciort/galantis-libre-search/releases/tag/v0.5.4) · 2026-12-29

**Light and dark follow the system.**

- Preferences: when the system changes between light and dark, the sidebar and the buttons change with the rest of the window. Their text no longer keeps the colour of the previous mode.
- Elegant style: an open panel follows the change too.

## [0.5.3](https://github.com/fabriciort/galantis-libre-search/releases/tag/v0.5.3) · 2026-12-29

**Icons from the theme of the system.**

- The panel uses the icon theme of the system, in the light and in the dark theme, and follows a change of it. Applications whose icon is only in that theme no longer have the generic icon.
- An application installed while the search is running has its icon as soon as it is in the results, without starting the session again.
- A shortcut whose icon has a file extension, or is the path of a file that is gone, gets the icon with that name in the icon theme.
- An icon that is damaged, or in a format that cannot be drawn, gives way to the generic icon instead of an empty space.

## [0.5.2](https://github.com/fabriciort/galantis-libre-search/releases/tag/v0.5.2) · 2026-12-29

**macOS applications with their own icon.**

<p align="center">
  <img src="docs/images/reef.png" width="527" alt="Ghostty and Rex, two macOS applications installed by Reef, in the search results">
</p>

- Reef applications have their own icon in the results, in the field and in the grid.
- Reef applications are described as macOS applications with their version, instead of by their folder. They appear in their category and are found by the keywords they declare.
- Elegant style: the empty field says “Search” and no longer shows a microphone, because Search has no questions or voice input.

## [0.5.1](https://github.com/fabriciort/galantis-libre-search/releases/tag/v0.5.1) · 2026-12-24

**Sharper on large screens, and preferences like the ones of the system.**

- Modern style: on screens with a scale above 100%, the highlight of the selected result, the filters and the dividers have the right size and place.
- Preferences: the window buttons follow the style chosen in the system, and so do the accent and the fonts, whichever theme is chosen.
- Preferences: the glass is only in the sidebar, with the blur and tint of the search. The content has a solid background, like the settings of the system.
- Preferences: the tint of the dock is read from the right place.

## [0.5.0](https://github.com/fabriciort/galantis-libre-search/releases/tag/v0.5.0) · 2026-12-23

**First public version.**

<p align="center">
  <img src="docs/images/elegant.png" width="600" alt="App grid in the Elegant style">
</p>

- Search for apps from the system, Flatpak, Snap and Reef.
- File search by name and by text content, with filters, thumbnails and a preview.
- System actions, such as locking the screen or emptying the trash, with quick keys.
- Clipboard history.
- Calculations, unit conversions and dictionary.
- Results ordered by similarity and by local usage.
- Two styles, Elegant and Modern, with the glass of the compositor. Its blur and tint can be changed, and the tint can follow the dock.
- English and Brazilian Portuguese, following the system or the choice in the preferences. Plurals, dates, numbers and sizes follow the language.
- Filters, commands and keywords in both languages, whichever is in use.
- Text composed by an input method is shown while it is being composed.
- Preferences for appearance, language, folders, clipboard, privacy and shortcuts.
- Thumbnails and previews made in an isolated process, and an index service without network access.
- Data, settings and shortcut taken over from `cutefish-search`. See [Migration](docs/ARCHITECTURE.md#migration-from-cutefish-search).
