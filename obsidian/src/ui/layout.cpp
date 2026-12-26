#include "obsidian/ui/layout.hpp"

#include <algorithm>
#include <cmath>

namespace obsidian::ui {
namespace {

Anchor read_anchor(const base::JsonValue& value, Anchor fallback) {
    Anchor anchor = fallback;
    if (value.is_string()) {
        const std::string& text = value.as_string();
        if (text == "left" || text == "top") {
            anchor = Anchor{0.0f, 0.0f};
        } else if (text == "center" || text == "centre" || text == "middle") {
            anchor = Anchor{0.5f, 0.5f};
        } else if (text == "right" || text == "bottom") {
            anchor = Anchor{1.0f, 1.0f};
        }
    } else if (value.is_array() && value.size() >= 2) {
        anchor = Anchor{value[0].as_float(fallback.x), value[1].as_float(fallback.y)};
    }
    return anchor;
}

// OreUI sizes may be absolute numbers, percentages of the parent ("50%"), "default", or
// "100%c" (percent of the parent plus a content offset, which this engine treats as the parent).
float read_size(const base::JsonValue& value, float parent_extent, float fallback) {
    if (value.is_number()) {
        return value.as_float(fallback);
    }
    if (value.is_string()) {
        const std::string text = value.as_string();
        if (text == "default") {
            return fallback;
        }
        if (!text.empty() && text.back() == '%') {
            const float percent = std::stof(text.substr(0, text.size() - 1));
            return parent_extent * percent * 0.01f;
        }
        if (text.size() > 2 && text.compare(text.size() - 2, 2, "%c") == 0) {
            return parent_extent * std::stof(text.substr(0, text.size() - 2)) * 0.01f;
        }
    }
    return fallback;
}

render::Rect2 resolve(const base::JsonValue& control, const LayoutContext& context,
                      const render::Rect2& parent, float parent_scale,
                      LayoutDiagnostics* diagnostics) {
    const base::JsonValue* size = control.find("size");
    float width = parent.width;
    float height = parent.height;
    if (size != nullptr && size->is_array() && size->size() >= 2) {
        width = read_size((*size)[0], parent.width, parent.width);
        height = read_size((*size)[1], parent.height, parent.height);
    } else if (size != nullptr && size->is_string()) {
        width = read_size(*size, parent.width, parent.width);
        height = read_size(*size, parent.height, parent.height);
    }

    Anchor anchor_from{0.0f, 0.0f};
    Anchor anchor_to{0.0f, 0.0f};
    if (const base::JsonValue* value = control.find("anchor_from"); value != nullptr) {
        anchor_from = read_anchor(*value, anchor_from);
    }
    if (const base::JsonValue* value = control.find("anchor_to"); value != nullptr) {
        anchor_to = read_anchor(*value, anchor_to);
    }

    float offset_x = 0.0f;
    float offset_y = 0.0f;
    if (const base::JsonValue* offset = control.find("offset"); offset != nullptr) {
        if (offset->is_array() && offset->size() >= 2) {
            offset_x = (*offset)[0].as_float(0.0f);
            offset_y = (*offset)[1].as_float(0.0f);
        }
    }

    const float x = parent.x + parent.width * anchor_from.x + offset_x - width * anchor_to.x;
    const float y = parent.y + parent.height * anchor_from.y + offset_y - height * anchor_to.y;

    // Report properties that would change layout but are not implemented yet, so a pack that leans
    // on them is visible in the logs instead of subtly misplaced.
    if (diagnostics != nullptr) {
        static const char* kUnsupported[] = {"clip_offset", "size_changed", "use_child_anchors",
                                             "always_handle_pointer", "propagate_alpha"};
        for (const char* name : kUnsupported) {
            if (control.find(name) != nullptr) {
                ++diagnostics->unsupported_properties;
                if (diagnostics->messages.size() < 32) {
                    diagnostics->messages.push_back(std::string("unsupported property: ") + name);
                }
            }
        }
    }
    (void)parent_scale;
    (void)context;
    return render::Rect2{x, y, width, height};
}

std::string resolve_text(const base::JsonValue& control, const LayoutContext& context,
                         LayoutDiagnostics* diagnostics) {
    const base::JsonValue* text = control.find("text");
    if (text == nullptr) {
        return {};
    }
    std::string value = text->as_string_or("");
    if (!value.empty() && value[0] == '#') {
        if (context.resolve_binding) {
            const std::string resolved = context.resolve_binding(value.substr(1));
            if (resolved.empty() && diagnostics != nullptr) {
                ++diagnostics->binding_failures;
                if (diagnostics->messages.size() < 64) {
                    diagnostics->messages.push_back("unresolved binding: " + value);
                }
            }
            return resolved;
        }
        if (diagnostics != nullptr) {
            ++diagnostics->binding_failures;
        }
        return {};
    }
    return value;
}

}  // namespace

UiNode layout_control(const base::JsonValue& control, const LayoutContext& context,
                      const render::Rect2& parent, float parent_scale,
                      LayoutDiagnostics* diagnostics) {
    UiNode node;
    node.id = control.string_or("id", control.string_or("$control_id", ""));
    node.type = control.string_or("type", "custom");
    node.rect = resolve(control, context, parent, parent_scale, diagnostics);
    node.text = resolve_text(control, context, diagnostics);
    node.layer = control.number_or("layer", 0.0f);
    if (const base::JsonValue* visible = control.find("visible"); visible != nullptr) {
        node.visible = visible->as_bool(true);
    }
    if (const base::JsonValue* enabled = control.find("enabled"); enabled != nullptr) {
        node.enabled = enabled->as_bool(true);
    }

    const base::JsonValue* controls = control.find("controls");
    if (controls == nullptr) {
        return node;
    }
    // Controls are objects keyed by name; arrays are also accepted because hand-written fragments
    // read better as arrays.
    if (controls->is_object()) {
        for (const std::string& key : controls->keys()) {
            const base::JsonValue& child = controls->at(key);
            UiNode child_node = layout_control(child, context, node.rect, parent_scale, diagnostics);
            if (child_node.id.empty()) {
                child_node.id = key;
            }
            node.children.push_back(std::move(child_node));
        }
    } else if (controls->is_array()) {
        for (std::size_t index = 0; index < controls->size(); ++index) {
            node.children.push_back(
                layout_control((*controls)[index], context, node.rect, parent_scale, diagnostics));
        }
    }
    return node;
}

UiNode layout_document(const base::JsonValue& document, const LayoutContext& context,
                       LayoutDiagnostics* diagnostics) {
    UiNode root;
    root.id = "root";
    root.type = "screen";
    root.rect = context.screen;

    const base::JsonValue* namespace_value = document.find("namespace");
    if (namespace_value != nullptr && namespace_value->is_string()) {
        const std::string name = namespace_value->as_string();
        if (const base::JsonValue* body = document.find(name); body != nullptr) {
            root = layout_control(*body, context, context.screen, context.scale, diagnostics);
            root.id = "root";
            root.rect = context.screen;
        }
    } else if (document.find("controls") != nullptr) {
        root = layout_control(document, context, context.screen, context.scale, diagnostics);
    }
    return root;
}

const UiNode* find_node(const UiNode& root, std::string_view id) {
    if (root.id == id) {
        return &root;
    }
    for (const UiNode& child : root.children) {
        if (const UiNode* found = find_node(child, id); found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

UiNode* find_node(UiNode& root, std::string_view id) {
    if (root.id == id) {
        return &root;
    }
    for (UiNode& child : root.children) {
        if (UiNode* found = find_node(child, id); found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

}  // namespace obsidian::ui
