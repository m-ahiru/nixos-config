#pragma once

#include <hyprland/src/render/pass/PassElement.hpp>

#include "hyprversion.hpp"

// One element type for both the trail and the circle cursor, so PLUGIN_EXIT can
// remove everything with a single removeAllOfType().
class CCursorTrailPassElement : public IPassElement {
  public:
    enum eKind : uint8_t {
        KIND_TRAIL = 0,
        KIND_CIRCLE,
        KIND_TEXT,
        KIND_PETALS,
        KIND_PETALS_LANDED,
    };

    explicit CCursorTrailPassElement(eKind kind) : m_kind(kind) {}
    virtual ~CCursorTrailPassElement() = default;

    virtual std::vector<UP<IPassElement>> draw(CT_PASS_CTX) override;
    virtual bool                          needsLiveBlur(CT_PASS_CTX) override {
        return false;
    }
    virtual bool needsPrecomputeBlur(CT_PASS_CTX) override {
        return false;
    }
    virtual const char* passName() override {
        return "CCursorTrailPassElement";
    }
    virtual ePassElementType type() override {
        return EK_CUSTOM;
    }
    // no bounding box / opaque region: we scissor to the damage ourselves

  private:
    eKind m_kind;
};
