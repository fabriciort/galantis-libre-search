# Visual design

The final values are in `src/elegant_panel.h` (Elegant) and at the top of `src/overlay.cpp` (Modern); if something here differs, the code wins.

| Name in the interface | Value in `config.json` | Code |
|---|---|---|
| Elegant (default) | `golden-gate` | `src/elegant_panel.cpp`, `src/soft_layer.h`, `src/transition.h` |
| Modern | `classic` | `src/overlay.cpp` |

## Shared decisions

- The glass is the compositor's and is **always on**, animations included. The client never replaces it with an opaque background. In the preferences, it is in the sidebar; the content is solid, as in the settings of the system.
- `Space` always types. The preview opens with `Ctrl+Y`.
- Icons are drawn in the project or come from the icon theme of the system, which the panel follows in the light and in the dark theme. An icon that is missing, damaged or in an unknown format gives way to the generic one. When one is missing and the icon folders changed, the theme is read again (`src/icon_file.h`). Applications is a grid of four rounded squares (`src/apps_glyph.h`).
- With the default settings, text has a minimum contrast of 4.5:1 over a background of the same tone as the theme. The glass is translucent: over the opposite tone, the contrast is lower. Text also has room for languages about 40% longer than Portuguese: labels and buttons follow their text, and descriptions wrap.
- Data, keyboard and IPC are in a shared base. Each style only draws.

### Glass

The panels and the preferences ask for the same material, built in `src/glass.cpp`. It repeats the dock's. Its tint is `glass_tint`, from the most transparent glass of the dock to a solid color, or `[Dock] GlassTint` of `~/.config/cutefish/shell.conf` with `follow_dock_tint`. `blend(a, b, c)` interpolates between transparent, default and tinted, and is the default with `glass_tint`.

| Parameter | Value |
|---|---|
| `blurSigma` with `blur_strength` 0 / 16 / 50 / 100 | `0.76` / about `6` / `blend(16, 18, 24)` / `blend(28, 32, 40)` |
| `displacement` | `blend(36, 36, 0)` |
| `saturation` | `blend(1.4, 1.3, 1.0)` |
| `chroma` | `0`: three times fewer texture reads per pixel |
| `bevel` / `depth` / `ior` / `profile` | `14` / `16` / `1.7` / `2.5` |
| `specularIntensity`, `sheen`, `ambientOcclusion` | `0` |

The dock's `blurSigma` (about 0.8) left dense text behind the card too readable. That is why the default here is higher; the measured cost was under 1 frame per second.

The tint has no layer of its own: it is part of the material sent to the compositor.

### Corners

- **Capsules** (pill and round buttons) use a true semicircle. The compositor rounds with a superellipse, which leaves the ends flat. So the capsule goes as a mask (`set_shape`), with `rim = 0`, and the edge is drawn in `paintCapsuleRim`.
- **Cards and panels** use the system's continuous corner, with `rim = 1`.
- Rectangles are aligned to whole pixels before they go to the compositor.

### Animation

`Spring(ω, ζ)` is a damped spring solved exactly in `src/transition.h`. Changing the target midway changes neither position nor speed, so every animation can be interrupted.

On screens of 90 Hz or more, the pace is adaptive:

- after 2 slow frames (more than 1.45 times the period) or 1 dropped, it draws every 2 refreshes;
- after 360 stable ms, it tries the full rate again;
- if it stalls again within 250 ms, it waits twice as long the next time, up to 2 s.

A steady 60 Hz looks smoother than alternating between 8 and 16 ms.

## Elegant

A pill centred at 14% from the top of the screen and a separate card below. The position is not remembered: it always opens in the centre.

The measures are for a 384 × 64 pill and grow with the screen by `min(width × 210 / 990 / 384, height × 0.86 / 467)`. At 2560 × 1440 the pill is 543 px wide and the grid, 853 px.

| Element | Measure |
|---|---|
| Pill | 384 × 64, radius 32 |
| Gap between pill and card | 8, transparent |
| Card radius | 21 |
| Mode menu | 4 rows of 35, margin 10 |
| List | width of the pill, up to 361 high, rows of 42, icon 26 |
| Clipboard | up to 378 high, rows of 46 |
| App grid | 7 columns × 4 rows, 383 high, cell of 80, icon 44 |
| Filter strip | 34 in the list, 38 in the grid |
| Caret | 2 × 20, glow of 10 to 12 px |

| Element (dark theme) | Colour |
|---|---|
| Pill | black, from 82–88% at the top to 34–46% at the bottom |
| Card | `#1E1E22` at 24–34%, lighter than the pill |
| Title / secondary text | white at 95–100% / 38–46% |
| Placeholder | white at 58–62% |
| Divider | white at 10–14% |
| Caret glow | `#CBE2FF` at the top, `#FFF8EC` in the middle, `#FFD699` at the bottom |

The caret blinks in 1 s: 600 ms on, 133 ms fading out, 167 ms off, 100 ms fading in. While an input method is composing, the field's own underlined text and caret show instead.

| Animation | Spring |
|---|---|
| Opening the card | width `(29.5; 0.83)`, height `(23.5; 0.69)`; starts at 67% of the width, blurred |
| Resizing the list | `(19; 0.87)` |
| List → grid | width `(22; 0.82)`, height `(22; 0.88)` |
| Grid → list | `(25; 0.81)` |
| Clipboard | `(25; 0.90)` |
| Closing the card | `(19; 0.87)`; shrinks towards the pill |
| “Show results” button | `(23.5; 0.82)` |
| Question: collapse / expand | `(24; 0.95)` / `(7; 0.66)` |

Content that enters or leaves is blurred by `SoftLayer`, which captures the image once per transition, at 1/3.7 scale.

## Modern

A pill with four round buttons beside it. On typing, everything becomes a single panel. The position is remembered while the resident process is open.

| Element | Measure |
|---|---|
| Collapsed set | 640 × 56: a pill of 376 and 4 buttons of 56, step 66, gap 10 |
| Open panel | 640 wide, radius 22 |
| List row | 55, thumbnail 38, app badge 16 |
| App grid | 5 columns, cell 124 × 96 |
| File grid | 5 columns, cell 124 high, thumbnail 96 × 64 |
| Suggested apps strip | 40 |
| Welcome | 640 × 444 |
| “Indexing…” strip | 30, with a track of 8 |

| Element | Light | Dark |
|---|---|---|
| Pill and buttons | white, 34% → 24% | `#1E2026`, 32% → 22% |
| Divider | text at 14% | text at 14% |
| Filter inside the field | black at 8% | white at 16% |
| Suggested app | white at 55–70% | white at 14% |
| Accent | `#2F80ED` | `#4A96FF` |
| Details | `#15171A` at 58% | white at 56% |

Buttons and panel use the same spring, `(22; 0.84)`.

## Preferences

A window with the header, the colours and the measures of the settings of the system. `src/settings_view.h` has the parts, `src/search_preview.h`, the preview of the search, and `src/settings.cpp`, the sections.

| Part | Background |
|---|---|
| Sidebar, 214 wide and the full height | the glass of the search, under a veil: `#1E1E22` at 45% in the dark theme, `#F8FAFF` at 62% in the light one |
| Page | the background colour of the theme, solid |
| Groups | the second background colour of the theme, radius 12, no border |
| Sidebar without glass in the compositor | the alternate background colour of the theme, solid |

- **Sidebar:** a white glyph on a coloured tile of 24, and the name. Sections of the same family are together, 16 apart from the others.
- **Header, 40 high:** back and forward, the title of the page and, at the right, what was just saved and the button to undo it. The page scrolls under it and is blurred there. What went well leaves after 5 s; a problem stays.
- **Page:** groups with a margin of 24, at most 820 wide and then centred.
- **Row:** the title at the left, a text under it only when it helps, and the control at the right. At least 44 high, and as high as its text needs. A thin line separates the rows. A row with an arrow opens a page inside the section.
- **Default values:** a control that is not at its default has a round button at its left, which takes it back. The place of the button is always kept, so nothing moves.
- **Sliders** say what each end means, and show the value while they are held. They save when released.

### Preview of the search

A small desktop of 204 high, in Appearance, where the search is only shapes: no text, no icon of the system and nothing of the user.

| Part of the story | Time |
|---|---|
| Opening: the search appears, the text is typed, the results come in | 2.4 s |
| Use: two steps down, `Enter`, the application opens and closes | 5.6 s |

- **Elegant:** a pill and a card apart, the glow of the caret and the symbol of the best result in the pill. **Modern:** four buttons go into the pill, which becomes the panel, and the selection turns blue after the first arrow key.
- It plays twice on a visit to the section, and once when the style changes or the pointer enters. It rests with the results open, and rests at once when a value of the glass is moved, the window is not the active one or the page scrolls it away. At rest it draws nothing.
- The desktop is drawn once, sharp and blurred, and the glass is a part of the blurred image. Each frame repaints only what moved.
- **Style and theme:** pictures of 88 × 56, radius 8, with the name under each. The chosen one has a ring of 2.5 in the accent of the system. The arrow keys change it.

The veil keeps the sections readable when what is behind the window has the opposite tone. The glass uses `rim = 0`: the outline is the one that the system gives to every window.

The window buttons, the accent, the fonts and the icons are the ones of the system, and follow it while the window is open. Choosing the light or the dark theme changes only the colours of the mode (`src/system_theme.h`). A text that stays when the mode changes has a colour that follows it (`followingMode` in `src/settings_view.h`), not a fixed one.

## The window of a new version

A window of 640 px (`src/update_view.h`) with the same glass and the same light and dark colours as the one that asks about an AppImage.

- Each change with a picture has a page: the picture in a 16:9 frame, a label (New, Improved or Fixed), a title and a text. The others share the last page.
- The pages follow a spring (`ω = 20`, `ζ = 0.86`). The dots, the arrow keys and two fingers to the side change the page.
- Only the picture of the page in front moves, from its first frame. A page without movement draws nothing.
- The window comes without being asked for, so `Enter` does not install. `Esc` leaves it for later.

## Checking a visual change

```bash
build/overlay --render-states /tmp/states --style golden-gate --language en_US
build/overlay --render-states /tmp/states --style classic --language pt_BR
build/settings --headless --render-dir /tmp/preferences --language pt_BR
```

Without `--language`, they follow the configuration. `--render-size 760 700` captures the preferences in another window size. `--render-theme light` captures them in the light mode, and `--render-theme dark,light` after a change with the window open. Each section and each page inside one has its picture.

These frames do not show the glass, which is the compositor's. To see it, use a Wayland session with a neutral wallpaper and made-up data.
