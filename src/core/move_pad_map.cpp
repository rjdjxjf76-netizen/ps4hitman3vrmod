#include "move_pad_map.hpp"

#include <algorithm>
#include <cmath>

namespace hm {

namespace {

constexpr std::array<std::string_view, kMoveButtonCount> kMoveNames{
    "select", "start", "triangle", "circle", "cross", "square", "move"};

constexpr std::array<std::string_view, kPadButtonCount> kPadNames{
    "cross", "circle", "square", "triangle", "l1", "r1", "l2", "r2",
    "l3",    "r3",     "options",  "touchpad", "up", "right", "down", "left"};

Action PadAction(PadButton b) { return {ActionKind::Pad, b}; }

void SetButton(ControllerProfile& p, MoveButton from, Action to) {
    p.buttons[static_cast<std::size_t>(from)] = to;
}

}  // namespace

std::string_view Name(MoveButton b) { return kMoveNames[static_cast<std::size_t>(b)]; }
std::string_view Name(PadButton b) { return kPadNames[static_cast<std::size_t>(b)]; }

std::optional<MoveButton> ParseMoveButton(std::string_view lowerCase) {
    for (std::size_t i = 0; i < kMoveNames.size(); ++i) {
        if (kMoveNames[i] == lowerCase) return static_cast<MoveButton>(i);
    }
    return std::nullopt;
}

std::optional<PadButton> ParsePadButton(std::string_view lowerCase) {
    for (std::size_t i = 0; i < kPadNames.size(); ++i) {
        if (kPadNames[i] == lowerCase) return static_cast<PadButton>(i);
    }
    return std::nullopt;
}

ControllerProfile DefaultPrimaryProfile() {
    ControllerProfile p;
    SetButton(p, MoveButton::Cross, PadAction(PadButton::Cross));
    SetButton(p, MoveButton::Circle, PadAction(PadButton::Circle));
    SetButton(p, MoveButton::Square, PadAction(PadButton::Square));
    SetButton(p, MoveButton::Triangle, PadAction(PadButton::Triangle));
    SetButton(p, MoveButton::Start, PadAction(PadButton::Options));
    SetButton(p, MoveButton::Move, PadAction(PadButton::L2));
    SetButton(p, MoveButton::Select, {ActionKind::Recenter, PadButton::Cross});
    p.trigger = TriggerTarget::R2;
    p.aimEnabled = true;
    return p;
}

ControllerProfile DefaultSecondaryProfile() {
    ControllerProfile p;
    // Both hands can press the face buttons (interact etc.); they OR together in the overlay.
    SetButton(p, MoveButton::Cross, PadAction(PadButton::Cross));
    SetButton(p, MoveButton::Circle, PadAction(PadButton::Circle));
    SetButton(p, MoveButton::Square, PadAction(PadButton::Square));
    SetButton(p, MoveButton::Triangle, PadAction(PadButton::Triangle));
    SetButton(p, MoveButton::Move, PadAction(PadButton::L1));
    p.trigger = TriggerTarget::L2;
    p.aimEnabled = false;
    return p;
}

PadOverlay BuildOverlay(const MoveSample& m, const ControllerProfile& p, ControllerRuntime& rt, float dt) {
    PadOverlay o;
    if (!m.connected) {
        rt = ControllerRuntime{};
        return o;
    }

    const std::uint16_t down = static_cast<std::uint16_t>(m.buttons & kAllMoveButtons);
    const std::uint16_t pressedEdge = static_cast<std::uint16_t>(down & ~rt.prevButtons);
    rt.prevButtons = down;

    const bool orientationOk = m.orientationValid && IsUnitQuat(m.orientation);

    bool wantRecenter = false;
    for (std::size_t i = 0; i < kMoveButtonCount; ++i) {
        const std::uint16_t bit = static_cast<std::uint16_t>(1u << i);
        if ((down & bit) == 0) continue;
        const Action& a = p.buttons[i];
        if (a.kind == ActionKind::Pad) {
            o.pressMask |= PadButtonBit(a.pad);
        } else if (a.kind == ActionKind::Recenter && (pressedEdge & bit) != 0) {
            wantRecenter = true;
        }
    }

    if (wantRecenter) {
        Recenter(rt.aim, m.orientation);
        o.recentered = true;
    }

    if (p.trigger != TriggerTarget::None) {
        const float t = std::isfinite(m.trigger) ? std::clamp(m.trigger, 0.0f, 1.0f) : 0.0f;
        const bool digital = t >= p.triggerDigitalThreshold;
        if (p.trigger == TriggerTarget::L2) {
            o.l2Active = true;
            o.l2 = t;
            if (digital) o.pressMask |= PadButtonBit(PadButton::L2);
        } else {
            o.r2Active = true;
            o.r2 = t;
            if (digital) o.pressMask |= PadButtonBit(PadButton::R2);
        }
    }

    if (p.aimEnabled) {
        if (orientationOk) {
            o.stick = UpdateAim(rt.aim, m.orientation, dt, p.aim);
            o.stickActive = true;
        } else {
            rt.aim.hasPrev = false;
        }
    }

    return o;
}

PadOverlay Combine(const PadOverlay& a, const PadOverlay& b) {
    PadOverlay o;
    o.pressMask = a.pressMask | b.pressMask;

    o.l2Active = a.l2Active || b.l2Active;
    o.l2 = std::max(a.l2Active ? a.l2 : 0.0f, b.l2Active ? b.l2 : 0.0f);
    o.r2Active = a.r2Active || b.r2Active;
    o.r2 = std::max(a.r2Active ? a.r2 : 0.0f, b.r2Active ? b.r2 : 0.0f);

    o.stickActive = a.stickActive || b.stickActive;
    if (a.stickActive && b.stickActive) {
        o.stick = Length(a.stick) >= Length(b.stick) ? a.stick : b.stick;
    } else if (a.stickActive) {
        o.stick = a.stick;
    } else if (b.stickActive) {
        o.stick = b.stick;
    }

    o.walkActive = a.walkActive || b.walkActive;
    o.walkForward = std::max(a.walkActive ? a.walkForward : 0.0f, b.walkActive ? b.walkForward : 0.0f);

    o.recentered = a.recentered || b.recentered;
    return o;
}

bool HasInput(const PadOverlay& o) {
    // An idle but connected Move still reports "active" triggers at 0 and an aim stick near 0, so look at values.
    constexpr float kTriggerEpsilon = 0.02f;
    constexpr float kStickEpsilon = 0.05f;
    if (o.pressMask != 0) return true;
    if (o.l2Active && std::isfinite(o.l2) && o.l2 > kTriggerEpsilon) return true;
    if (o.r2Active && std::isfinite(o.r2) && o.r2 > kTriggerEpsilon) return true;
    if (o.stickActive && Length(o.stick) > kStickEpsilon) return true;
    if (o.walkActive && std::isfinite(o.walkForward) && o.walkForward > 0.0f) return true;
    return false;
}

}  // namespace hm
