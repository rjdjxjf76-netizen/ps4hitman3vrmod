#include <string>

#include "ini_config.hpp"
#include "test_framework.hpp"

using namespace hm;

namespace {

bool AnyWarningContains(const ParseResult& r, const std::string& needle) {
    for (std::size_t i = 0; i < r.warningCount; ++i) {
        if (std::string(r.warnings[i].text).find(needle) != std::string::npos) return true;
    }
    return false;
}

const Action& Btn(const Config& c, int profile, MoveButton b) {
    return c.profiles[static_cast<std::size_t>(profile)].buttons[static_cast<std::size_t>(b)];
}

}  // namespace

TEST(ini_empty_text_gives_defaults_without_warnings) {
    const ParseResult r = ParseConfig("");
    CHECK(r.warningCount == 0);
    CHECK(r.config.enabled);
    CHECK(!r.config.injectAllHandles);
    CHECK(!r.config.profiles[0].aimEnabled);  // the tracked pose aims, not the right stick
    CHECK(r.config.profiles[0].trigger == TriggerTarget::R2);
    CHECK(!r.config.profiles[1].aimEnabled);
}

TEST(ini_overrides_and_comments) {
    const ParseResult r = ParseConfig(
        "; a comment\n"
        "# another\n"
        "[General]\n"
        "Enabled = off\n"
        "inject_all_handles = 1\n"
        "[primary]\n"
        "aim_mode = RATE\n"
        "max_rate_deg_per_sec = 240\n"
        "deadzone = 0.2\n"
        "invert_pitch = yes\n"
        "trigger = l2\n"
        "[secondary]\n"
        "aim = on\n");
    CHECK(r.warningCount == 0);
    CHECK(!r.config.enabled);
    CHECK(r.config.injectAllHandles);
    CHECK(r.config.profiles[0].aim.mode == AimMode::Rate);
    CHECK_NEAR(r.config.profiles[0].aim.maxRateDegPerSec, 240.0, 1e-4);
    CHECK_NEAR(r.config.profiles[0].aim.deadzone, 0.2, 1e-6);
    CHECK(r.config.profiles[0].aim.invertPitch);
    CHECK(r.config.profiles[0].trigger == TriggerTarget::L2);
    CHECK(r.config.profiles[1].aimEnabled);
}

TEST(ini_button_bindings) {
    const ParseResult r = ParseConfig(
        "[primary]\n"
        "btn.cross = r1\n"
        "btn.move = none\n"
        "btn.start = recenter\n"
        "[secondary]\n"
        "btn.triangle = touchpad\n");
    CHECK(r.warningCount == 0);
    CHECK(Btn(r.config, 0, MoveButton::Cross).kind == ActionKind::Pad);
    CHECK(Btn(r.config, 0, MoveButton::Cross).pad == PadButton::R1);
    CHECK(Btn(r.config, 0, MoveButton::Move).kind == ActionKind::None);
    CHECK(Btn(r.config, 0, MoveButton::Start).kind == ActionKind::Recenter);
    CHECK(Btn(r.config, 1, MoveButton::Triangle).pad == PadButton::TouchPad);
    // untouched defaults survive
    CHECK(Btn(r.config, 0, MoveButton::Circle).pad == PadButton::Circle);
}

TEST(ini_bad_lines_warn_and_keep_defaults) {
    const ParseResult r = ParseConfig(
        "orphan = 1\n"
        "[primary]\n"
        "bogus_key = 3\n"
        "deadzone = banana\n"
        "btn.cross = hologram\n"
        "btn.nothing = cross\n"
        "trigger = middle\n"
        "no equals sign here\n"
        "[mystery]\n"
        "anything = 1\n");
    CHECK(AnyWarningContains(r, "key outside any section"));
    CHECK(r.warnings[0].line == 1);
    CHECK(r.warnings[1].line == 3);  // bogus_key
    CHECK(AnyWarningContains(r, "unknown key 'bogus_key'"));
    CHECK(AnyWarningContains(r, "'deadzone' is not a number"));
    CHECK(AnyWarningContains(r, "unknown pad button 'hologram'"));
    CHECK(AnyWarningContains(r, "unknown Move button 'nothing'"));
    CHECK(AnyWarningContains(r, "'trigger' expects"));
    CHECK(AnyWarningContains(r, "expected key = value"));
    CHECK(AnyWarningContains(r, "unknown section 'mystery'"));
    CHECK_NEAR(r.config.profiles[0].aim.deadzone, AimSettings{}.deadzone, 1e-6);
    CHECK(Btn(r.config, 0, MoveButton::Cross).pad == PadButton::Cross);
    CHECK(r.config.profiles[0].trigger == TriggerTarget::R2);
}

TEST(ini_out_of_range_values_are_clamped_with_a_warning) {
    const ParseResult r = ParseConfig(
        "[primary]\n"
        "deadzone = 5\n"
        "max_yaw_deg = -3\n"
        "smoothing_ms = 9999\n");
    CHECK(r.warningCount == 3);
    CHECK_NEAR(r.config.profiles[0].aim.deadzone, 0.95, 1e-6);
    CHECK_NEAR(r.config.profiles[0].aim.maxYawDeg, 1.0, 1e-6);
    CHECK_NEAR(r.config.profiles[0].aim.smoothingMs, 500.0, 1e-6);
}

TEST(ini_orientation_axes) {
    const ParseResult ok = ParseConfig("[general]\norientation_axes = +x, +z, -y\n");
    CHECK(ok.warningCount == 0);
    CHECK(ok.config.orientationAxes.from[1] == 2);
    CHECK(ok.config.orientationAxes.sign[2] == -1);

    const ParseResult dup = ParseConfig("[general]\norientation_axes = +x +x +z\n");
    CHECK(AnyWarningContains(dup, "bad value for 'orientation_axes'"));
    CHECK(dup.config.orientationAxes.from[1] == 1);

    const ParseResult shortList = ParseConfig("[general]\norientation_axes = x y\n");
    CHECK(AnyWarningContains(shortList, "bad value"));
}

TEST(ini_handles_crlf_and_missing_final_newline) {
    const ParseResult r = ParseConfig("[primary]\r\ndeadzone = 0.3\r\ntrigger = none");
    CHECK(r.warningCount == 0);
    CHECK_NEAR(r.config.profiles[0].aim.deadzone, 0.3, 1e-6);
    CHECK(r.config.profiles[0].trigger == TriggerTarget::None);
}

TEST(ini_float_parser_grammar) {
    float f = 0.0f;
    CHECK(ParseFloatStrict("0.08", f));
    CHECK_NEAR(f, 0.08, 1e-7);
    CHECK(ParseFloatStrict("-12.5", f));
    CHECK_NEAR(f, -12.5, 1e-6);
    CHECK(ParseFloatStrict("+3", f));
    CHECK_NEAR(f, 3.0, 1e-6);
    CHECK(ParseFloatStrict(".5", f));
    CHECK_NEAR(f, 0.5, 1e-6);
    CHECK(ParseFloatStrict("5.", f));
    CHECK_NEAR(f, 5.0, 1e-6);
    CHECK(ParseFloatStrict("1e2", f));
    CHECK_NEAR(f, 100.0, 1e-4);
    CHECK(ParseFloatStrict("2.5E-1", f));
    CHECK_NEAR(f, 0.25, 1e-6);
    CHECK(ParseFloatStrict("000.0100", f));
    CHECK_NEAR(f, 0.01, 1e-7);
    CHECK(ParseFloatStrict("123456789012345678901234", f));  // more digits than a double holds exactly
    CHECK_NEAR(f / 1.2345679e23, 1.0, 1e-5);

    const char* bad[] = {"", "+", "-", ".", "e5", "1e", "1e+", "1.2.3", "abc", "1 2", "0x10", "--1", "nan", "inf", "1e999"};
    for (const char* text : bad) {
        float untouched = 42.0f;
        CHECK(!ParseFloatStrict(text, untouched));
        CHECK(untouched == 42.0f);
    }
}

TEST(ini_overlong_tokens_are_rejected_not_truncated) {
    const std::string longValue(200, '9');
    const ParseResult r = ParseConfig("[primary]\ndeadzone = " + longValue + "\n");
    CHECK(r.warningCount == 1);
    CHECK_NEAR(r.config.profiles[0].aim.deadzone, AimSettings{}.deadzone, 1e-6);
}

TEST(ini_warning_list_is_bounded) {
    std::string text = "[primary]\n";
    for (int i = 0; i < 40; ++i) text += "bogus" + std::to_string(i) + " = 1\n";
    const ParseResult r = ParseConfig(text);
    CHECK(r.warningCount == ParseResult::kMaxWarnings);
    CHECK(r.warningsDropped == 40 - ParseResult::kMaxWarnings);
    CHECK(r.warnings[0].line == 2);
}

TEST(ini_old_hook_selftest_key_is_accepted_and_ignored) {
    const ParseResult r = ParseConfig("[general]\nhook_selftest = on\n");
    CHECK(r.warningCount == 0);
    const ParseResult bad = ParseConfig("[general]\nhook_selftest = maybe\n");
    CHECK(bad.warningCount == 1);
}

TEST(ini_activate_mode_and_delay) {
    const Config defaults = ParseConfig("").config;
    CHECK(defaults.activation.mode == ActivateMode::Vr);
    CHECK(defaults.activation.delaySeconds == 10);

    const ParseResult a = ParseConfig("[general]\nactivate = DELAY\nactivate_delay_s = 45\n");
    CHECK(a.warningCount == 0);
    CHECK(a.config.activation.mode == ActivateMode::Delay);
    CHECK(a.config.activation.delaySeconds == 45);

    const ParseResult b = ParseConfig("[general]\nactivate = now\nactivate_delay_s = 0\n");
    CHECK(b.warningCount == 0 && b.config.activation.mode == ActivateMode::Now && b.config.activation.delaySeconds == 0);

    const ParseResult c = ParseConfig("[general]\nactivate = boot\n");
    CHECK(c.warningCount == 1);
    CHECK(c.config.activation.mode == ActivateMode::Vr);

    for (const char* bad : {"601", "-1", "abc", "2.5", ""}) {
        const ParseResult r = ParseConfig(std::string("[general]\nactivate_delay_s = ") + bad + "\n");
        CHECK(r.warningCount == 1);
        CHECK(r.config.activation.delaySeconds == 10);
    }
    CHECK(ParseConfig("[general]\nactivate_delay_s = 600\n").warningCount == 0);
}

TEST(ini_activate_fallback_seconds) {
    CHECK(ParseConfig("").config.activation.fallbackSeconds == 45);

    const ParseResult a = ParseConfig("[general]\nactivate_fallback_s = 120\n");
    CHECK(a.warningCount == 0 && a.config.activation.fallbackSeconds == 120);

    const ParseResult off = ParseConfig("[general]\nactivate_fallback_s = 0\n");
    CHECK(off.warningCount == 0 && off.config.activation.fallbackSeconds == 0);

    CHECK(ParseConfig("[general]\nactivate_fallback_s = 3600\n").warningCount == 0);
    for (const char* bad : {"3601", "-1", "abc", "1.5", ""}) {
        const ParseResult r = ParseConfig(std::string("[general]\nactivate_fallback_s = ") + bad + "\n");
        CHECK(r.warningCount == 1);
        CHECK(r.config.activation.fallbackSeconds == 45);
    }
}

TEST(ini_tracking_and_turn_keys) {
    const Config d = ParseConfig("").config;
    CHECK(d.trackWithMove);
    CHECK(d.trackingPitchOffsetDeg == 0.0f);

    const ParseResult r = ParseConfig(
        "[general]\ntracking = pad\ntracking_pitch_offset_deg = -20\n"
        "[primary]\nbtn.circle = turn_right\nturn_strength = 0.6\n[secondary]\nbtn.square = turn_left\n");
    CHECK(r.warningCount == 0);
    CHECK(!r.config.trackWithMove);
    CHECK(r.config.trackingPitchOffsetDeg == -20.0f);
    CHECK(r.config.profiles[0].buttons[static_cast<std::size_t>(MoveButton::Circle)].kind == ActionKind::TurnRight);
    CHECK(r.config.profiles[1].buttons[static_cast<std::size_t>(MoveButton::Square)].kind == ActionKind::TurnLeft);
    CHECK(r.config.profiles[0].turnStrength == 0.6f);

    CHECK(ParseConfig("[general]\ntracking = hmd\n").warningCount == 1);
    CHECK(ParseConfig("[general]\ntracking_pitch_offset_deg = 500\n").warningCount == 1);
    CHECK(ParseConfig("[primary]\nturn_strength = 0\n").config.profiles[0].turnStrength >= 0.1f);
}

TEST(ini_notifications_flag) {
    CHECK(ParseConfig("").config.notifications);
    const ParseResult r = ParseConfig("[general]\nnotifications = off\n");
    CHECK(r.warningCount == 0);
    CHECK(!r.config.notifications);
}

TEST(ini_move_enabled_and_start_delay) {
    const Config defaults = ParseConfig("").config;
    CHECK(defaults.moveEnabled);
    CHECK(defaults.moveStartDelayMs == 3000);

    const ParseResult r = ParseConfig("[general]\nmove_enabled = off\nmove_start_delay_ms = 0\n");
    CHECK(r.warningCount == 0);
    CHECK(!r.config.moveEnabled);
    CHECK(r.config.moveStartDelayMs == 0);

    const ParseResult hi = ParseConfig("[general]\nmove_start_delay_ms = 60000\n");
    CHECK(hi.warningCount == 0 && hi.config.moveStartDelayMs == 60000);

    for (const char* bad : {"60001", "-1", "abc", "1.5", ""}) {
        const ParseResult r2 = ParseConfig(std::string("[general]\nmove_start_delay_ms = ") + bad + "\n");
        CHECK(r2.warningCount == 1);
        CHECK(r2.config.moveStartDelayMs == 3000);
    }
}

TEST(ini_locomotion_defaults_are_the_documented_ones) {
    const ParseResult r = ParseConfig("");
    const SwingSettings& s = r.config.swing;
    CHECK(s.enabled);
    CHECK_NEAR(s.minRadPerSec, 2.5, 0.0);
    CHECK_NEAR(s.fullRadPerSec, 8.0, 0.0);
    CHECK_NEAR(s.attackMs, 60.0, 0.0);
    CHECK_NEAR(s.releaseMs, 300.0, 0.0);
    CHECK_NEAR(s.stickMax, 1.0, 0.0);
    CHECK(s.combine == SwingCombine::Mean);
    CHECK(!s.debugLog);
}

TEST(ini_locomotion_keys_parse) {
    const ParseResult r = ParseConfig(
        "[locomotion]\n"
        "swing_enabled = off\n"
        "swing_min_rad_s = 3\n"
        "swing_full_rad_s = 12.5\n"
        "swing_attack_ms = 40\n"
        "swing_release_ms = 450\n"
        "swing_stick_max = 0.75\n"
        "swing_curve = 1.5\n"
        "swing_combine = MAX\n"
        "swing_debug = on\n");
    CHECK(r.warningCount == 0);
    const SwingSettings& s = r.config.swing;
    CHECK(!s.enabled);
    CHECK_NEAR(s.minRadPerSec, 3.0, 0.0);
    CHECK_NEAR(s.fullRadPerSec, 12.5, 0.0);
    CHECK_NEAR(s.attackMs, 40.0, 0.0);
    CHECK_NEAR(s.releaseMs, 450.0, 0.0);
    CHECK_NEAR(s.stickMax, 0.75, 1e-6);
    CHECK_NEAR(s.curveExponent, 1.5, 0.0);
    CHECK(s.combine == SwingCombine::Max);
    CHECK(s.debugLog);
}

TEST(ini_locomotion_out_of_range_values_are_clamped_and_reported) {
    const ParseResult r = ParseConfig(
        "[locomotion]\n"
        "swing_stick_max = 7\n"
        "swing_release_ms = -5\n");
    CHECK(r.warningCount == 2);
    CHECK_NEAR(r.config.swing.stickMax, 1.0, 0.0);
    CHECK_NEAR(r.config.swing.releaseMs, 0.0, 0.0);
}

TEST(ini_locomotion_bad_values_keep_the_default) {
    const ParseResult r = ParseConfig(
        "[locomotion]\n"
        "swing_combine = median\n"
        "swing_min_rad_s = fast\n"
        "swing_enabled = maybe\n"
        "swing_bogus = 1\n");
    CHECK(r.warningCount == 4);
    CHECK(r.config.swing.combine == SwingCombine::Mean);
    CHECK_NEAR(r.config.swing.minRadPerSec, 2.5, 0.0);
    CHECK(r.config.swing.enabled);
}

TEST(ini_locomotion_full_must_exceed_min) {
    const ParseResult r = ParseConfig(
        "[locomotion]\n"
        "swing_full_rad_s = 4\n"
        "swing_min_rad_s = 6\n");  // order of the keys must not matter
    CHECK(r.warningCount == 1);
    CHECK(r.warnings[0].line == 0);
    CHECK_NEAR(r.config.swing.minRadPerSec, 6.0, 0.0);
    CHECK_NEAR(r.config.swing.fullRadPerSec, 6.1, 1e-5);
}

TEST(ini_fusion_keys_parse) {
    const ParseResult r = ParseConfig("[general]\naccel_sign = -1\nfusion_gain = 2.5\n");
    CHECK(r.warningCount == 0);
    CHECK_NEAR(r.config.fusion.accelSign, -1.0, 0.0);
    CHECK_NEAR(r.config.fusion.accelGain, 2.5, 0.0);

    const ParseResult bad = ParseConfig("[general]\naccel_sign = 2\n");
    CHECK(bad.warningCount == 1);
    CHECK_NEAR(bad.config.fusion.accelSign, 1.0, 0.0);
}

TEST(ini_there_is_no_ps_button_on_a_move) {
    const ParseResult r = ParseConfig("[primary]\nbtn.ps = cross\n");
    CHECK(r.warningCount == 1);
    CHECK(AnyWarningContains(r, "unknown Move button 'ps'"));
}

TEST(ini_parse_int32_strict) {
    std::int32_t v = 0;
    CHECK(ParseInt32Strict("0", v) && v == 0);
    CHECK(ParseInt32Strict("-1", v) && v == -1);
    CHECK(ParseInt32Strict("+42", v) && v == 42);
    CHECK(ParseInt32Strict("2147483647", v) && v == 2147483647);
    CHECK(ParseInt32Strict("-2147483648", v) && v == -2147483647 - 1);
    CHECK(!ParseInt32Strict("2147483648", v));
    CHECK(!ParseInt32Strict("-2147483649", v));
    CHECK(!ParseInt32Strict("99999999999999999999", v));
    CHECK(!ParseInt32Strict("", v));
    CHECK(!ParseInt32Strict("-", v));
    CHECK(!ParseInt32Strict("1.5", v));
    CHECK(!ParseInt32Strict("0x10", v));
    CHECK(!ParseInt32Strict(" 1", v));
}

TEST(ini_move_user_id_and_sensor_debug) {
    const ParseResult r = ParseConfig("[general]\nmove_user_id = 268435456\nsensor_debug = on\n");
    CHECK(r.warningCount == 0);
    CHECK(r.config.moveUserId == 268435456);  // exact, which a float could not promise for arbitrary ids
    CHECK(r.config.sensorLog);

    const ParseResult neg = ParseConfig("[general]\nmove_user_id = -5\n");
    CHECK(neg.warningCount == 1);
    CHECK(neg.config.moveUserId == -1);

    const ParseResult def = ParseConfig("");
    CHECK(def.config.moveUserId == -1);
    CHECK(!def.config.sensorLog);
}

TEST(ini_swap_moves) {
    CHECK(!ParseConfig("").config.swapMoves);
    const ParseResult r = ParseConfig("[general]\nswap_moves = on\n");
    CHECK(r.warningCount == 0);
    CHECK(r.config.swapMoves);
}

TEST(ini_walk_direction_and_r1_trigger) {
    CHECK(ParseConfig("").config.walkDirection == WalkDirection::Head);
    CHECK(ParseConfig("[locomotion]\nwalk_direction = game\n").config.walkDirection == WalkDirection::Game);
    CHECK(ParseConfig("[locomotion]\nwalk_direction = head_mirrored\n").config.walkDirection ==
          WalkDirection::HeadMirrored);
    const ParseResult bad = ParseConfig("[locomotion]\nwalk_direction = hand\n");
    CHECK(bad.warningCount == 1 && bad.config.walkDirection == WalkDirection::Head);
    CHECK(ParseConfig("[primary]\ntrigger = r1\n").config.profiles[0].trigger == TriggerTarget::R1);
}
