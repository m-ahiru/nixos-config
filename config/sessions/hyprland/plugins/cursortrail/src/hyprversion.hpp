#pragma once

// Which Hyprland we're built against, from the headers that exist. Kept free of Hyprland
// includes so every file can use it (compat.hpp has the actual differences).
//   0.56: pointer/cursor/monitor code moved into namespaces
//   0.57: rendering takes an explicit Render::CRenderContext instead of renderer globals

#if __has_include(<hyprland/src/pointer/PointerManager.hpp>)
#define CT_HYPRLAND_056 1
#endif

#if __has_include(<hyprland/src/workspace/HLWorkspace.hpp>)
#define CT_HYPRLAND_057 1
#endif

#ifdef CT_HYPRLAND_057
namespace Render {
    class CRenderContext;
}
using CTRenderCtx = Render::CRenderContext;
// parameter list of IPassElement's virtuals
#define CT_PASS_CTX Render::CRenderContext& ctx
#else
// before 0.57 the renderer kept this state itself; an empty stand-in keeps one code path
struct CTRenderCtx {};
#define CT_PASS_CTX
#endif
