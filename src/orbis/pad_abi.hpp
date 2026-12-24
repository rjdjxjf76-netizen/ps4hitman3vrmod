#pragma once

// Pad ABI as this plugin sees it. Written here instead of included from an SDK header so that nothing in the
// hook path depends on which toolchain headers are installed, and so the layout is pinned by static_assert.
//
// PROVENANCE (public sources only, not verified on hardware):
//   Layout:  two independent public declarations agree on every offset below and on the total size of 120:
//            - OpenOrbis toolchain, include/orbis/_types/pad.h (commit 0a1aaf9dd4a92695538bdeb09fb056d06dd11725)
//            - GoldHEN plugin repository, plugin_src/gamepad_helper/include/pad.h
//              (commit 998fe03fe0275b59310511187ba8550ed475a003)
//            Only the fields this plugin touches are named; the rest is opaque padding.
//   Buttons: the same two files list the same bit values for every button below.
//   kPadButtonIntercepted comes from the GoldHEN file only (one source).
// Entry point names are scePadReadState / scePadRead; both sources declare them as
//   int scePadReadState(int handle, PadData* data);
//   int scePadRead(int handle, PadData* data, int count);

#include <array>
#include <cstddef>
#include <cstdint>

#include "pad_apply.hpp"

namespace hm::orbis {

struct PadStick {
    std::uint8_t x;
    std::uint8_t y;
};

struct PadAnalogButtons {
    std::uint8_t l2;
    std::uint8_t r2;
};

struct PadData {
    std::uint32_t buttons;               // 0
    PadStick leftStick;                  // 4
    PadStick rightStick;                 // 6
    PadAnalogButtons analogButtons;      // 8
    std::uint8_t reserved0[2];           // 10  (padding in both sources)
    float orientation[4];                // 12
    float acceleration[3];               // 28
    float angularVelocity[3];            // 40
    std::uint8_t touch[24];              // 52  touch data, opaque here
    std::uint8_t connected;              // 76  nonzero = connected
    std::uint8_t reserved1[3];           // 77
    std::uint64_t timestamp;             // 80
    std::uint8_t reserved2[32];          // 88  extension unit data, counters, device data: opaque here
};

static_assert(offsetof(PadData, buttons) == 0);
static_assert(offsetof(PadData, leftStick) == 4);
static_assert(offsetof(PadData, rightStick) == 6);
static_assert(offsetof(PadData, analogButtons) == 8);
static_assert(offsetof(PadData, orientation) == 12);
static_assert(offsetof(PadData, acceleration) == 28);
static_assert(offsetof(PadData, angularVelocity) == 40);
static_assert(offsetof(PadData, touch) == 52);
static_assert(offsetof(PadData, connected) == 76);
static_assert(offsetof(PadData, timestamp) == 80);
static_assert(offsetof(PadData, reserved2) == 88);
static_assert(sizeof(PadData) == 120);

// What an untouched, connected DualShock lying flat reads as. Used to stand in for one that is switched off.
inline void MakeNeutralPad(PadData& pad, std::uint64_t timestamp) {
    pad = PadData{};
    pad.leftStick = PadStick{128, 128};
    pad.rightStick = PadStick{128, 128};
    pad.orientation[3] = 1.0f;
    pad.acceleration[1] = 1.0f;
    pad.connected = 1;
    pad.timestamp = timestamp;
    pad.reserved2[16] = 1;  // offset 104: connection count (OpenOrbis OrbisPadData::count)
}

static_assert(hm::PadDataLike<PadData>, "PadData must satisfy the ApplyOverlay concept");
static_assert(hm::PadMotionLike<PadData>, "PadData must expose the motion sensor fields");

namespace padbit {
inline constexpr std::uint32_t kL3 = 0x00000002;
inline constexpr std::uint32_t kR3 = 0x00000004;
inline constexpr std::uint32_t kOptions = 0x00000008;
inline constexpr std::uint32_t kUp = 0x00000010;
inline constexpr std::uint32_t kRight = 0x00000020;
inline constexpr std::uint32_t kDown = 0x00000040;
inline constexpr std::uint32_t kLeft = 0x00000080;
inline constexpr std::uint32_t kL2 = 0x00000100;
inline constexpr std::uint32_t kR2 = 0x00000200;
inline constexpr std::uint32_t kL1 = 0x00000400;
inline constexpr std::uint32_t kR1 = 0x00000800;
inline constexpr std::uint32_t kTriangle = 0x00001000;
inline constexpr std::uint32_t kCircle = 0x00002000;
inline constexpr std::uint32_t kCross = 0x00004000;
inline constexpr std::uint32_t kSquare = 0x00008000;
inline constexpr std::uint32_t kTouchPad = 0x00100000;
inline constexpr std::uint32_t kIntercepted = 0x80000000;  // set while the system has taken the pad (single source)
}  // namespace padbit

[[nodiscard]] constexpr hm::PadBitTable MakePadBitTable() {
    hm::PadBitTable t;
    const auto set = [&t](hm::PadButton button, std::uint32_t bit) {
        t.bits[static_cast<std::size_t>(button)] = bit;
    };
    set(hm::PadButton::Cross, padbit::kCross);
    set(hm::PadButton::Circle, padbit::kCircle);
    set(hm::PadButton::Square, padbit::kSquare);
    set(hm::PadButton::Triangle, padbit::kTriangle);
    set(hm::PadButton::L1, padbit::kL1);
    set(hm::PadButton::R1, padbit::kR1);
    set(hm::PadButton::L2, padbit::kL2);
    set(hm::PadButton::R2, padbit::kR2);
    set(hm::PadButton::L3, padbit::kL3);
    set(hm::PadButton::R3, padbit::kR3);
    set(hm::PadButton::Options, padbit::kOptions);
    set(hm::PadButton::TouchPad, padbit::kTouchPad);
    set(hm::PadButton::Up, padbit::kUp);
    set(hm::PadButton::Right, padbit::kRight);
    set(hm::PadButton::Down, padbit::kDown);
    set(hm::PadButton::Left, padbit::kLeft);
    return t;
}

}  // namespace hm::orbis
