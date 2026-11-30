#pragma once

#include <chrono>
#include <deque>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <GLES3/gl32.h>

#include <hyprland/src/helpers/math/Math.hpp>
#include <hyprland/src/helpers/memory/Memory.hpp>
#include <hyprland/src/desktop/DesktopTypes.hpp>

#include "hyprversion.hpp"

#include "CursorTheme.hpp"

class CEventLoopTimer;

namespace Render {
    class ITexture;
}

using TrailClock = std::chrono::steady_clock;

// Draws the glowing trail and (optionally) replaces the arrow cursor with an osu!-style circle.
class CCursorTrail {
  public:
    CCursorTrail()  = default;
    ~CCursorTrail() = default;

    // input side
    void onPointerMoved();
    void onPointerButton(bool pressed);
    void onCursorShape(const std::string& shape); // theme cursor by name (left_ptr, text, ...)
    void onCursorClientSurface(bool visible);     // app supplied its own cursor image (or hid it)
    void preloadKeptImages();                     // read the cursor_keep shapes from the theme now

    // render side (render-stage listener, GL context is current)
    void onRenderLastMoment(CTRenderCtx& ctx, PHLMONITOR monitor);
    void onRenderPost(PHLMONITOR monitor);

    // sakura petals (Petals.cpp): drawn right after the wallpaper, so windows and bars cover them
    void onRenderPostWallpaper(CTRenderCtx& ctx, PHLMONITOR monitor);
    void drawPetals(CTRenderCtx& ctx, PHLMONITOR monitor);
    // petals resting on top of windows: drawn right after the windows, under bars and overlays
    void onRenderPostWindows(CTRenderCtx& ctx, PHLMONITOR monitor);
    void drawLandedPetals(CTRenderCtx& ctx, PHLMONITOR monitor);
    void stopPetals();

    // called by the pass elements
    void drawTrail(CTRenderCtx& ctx, PHLMONITOR monitor);
    void drawCursor(CTRenderCtx& ctx, PHLMONITOR monitor);
    void drawTextCursor(CTRenderCtx& ctx, PHLMONITOR monitor);

    // applies the damage scheduled by queueDamage()
    void flushDamage();

    // releases GL objects, must be called with a current GL context (plugin exit)
    void destroyGL();

    void clear();

  private:
    struct SSample {
        Vector2D               pos;   // global layout coordinates
        TrailClock::time_point time;
        float                  speed; // smoothed px/s at this sample
    };

    struct SPoint {
        Vector2D pos;
        float    t;     // normalized age, 0 = head, 1 = end of life
        float    speed; // smoothed px/s
    };

    struct SVertex {
        float x, y; // monitor-local pixel coords
        float a, b; // trail: age / side   circle: local uv
    };

    struct SProgram {
        GLuint                     id = 0;
        std::vector<GLint>         loc;
        GLint                      operator[](size_t i) const {
            return loc[i];
        }
    };

    // trail state
    std::deque<SSample> m_samples;
    float               m_smoothedSpeed = 0.F;
    std::vector<SPoint> m_points;
    bool                m_hadTrail = false;

    // cursor state
    enum eShape : uint8_t {
        SHAPE_NORMAL = 0, // arrow, resize, move, app-supplied images, ...
        SHAPE_LINK,       // pointer / hand: something clickable → circle grows a bit
        SHAPE_TEXT,       // I-beam: real cursor stays, trail pauses
        SHAPE_KEEP,       // cursor_keep (crosshair, ...): real cursor stays right away, trail pauses
    };
    eShape                 m_shape = SHAPE_NORMAL;
    bool                   m_appHidCursor    = false; // app set an empty cursor (games while playing)
    TrailClock::time_point m_textSince{};             // when the cursor turned into the I-beam
    bool                   m_noCursorDrawn   = false; // last frame on the pointer's monitor had no cursor
    int                    m_buttonsDown   = 0;
    float                  m_clickScale    = 1.F;
    TrailClock::time_point m_lastAnimTick{};
    bool                   m_cursorDrawnThisFrame = false;

    // apps that send a theme cursor as an image (slurp's crosshair): compare it with the
    // cursor_keep shapes of the theme, once per new image
    bool                   m_clientCursor   = false; // current cursor is an image from the app
    bool                   m_analyzePending = false;
    void*                  m_analyzedTex    = nullptr;
    CCursorThemeImages     m_keepImages;
    GLuint                 m_readFbo = 0, m_readTex = 0, m_copyProg = 0;
    Vector2D               m_readTexSize;
    std::vector<uint8_t>   m_readScratch;
    std::string            m_debugRead; // what matchesKeptImage saw, for cursortrail:debug
    bool                   m_readEmpty   = false; // last readback had no visible pixel
    int                    m_readRetries = 0;
    int                    m_recheckFrames = 0;   // frames left to look at a new app cursor again

    // the last kept cursor image, shown a bit longer after it's gone (cursor_keep_linger)
    SP<Render::ITexture>   m_keptTex;
    Vector2D               m_keptHotspot;
    float                  m_keptScale = 1.F;
    TrailClock::time_point m_lingerUntil{};
    void                   rememberKeptCursor();
    void                   leaveKeep();       // shape switches away from a kept one → start lingering
    bool                   lingering() const;
    std::string            m_lastDebugMsg;

    // damage tracking (global logical coords)
    CBox m_trailBox, m_cursorBox, m_lastDamaged;
    bool m_damageQueued = false;

    // GL
    SProgram           m_trailProg, m_circleProg, m_contrastProg, m_textProg;
    GLuint             m_vao = 0, m_vbo = 0; // one quad buffer for everything
    std::vector<float> m_ptsScratch;         // trail points for the uniform array
    std::vector<float> m_coreScratch;        // core radius per trail point
    bool                 m_glFailed = false;
    // blend = auto: copy of the screen under the trail
    GLuint               m_bgTex = 0, m_bgFbo = 0;
    int                  m_bgW = 0, m_bgH = 0;
    GLenum               m_bgFormat = 0;
    bool                 m_bgFailed = false;
    bool                 grabBackground(CTRenderCtx& ctx, PHLMONITOR monitor, float x1, float y1, float x2, float y2, float rect[4], float maxUV[2]);
    std::vector<SVertex> m_vertexScratch;

    // ── sakura petals (Petals.cpp) ──
    struct SPetal {
        float    a = 0, b = 0, c = 0; // the site's three pseudo-random values
        Vector2D off, vel;            // wind: offset (logical px) and its velocity (px/s)
        float    spinOff = 0.F;       // extra spin from gusts, degrees
        long     cycle   = -1;        // fall cycle, wind resets when a petal starts over
        long     landed  = -2;        // the cycle in which it landed on a window: hidden until the next
        double   prevBottom = 0.0;    // lower edge last frame (global y), for landing
        bool     hasPrev    = false;
    };
    struct SPetalPose {
        Vector2D center; // global logical px
        float    w = 0, h = 0, rot = 0, squash = 1, opacity = 1, blur = 0;
        float    variant = 0; // lotus: petal count + phase (see PETAL_FRAG)
    };
    // a petal lying on a window's top edge, or sliding / blown off it
    struct SLandedPetal {
        PHLWINDOWREF           window;
        double                 relX = 0, lift = 0;  // center: window left + relX, top edge - lift
        float                  w = 0, h = 0, rot = 0, squash = 1, opacity = 1, blur = 0, variant = 0;
        TrailClock::time_point at{};
        double                 rest = 8.0;          // seconds before it slides off
        bool                   loose = false;       // sliding / blown off: moves freely and fades
        Vector2D               pos, vel;            // while loose: center (global) and velocity
        float                  spin = 0.F;          // while loose: rad/s
        double                 fade = 1.0;          // while loose: 1 → 0
    };
    struct SPetalField {
        std::vector<SPetal>    petals;
        std::vector<SLandedPetal> landed;
        std::vector<PHLWINDOWREF> stack;  // windows on screen, bottom → top (this frame)
        TrailClock::time_point lastLanded{};
        int                    style = -1; // petals_style the landed ones were made with
        Vector2D               pos, size; // monitor box, logical
        float                  scale = 1.F;
        bool                   paused = false;
        TrailClock::time_point last{};
    };
    std::unordered_map<std::string, SPetalField> m_petalFields; // by monitor name
    SProgram                                     m_petalProg;
    SP<CEventLoopTimer>                          m_petalTimer;
    std::vector<CBox>                            m_petalDamaged; // global boxes drawn last time
    Vector2D                                     m_petalMouse;
    TrailClock::time_point                       m_petalMouseAt{};
    TrailClock::time_point                       m_petalEpoch = TrailClock::now();
    std::vector<float>                           m_petalShape, m_petalLook;

    SPetalPose petalPose(const SPetal& p, const SPetalField& f, double t) const;
    void       petalsLand(SPetalField& f, PHLMONITOR monitor, double t, TrailClock::time_point now);
    SPetalPose landedPose(const SLandedPetal& l) const;
    void       drawPetalBatch(CTRenderCtx& ctx, PHLMONITOR monitor, const std::vector<SPetalPose>& poses);
    void       petalsWind(const Vector2D& pos, TrailClock::time_point now);
    void       petalsTick();
    void       armPetalTimer();
    bool       ensurePetalGL();

    void                 prune(TrailClock::time_point now);
    void                 buildPoints(TrailClock::time_point now);
    void                 updateCursorBox();
    void                 tickClickAnimation();
    bool                 clickAnimating() const;
    float                targetScale() const;
    bool                 textMode() const;
    bool                 textPending() const; // over text, dwell delay not reached yet
    bool                 cursorHidden() const; // app hid it, Hyprland hid it, or no cursor was drawn
    float                halfWidthAt(const SPoint& p) const;
    float                glowFactor() const;
    float                cursorOuterRadius() const; // incl. glow & max click scale, logical px
    bool                 fullscreenOn(PHLMONITOR monitor) const;
    std::vector<std::string> keptShapes() const;   // cursor_keep, split
    void                 analyzeClientCursor();     // client image = one of the kept shapes?
    bool                 matchesKeptImage(const SP<Render::ITexture>& tex);
    bool                 readClientCursorShm(int& w, int& h); // app's cursor pixels from Hyprland's CPU copy → m_readScratch
    bool                 wantCircle(PHLMONITOR monitor) const;
    bool                 wantStyledText(PHLMONITOR monitor) const;
    bool                 ensureGL();
    void                 uploadAndDraw(CTRenderCtx& ctx, PHLMONITOR monitor, const SProgram& prog, GLenum mode);
    void                 queueDamage();
};

inline UP<CCursorTrail> g_trail;
