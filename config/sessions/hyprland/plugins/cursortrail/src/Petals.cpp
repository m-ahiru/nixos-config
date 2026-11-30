// Sakura petals: the falling petals from mahiru.dev, drawn by the compositor right after the
// wallpaper. Windows, bars and widgets are drawn later, so they always cover them.
//
// Motion is the site's CSS, evaluated per frame: a linear fall from above the screen to below
// it, a sideways sway (ease-in-out), and a spin of rotate(θ) + rotateX(φ). On top of that quick
// mouse moves push nearby petals ("wind"), which then drift and slow down again.
//
// Some petals land on the top edge of a window they hit (petals_land), lie there for a while
// (petals_rest) and then slide off. Those are drawn right after the windows, so they sit on
// top of the window they landed on but still under bars and overlays. They ride along when the
// window moves, a quick mouse flick blows them off, and they vanish when the window closes, is
// covered or its workspace goes away.
//
// Petals only cost something while they're visible: a timer moves them at petals_fps and only
// their own small boxes get redrawn. While a window is fullscreen they pause completely.

#if __has_include(<bits/stdc++.h>)
#include <bits/stdc++.h>
#else
#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <string>
#include <vector>
#endif

#include <hyprland/src/includes.hpp>

// same access hack as Trail.cpp (render pass internals), wrapping every header that pulls in Pass.hpp
#define private public
#define protected public
#include <hyprland/src/render/pass/Pass.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/Compositor.hpp>
#include "compat.hpp"
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopTimer.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#ifdef CT_HYPRLAND_056
#include <hyprland/src/desktop/state/WindowState.hpp>
#endif
#ifdef CT_HYPRLAND_057
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#else
#include <hyprland/src/desktop/view/Window.hpp>
#endif
#undef protected
#undef private

#include "Trail.hpp"
#include "TrailPassElement.hpp"
#include "Shaders.hpp"
#include "globals.hpp"

GLuint ctLinkProgram(const char* vert, const char* frag); // Trail.cpp

namespace {
    // the site's pseudo-random generator: rnd(i, k) = |sin(i·k)·43758.5453 mod 1|
    float siteRnd(int i, float k) {
        return std::abs(std::fmod(std::sin(sc<double>(i) * k) * 43758.5453, 1.0));
    }

    double frac(double x) {
        return x - std::floor(x);
    }

    // CSS ease-in-out = cubic-bezier(0.42, 0, 0.58, 1)
    double easeInOut(double x) {
        auto bez = [](double t, double p1, double p2) { return 3 * (1 - t) * (1 - t) * t * p1 + 3 * (1 - t) * t * t * p2 + t * t * t; };
        double t = x;
        for (int i = 0; i < 6; ++i) { // Newton on x(t) = x
            const double dx = 3 * (1 - t) * (1 - t) * 0.42 + 6 * (1 - t) * t * (0.58 - 0.42) + 3 * t * t * (1 - 0.58);
            if (std::abs(dx) < 1e-6)
                break;
            t = std::clamp(t - (bez(t, 0.42, 0.58) - x) / dx, 0.0, 1.0);
        }
        return bez(t, 0.0, 1.0);
    }

    float fv(const SP<Config::Values::CFloatValue>& v) {
        return sc<float>(v->value());
    }

    CHyprColor mixWhite(const CHyprColor& c, double k) {
        return CHyprColor{sc<float>(c.r + (1.0 - c.r) * k), sc<float>(c.g + (1.0 - c.g) * k), sc<float>(c.b + (1.0 - c.b) * k), 1.F};
    }

    struct SGLGuard {
        GLint program = 0, vao = 0, vbo = 0;
        SGLGuard() {
            glGetIntegerv(GL_CURRENT_PROGRAM, &program);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
            glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &vbo);
        }
        ~SGLGuard() {
            glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glBindBuffer(GL_ARRAY_BUFFER, vbo);
            glBindVertexArray(vao);
            glUseProgram(program);
        }
    };

    // ── windows (moved around between Hyprland versions) ──
#ifdef CT_HYPRLAND_056
    const std::vector<PHLWINDOW>& allWindows() {
        return Desktop::windowState()->windows();
    }
#else
    const std::vector<PHLWINDOW>& allWindows() {
        return g_pCompositor->m_windows;
    }
#endif
#ifdef CT_HYPRLAND_057
    bool winFloating(const PHLWINDOW& w) {
        return w->isFloating();
    }
    bool winPinned(const PHLWINDOW& w) {
        return sc<bool>(w->m_state & Desktop::View::WINDOW_STATE_PINNED);
    }
    double winBorder(const PHLWINDOW& w) {
        return w->presentation().borderSize();
    }
    double winRounding(const PHLWINDOW& w) {
        return w->presentation().rounding();
    }
#else
    bool winFloating(const PHLWINDOW& w) {
        return w->m_isFloating;
    }
    bool winPinned(const PHLWINDOW& w) {
        return w->m_pinned;
    }
    double winBorder(const PHLWINDOW& w) {
        return w->getRealBorderSize();
    }
    double winRounding(const PHLWINDOW& w) {
        return w->rounding();
    }
#endif
    bool winShown(const PHLWINDOW& w) {
        return w && w->m_isMapped && !w->isHidden();
    }

    // the window including its border
    CBox winOuterBox(const PHLWINDOW& w) {
        const CBox   b  = w->getWindowMainSurfaceBox();
        const double bd = winBorder(w);
        return {b.x - bd, b.y - bd, b.w + 2.0 * bd, b.h + 2.0 * bd};
    }

    // windows on the monitor in the order Hyprland draws them: tiled (focused last), floating,
    // the special workspace on top, then pinned
    std::vector<PHLWINDOWREF> windowStack(const PHLMONITOR& monitor) {
        std::vector<PHLWINDOWREF> out;
        const auto                focused = Desktop::focusState() ? Desktop::focusState()->window() : nullptr;
        auto                      addWorkspace = [&](const PHLWORKSPACE& ws) {
            if (!ws)
                return;
            PHLWINDOW last;
            for (const auto& w : allWindows()) {
                if (!winShown(w) || w->m_workspace != ws || winFloating(w))
                    continue;
                if (w == focused)
                    last = w;
                else
                    out.emplace_back(w);
            }
            if (last)
                out.emplace_back(last);
            for (const auto& w : allWindows())
                if (winShown(w) && w->m_workspace == ws && winFloating(w) && !winPinned(w))
                    out.emplace_back(w);
        };
        addWorkspace(monitor->m_activeWorkspace);
        addWorkspace(monitor->m_activeSpecialWorkspace);
        for (const auto& w : allWindows())
            if (winShown(w) && winFloating(w) && winPinned(w) && w->m_monitor.lock() == monitor)
                out.emplace_back(w);
        return out;
    }

    // the window drawn on top at pos, if any
    PHLWINDOW windowAt(const std::vector<PHLWINDOWREF>& stack, const Vector2D& pos) {
        for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
            const auto w = it->lock();
            if (winShown(w) && winOuterBox(w).containsPoint(pos))
                return w;
        }
        return nullptr;
    }

    bool lotusStyle() {
        return g_config.petalsStyle->value() == "lotus";
    }

    // same shape as sdLotus in PETAL_FRAG, inside test only
    bool insideLotus(double x, double y, double L, double n, double phase) {
        const double sec = 2.0 * M_PI / n;
        const double a   = std::atan2(y, x) + phase;
        const double da  = a + 0.5 * sec - std::floor((a + 0.5 * sec) / sec) * sec - 0.5 * sec;
        const double r   = std::hypot(x, y);
        if (r < L * 0.17)
            return true;
        auto petal = [&](double ang) {
            const double px = r * std::cos(ang), py = r * std::sin(ang);
            const double t  = std::clamp(px / L, 0.0, 1.0);
            const double W  = L * 0.25;
            const double hw = W * std::sin(M_PI * std::pow(t, 0.72)) + W * 0.22 * (1.0 - t);
            return px <= L && std::abs(py - W * 0.55 * t * t) <= hw;
        };
        return petal(da) || petal(da - (da >= 0 ? sec : -sec));
    }

    // how far the lowest point of a petal lies below its center (shapes as in PETAL_FRAG)
    double petalBottom(float w, float h, float rot, float squash, bool lotus, float variant) {
        const double c = std::cos(rot), s = std::sin(rot);
        const double n = std::max(3.0, std::floor(sc<double>(variant))), phase = (variant - std::floor(sc<double>(variant))) * 2.0 * M_PI / n;
        double       low = 0.0;
        for (int iy = 0; iy <= 24; ++iy) {
            for (int ix = 0; ix <= 24; ++ix) {
                const double x = (ix / 24.0 - 0.5) * w, y = (iy / 24.0 - 0.5) * h;
                if (lotus) {
                    if (!insideLotus(x, y, w * 0.5, n, phase))
                        continue;
                } else {
                    const double e1 = std::pow((x - w * 0.5) / w, 2) + std::pow((y - h * 0.5) / h, 2);
                    const double e2 = std::pow((x + w * 0.5) / w, 2) + std::pow((y + h * 0.5) / h, 2);
                    if (e1 > 1.0 || e2 > 1.0)
                        continue;
                }
                low = std::max(low, s * x + c * y * squash);
            }
        }
        return low;
    }

    constexpr size_t MAX_LANDED     = 24;     // per monitor
    constexpr double SLIDE_FADE     = 1.4;    // s, sliding off after the rest
    constexpr double BLOWN_FADE     = 0.9;    // s, blown off by the mouse
    constexpr double SHAKE_SPEED    = 2200.0; // px/s: a window moved faster than this shakes them off
    constexpr double GRAVITY        = 260.0;  // px/s² while sliding off

    constexpr double WIND_RADIUS    = 170.0;  // logical px around the cursor that a gust reaches
    constexpr double WIND_MIN_SPEED = 250.0;  // px/s: slower mouse moves don't blow anything
    constexpr double WIND_PUSH      = 0.22;   // share of the mouse speed a petal right at the cursor gets
    constexpr double WIND_MAX       = 1800.0; // px/s cap
    constexpr double WIND_DRAG      = 1.4;    // 1/s, how quickly a pushed petal calms down
    // the site's `box-shadow: 0 0 12px` at 35 %, fitted against Chromium's rendering of it
    constexpr double GLOW_SIGMA     = 4.0;    // px
    constexpr double GLOW_ALPHA     = 0.14;
    // the site's `filter: blur(1.5px)`: a gaussian edge is about twice as wide as a smoothstep
    constexpr float  BLUR_EDGE      = 2.0F;
}

// ───────────────────────────── motion ─────────────────────────────────────────

CCursorTrail::SPetalPose CCursorTrail::petalPose(const SPetal& p, const SPetalField& f, double t) const {
    const double speed = std::max(0.1F, fv(g_config.petalsSpeed));
    const double size  = (9.0 + p.b * 12.0) * fv(g_config.petalsSize);

    // fall: linear, starts at -40px, ends 80px below the screen; delay -(b·dur) like the site
    const double dur   = (11.0 + p.c * 10.0) / speed;
    const double shift = p.b * dur;
    const double fallP = frac((t + shift) / dur);

    // sway: -30px → +40px → -30px, ease-in-out per half, same delay as the fall
    const double sway  = (3.0 + p.a * 3.0) / speed;
    const double q     = frac((t + shift) / sway);
    const double sx    = q < 0.5 ? -30.0 + 70.0 * easeInOut(q * 2.0) : 40.0 - 70.0 * easeInOut((q - 0.5) * 2.0);

    // spin: rotate 0 → 160° → 360°, rotateX 0 → 70° → 0, linear per half
    const double spin  = (4.0 + p.c * 5.0) / speed;
    const double r     = frac(t / spin);
    const double rot   = (r < 0.5 ? 160.0 * r * 2.0 : 160.0 + 200.0 * (r - 0.5) * 2.0) + p.spinOff;
    const double rx    = r < 0.5 ? 70.0 * r * 2.0 : 70.0 * (1.0 - (r - 0.5) * 2.0);

    SPetalPose pose;
    if (lotusStyle()) {
        // flowers: bigger and round, 5 or 6 petals, each turned a bit differently
        pose.w       = sc<float>(size * 1.7);
        pose.h       = pose.w;
        pose.variant = sc<float>((p.c < 0.35F ? 5.0 : 6.0) + frac(p.b * 7.31) * 0.999);
    } else {
        pose.w = sc<float>(size);
        pose.h = sc<float>(size * 0.72);
    }
    pose.rot     = sc<float>(rot * M_PI / 180.0);
    pose.squash  = sc<float>(std::cos(rx * M_PI / 180.0));
    pose.opacity = sc<float>((0.55 + p.a * 0.4) * fv(g_config.petalsOpacity));
    pose.blur    = p.c > 0.8F ? 1.5F : 0.F;

    // left edge at a·width, top edge falling; wind on top. Petals blown off the side come back
    // in on the other side.
    const double span = f.size.x + 160.0;
    double       x    = p.a * f.size.x + sx + pose.w * 0.5 + p.off.x + 80.0;
    x                 = x - std::floor(x / span) * span - 80.0;
    const double y    = -40.0 + fallP * (f.size.y + 80.0) + pose.h * 0.5 + p.off.y;

    pose.center = f.pos + Vector2D{x, y};
    return pose;
}

// a quick mouse move pushes the petals near the cursor in its direction
void CCursorTrail::petalsWind(const Vector2D& pos, TrailClock::time_point now) {
    const Vector2D last   = m_petalMouse;
    const auto     lastAt = m_petalMouseAt;
    m_petalMouse          = pos;
    m_petalMouseAt        = now;

    const double wind = fv(g_config.petalsWind);
    if (!g_config.petals->value() || wind <= 0.0 || m_petalFields.empty())
        return;

    const double dt = std::chrono::duration<double>(now - lastAt).count();
    if (dt <= 0.0005 || dt > 0.1)
        return;
    const Vector2D v     = (pos - last) / dt;
    const double   speed = v.size();
    if (speed < WIND_MIN_SPEED)
        return;

    const double t = std::chrono::duration<double>(now - m_petalEpoch).count();
    for (auto& [name, f] : m_petalFields) {
        if (f.paused)
            continue;
        for (auto& l : f.landed) {
            const double d = l.pos.distance(pos);
            if (d >= WIND_RADIUS)
                continue;
            const double k = (1.0 - d / WIND_RADIUS) * (1.0 - d / WIND_RADIUS);
            if (k < 0.15)
                continue; // only a gust right next to it lifts a resting petal
            const Vector2D push = v * (WIND_PUSH * wind * k);
            if (!l.loose) {
                l.loose = true;
                l.fade  = 1.0;
                l.vel   = push;
                l.spin  = sc<float>((v.x >= 0 ? 1.0 : -1.0) * (4.0 + 6.0 * k));
            } else
                l.vel = l.vel + push;
            if (const double sp = l.vel.size(); sp > WIND_MAX)
                l.vel = l.vel * (WIND_MAX / sp);
            l.rest = BLOWN_FADE; // fade time once loose
        }
        for (auto& p : f.petals) {
            if (p.landed == p.cycle)
                continue;
            const double d = petalPose(p, f, t).center.distance(pos);
            if (d >= WIND_RADIUS)
                continue;
            const double k = (1.0 - d / WIND_RADIUS) * (1.0 - d / WIND_RADIUS);
            p.vel          = p.vel + v * (WIND_PUSH * wind * k);
            if (const double s = p.vel.size(); s > WIND_MAX)
                p.vel = p.vel * (WIND_MAX / s);
        }
    }
}

// ───────────────────────────── per frame ──────────────────────────────────────

void CCursorTrail::onRenderPostWallpaper(CTRenderCtx& ctx, PHLMONITOR monitor) {
    if (!monitor)
        return;
    if (!g_config.petals->value()) {
        if (!m_petalFields.empty() || m_petalTimer)
            stopPetals();
        return;
    }

    const auto now  = TrailClock::now();
    auto&      f    = m_petalFields[monitor->m_name];
    const int  want = std::clamp(sc<int>(g_config.petalsCount->value()), 1, MAX_PETALS);
    if (sc<int>(f.petals.size()) != want) {
        // the first monitor gets exactly the site's petals, further ones a different set
        const int seed = sc<int>(std::distance(m_petalFields.begin(), m_petalFields.find(monitor->m_name))) * 97;
        f.petals.resize(want);
        for (int i = 0; i < want; ++i) {
            auto& p = f.petals[i];
            p.a     = siteRnd(i + 1 + seed, 12.9898F);
            p.b     = siteRnd(i + 1 + seed, 78.233F);
            p.c     = siteRnd(i + 1 + seed, 3.7F);
        }
    }
    if (const int style = lotusStyle() ? 1 : 0; style != f.style) {
        f.style = style;
        f.landed.clear();
        for (auto& p : f.petals)
            p.landed = -2;
    }
    f.pos   = monitor->m_position;
    f.size  = monitor->m_size;
    f.scale = sc<float>(monitor->m_scale);

    // a fullscreen window covers the wallpaper anyway: no element, no frames. Not tied to a hidden
    // pointer: Hyprland hides it on key presses (workspace switch) and terminals while typing.
    f.paused = CTCompat::hasFullscreen(monitor->m_activeWorkspace) && !monitor->m_activeSpecialWorkspace;
    if (f.paused) {
        f.last = now;
        for (auto& p : f.petals)
            p.hasPrev = false;
        return;
    }

    // wind: drift and calm down; a petal that starts a new fall forgets it
    const double dt = f.last == TrailClock::time_point{} ? 0.0 : std::clamp(std::chrono::duration<double>(now - f.last).count(), 0.0, 0.1);
    const double t  = std::chrono::duration<double>(now - m_petalEpoch).count();
    f.last          = now;
    const double speed = std::max(0.1F, fv(g_config.petalsSpeed));
    for (auto& p : f.petals) {
        const double dur   = (11.0 + p.c * 10.0) / speed;
        const long   cycle = sc<long>(std::floor((t + p.b * dur) / dur));
        if (cycle != p.cycle) {
            p.cycle   = cycle;
            p.off     = {};
            p.vel     = {};
            p.spinOff = 0.F;
            p.hasPrev = false;
        }
        if (dt > 0.0 && (p.vel.x != 0.0 || p.vel.y != 0.0)) {
            p.off     = p.off + p.vel * dt;
            p.spinOff += sc<float>(p.vel.size() * dt * 0.25);
            p.vel     = p.vel * std::exp(-WIND_DRAG * dt);
            if (p.vel.size() < 1.0)
                p.vel = {};
        }
    }

    f.stack = windowStack(monitor);
    petalsLand(f, monitor, t, now);

    CTCompat::pass(ctx).add(makeUnique<CCursorTrailPassElement>(CCursorTrailPassElement::KIND_PETALS));
    armPetalTimer();
}

// ───────────────────────────── landing ────────────────────────────────────────

// A falling petal whose lower edge crosses the visible top edge of a window this frame may stay
// there. The falling copy is hidden until that petal starts its next fall.
void CCursorTrail::petalsLand(SPetalField& f, PHLMONITOR monitor, double t, TrailClock::time_point now) {
    const double chance = fv(g_config.petalsLand);
    const double rest   = fv(g_config.petalsRest);

    for (size_t i = 0; i < f.petals.size(); ++i) {
        auto& p = f.petals[i];
        if (p.landed == p.cycle)
            continue;
        const auto   pose   = petalPose(p, f, t);
        const double bottom = pose.center.y + pose.h * 0.5;

        if (chance > 0.0 && p.hasPrev && bottom > p.prevBottom && f.landed.size() < MAX_LANDED) {
            const double x = pose.center.x;
            for (const auto& ref : f.stack) {
                const auto w = ref.lock();
                if (!winShown(w))
                    continue;
                const CBox   box = winOuterBox(w);
                const double top = box.y;
                if (!(p.prevBottom < top && bottom >= top))
                    continue;
                // not on the rounded corners
                const double inset = std::max(winRounding(w) + winBorder(w), pose.w * 0.5);
                if (x < box.x + inset || x > box.x + box.w - inset)
                    continue;
                // the edge has to be this window's and visible, and the petal can't be hidden there
                if (windowAt(f.stack, {x, top + 1.0}) != w || windowAt(f.stack, {x, top - 2.0}))
                    continue;
                // the same petal decides the same way every fall, but differently per fall
                if (siteRnd(sc<int>(i) * 131 + sc<int>(p.cycle % 100000) + 7, 4.1F) >= chance)
                    break;

                SLandedPetal l;
                const float  k = siteRnd(sc<int>(i) * 17 + sc<int>(p.cycle % 100000), 9.3F);
                l.window       = w;
                l.w            = pose.w;
                l.h            = pose.h;
                l.opacity      = pose.opacity;
                l.blur         = pose.blur;
                l.variant      = pose.variant;
                const bool lotus = lotusStyle();
                if (lotus) {
                    // a flower lying flat, seen from the front at an angle
                    l.squash = 0.30F + 0.14F * k;
                    l.rot    = (k - 0.5F) * 0.12F;
                } else {
                    // tip to tip horizontal, then a slight random tilt
                    l.squash = 0.36F + 0.22F * k;
                    l.rot    = sc<float>(std::atan2(l.h * l.squash, l.w) + (k - 0.5F) * 0.35F);
                }
                l.lift = petalBottom(l.w, l.h, l.rot, l.squash, lotus, l.variant) - 0.5; // sink in by half a pixel
                l.relX = x - box.x;
                l.pos  = {x, top - l.lift};
                l.at   = now;
                l.rest = rest * (0.5 + siteRnd(sc<int>(i) * 7 + sc<int>(p.cycle % 100000), 2.9F));
                f.landed.push_back(l);
                p.landed = p.cycle;
                break;
            }
        }
        p.prevBottom = bottom;
        p.hasPrev    = true;
    }
}

CCursorTrail::SPetalPose CCursorTrail::landedPose(const SLandedPetal& l) const {
    SPetalPose pose;
    pose.center  = l.pos;
    pose.w       = l.w;
    pose.h       = l.h;
    pose.rot     = l.rot;
    pose.squash  = l.squash;
    pose.blur    = l.blur;
    pose.opacity = sc<float>(l.opacity * std::clamp(l.fade, 0.0, 1.0));
    pose.variant = l.variant;
    return pose;
}

void CCursorTrail::onRenderPostWindows(CTRenderCtx& ctx, PHLMONITOR monitor) {
    if (!monitor || !g_config.petals->value())
        return;
    const auto it = m_petalFields.find(monitor->m_name);
    if (it == m_petalFields.end())
        return;
    auto& f = it->second;
    if (f.paused || f.landed.empty())
        return;

    const auto   now = TrailClock::now();
    const double dt  = f.lastLanded == TrailClock::time_point{} ? 0.0 : std::clamp(std::chrono::duration<double>(now - f.lastLanded).count(), 0.0, 0.1);
    f.lastLanded     = now;

    std::erase_if(f.landed, [&](SLandedPetal& l) {
        if (!l.loose) {
            const auto w = l.window.lock();
            // window gone, on another workspace now, or minimized: the petal goes with it
            if (!winShown(w) || std::ranges::find_if(f.stack, [&](const PHLWINDOWREF& r) { return r.lock() == w; }) == f.stack.end())
                return true;
            const CBox box = winOuterBox(w);
            if (l.relX > box.w)
                return true;
            const Vector2D at{box.x + l.relX, box.y - l.lift};
            // something moved over it: it would show on top of that window, so it's gone
            for (const double dx : {-0.5, 0.0, 0.5})
                if (windowAt(f.stack, {at.x + dx * l.w, box.y + 1.0}) != w || windowAt(f.stack, {at.x + dx * l.w, box.y - l.lift}))
                    return true;
            const double moved = dt > 0.0 ? at.distance(l.pos) / dt : 0.0;
            const double age   = std::chrono::duration<double>(now - l.at).count();
            if (moved > SHAKE_SPEED) {
                // window flung around: the petal flies off
                l.loose = true;
                l.vel   = (at - l.pos) / dt * 0.35;
                l.spin  = sc<float>(l.vel.x >= 0 ? 6.0 : -6.0);
                l.rest  = BLOWN_FADE;
            } else if (age > l.rest) {
                // slides off sideways and drops
                const float k = siteRnd(sc<int>(l.relX * 13.0) + 3, 5.1F);
                l.loose       = true;
                l.vel         = {(k < 0.5F ? -1.0 : 1.0) * (25.0 + 35.0 * k), -8.0};
                l.spin        = sc<float>((k < 0.5F ? -1.0 : 1.0) * 1.5);
                l.rest        = SLIDE_FADE;
            }
            l.pos = at;
            if (!l.loose)
                return false;
        }
        // loose: fly, fall, turn over and fade
        if (dt > 0.0) {
            l.pos  = l.pos + l.vel * dt;
            l.vel  = l.vel * std::exp(-WIND_DRAG * dt) + Vector2D{0.0, GRAVITY * dt};
            l.rot += l.spin * sc<float>(dt);
            l.squash = sc<float>(std::abs(std::cos(std::acos(std::clamp<double>(l.squash, -1.0, 1.0)) + 2.5 * dt)));
            l.fade -= dt / std::max(0.2, l.rest);
        }
        return l.fade <= 0.0;
    });

    if (!f.landed.empty())
        CTCompat::pass(ctx).add(makeUnique<CCursorTrailPassElement>(CCursorTrailPassElement::KIND_PETALS_LANDED));
}

bool CCursorTrail::ensurePetalGL() {
    if (m_petalProg.id)
        return true;
    m_petalProg.id = ctLinkProgram(CURSORCIRCLE_VERT, PETAL_FRAG);
    if (!m_petalProg.id)
        return false;
    m_petalProg.loc.clear();
    for (const char* name : {"uProj", "uFullSize", "uShape", "uLook", "uC0", "uC1", "uC2", "uGlow", "uGlowSigma", "uStyle", "uC3"})
        m_petalProg.loc.push_back(glGetUniformLocation(m_petalProg.id, name));
    return true;
}

void CCursorTrail::drawPetals(CTRenderCtx& ctx, PHLMONITOR monitor) {
    if (!monitor || !g_config.petals->value())
        return;
    const auto it = m_petalFields.find(monitor->m_name);
    if (it == m_petalFields.end() || it->second.paused)
        return;

    const auto&             f = it->second;
    const double            t = std::chrono::duration<double>(TrailClock::now() - m_petalEpoch).count();
    std::vector<SPetalPose> poses;
    poses.reserve(f.petals.size());
    for (const auto& p : f.petals)
        if (p.landed != p.cycle)
            poses.push_back(petalPose(p, f, t));
    drawPetalBatch(ctx, monitor, poses);
}

void CCursorTrail::drawLandedPetals(CTRenderCtx& ctx, PHLMONITOR monitor) {
    if (!monitor || !g_config.petals->value())
        return;
    const auto it = m_petalFields.find(monitor->m_name);
    if (it == m_petalFields.end() || it->second.paused)
        return;

    std::vector<SPetalPose> poses;
    for (const auto& l : it->second.landed)
        poses.push_back(landedPose(l));
    drawPetalBatch(ctx, monitor, poses);
}

void CCursorTrail::drawPetalBatch(CTRenderCtx& ctx, PHLMONITOR monitor, const std::vector<SPetalPose>& poses) {
    if (poses.empty() || CTCompat::renderData(ctx).damage.empty())
        return;
    if (!ensureGL() || !ensurePetalGL())
        return;

    const double scale = monitor->m_scale;
    const double sigma = GLOW_SIGMA * fv(g_config.petalsSize);
    const int    n     = std::min(sc<int>(poses.size()), MAX_PETALS);

    m_vertexScratch.clear();
    m_petalShape.assign(sc<size_t>(n) * 4, 0.F);
    m_petalLook.assign(sc<size_t>(n) * 4, 0.F);

    for (int i = 0; i < n; ++i) {
        const auto&  pose = poses[i];
        const double half = (0.5 * std::hypot(pose.w, pose.h) + 3.0 * sigma + pose.blur + 2.0) * scale;
        const auto   c    = (pose.center - monitor->m_position) * scale;
        const float  x0 = sc<float>(c.x - half), x1 = sc<float>(c.x + half), y0 = sc<float>(c.y - half), y1 = sc<float>(c.y + half);
        const float  u  = sc<float>(i) * 4.F; // petal index rides along in the uv (see PETAL_FRAG)

        m_vertexScratch.push_back({x0, y0, u - 1.F, -1.F});
        m_vertexScratch.push_back({x1, y0, u + 1.F, -1.F});
        m_vertexScratch.push_back({x0, y1, u - 1.F, 1.F});
        m_vertexScratch.push_back({x1, y0, u + 1.F, -1.F});
        m_vertexScratch.push_back({x1, y1, u + 1.F, 1.F});
        m_vertexScratch.push_back({x0, y1, u - 1.F, 1.F});

        m_petalShape[i * 4 + 0] = sc<float>(pose.w * scale);
        m_petalShape[i * 4 + 1] = sc<float>(pose.h * scale);
        m_petalShape[i * 4 + 2] = pose.rot;
        m_petalShape[i * 4 + 3] = pose.squash;
        m_petalLook[i * 4 + 0]  = pose.opacity;
        m_petalLook[i * 4 + 1]  = sc<float>(pose.blur * BLUR_EDGE * scale);
        m_petalLook[i * 4 + 2]  = sc<float>(half);
        m_petalLook[i * 4 + 3]  = pose.variant;
    }

    // the site's gradient: #e6d8ff → #c7aefc → accent, i.e. the accent mixed with white
    const CHyprColor accent{sc<uint64_t>(g_config.petalsColor->value())};
    const auto       c0 = CTCompat::convertColor(ctx, mixWhite(accent, 0.62));
    const auto       c1 = CTCompat::convertColor(ctx, mixWhite(accent, 0.30));
    const auto       c2 = CTCompat::convertColor(ctx, mixWhite(accent, 0.0));
    const auto       c3 = CTCompat::convertColor(ctx, CHyprColor{sc<float>(accent.r * 0.45), sc<float>(accent.g * 0.38), sc<float>(accent.b * 0.55), 1.F});

    SGLGuard guard;
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(m_petalProg.id);
    glUniform4fv(m_petalProg[2], n, m_petalShape.data());
    glUniform4fv(m_petalProg[3], n, m_petalLook.data());
    glUniform3f(m_petalProg[4], sc<float>(c0.r), sc<float>(c0.g), sc<float>(c0.b));
    glUniform3f(m_petalProg[5], sc<float>(c1.r), sc<float>(c1.g), sc<float>(c1.b));
    glUniform3f(m_petalProg[6], sc<float>(c2.r), sc<float>(c2.g), sc<float>(c2.b));
    glUniform1f(m_petalProg[7], sc<float>(GLOW_ALPHA * fv(g_config.petalsGlow)));
    glUniform1f(m_petalProg[8], sc<float>(sigma * scale));
    glUniform1i(m_petalProg[9], lotusStyle() ? 1 : 0);
    glUniform3f(m_petalProg[10], sc<float>(c3.r), sc<float>(c3.g), sc<float>(c3.b));
    uploadAndDraw(ctx, monitor, m_petalProg, GL_TRIANGLES);
}

// ───────────────────────────── frames ─────────────────────────────────────────

// Every 1/petals_fps: redraw where the petals were and where they are now. Only those small
// boxes get damaged, so the rest of the screen isn't repainted.
void CCursorTrail::petalsTick() {
    if (!g_config.petals->value()) {
        stopPetals();
        return;
    }

    const double t     = std::chrono::duration<double>(TrailClock::now() - m_petalEpoch).count();
    const double speed = std::max(0.1F, fv(g_config.petalsSpeed));
    const double sigma = GLOW_SIGMA * fv(g_config.petalsSize);

    std::vector<CBox> boxes;
    for (const auto& [name, f] : m_petalFields) {
        if (f.paused)
            continue;
        for (const auto& l : f.landed) {
            // resting ones only move with their window; loose ones fly
            const double lead = 4.0 + (l.loose ? 0.04 * l.vel.size() + 4.0 : 0.0);
            const double half = 0.5 * std::hypot(l.w, l.h) + 3.0 * sigma + l.blur + 2.0 + lead;
            Vector2D     at   = l.pos;
            if (!l.loose) {
                if (const auto w = l.window.lock(); winShown(w)) {
                    const CBox box = winOuterBox(w);
                    at             = {box.x + l.relX, box.y - l.lift};
                    if (at.distance(l.pos) > 0.5) // moving with the window: where it was, too
                        boxes.emplace_back(l.pos.x - half, l.pos.y - half, half * 2.0, half * 2.0);
                }
            }
            boxes.emplace_back(at.x - half, at.y - half, half * 2.0, half * 2.0);
        }
        for (const auto& p : f.petals) {
            if (p.landed == p.cycle)
                continue;
            const auto pose = petalPose(p, f, t);
            // room for the movement until the frame actually gets drawn
            const double lead = 4.0 + 0.04 * (p.vel.size() + 150.0 * speed);
            const double half = 0.5 * std::hypot(pose.w, pose.h) + 3.0 * sigma + pose.blur + 2.0 + lead;
            boxes.emplace_back(pose.center.x - half, pose.center.y - half, half * 2.0, half * 2.0);
        }
    }

    if (g_pHyprRenderer) {
        for (const auto& b : m_petalDamaged)
            g_pHyprRenderer->damageBox(b);
        for (const auto& b : boxes)
            g_pHyprRenderer->damageBox(b);
    }
    m_petalDamaged = std::move(boxes);

    if (m_petalTimer)
        m_petalTimer->updateTimeout(std::chrono::microseconds(1000000 / std::clamp<int>(sc<int>(g_config.petalsFps->value()), 10, 240)));
}

void CCursorTrail::armPetalTimer() {
    if (m_petalTimer || !g_pEventLoopManager)
        return;
    const auto every = std::chrono::microseconds(1000000 / std::clamp<int>(sc<int>(g_config.petalsFps->value()), 10, 240));
    // go through g_trail instead of capturing `this`, in case the plugin is unloaded meanwhile
    m_petalTimer = makeShared<CEventLoopTimer>(
        std::optional<Time::steady_dur>{every},
        [](SP<CEventLoopTimer>, void*) {
            if (g_trail)
                g_trail->petalsTick();
        },
        nullptr);
    g_pEventLoopManager->addTimer(m_petalTimer);
}

void CCursorTrail::stopPetals() {
    if (m_petalTimer) {
        m_petalTimer->cancel();
        if (g_pEventLoopManager)
            g_pEventLoopManager->removeTimer(m_petalTimer);
        m_petalTimer.reset();
    }
    // one last frame where they were, so nothing stays behind
    if (g_pHyprRenderer)
        for (const auto& b : m_petalDamaged)
            g_pHyprRenderer->damageBox(b);
    m_petalDamaged.clear();
    m_petalFields.clear();
}
