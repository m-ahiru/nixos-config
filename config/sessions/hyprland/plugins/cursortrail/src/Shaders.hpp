#pragma once

// GLES 3.0 so it runs on every context Hyprland can create.

// ─────────────────────────────── trail ───────────────────────────────────────
// Single pass, no offscreen buffer: one quad over the trail's bounding box, every fragment
// evaluates the true distance to each capsule (segment) of the resampled trail and keeps the
// MAX contribution. Max instead of sum means overlaps, 180° turns and self-crossings never
// double up or fold; head and tail get round caps. Same vertex shader as the circle.

#define CURSORTRAIL_MAX_POINTS 64

inline constexpr const char* CURSORTRAIL_FRAG = R"glsl(#version 300 es
precision highp float;

#define MAX_POINTS 64

uniform vec4  uPts[MAX_POINTS]; // x, y (monitor px), glow radius (px), age (0 head .. 1 tail)
uniform float uCoreR[MAX_POINTS]; // core radius (px); the glow shrinks towards the head, the core doesn't
uniform int   uCount;
uniform vec3  uHeadColor;
uniform vec3  uTailColor;
uniform float uOpacity;
uniform float uGlow;     // glow strength (0 = none)
uniform float uHot;      // push the core towards white
uniform int   uAdditive;
// blend = auto: the screen under the trail (copied right before drawing, mipmapped), so every
// pixel can pick glow (dark background) or a darker shade of the color (bright background)
uniform int       uAdaptive;
uniform sampler2D uBg;
uniform vec4      uBgRect; // framebuffer px of the copy's origin, 1 / texture size
uniform vec2      uBgMax;  // last usable uv
uniform float     uBgLod;  // mip level: average over a few px so text and edges don't speckle
uniform float     uDarkL;  // luminance of the trail on bright backgrounds

in vec2 vUV; // monitor px

out vec4 fragColor;

float luma(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

// the same hue, saturated and brought down to luminance l: matugen's pastels would turn grey
// if they were only darkened
vec3 deepShade(vec3 c, float l) {
    float mx = max(c.r, max(c.g, c.b)), mn = min(c.r, min(c.g, c.b));
    vec3  hue = mx - mn > 1e-3 ? (c - mn) / (mx - mn) : vec3(1.0); // hue at full saturation, max = 1
    vec3  s   = mix(vec3(1.0), hue, mx - mn > 1e-3 ? 0.8 : 0.0);  // 80 % saturation
    return s * (l / max(luma(s), 0.02));
}

void main() {
    vec4 best = vec4(0.0);
    vec4 over = vec4(0.0); // auto: the same trail with normal blending, for bright backgrounds

    for (int i = 0; i < MAX_POINTS - 1; ++i) {
        if (i >= uCount - 1)
            break;

        vec4  P0 = uPts[i], P1 = uPts[i + 1];
        vec2  AB = P1.xy - P0.xy;
        float L2 = dot(AB, AB);
        float h  = L2 > 1e-6 ? clamp(dot(vUV - P0.xy, AB) / L2, 0.0, 1.0) : 0.0;
        float r  = mix(P0.z, P1.z, h);
        float rc = mix(uCoreR[i], uCoreR[i + 1], h);
        float dp = length(vUV - (P0.xy + AB * h));
        float d  = dp / max(r, 1e-3); // 0 spine .. 1 glow edge

        if (d >= 1.0)
            continue;

        float age  = mix(P0.w, P1.w, h);
        float life = clamp(1.0 - age, 0.0, 1.0);

        float core = 1.0 - smoothstep(rc * 0.45, rc, dp);

        const float K = 5.0;
        float halo = (exp(-d * d * K) - exp(-K)) / (1.0 - exp(-K));
        halo *= uGlow * (0.55 + 0.45 * life);

        float intensity = uAdditive == 1 ? min(core + halo, 1.6) : clamp(core + halo * (1.0 - core), 0.0, 1.0);
        float a         = intensity * pow(life, 1.15) * uOpacity;

        vec3 col = mix(uHeadColor, uTailColor, age);
        col      = mix(col, vec3(1.0), core * uHot * life);

        best = max(best, vec4(col * a, a));
        if (uAdaptive == 1) {
            // on light backgrounds a wide dark halo looks like a smudge: keep it tighter
            float ao = clamp(core + halo * 0.6 * (1.0 - core), 0.0, 1.0) * pow(life, 1.15) * uOpacity;
            over     = max(over, vec4(col * ao, ao));
        }
    }

    if (best.a <= 0.0 && over.a <= 0.0)
        discard;

    if (uAdaptive == 1) {
        vec2  uv  = clamp((gl_FragCoord.xy - uBgRect.xy) * uBgRect.zw, vec2(0.0), uBgMax);
        float bgL = luma(textureLod(uBg, uv, uBgLod).rgb);
        // 0 dark .. 1 bright background. Both looks still read on mid tones, so switch in the middle
        // and quickly: half glow + half dark would cancel out
        float w   = smoothstep(0.47, 0.55, bgL);

        vec3  c    = over.a > 0.0 ? over.rgb / over.a : vec3(0.0);
        vec3  dark = deepShade(c, uDarkL);
        float ao   = over.a * w;

        // premultiplied over: glow adds on dark parts, the dark trail covers bright parts
        fragColor = vec4(best.rgb * (1.0 - w) + dark * ao, ao);
        return;
    }

    // premultiplied; additive keeps the framebuffer alpha untouched
    fragColor = uAdditive == 1 ? vec4(best.rgb, 0.0) : vec4(best.rgb, min(best.a, 1.0));
}
)glsl";

// ───────────────────────── osu!-style circle cursor ─────────────────────────

inline constexpr const char* CURSORCIRCLE_VERT = R"glsl(#version 300 es
precision highp float;

uniform mat3 uProj;
uniform vec2 uFullSize;

in vec2 aPos;  // monitor-local pixels
in vec2 aData; // quad uv in -1 .. 1

out vec2 vUV;

void main() {
    vec3 p      = uProj * vec3(aPos / uFullSize, 1.0);
    gl_Position = vec4(p.xy, 0.0, 1.0);
    vUV         = aData;
}
)glsl";

// Shape library shared by the circle and its contrast pass. Every style fits inside
// uRadius, so size, hover/click scaling and the quad bounds work the same for all of them.
// Distances are in px, negative inside. Prepended to the two shaders below at link time.
inline constexpr const char* CURSORSHAPE_LIB = R"glsl(#version 300 es
precision highp float;

uniform int   uStyle;  // cursor_style
uniform float uRadius; // outer edge of the shape in px
uniform float uRing;   // ring / rim thickness in px

const float NONE = 1e5;
const float PI   = 3.14159265;

float sdCircle(vec2 p, float r) { return length(p) - r; }
float sdRing(vec2 p, float rc, float t) { return abs(length(p) - rc) - t * 0.5; }
float sdBox(vec2 p, vec2 b) {
    vec2 d = abs(p) - b;
    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0);
}
float sdRoundBox(vec2 p, vec2 b, float r) { return sdBox(p, b - r) - r; }
float sdRhombus(vec2 p, float r) { // square turned 45°, corners at r
    vec2 q = vec2(p.x + p.y, p.y - p.x) * 0.70710678;
    return sdRoundBox(q, vec2(r * 0.70710678), r * 0.08);
}
float sdHexagon(vec2 p, float r) { // r = inradius
    const vec3 k = vec3(-0.866025404, 0.5, 0.577350269);
    p = abs(p);
    p -= 2.0 * min(dot(k.xy, p), 0.0) * k.xy;
    p -= vec2(clamp(p.x, -k.z * r, k.z * r), r);
    return length(p) * sign(p.y);
}
float sdStar5(vec2 p, float r, float rf) {
    const vec2 k1 = vec2(0.809016994375, -0.587785252292);
    const vec2 k2 = vec2(-k1.x, k1.y);
    p.x = abs(p.x);
    p -= 2.0 * max(dot(k1, p), 0.0) * k1;
    p -= 2.0 * max(dot(k2, p), 0.0) * k2;
    p.x = abs(p.x);
    p.y -= r;
    vec2  ba = rf * vec2(-k1.y, k1.x) - vec2(0.0, 1.0);
    float h  = clamp(dot(p, ba) / dot(ba, ba), 0.0, r);
    return length(p - ba * h) * sign(p.y * ba.x - p.x * ba.y);
}
// ring cut into n arcs with round ends (exact distance); duty = arc share of each segment
float sdDashRing(vec2 p, float rc, float t, float n, float duty, float phase) {
    float seg = 2.0 * PI / n;
    float ac  = floor((atan(p.y, p.x) + phase) / seg + 0.5) * seg - phase; // nearest arc center
    float ca = cos(PI * 0.5 - ac), sa = sin(PI * 0.5 - ac);
    vec2  q   = vec2(ca * p.x - sa * p.y, sa * p.x + ca * p.y);              // that center → +y
    float ap  = max(seg * duty * 0.5 - t * 0.5 / rc, 0.0);                  // half aperture minus the cap
    vec2  sc  = vec2(sin(ap), cos(ap));
    q.x       = abs(q.x);
    return ((sc.y * q.x > sc.x * q.y) ? length(q - sc * rc) : abs(length(q) - rc)) - t * 0.5;
}
// four arms from r0 to r1, thickness t, round ends
float sdPlus(vec2 p, float r0, float r1, float t) {
    p = abs(p);
    if (p.y > p.x)
        p = p.yx;
    return sdRoundBox(p - vec2((r0 + r1) * 0.5, 0.0), vec2((r1 - r0) * 0.5 + t * 0.5, t * 0.5), t * 0.5);
}

// dA is painted in uColor, dB in uCenterColor on top, dC in uColor on top of that.
void cursorShape(vec2 p, out float dA, out float dB, out float dC) {
    float R = uRadius, T = uRing;
    dA = NONE; dB = NONE; dC = NONE;

    if (uStyle == 1) {        // ring
        dA = sdRing(p, R - T * 0.5, T);
    } else if (uStyle == 2) { // solid
        dA = sdCircle(p, R);
    } else if (uStyle == 3) { // ring + dot
        dA = sdRing(p, R - T * 0.35, T * 0.7);
        dB = sdCircle(p, max(R * 0.28, 1.5));
    } else if (uStyle == 4) { // double ring
        dA = min(sdRing(p, R - T * 0.3, T * 0.6), sdRing(p, R * 0.5, T * 0.6));
        dB = sdCircle(p, max(R * 0.13, 1.2));
    } else if (uStyle == 5) { // bullseye
        dA = sdCircle(p, R);
        dB = dA + T * 0.9;
        dC = sdCircle(p, max(R * 0.3, 1.5));
    } else if (uStyle == 6) { // dashed ring
        dA = sdDashRing(p, R - T * 0.375, T * 0.75, 6.0, 0.62, 0.0);
    } else if (uStyle == 7) { // split ring + dot
        dA = sdDashRing(p, R - T * 0.4, T * 0.8, 4.0, 0.72, PI / 4.0);
        dB = sdCircle(p, max(R * 0.22, 1.5));
    } else if (uStyle == 8) { // crosshair
        dA = sdPlus(p, R * 0.32, R, max(T * 0.6, 1.6));
        dB = sdCircle(p, max(T * 0.4, 1.2));
    } else if (uStyle == 9) { // orb (center → ring color gradient, see main)
        dA = sdCircle(p, R);
    } else if (uStyle == 10) { // diamond
        dA = sdRhombus(p, R);
        dB = dA + T;
    } else if (uStyle == 11) { // hexagon
        dA = sdHexagon(p, R * 0.866);
        dB = dA + T;
    } else if (uStyle == 12) { // rounded square
        dA = sdRoundBox(p, vec2(R * 0.74), R * 0.3);
        dB = dA + T;
    } else if (uStyle == 13) { // star
        dA = sdStar5(vec2(p.x, -p.y), R, 0.5);
        dB = dA + T * 0.75;
    } else if (uStyle == 14) { // scope
        dA = min(sdRing(p, R - T * 0.3, T * 0.6), sdPlus(p, R * 0.3, R * 0.7, max(T * 0.45, 1.4)));
        dB = sdCircle(p, max(R * 0.1, 1.0));
    } else if (uStyle == 15) { // small dot
        dA = sdCircle(p, R * 0.5);
        dB = dA + max(T * 0.5, 1.0);
    } else if (uStyle >= 16) { // gem styles: a flat disc, the look is all color (gemColor)
        dA = sdCircle(p, R);
    } else {                  // 0: classic osu! circle
        dA = sdCircle(p, R);
        dB = dA + T;
    }
}

float cursorSDF(vec2 p) {
    float dA, dB, dC;
    cursorShape(p, dA, dB, dC);
    return min(dA, min(dB, dC));
}
)glsl";

inline constexpr const char* CURSORCIRCLE_FRAG = R"glsl(
// solid osu!-style cursor: shape from cursorShape(), soft glow + shadow around it
uniform vec3  uColor;       // ring + glow
uniform vec3  uCenterColor; // filled center
uniform float uOuter;       // quad half size in px
uniform float uGlow;        // glow strength
uniform float uGlowSize;    // glow reach in px
uniform float uOutline;     // dark edge opacity
uniform float uShadow;      // soft dark halo behind everything (contrast on light backgrounds)
uniform float uShadowSize;  // its reach in px
// cursor_gradient: uColor → uColor2 across the shape, like the trail's head → tail
uniform int   uGradMode;    // 0 off, 1 radial, 2 linear, 3 motion
uniform vec3  uColor2;      // gradient end; the gem styles' second color
uniform vec2  uGradDir;     // linear: towards uColor2; motion: towards the trail (backwards)
uniform float uMotion;      // motion: 0 standing still (radial) .. 1 moving

in vec2 vUV;

out vec4 fragColor;

// ── gem styles (16+): flat disc, colors that glow from inside like a gemstone ──
float gHash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float gNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(gHash(i), gHash(i + vec2(1, 0)), f.x), mix(gHash(i + vec2(0, 1)), gHash(i + vec2(1, 1)), f.x), f.y);
}
float gFbm(vec2 p) {
    float a = 0.5, s = 0.0;
    for (int i = 0; i < 4; ++i) {
        s += a * gNoise(p);
        p *= 2.03;
        a *= 0.5;
    }
    return s;
}
vec3 gSat(vec3 c, float k) { return clamp(mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, k), 0.0, 1.0); }
vec3 gScreen(vec3 a, vec3 b) { return 1.0 - (1.0 - a) * (1.0 - b); }
vec3 gHue(vec3 c, float a) { // rotate the hue a little (YIQ), stays close to the wallpaper's colors
    const mat3 toY = mat3(0.299, 0.596, 0.211, 0.587, -0.274, -0.523, 0.114, -0.322, 0.312);
    const mat3 toR = mat3(1.0, 1.0, 1.0, 0.956, -0.272, -1.106, 0.621, -0.647, 1.703);
    vec3  y = toY * c;
    float h = atan(y.z, y.y) + a, ch = length(y.yz);
    return clamp(toR * vec3(y.x, ch * cos(h), ch * sin(h)), 0.0, 1.0);
}
// matugen's colors range from pale pastel to deep; the gems only take the hue and set their own
// saturation and brightness (those of #b490fc / #f3a6d8), so every palette looks as intended
vec3 gNorm(vec3 c) {
    float mx = max(c.r, max(c.g, c.b)), mn = min(c.r, min(c.g, c.b)), d = mx - mn;
    if (d < 0.02)
        return vec3(mx); // grey stays grey
    float h = mx == c.r ? mod((c.g - c.b) / d, 6.0) : mx == c.g ? (c.b - c.r) / d + 2.0 : (c.r - c.g) / d + 4.0;
    vec3  k = clamp(abs(mod(h + vec3(0.0, 4.0, 2.0), 6.0) - 3.0) - 1.0, 0.0, 1.0); // hue at full saturation
    return 0.97 * mix(vec3(1.0), k, 0.42);
}

vec3 gemColor(vec2 p) {
    vec2  q   = vec2(p.x, -p.y) / uRadius;
    float t   = clamp(length(q), 0.0, 1.0);
    float ang = atan(q.y, q.x);
    vec3  B1 = gNorm(uColor), B2 = gNorm(uColor2);
    vec3  A1 = gSat(B1, 1.9) * 0.92, A2 = gSat(B2, 1.9) * 0.95;
    vec3  A3 = gSat(gHue(mix(B1, B2, 0.5), 0.35), 1.8);
    float cw = smoothstep(0.0, 0.55, t); // the hue sweep fades into a soft middle (no pinch point)
    vec3  conic  = mix(mix(A1, A2, 0.5), mix(A1, A2, 0.5 + 0.5 * sin(ang + 0.8)), cw);
    float swa    = ang + t * 2.0;
    vec3  swirl  = mix(mix(A1, A2, 0.5), mix(A1, A2, 0.5 + 0.5 * sin(swa + 0.8)), cw);
    vec2  sq     = q - vec2(-0.25, -0.2);
    float sheen  = exp(-dot(sq, sq) * 2.4);
    vec3  col;
    if (uStyle == 16) {        // light pool
        col = mix(gScreen(conic, vec3(0.35)), conic, smoothstep(0.0, 0.8, t));
    } else if (uStyle == 17) { // moonstone
        col = gScreen(conic, mix(vec3(1.0), A3, 0.35) * sheen * 0.45);
        col = gScreen(col, A3 * gFbm(q * 2.6 + 3.0) * 0.3);
    } else if (uStyle == 18) { // pool + sheen
        col = mix(gScreen(conic, vec3(0.3)), conic, smoothstep(0.0, 0.8, t));
        col = gScreen(col, mix(vec3(1.0), A3, 0.4) * sheen * 0.35);
    } else if (uStyle == 19) { // soft swirl
        col = mix(gScreen(swirl, vec3(0.3)), swirl, smoothstep(0.0, 0.8, t));
        col = gScreen(col, A3 * (0.5 + 0.5 * sin(swa * 2.0 + 2.0)) * cw * 0.3);
    } else if (uStyle == 20) { // double conic
        vec3 conicB = mix(mix(A3, A1, 0.5), mix(A3, A1, 0.5 + 0.5 * sin(-ang * 2.0 + t * 4.0)), cw);
        col         = gScreen(conic * 0.9, conicB * 0.45);
        col         = mix(gScreen(col, vec3(0.25)), col, smoothstep(0.0, 0.8, t));
    } else if (uStyle == 21) { // moon swirl
        col = gScreen(swirl, mix(vec3(1.0), A3, 0.35) * sheen * 0.4);
        col = gScreen(col, A3 * gFbm(q * 2.2 + vec2(-q.y, q.x) * t * 1.5 + 3.0) * 0.3);
    } else {                   // 22 drifting light
        vec2  s1q = q - vec2(-0.35, -0.3), s2q = q - vec2(0.4, 0.35);
        float s1 = exp(-dot(s1q, s1q) * 3.0), s2 = exp(-dot(s2q, s2q) * 3.5);
        col = gScreen(conic, mix(A2, vec3(1.0), 0.5) * s1 * 0.45);
        col = gScreen(col, mix(A3, vec3(1.0), 0.4) * s2 * 0.4);
    }
    return col * mix(1.0, 0.66, smoothstep(0.55, 1.0, t)); // deeper towards the edge
}

vec3 gradColor(vec2 p) {
    if (uGradMode == 0)
        return uColor;
    float tr = clamp(length(p) / uRadius, 0.0, 1.0);
    float tl = clamp(dot(p, uGradDir) / (2.0 * uRadius) + 0.5, 0.0, 1.0);
    float t  = uGradMode == 1 ? tr : (uGradMode == 2 ? tl : mix(tr, tl, uMotion));
    return mix(uColor, uColor2, smoothstep(0.0, 1.0, t));
}

// premultiplied "over"
void over(inout vec4 dst, vec3 col, float a) {
    dst.rgb = col * a + dst.rgb * (1.0 - a);
    dst.a   = a + dst.a * (1.0 - a);
}

float fill(float d) {
    return 1.0 - smoothstep(-0.8, 0.8, d);
}

void main() {
    vec2  p = vUV * uOuter;
    float dA, dB, dC;
    cursorShape(p, dA, dB, dC);
    float d    = min(dA, min(dB, dC));
    float edge = 1.0 - smoothstep(uOuter - 2.0, uOuter, length(p)); // everything reaches 0 before the quad edge

    vec4 c = vec4(0.0);

    // soft drop shadow first: barely visible on dark, separates the cursor from light backgrounds
    if (uShadow > 0.0 && uShadowSize > 0.0) {
        float s = max(d + uRadius * 0.3, 0.0) / uShadowSize;
        over(c, vec3(0.0), clamp(exp(-s * s * 2.0) * edge * uShadow, 0.0, 1.0));
    }

    // glow around the shape, in the color of the nearest part of it
    vec3 col = uStyle >= 16 ? mix(gNorm(uColor), gNorm(uColor2), 0.5) : gradColor(p);
    if (uGlow > 0.0 && uGlowSize > 0.0) {
        float g = max(d, 0.0) / uGlowSize;
        over(c, col, clamp(exp(-g * g * 2.5) * edge * uGlow * 0.75, 0.0, 1.0));
    }

    // optional dark edge so it stays readable on white
    if (uOutline > 0.0)
        over(c, vec3(0.0), (1.0 - smoothstep(0.0, 1.4, abs(d - 0.7) - 0.3)) * uOutline);

    vec3 colA = uStyle >= 16 ? gemColor(p) : col;
    if (uStyle == 9)
        colA = mix(uCenterColor, col, smoothstep(uRadius * 0.1, uRadius, length(p)));

    over(c, colA, fill(dA));
    over(c, uCenterColor, fill(dB));
    over(c, col, fill(dC));

    fragColor = c;
}
)glsl";

// Second pass for the cursor: a hairline right outside the shape that inverts whatever is
// behind it (blend ONE_MINUS_DST_COLOR, ZERO), so there's always contrast, even on a
// background with the exact ring color. Same vertex shader as the circle.
inline constexpr const char* CURSORCONTRAST_FRAG = R"glsl(
uniform float uOuter;
uniform float uContrast;

in vec2 vUV;

out vec4 fragColor;

void main() {
    float d    = cursorSDF(vUV * uOuter);
    float edge = 1.0 - smoothstep(0.35, 1.15, abs(d - 1.1));
    float k    = edge * uContrast;
    // with blend (ONE_MINUS_DST_COLOR, ONE_MINUS_SRC_ALPHA): out = k*(1-dst) + (1-k)*dst
    fragColor = vec4(vec3(k), k);
}
)glsl";

// ───────────────────────── styled text cursor (I-beam) ──────────────────────
// Same look as the circle (colored rim, light core, glow, shadow) on an I-beam shape built
// from rounded boxes. vUV = px offset from the hotspot (center of the beam).

inline constexpr const char* CURSORTEXT_FRAG = R"glsl(#version 300 es
precision highp float;

uniform vec3  uColor;       // rim + glow
uniform vec3  uCenterColor; // core
uniform float uOuter;       // quad half size in px
uniform vec2  uBar;         // half size of the vertical bar
uniform vec2  uSerif;       // half size of the top/bottom serifs
uniform float uRing;        // rim thickness
uniform float uGlow;
uniform float uGlowSize;
uniform float uShadow;
uniform float uShadowSize;
uniform float uOutline;

in vec2 vUV;

out vec4 fragColor;

float sdBox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float smin(float a, float b, float k) {
    float h = clamp(0.5 + 0.5 * (b - a) / k, 0.0, 1.0);
    return mix(b, a, h) - k * h * (1.0 - h);
}

void over(inout vec4 dst, vec3 col, float a) {
    dst.rgb = col * a + dst.rgb * (1.0 - a);
    dst.a   = a + dst.a * (1.0 - a);
}

void main() {
    vec2  p   = vUV;
    float off = uBar.y - uSerif.y;

    float d = sdBox(p, uBar, min(uBar.x, uBar.y));
    d       = smin(d, sdBox(p - vec2(0.0, off), uSerif, uSerif.y), 1.2);
    d       = smin(d, sdBox(p + vec2(0.0, off), uSerif, uSerif.y), 1.2);

    float aa   = 0.7;
    float edge = 1.0 - smoothstep(uOuter - 2.0, uOuter, max(abs(p.x), abs(p.y)));
    vec4  c    = vec4(0.0);

    if (uShadow > 0.0 && uShadowSize > 0.0) {
        float s = max(d + 1.0, 0.0) / uShadowSize;
        over(c, vec3(0.0), clamp(exp(-s * s * 2.0) * uShadow * edge, 0.0, 1.0));
    }

    if (uGlow > 0.0 && uGlowSize > 0.0) {
        float g = max(d, 0.0) / uGlowSize;
        over(c, uColor, clamp(exp(-g * g * 2.5) * uGlow * 0.75 * edge, 0.0, 1.0));
    }

    if (uOutline > 0.0) {
        float o = 1.0 - smoothstep(0.0, 1.2, abs(d - 0.6) - 0.3);
        over(c, vec3(0.0), o * uOutline);
    }

    over(c, uColor, 1.0 - smoothstep(-aa, aa, d));                 // colored body
    over(c, uCenterColor, 1.0 - smoothstep(-aa, aa, d + uRing));   // light core

    fragColor = c;
}
)glsl";

// ───────────────────────── cursor image readback ─────────────────────────────
// Copies an app's cursor texture 1:1 into our own RGBA8 texture so it can be read back on any
// driver (some can't attach the app's BGRA texture to a framebuffer directly).
inline constexpr const char* CURSORCOPY_VERT = R"glsl(#version 300 es
precision highp float;
in vec2 aPos;  // clip space
in vec2 aData;
void main() {
    gl_Position = vec4(aPos, 0.0, 1.0);
}
)glsl";

inline constexpr const char* CURSORCOPY_FRAG = R"glsl(#version 300 es
precision highp float;
uniform sampler2D uTex;
out vec4 fragColor;
void main() {
    fragColor = texelFetch(uTex, ivec2(gl_FragCoord.xy), 0);
}
)glsl";

// ───────────────────────── sakura petals ─────────────────────────────────────
// Same look as the petals on mahiru.dev: a box with two opposite corners rounded all the way
// (border-radius: 120% 0 120% 0), a 135° gradient from very light over light to the accent
// color, a soft glow like `box-shadow: 0 0 12px` and an optional slight blur. Spin is
// rotate(θ) rotateX(φ) without perspective, i.e. a rotation plus a vertical squash by cos φ.
// All petals of a monitor are one draw call: aData.x carries the petal index (4·i + u).
//
// uStyle 1 draws star-shaped lotus flowers instead: 5–6 pointed, slightly curled petals around a
// dark center with a light dot, accent at the base fading to the pale tint at the tips.
inline constexpr const char* PETAL_FRAG = R"glsl(#version 300 es
precision highp float;

#define MAX_PETALS 64

uniform vec4  uShape[MAX_PETALS]; // w, h (px), rotation (rad), squash (cos φ)
uniform vec4  uLook[MAX_PETALS];  // opacity, blur (px), half quad size (px), lotus: petal count + phase
uniform vec3  uC0;                // gradient start (very light)
uniform vec3  uC1;                // gradient middle (light)
uniform vec3  uC2;                // gradient end (accent)
uniform float uGlow;              // glow strength (site: 0.35)
uniform float uGlowSigma;         // glow softness in px (site: 12px blur → σ 6px)
uniform int   uStyle;             // 0 sakura, 1 lotus
uniform vec3  uC3;                // lotus center (dark accent)

in vec2 vUV;

out vec4 fragColor;

float sdBox(vec2 p, vec2 b) {
    vec2 d = abs(p) - b;
    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0);
}

float erfApprox(float x) { // Abramowitz-Stegun 7.1.26 is overkill here; tanh fit, |err| < 0.01
    return tanh(1.202 * x * (1.0 + 0.0895 * x * x));
}

// iq's ellipse approximation, good enough for a few pixels of falloff
float sdEllipse(vec2 p, vec2 r) {
    float k0 = length(p / r);
    float k1 = length(p / (r * r));
    return k0 * (k0 - 1.0) / max(k1, 1e-5);
}

// lotus: n pointed petals of length L. One petal along +x: distance in px (negative inside),
// t = position along it 0..1, y = across it relative to its half width.
float sdLotusPetal(float r, float da, float L, out float t, out float y) {
    vec2  pp   = r * vec2(cos(da), sin(da));
    t          = clamp(pp.x / L, 0.0, 1.0);
    float W    = L * 0.25;
    float hwid = W * sin(3.14159265 * pow(t, 0.72)) + W * 0.22 * (1.0 - t); // widest early, pointed tip
    float yc   = pp.y - W * 0.55 * t * t;                                    // curled to one side
    y          = yc / max(hwid, 1e-3);
    return max(abs(yc) - hwid, pp.x - L);
}

// the nearest petal and its neighbour (the curl reaches across the sector border), plus the middle
float sdLotus(vec2 q, float L, float n, float phase, out float t, out float y, out float r) {
    float sec = 6.2831853 / n;
    float a   = atan(q.y, q.x) + phase;
    float da  = mod(a + 0.5 * sec, sec) - 0.5 * sec; // angle from the nearest petal's axis
    r         = length(q);
    float t2, y2;
    float d   = sdLotusPetal(r, da, L, t, y);
    float d2  = sdLotusPetal(r, da - sign(da) * sec, L, t2, y2);
    if (d2 < d) {
        d = d2;
        t = t2;
        y = y2;
    }
    return min(d, r - L * 0.17);                     // closed in the middle
}

void main() {
    float idx   = floor((vUV.x + 2.0) / 4.0);
    int   i     = int(idx);
    vec2  uv    = vec2(vUV.x - idx * 4.0, vUV.y);
    vec4  shape = uShape[i];
    vec4  look  = uLook[i];

    vec2  p = uv * look.z;                     // px from the petal's center
    float c = cos(-shape.z), s = sin(-shape.z);
    vec2  q = vec2(c * p.x - s * p.y, s * p.x + c * p.y);
    q.y /= max(shape.w, 0.06);                 // undo the rotateX squash

    float d;
    vec3  col;
    float area = 1.0; // share of the box the shape covers, for the glow
    if (uStyle == 1) {
        float L = shape.x * 0.5, t, y, r;
        float n = floor(look.w);
        d       = sdLotus(q, L, n, fract(look.w) * 6.2831853 / n, t, y, r);
        // accent at the base, pale towards the tips, a lighter midrib
        col     = mix(uC2, uC1, smoothstep(0.08, 0.45, t));
        col     = mix(col, uC0, smoothstep(0.35, 1.0, t) * 0.8);
        col     = mix(col, uC0, (1.0 - smoothstep(0.0, 0.35, abs(y))) * smoothstep(0.15, 0.5, t) * 0.4);
        // dark center with a small light dot
        float cr = L * 0.17;
        col      = mix(uC3, col, smoothstep(cr * 0.75, cr * 1.15, r));
        col      = mix(uC0, col, smoothstep(cr * 0.28, cr * 0.5, r));
        area     = 0.45;
    } else {
        vec2  hw = shape.xy * 0.5;
        // inside the box and inside both corner ellipses (centered on the opposite corners)
        d = max(sdBox(q, hw), max(sdEllipse(q - hw, shape.xy), sdEllipse(q + hw, shape.xy)));
        // 135° gradient across the (unrotated) box, like the CSS linear-gradient
        float t = clamp(dot(q, vec2(0.70710678)) / (0.70710678 * (shape.x + shape.y)) + 0.5, 0.0, 1.0);
        col     = t < 0.45 ? mix(uC0, uC1, t / 0.45) : mix(uC1, uC2, (t - 0.45) / 0.55);
    }

    float aa   = max(fwidth(d), 0.35) + look.y;
    float fill = 1.0 - smoothstep(-aa, aa, d);

    // box-shadow: the whole (small) shape blurred with a gaussian. For a petal only a few px
    // across that spreads the color out a lot, which is why it's so faint on the site: peak =
    // erf over the petal's on-screen width and height, then a gaussian falloff outside.
    float sw   = shape.x / (2.83 * uGlowSigma);
    float sh   = shape.y * max(shape.w, 0.06) / (2.83 * uGlowSigma);
    float cov  = erfApprox(sw) * erfApprox(sh) * area;
    float od   = max(d, 0.0) / uGlowSigma;
    float g    = uGlow * cov * exp(-0.5 * od * od);
    float edge = 1.0 - smoothstep(look.z - 2.0, look.z, max(abs(p.x), abs(p.y)));
    g *= edge;

    // premultiplied: glow under the petal, then the petal; opacity applies to both (CSS opacity)
    vec3  rgb   = uC2 * g * (1.0 - fill) + col * fill;
    float alpha = g * (1.0 - fill) + fill;
    fragColor   = vec4(rgb, alpha) * look.x;
}
)glsl";
