// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "prism/Application.h"
#include "prism/Canvas.h"
#include "prism/Controls.h"
#include "prism/Icons.h"
#include "prism/Theme.h"
#include "prism/Widget.h"

#include <array>
#include <cmath>
#include <functional>
#include <string>

namespace AE::Editor::PackageGame {

enum class PlatformId { Windows, Linux, Android, Mac, IPhone, None };
#if defined(_WIN32)
inline constexpr PlatformId kNative = PlatformId::Windows;
#elif defined(__linux__) && !defined(__ANDROID__)
inline constexpr PlatformId kNative = PlatformId::Linux;
#else
inline constexpr PlatformId kNative = PlatformId::None;
#endif

struct Target {
    PlatformId id;
    const char* name;
    const char* reason;
    const char* help;
};

inline constexpr std::array<Target, 5> kTargets{{
    {PlatformId::Windows, "Windows", "Needs Windows", "Package from the Windows editor with its Windows runtime."},
    {PlatformId::Linux, "Linux", "Needs Linux", "Package from the Linux editor with its Linux runtime."},
    {PlatformId::Android, "Android", "Needs desktop", "Enable Android ARM64 export from a Windows or Linux editor."},
    {PlatformId::Mac, "macOS", "No Mac runtime", "This version does not include a macOS game runtime."},
    {PlatformId::IPhone, "iOS", "No iOS runtime", "iOS requires a native runtime and a signing workflow."},
}};

// PRISM artwork on a 32-unit grid. Apple and Microsoft platforms use original device symbols,
// not vendor logos. See THIRD_PARTY_NOTICES.md for the Linux and Android mascots.
inline void DrawTarget(prism::Canvas& c, PlatformId id, prism::Vec2 origin, prism::Color ink,
                       prism::Color paper, prism::Color detail) {
    const auto p = [origin](float x, float y) { return origin + prism::Vec2{x, y}; };
    const auto box = [origin](float x, float y, float w, float h) {
        return prism::Rect{origin.x + x, origin.y + y, w, h};
    };
    switch (id) {
    case PlatformId::Windows:
        c.strokeRoundRect(box(1, 4, 30, 20), 3, ink, 2);
        c.line(p(16, 24), p(16, 28), ink, 2);
        c.line(p(10, 28), p(22, 28), ink, 2);
        c.fillRoundRect(box(6, 8, 20, 12), 2, ink);
        c.fillRect(box(7, 11, 18, 8), paper);
        c.fillRect(box(8, 12, 4, 6), ink.alpha(0.6F));
        break;
    case PlatformId::Linux:
        c.fillRoundRect(box(9, 1, 14, 21), 7, ink);
        c.fillRoundRect(box(4, 11, 24, 18), 9, ink);
        c.fillRoundRect(box(8, 13, 16, 14), 7, paper);
        for (float x : {13.F, 19.F}) {
            c.fillRoundRect(box(x - 2.5F, 5, 5, 7), 2.5F, paper);
            c.fillCircle(p(x, 9), 1.25F, ink);
        }
        c.fillPolygon(std::array{p(11, 12), p(16, 10), p(21, 12), p(16, 15)}, detail);
        c.fillRoundRect(box(3, 24, 11, 6), 3, detail);
        c.fillRoundRect(box(18, 24, 11, 6), 3, detail);
        break;
    case PlatformId::Android:
        c.line(p(6, 5), p(10, 12), ink, 2);
        c.line(p(26, 5), p(22, 12), ink, 2);
        c.pushClip(box(0, 7, 32, 17));
        c.fillCircle(p(16, 24), 15, ink);
        c.popClip();
        c.fillCircle(p(9, 18), 1.6F, paper);
        c.fillCircle(p(23, 18), 1.6F, paper);
        break;
    case PlatformId::Mac:
        c.strokeRoundRect(box(3, 5, 26, 18), 3, ink, 2);
        c.fillRoundRect(box(13, 6, 6, 2), 1, ink);
        c.fillPolygon(std::array{p(0, 24), p(32, 24), p(28, 27), p(4, 27)}, ink);
        c.fillRoundRect(box(12, 23, 8, 2), 1, paper);
        break;
    case PlatformId::IPhone:
        c.strokeRoundRect(box(7, 1, 18, 30), 5, ink, 2);
        c.fillRoundRect(box(12, 4, 8, 2.5F), 1.25F, ink);
        c.line(p(12, 27), p(20, 27), ink, 1.5F);
        break;
    case PlatformId::None: break;
    }
}

/// Available backends are selectable. Unimplemented targets remain informational.
class TargetTile final : public prism::Widget {
public:
    explicit TargetTile(Target target) : m_target(target) {
        SetState(target.id == kNative, false, target.reason, target.help);
    }

    void SetState(const bool selected, const bool interactive, const std::string& status,
                  const std::string& help) {
        if (m_selected == selected && m_interactive == interactive && m_status == status && tooltip() == help) return;
        m_selected = selected;
        m_interactive = interactive;
        m_status = status;
        setAccessRole(interactive ? prism::AccessRole::Button : prism::AccessRole::Label);
        setAccessName(std::string(m_target.name) + (selected ? ", selected" : ", " + status));
        setTooltip(help);
        setAccessDescription(help);
        invalidate();
    }

    std::function<void()> onSelect;
    bool focusable() const override { return m_interactive && enabled(); }
    prism::Cursor cursor() const override {
        return focusable() ? prism::Cursor::Hand : prism::Cursor::Arrow;
    }
    bool accessActivate() override {
        if (!focusable() || !onSelect) return false;
        onSelect();
        return true;
    }
    bool onKeyDown(const prism::KeyEvent& e) override {
        return (e.key == prism::Key::Space || e.key == prism::Key::Enter) && accessActivate();
    }
    bool onMouseDown(const prism::MouseEvent& e) override {
        if (!focusable() || e.button != prism::MouseButton::Left) return false;
        prism::Application::get().setFocus(this);
        return true;
    }
    bool onMouseUp(const prism::MouseEvent& e) override {
        return e.button == prism::MouseButton::Left && rect().contains(e.pos) && accessActivate();
    }
    void onMouseEnter() override { invalidate(); }
    void onMouseLeave() override { invalidate(); }
    void onFocusChanged(bool) override { invalidate(); }
    prism::Vec2 measure(prism::Vec2) override {
        return m_desired = constrain({116, 62 + prism::theme().ui->lineHeight() + prism::theme().small->lineHeight()});
    }
    void paint(prism::Canvas& c) override {
        const auto& t = prism::theme();
        const auto r = rect();
        const bool active = m_selected;
        const auto bg = active ? t.rowSelected : (hovered() && focusable() ? t.controlHover : t.panel);
        const auto ink = active ? t.textBright : t.textDim;
        c.pushClip(r);
        c.fillRoundRect(r, t.radiusCard, bg);
        c.strokeRoundRect(r, t.radiusCard, active ? t.highlight : t.borderSoft);
        DrawTarget(c, m_target.id, {std::round(r.center().x - 16), r.y + 9}, ink, bg,
                   active ? t.accent : ink.mix(bg, 0.24F));
        c.textIn(*t.semibold, {r.x + 4, r.y + 46, r.w - 8, t.ui->lineHeight()}, m_target.name,
                 ink, prism::HAlign::Center);
        c.textIn(*t.small, {r.x + 4, r.y + 50 + t.ui->lineHeight(), r.w - 8, t.small->lineHeight()},
                 active ? "Selected" : m_status, active ? t.textBright : t.textDim, prism::HAlign::Center);
        if (active) prism::drawIcon(c, prism::Icon::Check, {r.right() - 21, r.y + 7, 14, 14}, t.success, 1.8F);
        c.popClip();
        prism::drawFocusRing(c, *this, r.deflated(2), t.radiusCard);
    }

private:
    Target m_target;
    std::string m_status;
    bool m_selected = false;
    bool m_interactive = false;
};

} // namespace AE::Editor::PackageGame
