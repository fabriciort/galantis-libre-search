# Compositor limits and measurements

The glass, the shadow and the outline of the windows belong to `cutefish-compositor`. This document lists the limits that affect Search and how to measure them.

Measured in December 2026 at 2560 × 1440, 119.998 Hz, scale 1, on an AMD Radeon Vega 8, with `cutefish-compositor` 702ac6c and `cutefish-toolkit` 400e09f. The lines cited are from that commit.

## Animation with glass

With the glass on, an animation that changes the outline runs at 60 Hz on a 120 Hz screen. The client spends 0.09 to 1.16 ms of GPU time per frame.

| Scenario | Intervals above 1 frame |
|---|---:|
| Normal | 45.1% |
| No blur in the client | 43.3% |
| No compositor glass | 42.6% |
| Neither | 40.8% |

| Step | No glass, with `set_body_shape` | No glass and no `set_body_shape` | With glass, no `set_body_shape` |
|---|---|---|---|
| Menu | 16.64 ms | 8.32 ms | 16.64 ms |
| Grid | 16.64 ms | 8.32 ms | 16.64 ms |
| List | 16.64 ms | 8.32 ms | 16.64 ms |
| Typing | 16.64 ms | 8.32 ms | 16.64 ms |

Causes:

1. **Shadow of the outline** (`src/decoration/shadow.cpp:205-272`). The cache key is a hash of the points of the shape, which changes on every frame of the spring. The mask is made again on the CPU and sent to the GPU.
2. **Blurred background discarded** (`src/scene/surface_node.cpp:59-66`). `setBackgroundBlur` reports a change whenever the area or the shape changes, even when the background is still.
3. **Mask on the CPU** (`src/render/backdrop_filter.cpp:207-227`, `src/render/shape_mask.cpp:77-85`). Each new shape uploads about 2.2 MB.
4. **Cost of the shader** (`glass_fragment_shader.glsl:83-134`). With `chroma > 0` there are 12 texture reads per pixel, also in the flat area.

The adaptive pace described in [VISUAL.md](VISUAL.md#animation) keeps a steady 60 Hz when 120 Hz cannot be sustained:

| Step | Median interval | 8.3 ms | 16.6 ms | 25 ms or more | Drawing in the client |
|---|---:|---:|---:|---:|---:|
| Open | 8.32 ms | 93.3% | 6.7% | 0% | 1.48 ms |
| Menu | 16.64 ms | 24.3% | 73.0% | 2.7% | 1.53 ms |
| Grid | 16.64 ms | 0% | 59.3% | 40.7% | 1.62 ms |
| List | 16.64 ms | 0% | 67.9% | 32.1% | 1.58 ms |
| Typing | 16.64 ms | 0% | 67.7% | 32.3% | 1.53 ms |
| Close | 16.64 ms | 0% | 100% | 0% | 0.91 ms |
| Total | 16.64 ms | 20.1% | 66.3% | 13.6% | 1.51 ms |

## Corners of capsules

`src/render/shaders/rounded_clip.glsl:12-16` multiplies the radius by 1.5 to make the continuous corner. In a capsule, where the radius is half the height, the curve becomes a superellipse with a straight stretch of about 24 px. `cutefish_surface_blur_v1` has no way to ask for a circular corner.

Search sends the circular mask, with `rim = 0`, and draws the edge. Inset of the edge, divided by the radius, by distance from the centre:

| Distance / radius | Circle | Compositor | With the client's outline |
|---:|---:|---:|---:|
| 0.4 | 0.083 | 0.022 | 0.089 |
| 0.6 | 0.200 | 0.088 | 0.200 |
| 0.8 | 0.400 | 0.286 | 0.400 |

## Other limits

- **Shadow on `wl_subsurface`:** there is none (`src/decoration/shadow_node.cpp:155-198`), so the pill and the card share one surface.
- **Window without `set_body_shape`:** a plain window without decoration gets an outline and a shadow on the whole transparent surface (`src/wm/window_visual_controller.cpp:80-90`).
- **Shadow radius:** limited to 72 px (`src/decoration/shadow.h:35`).
- **Clipboard history:** the compositor's item limit cannot be configured.

## Measuring

```bash
python3 tools/measure_overlay.py build/overlay /tmp/measurement
```

The script opens the overlay with made-up data, goes through the states and writes `callbacks.csv` and `presentation.csv`. In `presentation.csv`, `delta_ns` is the real interval between frames and `skipped` is how many were lost. Only compare intervals within the same animation.

To measure the GPU, build with `-DGALANTIS_SEARCH_GPU_PROBE=ON` and use `--matrix` with `overlay_probe`. Do not keep the raw output of `WAYLAND_DEBUG`: it may contain what was typed.

Without a free screen, use a separate compositor without video, with its own `HOME` and D-Bus. It has no presentation events: only `callbacks.csv` is useful.

```bash
cutefish-compositor --no-drm --no-xwayland --headless-outputs 1 --socket cutefish-test
```
