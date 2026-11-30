#pragma once

// Small layer over the parts of Hyprland's internals that moved between versions.
// 0.56 moved pointer/cursor/monitor code into namespaces and replaced a few globals
// with accessors, 0.57 moved rendering state into an explicit render context.
// Everything version-specific lives here.

#include "hyprversion.hpp"

#ifdef CT_HYPRLAND_056
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/pointer/PointerManager.hpp>
#include <hyprland/src/pointer/cursor/CursorManager.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#else
#include <hyprland/src/helpers/Monitor.hpp>
#include <hyprland/src/managers/PointerManager.hpp>
#include <hyprland/src/managers/CursorManager.hpp>
#endif
#include <hyprland/src/Compositor.hpp>
#ifdef CT_HYPRLAND_057
#include <hyprland/src/workspace/HLWorkspace.hpp>
#include <hyprland/src/render/Context.hpp>
#else
#include <hyprland/src/desktop/Workspace.hpp>
#endif
#include <hyprland/src/desktop/view/WLSurface.hpp>
#include <hyprland/src/protocols/core/Compositor.hpp>
#include <hyprland/src/protocols/core/Seat.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/OpenGL.hpp>

namespace CTCompat {

#ifdef CT_HYPRLAND_056
    using CursorManager = Pointer::Cursor::CCursorManager;

    // mangled names, checked against the hooked symbol so we never hook the wrong function
    inline constexpr const char* SET_CURSOR_FROM_NAME_SYM =
        "_ZN7Pointer6Cursor14CCursorManager17setCursorFromNameERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE";
    inline constexpr const char* SET_CURSOR_SURFACE_SYM =
        "_ZN7Pointer6Cursor14CCursorManager16setCursorSurfaceEN9Hyprutils6Memory14CSharedPointerIN7Desktop4View10CWLSurfaceEEERKNS2_4Math8Vector2DE";

    inline Pointer::CPointerManager* pointer() {
        return Pointer::mgr().get();
    }

    inline PHLMONITOR monitorAt(const Vector2D& pos) {
        return State::monitorState() ? State::monitorState()->query().vec(pos).run() : nullptr;
    }

    inline bool hasFullscreen(const PHLWORKSPACE& ws) {
        return ws && Fullscreen::controller() && Fullscreen::controller()->hasFullscreen(ws);
    }
#else
    using CursorManager = CCursorManager;

    inline constexpr const char* SET_CURSOR_FROM_NAME_SYM =
        "_ZN14CCursorManager17setCursorFromNameERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE";
    inline constexpr const char* SET_CURSOR_SURFACE_SYM =
        "_ZN14CCursorManager16setCursorSurfaceEN9Hyprutils6Memory14CSharedPointerIN7Desktop4View10CWLSurfaceEEERKNS0_4Math8Vector2DE";

    inline CPointerManager* pointer() {
        return g_pPointerManager.get();
    }

    inline PHLMONITOR monitorAt(const Vector2D& pos) {
        return g_pCompositor ? g_pCompositor->getMonitorFromVector(pos) : nullptr;
    }

    inline bool hasFullscreen(const PHLWORKSPACE& ws) {
        return ws && ws->m_hasFullscreenWindow;
    }
#endif


    // ── rendering ──────────────────────────────────────────────────────────────
#ifdef CT_HYPRLAND_057
    inline Render::SRenderData& renderData(CTRenderCtx& ctx) {
        return ctx.m_data;
    }
    inline auto& pass(CTRenderCtx& ctx) {
        return g_pHyprRenderer->currentPass(ctx);
    }
    inline Mat3x3 projectBox(CTRenderCtx& ctx, const CBox& box) {
        return g_pHyprRenderer->projectBoxToTarget(ctx, box);
    }
    inline void scissor(CTRenderCtx& ctx, const pixman_box32* rect) {
        Render::GL::g_pHyprOpenGL->scissor(ctx, rect, ctx.m_data.transformDamage);
    }
    inline CHyprColor convertColor(CTRenderCtx& ctx, const CHyprColor& c) {
        return g_pHyprRenderer->getConvertedColor(ctx, c);
    }
#else
    inline auto& renderData(CTRenderCtx&) {
        return g_pHyprRenderer->m_renderData;
    }
    inline auto& pass(CTRenderCtx&) {
        return g_pHyprRenderer->m_renderPass;
    }
    inline Mat3x3 projectBox(CTRenderCtx&, const CBox& box) {
        return g_pHyprRenderer->projectBoxToTarget(box);
    }
    inline void scissor(CTRenderCtx&, const pixman_box32* rect) {
        Render::GL::g_pHyprOpenGL->scissor(rect, g_pHyprRenderer->m_renderData.transformDamage);
    }
    inline CHyprColor convertColor(CTRenderCtx&, const CHyprColor& c) {
        return g_pHyprRenderer->getConvertedColor(c);
    }
#endif

}
