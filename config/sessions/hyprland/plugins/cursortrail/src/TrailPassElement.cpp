#include "TrailPassElement.hpp"
#include "Trail.hpp"

#include <hyprland/src/render/Renderer.hpp>
#ifdef CT_HYPRLAND_057
#include <hyprland/src/render/Context.hpp>
#endif

std::vector<UP<IPassElement>> CCursorTrailPassElement::draw(CT_PASS_CTX) {
    if (!g_trail)
        return {};

#ifdef CT_HYPRLAND_057
    const auto monitor = ctx.m_data.pMonitor.lock();
#else
    CTRenderCtx ctx;
    const auto  monitor = g_pHyprRenderer->m_renderData.pMonitor.lock();
#endif
    switch (m_kind) {
        case KIND_TRAIL: g_trail->drawTrail(ctx, monitor); break;
        case KIND_CIRCLE: g_trail->drawCursor(ctx, monitor); break;
        case KIND_TEXT: g_trail->drawTextCursor(ctx, monitor); break;
        case KIND_PETALS: g_trail->drawPetals(ctx, monitor); break;
        case KIND_PETALS_LANDED: g_trail->drawLandedPetals(ctx, monitor); break;
    }
    return {};
}
