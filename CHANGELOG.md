# Changes

## 0.6.0

- AppImages left in a folder appear as applications, with the name, version and icon that they carry, and are found by the keywords they declare. The ones that already have a shortcut are not repeated.
- AppImages are looked for in the indexed folders, in the personal folder, in `~/Applications` and in `~/AppImages`.
- `Enter` on an AppImage shows the folder where it is. Search does not run it.
- Updating the package, or restarting the search, no longer closes the applications opened from it.
- The package depends on `libsquashfs1`, which reads the contents of an AppImage without running it.

## 0.5.4

- Preferences: when the system changes between light and dark, the sidebar and the buttons change with the rest of the window. Their text no longer keeps the colour of the previous mode.
- Elegant style: an open panel follows the change too.

## 0.5.3

- The panel uses the icon theme of the system, in the light and in the dark theme, and follows a change of it. Applications whose icon is only in that theme no longer have the generic icon.
- An application installed while the search is running has its icon as soon as it is in the results, without starting the session again.
- A shortcut whose icon has a file extension, or is the path of a file that is gone, gets the icon with that name in the icon theme.
- An icon that is damaged, or in a format that cannot be drawn, gives way to the generic icon instead of an empty space.

## 0.5.2

- Reef applications have their own icon in the results, in the field and in the grid.
- Reef applications are described as macOS applications with their version, instead of by their folder. They appear in their category and are found by the keywords they declare.
- Elegant style: the empty field says “Search” and no longer shows a microphone, because Search has no questions or voice input.

## 0.5.1

- Modern style: on screens with a scale above 100%, the highlight of the selected result, the filters and the dividers have the right size and place.
- Preferences: the window buttons follow the style chosen in the system, and so do the accent and the fonts, whichever theme is chosen.
- Preferences: the glass is only in the sidebar, with the blur and tint of the search. The content has a solid background, like the settings of the system.
- Preferences: the tint of the dock is read from the right place.

## 0.5.0

First public version.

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
