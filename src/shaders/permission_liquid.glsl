// Shared by Skia and Vulkan. Positions are in device pixels, with Y down.
// Distances along the wave are fractions of the height, and what is measured
// against the letters is in `u_unit`, one logical pixel.
//
// The wave spreads from far above the window, so its front is an arc that
// gets flatter on the way. Every point of the card is a spring at rest until
// the front reaches it: the wave drags it along, and it swings back.
const float kOrigin = 1.15;  // how far above the window the wave comes from
const float kSettle = 0.42;  // seconds that a point takes to rest

float squared(float x) { return x * x; }
float bell(float x) { return exp2(-x * x); }
float noise(float2 p) { return fract(52.9829189 * fract(dot(p, float2(0.06711056, 0.00583715)))); }

float roundedDistance(float2 p, float2 extent, float radius) {
    float2 d = abs(p) - extent + radius;
    return length(max(d, float2(0.0))) + min(max(d.x, d.y), 0.0) - radius;
}

// The same for the window, with the continuous corner of the system: an arc of
// a cubic superellipse, one and a half radii long.
float outlineDistance(float2 p, float2 extent) {
    float size = min(1.5 * u_radius, min(extent.x, extent.y));
    float2 d = abs(p) - extent + size;
    float2 q = max(d, float2(0.0));
    return pow(q.x * q.x * q.x + q.y * q.y * q.y, 1.0 / 3.0) + min(max(d.x, d.y), 0.0) - size;
}

// The colour of the light across the window.
float3 hueAt(float x) {
    return mix(mix(u_left, u_middle, smoothstep(0.05, 0.50, x)), u_right, smoothstep(0.50, 0.95, x));
}

// When the front gets to a height, in seconds: the inverse of the critically
// damped spring 1 - (1 + z) exp(-z), by a fixed point that converges in three
// turns to less than a millisecond.
float arrival(float height) {
    float x = clamp((height - u_spring.x) / u_spring.y, 0.0, 0.985);
    float u = -log(1.0 - x);
    float z = u + sqrt(2.0 * u);
    z = u + log(1.0 + z);
    z = u + log(1.0 + z);
    z = u + log(1.0 + z);
    return z / u_spring.z;
}

// The card out of focus: 0 sharp, 1 fine, 2 soft, 3 deep.
float4 focusAt(float2 p, float level) {
    float4 near = mix(readCard(p), readFine(p), min(level, 1.0));
    float4 far = mix(readSoft(p), readDeep(p), clamp(level - 2.0, 0.0, 1.0));
    return mix(near, far, clamp(level - 1.0, 0.0, 1.0));
}

// Motion blur: nine taps along the movement, each one wider than half the
// gap, so a letter becomes a streak and not nine letters. Red comes late and
// blue early; the tilt of one side undoes the one of the other.
float4 streak(float2 p, float2 gap, float wide) {
    float4 sum = float4(0.0);
    for (int i = -4; i <= 4; i++) {
        float k = float(i);
        sum += mix(readSoft(p + k * gap), readDeep(p + k * gap), wide)
             * exp2(-0.13 * k * k) * float4(1.0 - 0.19 * k, 1.0, 1.0 + 0.19 * k, 1.0);
    }
    return sum / 5.5843;
}

float4 reveal(float2 p) {
    float4 base = readCard(p);
    if (base.a <= 0.0) return base;
    float2 uv = p / u_resolution;
    float2 way = p - float2(0.5 * u_resolution.x, -kOrigin * u_resolution.y);
    float far = length(way);
    way /= far;
    float height = far / u_resolution.y - kOrigin
                 + 0.012 * sin(3.6 * uv.x + 4.0 * u_time + 1.9) + 0.003 * sin(11.0 * uv.x - 8.0 * u_time);
    float d = height - u_front;             // positive: the wave is still to come
    float age = u_time - arrival(height);   // seconds since it passed
    if (age >= kSettle && d < -0.70) return base;

    // The rim has nothing written on it and keeps its pixels and outline.
    float2 extent = 0.5 * u_resolution;
    float edge = -outlineDistance(p - extent, extent) / u_unit;
    // How much of the pixel is inside the window, corners included.
    float inside = clamp(base.a / max(u_panel.a, 0.001), 0.0, 1.0);
    float inner = smoothstep(4.0, 12.0, edge);
    float4 seen = mix(base, u_panel, inner);

    float shown = smoothstep(-0.060, 0.030, age);
    if (shown > 0.0 && age < kSettle) {
        // The swing of the spring: one at the crest, a little past the place
        // where it rests, and still.
        float t = max(age, 0.0);
        float rest = 1.0 - smoothstep(0.24, kSettle, t);
        float swing = exp(-9.0 * t) * (cos(12.5 * t) + 0.50 * sin(12.5 * t)) * rest;
        float2 q = p - way * u_unit * (30.0 * swing + 9.0 * (d / 0.06) * bell(d / 0.06));
        q.x -= (p.x - extent.x) * 0.055 * swing;
        q = clamp(q, float2(14.0 * u_unit), u_resolution - 14.0 * u_unit);

        float level = 3.0 * exp(-t / 0.095) * rest;
        float4 card = focusAt(q, level);
        float trail = exp(-t / 0.080) * rest;
        if (trail > 0.02) {
            float4 drawn = streak(q, way * u_unit * 7.5 * trail, clamp(1.9 * trail - 0.35, 0.0, 1.0));
            card = mix(card, drawn, smoothstep(0.02, 0.35, trail));
        }
        seen = mix(seen, mix(base, card, inner), shown);
    } else if (age >= kSettle) {
        seen = base;
    }
    if (u_light <= 0.0) return seen;

    // The light in the crest: a tube with a white heart, a body with the
    // colour, and a long aura over what it has just crossed.
    float ahead = step(0.0, d);
    float heart = bell(d / mix(0.056, 0.036, ahead));
    float body = bell(d / mix(0.125, 0.070, ahead));
    float aura = mix(exp(d / 0.150), bell(d / 0.105), ahead) * smoothstep(-0.70, -0.40, d);
    float3 hue = hueAt(uv.x + 0.05 * sin(6.0 * u_time + 3.0 * uv.y));
    // It is not even: a highlight slides across while the wave goes down.
    float gloss = 0.55 + 0.45 * bell((uv.x - 0.20 - 0.60 * u_front) / 0.40);
    // The rim of the glass catches it before and after the crest.
    float rim = exp2(-max(edge - 0.4, 0.0) / 1.5) * bell(d / 0.24) + exp2(-edge / 7.0) * body * 0.35;
    // Dust in the light, a few points that twinkle.
    float2 cell = floor(p / (u_unit * 23.0));
    float2 seed = float2(noise(cell * 7.13), noise(cell * 3.71 + 19.0));
    float2 star = (cell + 0.15 + 0.7 * seed) * u_unit * 23.0;
    float dust = step(0.72, noise(cell + 5.0)) * exp2(-squared(length(p - star) / (0.62 * u_unit)))
               * (0.5 + 0.5 * sin(30.0 * u_time + 40.0 * seed.x)) * aura * (1.0 - ahead) * inner;

    float3 shine = mix(hue, float3(1.0), 0.66) * heart * gloss * 0.38
                 + mix(hue, float3(1.0), 0.22) * body * gloss * 0.36
                 + hue * aura * 0.22
                 + mix(hue, float3(1.0), 0.55) * (rim * 0.50 + dust * 0.8);
    shine *= u_light;
    shine += (noise(p) - 0.5) / 170.0 * step(0.004, shine.g); // no bands in the soft part
    shine = clamp(shine, float3(0.0), float3(1.0));

    // Light covers the glass: the desktop shows less where it is bright.
    float alpha = seen.a + max(inside - seen.a, 0.0) * max(shine.r, max(shine.g, shine.b));
    float3 lit = seen.rgb + shine * (alpha - seen.rgb);
    // White on white says nothing. On a light card the crest is seen by its
    // colour and by a soft shade at its sides, as in a drop of water.
    float shade = (0.085 * bell((d - 0.090) / 0.065) + 0.050 * bell((d + 0.150) / 0.100)) * u_light;
    float tint = (0.40 * aura + 0.34 * body) * (1.0 - 0.55 * heart) + 0.16 * rim;
    float3 dyed = seen.rgb * (1.0 - (1.0 - hue) * min(tint, 1.0) * u_light) * (1.0 - shade * clamp(edge / 6.0, 0.0, 1.0));
    float white = clamp(0.62 * heart * gloss + 0.34 * body * gloss + 0.30 * rim, 0.0, 1.0) * u_light;
    dyed += mix(hue, float3(1.0), 0.80) * white * (alpha - dyed);
    return float4(clamp(mix(dyed, lit, u_dark), float3(0.0), float3(alpha)), alpha);
}

// The primary action under the pointer: the same light behind the accent and
// along the lower lip. The label keeps its own colour.
float4 illuminate(float2 p, float4 col) {
    float2 extent = 0.5 * (u_button.zw - u_button.xy);
    float2 local = p - (u_button.xy + extent);
    float h = max(extent.y, 1.0);
    float sd = roundedDistance(local, extent, h) / h; // 0 on the outline
    if (sd >= 1.0) return col;

    float y = local.y / h;
    float dx = (local.x - (2.0 * u_pointer - 1.0) * extent.x) / (3.4 * h);
    float spot = exp2(-dx * dx);
    float wide = exp2(-0.10 * dx * dx);
    float low = smoothstep(-0.35, 1.0, y);

    // Dark enough for a white label, whatever the colour is.
    float3 hue = hueAt(0.5 + 0.5 * local.x / extent.x);
    float3 deep = mix(u_accent, hue, 0.42);
    deep *= min(1.0, 0.36 / max(dot(deep, float3(0.30, 0.59, 0.11)), 0.001));
    deep = mix(deep, mix(hue, float3(1.0), 0.45), spot * smoothstep(0.50, 1.0, y));
    float label = clamp(dot(col.rgb - u_accent, 1.0 - u_accent)
                        / max(dot(1.0 - u_accent, 1.0 - u_accent), 0.001), 0.0, 1.0);
    float inside = 1.0 - smoothstep(-0.03, 0.045, sd);
    float body = (0.26 + 0.36 * low * wide + 0.24 * spot * low) * (1.0 - label);
    float3 pill = mix(col.rgb, deep * col.a, body);
    // Two lips of glass: a thin one above, and one that follows the pointer.
    float lip = exp2(-70.0 * (sd + 0.07) * (sd + 0.07)) * (1.0 - label);
    float3 bright = mix(hue, float3(1.0), 0.50);
    pill += bright * mix(0.26, 0.22 + 0.62 * spot, low) * lip * (col.a - pill);

    float halo = exp2(-5.5 * sd * sd) * (1.0 - smoothstep(0.55, 1.0, sd)) * (0.16 + 0.20 * wide * low + 0.18 * spot * low);
    float3 around = mix(col.rgb * (1.0 - (1.0 - hue) * halo * 1.3),
                        col.rgb + hue * halo * (col.a - col.rgb), u_dark);
    col.rgb = mix(col.rgb, mix(around, pill, inside), u_hover);
    return col;
}
