// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "prism/Layouts.h"

#include <algorithm>
#include <utility>

namespace AE::Editor {

/// Adapts to the enclosing panel, not the editor window. Actions wrap as needed;
/// the existing input keeps its text, selection and focus when it moves to its own row.
class DockToolbar final : public prism::Widget {
public:
    explicit DockToolbar(prism::Margin padding = {6.0F, 3.0F, 6.0F, 3.0F})
        : m_actions(prism::make<prism::WrapBox>(prism::Orientation::Horizontal, 4.0F, 2.0F)), m_padding(padding) {
        addChild(m_actions);
    }

    void AddAction(prism::Ref<prism::Widget> action) { m_actions->add(std::move(action)); }
    void SetInput(prism::Ref<prism::Widget> input) { m_input = input; addChild(std::move(input)); }
    void SetInfo(prism::Ref<prism::Widget> info) { m_info = info; addChild(std::move(info)); }
    bool hitSelf() const override { return false; }

    prism::Vec2 measure(prism::Vec2 avail) override {
        const prism::Rect inner = prism::Rect{0, 0, avail.x, avail.y}.deflated(m_padding);
        return m_desired = constrain({avail.x, Layout(inner, false) + m_padding.vertical()});
    }
    void arrange(prism::Rect r) override {
        m_rect = r;
        Layout(r.deflated(m_padding), true);
    }
private:
    float Layout(prism::Rect r, bool arrange) {
        const float w = std::max(0.0F, r.w);
        constexpr float gap = 4.0F;
        const prism::Vec2 actions = m_actions->measure({w, r.h});
        const prism::Vec2 input = m_input ? m_input->measure({w, r.h}) : prism::Vec2{};
        const prism::Vec2 info = m_info ? m_info->measure({w, r.h}) : prism::Vec2{};
        const float aw = std::min(w, actions.x);
        const bool stack = m_input && aw + gap + 104.0F > w;
        const bool infoBelow = info.x > 0.0F &&
            (stack || aw + gap + (m_input ? 104.0F + gap : 0.0F) + info.x > w);
        const float rowH = std::max({actions.y, stack ? 0.0F : input.y, infoBelow ? 0.0F : info.y});
        const float infoW = infoBelow ? w : std::min(info.x, w);
        const float bodyH = rowH + (stack ? gap + input.y : 0.0F);
        if (arrange) {
            m_actions->arrange({r.x, r.y + (rowH - actions.y) * 0.5F, aw, actions.y});
            if (m_input) {
                const float x = stack ? 0.0F : aw + gap;
                const float reserve = !infoBelow && infoW > 0.0F ? infoW + gap : 0.0F;
                m_input->arrange({r.x + x, stack ? r.y + rowH + gap : r.y + (rowH - input.y) * 0.5F,
                                  std::max(0.0F, w - x - reserve), input.y});
            }
            if (m_info) {
                m_info->arrange({r.x + (infoBelow ? 0.0F : w - infoW),
                                 r.y + (infoBelow ? bodyH + gap : (rowH - info.y) * 0.5F), infoW, info.y});
            }
        }
        return bodyH + (infoBelow ? gap + info.y : 0.0F);
    }

    prism::Ref<prism::WrapBox> m_actions;
    prism::Ref<prism::Widget> m_input;
    prism::Ref<prism::Widget> m_info;
    prism::Margin m_padding;
};

} // namespace AE::Editor
