# Architecture

```text
shortcut / command line ──IPC──> galantis-libre-search (resident) ──JSON──> overlay (window)
                                          │
                                          ├── index.db, state.db (SQLite)
                                          └──IPC──> galantis-libre-searchd (index, inotify, thumbnails)
```

| Component | Responsibility | Code |
|---|---|---|
| `galantis-libre-search` | command line and resident process: search, ranking, activation | `controller`, `engine` |
| `overlay` | draws the pill, the cards and the preview; searches nothing | `src/overlay.cpp`, `src/elegant_panel.cpp`, `src/placer.cpp`, `src/placement.h`, `src/glass.cpp` |
| `permission` | the window that asks whether an AppImage may open, gives the permission and opens it | `src/permission.cpp`, `src/permission_view.h`, `appimage_launch` |
| `chime` | the sound of that window, through PipeWire; with `--wake`, only silence that keeps the device awake | `src/chime.cpp`, `src/chime.h` |
| `settings` | the Search Preferences window | `src/settings.cpp`, `src/settings_view.h`, `src/search_preview.h`, `src/position_picker.h`, `src/glass.cpp` |
| `update` | looks for a new version, downloads it and starts its installation; a `systemd --user` timer runs it ([steps](#updates)) | `main_update`, `update`, `release` |
| `update-install` | the only program that runs as root: checks and installs a downloaded version ([limits](SECURITY.md#updates)) | `main_update_install`, `update_install` |
| `update-window` | the window that presents a new version | `src/update_window.cpp`, `src/update_view.h` |
| `galantis-libre-searchd` | index, `inotify` and thumbnail queue; a `systemd --user` service | `daemon`, `indexer`, `thumbs` |
| `/usr/lib/galantis-libre-search/thumbnailer` | reads an image, an application icon, an AppImage, a PDF or a text away from everything else ([limits](SECURITY.md#thumbnails-and-preview)) | `main_thumbnailer`, `appimage`, `isolated`, `preview` |
| `galantis-libre-actions` (optional) | runs custom actions and actions with fields ([contract](#actions-and-galantis-libre-actions)) | another project; here, only `action_service` |
| compositor | glass, global shortcut and clipboard history | another project |

The core is in `src/core/`, in the `search_core` namespace. In `config.json`, `golden-gate` is the Elegant style and `classic` the Modern one.

The product name and the package identifier are the CMake options `GALANTIS_SEARCH_PRODUCT` and `GALANTIS_SEARCH_PACKAGE`, and the version is the one of `project()`. From them come `identity.h`, the services, the menu entry, the catalogs, the icons and the package, in `build/package`. The names below are those of the default values.

## Communication

- One JSON message per line. The resident talks to the overlay through standard input and output.
- The overlay tells the resident where the search was left (`place`), and the resident saves it when `position_remember` is on.
- The overlay asks the session (`org.cutefish.WindowDebug1`) where its own window is and moves it there ([movement](VISUAL.md#position)).
- The sockets are in `$XDG_RUNTIME_DIR`: `galantis-libre-search-ui.sock`, `galantis-libre-search-daemon.sock` and `galantis-libre-search-settings.sock`.
- The resident accepts `op`: `show`, `toggle`, `close`, `reset`, `idle`, `reload_config`, `reload_quick_keys`, `clear_history`, `prune_clipboard`.
- The daemon accepts `cmd`: `ping`, `status`, `reindex`, `reload_config`, `thumb`, `prune_clipboard`, `clear_clipboard`, `vacuum`.
- The access rules are in [SECURITY.md](SECURITY.md).

## Index and search

- The daemon follows changes with `inotify` and scans everything again every 30 minutes.
- Names and pieces of text go to an FTS5 table. PDFs and binaries are indexed by name only.
- The order combines similarity, usage, recency, time of day and earlier choices. Calculations and conversions come first.
- `plocate`, when installed, completes searches by name that have few results.

## Updates

A release on GitHub has the package, `update.json` (version, hash of the package, news and pictures) and `update.json.sig`, its signature. How to make them is in [CONTRIBUTING.md](../CONTRIBUTING.md#releasing-a-version).

1. The timer starts `update` 3 minutes after the session and then every hour. It checks once every 24 hours; without internet, it tries again in the next hour.
2. A newer version is downloaded to the cache, with its pictures and with the package of the installed version, for the way back.
3. With `download`, `update-window` presents it, at most once a day. With `auto`, it is installed when the panel has not been used for 2 minutes, and the window then shows what changed.
4. `update --install` calls `update-install` through `pkexec`. It checks everything again on a copy that only root can change, simulates the installation, installs, and starts the command and the interface to see if they open. If they do not, the previous package is installed again.

`update` writes how far it went in `update-state.json`, and the preferences and the window read it. Only one runs at a time.

The updates exist only in a build with `GALANTIS_SEARCH_UPDATE_KEY`, the public key, and `GALANTIS_SEARCH_RELEASES`, the address. Without the key, the package has no timer, no program that runs as root and no Updates section.

## Languages

The texts use `gettext` through `cutefish::i18n`, like the other Cutefish apps. American English is the source language and the fallback. The template in `po/` is `search.pot`, whatever the package is called. How to translate is in [CONTRIBUTING.md](../CONTRIBUTING.md).

- `ui_language` in `config.json` is `system` or the name of a catalog. The list in the preferences comes from the installed catalogs.
- With `system`, the resident follows the session. The overlay tells it when the language changes (`session_language`), so results and interface never mix languages. The daemon answers with codes, not sentences.
- Filters, commands and keywords (`src/core/filters.cpp`, `src/core/actions.cpp`) work in English and Portuguese in any language. A catalog adds its own words. What goes to the database and to the configuration does not depend on the language.
- `gettext` needs a generated locale other than `C`. On a system that only has `C.UTF-8`, the interface stays in English.

Known limits with Chinese, Japanese and Korean:

- Names are found by any part. Inside files, a word is only found at the start of a run of text, because the FTS5 tokenizer splits at spaces and punctuation.
- Korean names stored in decomposed form (NFD), common in files that come from other systems, are not matched by composed typing.
- The glyphs come from the installed fonts, such as `fonts-noto-cjk`. The package does not require them.

## Command line

| Command | What it does |
|---|---|
| `galantis-libre-search --toggle` | opens or closes, starting the resident if needed |
| `galantis-libre-search --close` | closes |
| `galantis-libre-search --background` | only keeps the resident |
| `galantis-libre-search --settings` | opens the preferences |
| `galantis-libre-search --status` / `--reindex` | shows the index / updates it now |
| `galantis-libre-search --bind` / `--unbind` | registers / removes the global shortcut |
| `galantis-libre-search --release-shortcut` | removes only the shortcut that Search created (used on uninstall) |
| `galantis-libre-search --reset-position` | goes back to the default place |
| `galantis-libre-search --version` | shows the installed version |
| `galantis-libre-search --migrate` | copies the data of `cutefish-search` |
| `galantis-libre-search 'galantis-libre-search://search?q=note&mode=files'` | opens with text and mode |

`galantis-libre-searchd --once` indexes once and exits. The log of a resident started from the command line is in `$XDG_RUNTIME_DIR/galantis-libre-search-ui.log`.

## Files

| Path | Contents |
|---|---|
| `~/.config/galantis-libre-search/config.json` | preferences |
| `~/.config/galantis-libre-search/actions.json` | custom actions, kept for `galantis-libre-actions` |
| `~/.local/share/galantis-libre-search/index.db` | file index |
| `~/.local/share/galantis-libre-search/state.db` | usage, search history, quick keys and allowed AppImages |
| `~/.local/share/galantis-libre-search/clipboard.db` | copied items, only when there is no system history |
| `~/.local/share/galantis-libre-search/update-state.json` | last check, version that is ready and version to skip |
| `~/.cache/galantis-libre-search/updates` | the version that was downloaded, its pictures and the package of the installed one |
| `~/.cache/galantis-libre-search/thumbs` | thumbnails |
| `~/.cache/galantis-libre-search/wallpaper-light.json` | the colours of the current wallpaper, with its path, size and date |
| `~/.cache/galantis-libre-search/app-icons` | icons of Reef applications and AppImages, in 32, 64 and 128 px, and the shortcut inside each AppImage |

`config.json` is optional. The preferences window covers almost everything; these are the keys:

| Key | Default | Use |
|---|---|---|
| `ui_language` | `system` | `system`, `en_US`, `pt_BR` or another installed catalog |
| `visual_style` | `golden-gate` | `golden-gate` (Elegant) or `classic` (Modern) |
| `theme` | `auto` | `auto`, `dark` or `light` |
| `blur_strength` | `16` | blur of the glass, from 0 to 100 |
| `glass_tint` | `35` | tint of the glass, from 0 (most transparent) to 100 (solid) |
| `follow_dock_tint` | `false` | uses the tint of the dock instead of `glass_tint` |
| `apps_view_mode` | `grid` | `grid` or `list`; changes with `Ctrl+L` |
| `position_x`, `position_y` | `0.5`, `0.275` | where the bar is, as a part of the way it can go in the work area: 0 is the left or the top, 1 the right or the bottom |
| `position_screen` | empty | name of the screen; empty is the main one |
| `position_mode` | `grid` | `grid` takes the bar to the closest point when it is moved; `free` leaves it where it is dropped |
| `position_remember` | `true` | keeps the place where the search was left |
| `max_results_per_category` | `6` | from 3 to 20 |
| `indexed_dirs` | the user's folders | empty uses the folders in `user-dirs.dirs` |
| `excluded_dirs`, `excluded_paths`, `excluded_extensions` | lists | a list replaces the whole default |
| `index_hidden_files` | `false` | includes hidden files |
| `index_file_contents` | `true` | indexes the text of files |
| `max_content_file_kb` | `256` | from 16 to 4096 |
| `max_indexed_files` | `120000` | from 1,000 to 500,000 |
| `enable_plocate_fallback`, `enable_reef_apps` | `true` | extra sources |
| `appimage_action` | `open` | what `Enter` does with an allowed AppImage: `open` or `ask` |
| `opening_light` | `wallpaper` | light of the window that asks about an AppImage: colours of the `wallpaper`, `white` or `none` |
| `opening_sound` | `true` | sound of that window |
| `updates` | `download` | new versions: `auto` installs, `download` downloads and asks, `off` does not look for them |
| `enable_clipboard_history`, `max_clipboard_items` | `true`, `200` | clipboard, from 20 to 1,000 |
| `enable_web_search`, `web_search_url` | `true`, DuckDuckGo | the URL must contain `{query}` |
| `enable_dictionary_online` | `true` | online dictionary |
| `save_search_history` | `true` | keeps confirmed searches |
| `simulate_answers` | `false` | only for tests: a fixed sample answer |

`actions.json` belongs to `galantis-libre-actions`: Search does not read, change or delete that file. The format:

```json
[{"id": "custom:1", "name": "Open project", "command": "code ~/Projects/app", "keywords": ["project"], "icon": "utilities-terminal"}]
```

## Actions and galantis-libre-actions

Search only runs simple actions without fields: its own (reindex, preferences, clear the copied history) and the system's (terminal, folders, settings, screenshot, audio, trash, lock, suspend, restart, shut down).

E-mail, actions with fields and custom actions are run by a separate service. For those, Search is only the interface: it finds, fills in the fields, confirms and shows the result. Without the service, those actions do not appear, and their quick keys are kept.

The whole integration is in `src/core/action_service.{h,cpp}`. The tests use a fake service.

### Contract, version 1

The service listens on `$XDG_RUNTIME_DIR/galantis-actions.sock`. Each connection carries one request and one answer, one JSON line each, and the service closes it.

- Every request and every answer has `"v": 1`. An answer of another version counts as no service. The service refuses a version that it does not know.
- Every request has `lang`, the language of the interface, such as `en_US`. Names, labels and messages come in that language, or in English.
- Every answer has `ok`. When it is `false`, `message` says what happened and what to do.
- Unknown fields are ignored, so the contract can grow without a new version.

| `op` | Request | Answer |
|---|---|---|
| `list` | | `actions` |
| `suggest` | `action`, `param`, `text` | `items`: up to 20 texts |
| `run` | `run`, `action`, `values` | `state` and `message` |
| `result` | `run` | `state` and `message` |
| `cancel` | `run` | `state` and `message` |

An action:

```json
{"id": "action:mail", "name": "Send e-mail", "description": "Prepares a message", "icon": "mail-message-new",
 "keywords": ["email"], "confirm": false,
 "params": [{"id": "address", "label": "contact", "prefix": "to", "required": true, "suggest": true}]}
```

- **Identifier:** lowercase letters, digits and `: . _ -`. The quick keys depend on it: `action:mail` is the e-mail, and custom actions use the `id` in `actions.json`. An `id` equal to one of Search's own actions is ignored.
- **Fields:** up to 4, all text. An action with an invalid field or too many fields does not appear.
- **Suggestions:** requested together with the list, with an empty `text`. Search filters them as the person types.
- **Running:** Search creates `run` and sends it only once. The service answers right away and goes on by itself. A repeated `run` does not run again.
- **States:** `running`, `done`, `failed` and `cancelled`. Search asks for the result every 200 ms. Closing Search does not cancel the action, and the result becomes a notification.
- **Cancelling:** the answer carries the real state. If it is too late, it stays `running` or `done`.

**Live detection.** Search checks whether the socket exists on every search. It asks for the list when the socket is new, or when the panel opens and the list is more than 10 seconds old. If the socket goes away, the actions go away on the next search.

**Who connects.** A `0600` socket, in a folder of the user only. Both sides check through the kernel (`SO_PEERCRED`) that the other belongs to the same user. This does not separate programs of the same account. So the service must validate `values` as untrusted text, never join it to a shell command, and confirm by itself what cannot be undone.

**Limits.** Requests up to 1 MB, 200 actions, 2 seconds to answer `run` and 1 second for `result`. After 3 questions without an answer, Search says that the service did not respond.

## Build, test and package

The packages needed are in the [README](../README.md#build).

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
./build/build_deb
```

| Test | Covers |
|---|---|
| `translations` | syntax, plurals and `{name}` variables of the catalogs |
| `texts` | every text is in the template and in Portuguese, and none is fixed in the interface |
| `language` | choice of language, fallback, plurals, numbers, dates, filters in both languages |
| `search` | calculation, configuration, index, ranking, filters, IPC, actions with a fake service, migration |
| `native` | clipboard, `inotify`, overlay protocol |
| `update` | signature and limits of a release, checks, state, installation and the way back, with a fake network and a fake `apt` |
| `install` | the installation script: options, languages, changed or older releases, refusals, failures of `apt` and a script that was cut, with a fake network, `apt` and `sudo` |
| `update_window` | pages, answers and installation in the window of the news |
| `elegant` | springs, geometry and navigation of the Elegant style; input method in both styles |

`native` and `elegant` open the overlay without a screen; its path comes from `GALANTIS_SEARCH_OVERLAY`. `packaging/` holds the templates of the package and `install.sh.in`, the script of the releases that installs it ([what it does](SECURITY.md#installation-script)).

## Performance

Reference measurements (Debian 13, 2,100 entries, 1,000 queries):

| Load | Result |
|---|---:|
| Command line start | 3.5 ms |
| Cold start of the engine | 13.4 ms |
| Full search | 3.5 ms per query |
| Search in the index only | 2.8 ms per query |
| Indexing | 80 µs per entry |
| Peak memory | 11.7 MB |

The limit of the search is SQLite. The animation measurements are in [COMPOSITOR.md](COMPOSITOR.md).

## Migration from cutefish-search

`cutefish-search` is the previous name of the program. On the first run, `src/core/migration.cpp` copies its configuration, databases and thumbnails to the folders above:

- The old folders are only read. Nothing in them is changed or deleted, and a file that already exists in the new folder is never overwritten.
- `blur_strength` `50`, the previous default, becomes `16`. Any other value is kept.
- The databases go through SQLite's backup API and are checked before they count. Each file is written under a temporary name and then renamed, so an interrupted copy can be repeated.
- `migration.json`, in the data folder, marks the end and lists what was copied, kept or skipped. If a file other than the index cannot be copied, Search says so and does not open.
- The old service and resident are stopped, and the old autostart entry is turned off in `~/.config/autostart`.
- The global shortcut moves to the new command with the same keys. Removing `cutefish-search` deletes its shortcut, so `packaging/debian/config.in`, which `apt` runs before removing it, keeps a copy of the keys. `dpkg -i` does not run that step: the shortcut then goes back to `Super+Space`.
