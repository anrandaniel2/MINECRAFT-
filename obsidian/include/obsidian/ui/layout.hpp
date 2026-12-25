// Layout: JSON-UI documents resolved into screen rectangles.
//
// OreUI screens are JSON-UI: a tree of controls whose `size`, `offset`, `anchor_from`,
// `anchor_to`, `layer` and `bindings` properties decide placement. This module parses that subset
// faithfully (absolute and relative sizes, anchors, offsets, inheritance, nested controls) and
// exposes a resolved node tree the screens draw from. Properties it does not yet resolve are
// reported through `LayoutDiagnostics` rather than silently ignored, and docs/parity.md lists them.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "obsidian/base/json.hpp"
#include "obsidian/render/draw_list.hpp"
#include "obsidian/ui/theme.hpp"

namespace obsidian::ui {

struct Anchor {
    float x = 0.0f;  // 0 = left/top, 1 = right/bottom, 0.5 = centre
    float y = 0.0f;
};

struct LayoutDiagnostics {
    std::uint32_t unsupported_properties = 0;
    std::uint32_t binding_failures = 0;
    std::vector<std::string> messages;
};

struct UiNode {
    std::string id;
    std::string type;  // "button", "label", "image", "custom", "stack_panel", ...
    std::string text;
    render::Rect2 rect;
    bool visible = true;
    bool enabled = true;
    float layer = 0.0f;
    std::vector<UiNode> children;
};

struct LayoutContext {
    render::Rect2 screen;
    float scale = 1.0f;
    Theme theme;
    // Bindings provide values for `#name` references in text and sizes (game state such as the
    // selected hotbar item or the player's health).
    std::function<std::string(std::string_view)> resolve_binding;
};

// Resolves every control in `document`'s root namespace for a screen of `size`.
[[nodiscard]] UiNode layout_document(const base::JsonValue& document, const LayoutContext& context,
                                     LayoutDiagnostics* diagnostics = nullptr);

// Resolves a single control (used by the built-in screens, which describe themselves as JSON-UI
// fragments so pack overrides and built-in screens share one layout path).
[[nodiscard]] UiNode layout_control(const base::JsonValue& control, const LayoutContext& context,
                                    const render::Rect2& parent, float parent_scale,
                                    LayoutDiagnostics* diagnostics = nullptr);

// Finds a node by id in a resolved tree.
[[nodiscard]] const UiNode* find_node(const UiNode& root, std::string_view id);
[[nodiscard]] UiNode* find_node(UiNode& root, std::string_view id);

}  // namespace obsidian::ui
