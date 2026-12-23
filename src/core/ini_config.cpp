#include "ini_config.hpp"

#include <cmath>
#include <cstdarg>
#include <cstdio>

namespace hm {

namespace {

enum class Section { None, General, Primary, Secondary, Locomotion, Unknown };

enum class RangeResult { Ok, Clamped, Bad };

constexpr std::size_t kMaxToken = 63;  // longest key or value the parser keeps, anything longer is rejected

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// Non-throwing substring: std::string_view::substr throws on a bad position, and the PS4 build has no exceptions.
std::string_view Sub(std::string_view s, std::size_t pos, std::size_t count = std::string_view::npos) {
    if (pos > s.size()) pos = s.size();
    const std::size_t room = s.size() - pos;
    return std::string_view(s.data() + pos, count < room ? count : room);
}

bool HasPrefix(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (s[i] != prefix[i]) return false;
    }
    return true;
}

std::string_view Trim(std::string_view s) {
    while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
    return s;
}

// ASCII lower-casing into caller storage. false = does not fit.
class LowerToken {
public:
    bool Set(std::string_view s) {
        if (s.size() > kMaxToken) return false;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const char c = s[i];
            buf_[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        }
        buf_[s.size()] = '\0';
        len_ = s.size();
        return true;
    }
    [[nodiscard]] std::string_view view() const { return {buf_, len_}; }

private:
    char buf_[kMaxToken + 1] = {};
    std::size_t len_ = 0;
};

class Warnings {
public:
    explicit Warnings(ParseResult& r) : r_(r) {}

#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 3, 4)))
#endif
    void Add(int line, const char* fmt, ...) {
        if (r_.warningCount >= ParseResult::kMaxWarnings) {
            ++r_.warningsDropped;
            return;
        }
        ConfigWarning& w = r_.warnings[r_.warningCount++];
        w.line = line;
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(w.text, sizeof(w.text), fmt, args);
        va_end(args);
    }

private:
    ParseResult& r_;
};

bool ParseBool(std::string_view v, bool& out) {
    if (v == "1" || v == "true" || v == "on" || v == "yes") {
        out = true;
        return true;
    }
    if (v == "0" || v == "false" || v == "off" || v == "no") {
        out = false;
        return true;
    }
    return false;
}

RangeResult ParseRanged(std::string_view v, float lo, float hi, float& dst) {
    float f = 0.0f;
    if (!ParseFloatStrict(v, f)) return RangeResult::Bad;
    if (f < lo || f > hi) {
        dst = f < lo ? lo : hi;
        return RangeResult::Clamped;
    }
    dst = f;
    return RangeResult::Ok;
}

bool ParseAxisMap(std::string_view v, AxisMap& out) {
    AxisMap m;
    std::size_t count = 0;
    std::size_t i = 0;
    while (i < v.size()) {
        while (i < v.size() && (v[i] == ' ' || v[i] == '\t' || v[i] == ',')) ++i;
        if (i >= v.size()) break;

        int sign = 1;
        if (v[i] == '+' || v[i] == '-') {
            sign = (v[i] == '-') ? -1 : 1;
            ++i;
        }
        if (i >= v.size()) return false;

        int axis = -1;
        if (v[i] == 'x') axis = 0;
        else if (v[i] == 'y') axis = 1;
        else if (v[i] == 'z') axis = 2;
        else return false;
        ++i;

        if (i < v.size() && v[i] != ' ' && v[i] != '\t' && v[i] != ',') return false;
        if (count >= 3) return false;
        m.from[count] = axis;
        m.sign[count] = sign;
        ++count;
    }
    if (count != 3 || !IsValidAxisMap(m)) return false;
    out = m;
    return true;
}

// Same reporting as the lambdas in ApplyProfileKey, shared by the sections that are not controller profiles.
bool ApplyRanged(std::string_view value, const char* name, float lo, float hi, float& dst, Warnings& warnings,
                 int line) {
    switch (ParseRanged(value, lo, hi, dst)) {
        case RangeResult::Ok: return true;
        case RangeResult::Clamped:
            warnings.Add(line, "'%s' out of range, clamped to [%g, %g]", name, static_cast<double>(lo),
                         static_cast<double>(hi));
            return false;
        case RangeResult::Bad: break;
    }
    warnings.Add(line, "'%s' is not a number", name);
    return false;
}

// [locomotion]. Returns true when nothing was wrong.
bool ApplyLocomotionKey(SwingSettings& s, std::string_view key, std::string_view value, Warnings& warnings,
                        int line) {
    const auto boolean = [&](const char* name, bool& dst) {
        if (ParseBool(value, dst)) return true;
        warnings.Add(line, "'%s' expects on/off", name);
        return false;
    };

    if (key == "swing_enabled") return boolean("swing_enabled", s.enabled);
    if (key == "swing_debug") return boolean("swing_debug", s.debugLog);
    if (key == "swing_min_rad_s") return ApplyRanged(value, "swing_min_rad_s", 0.2f, 30.0f, s.minRadPerSec, warnings, line);
    if (key == "swing_full_rad_s") return ApplyRanged(value, "swing_full_rad_s", 0.5f, 60.0f, s.fullRadPerSec, warnings, line);
    if (key == "swing_attack_ms") return ApplyRanged(value, "swing_attack_ms", 0.0f, 1000.0f, s.attackMs, warnings, line);
    if (key == "swing_release_ms") return ApplyRanged(value, "swing_release_ms", 0.0f, 3000.0f, s.releaseMs, warnings, line);
    if (key == "swing_stick_max") return ApplyRanged(value, "swing_stick_max", 0.05f, 1.0f, s.stickMax, warnings, line);
    if (key == "swing_curve") return ApplyRanged(value, "swing_curve", 0.25f, 4.0f, s.curveExponent, warnings, line);
    if (key == "swing_combine") {
        if (value == "mean") s.combine = SwingCombine::Mean;
        else if (value == "max") s.combine = SwingCombine::Max;
        else {
            warnings.Add(line, "'swing_combine' expects mean or max");
            return false;
        }
        return true;
    }

    warnings.Add(line, "unknown key '%.*s'", static_cast<int>(key.size()), key.data());
    return false;
}

// Reports a problem through `warnings` (value may still have been clamped in). Returns true when nothing was wrong.
bool ApplyProfileKey(ControllerProfile& p, std::string_view key, std::string_view value, Warnings& warnings,
                     int line) {
    const auto ranged = [&](const char* name, float lo, float hi, float& dst) {
        return ApplyRanged(value, name, lo, hi, dst, warnings, line);
    };
    const auto boolean = [&](const char* name, bool& dst) {
        if (ParseBool(value, dst)) return true;
        warnings.Add(line, "'%s' expects on/off", name);
        return false;
    };

    if (key == "aim") return boolean("aim", p.aimEnabled);
    if (key == "invert_pitch") return boolean("invert_pitch", p.aim.invertPitch);
    if (key == "max_yaw_deg") return ranged("max_yaw_deg", 1.0f, 180.0f, p.aim.maxYawDeg);
    if (key == "max_pitch_deg") return ranged("max_pitch_deg", 1.0f, 89.0f, p.aim.maxPitchDeg);
    if (key == "max_rate_deg_per_sec") return ranged("max_rate_deg_per_sec", 10.0f, 2000.0f, p.aim.maxRateDegPerSec);
    if (key == "deadzone") return ranged("deadzone", 0.0f, 0.95f, p.aim.deadzone);
    if (key == "curve") return ranged("curve", 0.25f, 4.0f, p.aim.curveExponent);
    if (key == "smoothing_ms") return ranged("smoothing_ms", 0.0f, 500.0f, p.aim.smoothingMs);
    if (key == "turn_strength") return ranged("turn_strength", 0.1f, 1.0f, p.turnStrength);
    if (key == "trigger_threshold") return ranged("trigger_threshold", 0.05f, 1.0f, p.triggerDigitalThreshold);

    if (key == "aim_mode") {
        if (value == "deflection") p.aim.mode = AimMode::Deflection;
        else if (value == "rate") p.aim.mode = AimMode::Rate;
        else {
            warnings.Add(line, "'aim_mode' expects deflection or rate");
            return false;
        }
        return true;
    }

    if (key == "trigger") {
        if (value == "none") p.trigger = TriggerTarget::None;
        else if (value == "l2") p.trigger = TriggerTarget::L2;
        else if (value == "r2") p.trigger = TriggerTarget::R2;
        else if (value == "r1") p.trigger = TriggerTarget::R1;
        else {
            warnings.Add(line, "'trigger' expects none, l2, r2 or r1");
            return false;
        }
        return true;
    }

    if (HasPrefix(key, "btn.")) {
        const std::string_view name = Sub(key, 4);
        const auto from = ParseMoveButton(name);
        if (!from) {
            warnings.Add(line, "unknown Move button '%.*s'", static_cast<int>(name.size()), name.data());
            return false;
        }
        Action action;
        if (value == "none") {
            action.kind = ActionKind::None;
        } else if (value == "recenter") {
            action.kind = ActionKind::Recenter;
        } else if (value == "turn_left") {
            action.kind = ActionKind::TurnLeft;
        } else if (value == "turn_right") {
            action.kind = ActionKind::TurnRight;
        } else if (const auto to = ParsePadButton(value)) {
            action.kind = ActionKind::Pad;
            action.pad = *to;
        } else {
            warnings.Add(line, "unknown pad button '%.*s'", static_cast<int>(value.size()), value.data());
            return false;
        }
        p.buttons[static_cast<std::size_t>(*from)] = action;
        return true;
    }

    warnings.Add(line, "unknown key '%.*s'", static_cast<int>(key.size()), key.data());
    return false;
}

}  // namespace

bool ParseFloatStrict(std::string_view text, float& out) {
    std::size_t i = 0;
    const std::size_t n = text.size();
    if (n == 0) return false;

    bool negative = false;
    if (text[i] == '+' || text[i] == '-') {
        negative = text[i] == '-';
        ++i;
    }

    double mantissa = 0.0;
    int significant = 0;   // significant digits folded into the mantissa so far (leading zeros do not count)
    int dropped = 0;       // integer digits beyond what a double holds exactly, tracked as a power of ten
    int fractionDigits = 0;
    bool sawDigits = false;

    while (i < n && text[i] >= '0' && text[i] <= '9') {
        sawDigits = true;
        if (significant < 18) {
            mantissa = mantissa * 10.0 + (text[i] - '0');
            if (mantissa != 0.0) ++significant;
        } else {
            ++dropped;
        }
        ++i;
    }

    if (i < n && text[i] == '.') {
        ++i;
        while (i < n && text[i] >= '0' && text[i] <= '9') {
            sawDigits = true;
            if (significant < 18) {
                mantissa = mantissa * 10.0 + (text[i] - '0');
                if (mantissa != 0.0) ++significant;
                ++fractionDigits;
            }
            ++i;
        }
    }
    if (!sawDigits) return false;

    int exponent = 0;
    if (i < n && (text[i] == 'e' || text[i] == 'E')) {
        ++i;
        bool expNegative = false;
        if (i < n && (text[i] == '+' || text[i] == '-')) {
            expNegative = text[i] == '-';
            ++i;
        }
        const std::size_t expStart = i;
        while (i < n && text[i] >= '0' && text[i] <= '9') {
            if (exponent < 10000) exponent = exponent * 10 + (text[i] - '0');
            ++i;
        }
        if (i == expStart) return false;
        if (expNegative) exponent = -exponent;
    }
    if (i != n) return false;

    int scale = exponent + dropped - fractionDigits;
    if (scale > 60) scale = 60;    // anything this large overflows float below anyway
    if (scale < -60) scale = -60;  // and this underflows to zero
    double value = mantissa;
    for (; scale > 0; --scale) value *= 10.0;
    for (; scale < 0; ++scale) value /= 10.0;
    if (negative) value = -value;

    const float f = static_cast<float>(value);
    if (!std::isfinite(f)) return false;
    out = f;
    return true;
}

bool ParseInt32Strict(std::string_view text, std::int32_t& out) {
    std::size_t i = 0;
    bool negative = false;
    if (!text.empty() && (text[0] == '+' || text[0] == '-')) {
        negative = text[0] == '-';
        i = 1;
    }
    if (i >= text.size()) return false;

    std::int64_t value = 0;
    for (; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
        value = value * 10 + (text[i] - '0');
        if (value > 2147483648ll) return false;  // already out of range, and keeps the accumulator from overflowing
    }
    if (negative) value = -value;
    if (value < -2147483648ll || value > 2147483647ll) return false;
    out = static_cast<std::int32_t>(value);
    return true;
}

ParseResult ParseConfig(std::string_view text) {
    ParseResult result;
    Warnings warnings(result);
    Config& cfg = result.config;
    Section section = Section::None;

    int lineNo = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        const std::string_view line = Trim(Sub(text, pos, eol - pos));
        pos = eol + 1;
        ++lineNo;

        if (line.empty() || line.front() == ';' || line.front() == '#') continue;

        if (line.front() == '[') {
            const std::size_t close = line.find(']');
            if (close == std::string_view::npos) {
                warnings.Add(lineNo, "unterminated section header");
                section = Section::Unknown;
                continue;
            }
            LowerToken name;
            if (!name.Set(Trim(Sub(line, 1, close - 1)))) {
                warnings.Add(lineNo, "section name too long");
                section = Section::Unknown;
                continue;
            }
            if (name.view() == "general") section = Section::General;
            else if (name.view() == "primary") section = Section::Primary;
            else if (name.view() == "secondary") section = Section::Secondary;
            else if (name.view() == "locomotion") section = Section::Locomotion;
            else {
                warnings.Add(lineNo, "unknown section '%.*s'", static_cast<int>(name.view().size()),
                             name.view().data());
                section = Section::Unknown;
            }
            continue;
        }

        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            warnings.Add(lineNo, "expected key = value");
            continue;
        }
        LowerToken keyToken;
        LowerToken valueToken;
        if (!keyToken.Set(Trim(Sub(line, 0, eq))) || !valueToken.Set(Trim(Sub(line, eq + 1)))) {
            warnings.Add(lineNo, "key or value longer than %d characters", static_cast<int>(kMaxToken));
            continue;
        }
        const std::string_view key = keyToken.view();
        const std::string_view value = valueToken.view();

        switch (section) {
            case Section::None:
                warnings.Add(lineNo, "key outside any section");
                break;
            case Section::Unknown:
                break;  // already warned at the header
            case Section::General: {
                bool ok = true;
                if (key == "enabled") ok = ParseBool(value, cfg.enabled);
                else if (key == "inject_all_handles") ok = ParseBool(value, cfg.injectAllHandles);
                else if (key == "notifications") ok = ParseBool(value, cfg.notifications);
                else if (key == "move_enabled") ok = ParseBool(value, cfg.moveEnabled);
                else if (key == "hook_selftest") {  // old key: the hooks are always installed now, so it has no effect
                    bool ignored = false;
                    ok = ParseBool(value, ignored);
                } else if (key == "activate") {
                    ok = true;
                    if (value == "vr") cfg.activation.mode = ActivateMode::Vr;
                    else if (value == "delay") cfg.activation.mode = ActivateMode::Delay;
                    else if (value == "now") cfg.activation.mode = ActivateMode::Now;
                    else ok = false;
                } else if (key == "activate_delay_s") {
                    std::int32_t seconds = 0;
                    ok = ParseInt32Strict(value, seconds) && seconds >= 0 && seconds <= 600;
                    if (ok) cfg.activation.delaySeconds = seconds;
                } else if (key == "activate_fallback_s") {
                    std::int32_t seconds = 0;
                    ok = ParseInt32Strict(value, seconds) && seconds >= 0 && seconds <= 3600;
                    if (ok) cfg.activation.fallbackSeconds = seconds;
                } else if (key == "move_start_delay_ms") {
                    std::int32_t ms = 0;
                    ok = ParseInt32Strict(value, ms) && ms >= 0 && ms <= 60000;
                    if (ok) cfg.moveStartDelayMs = ms;
                }
                else if (key == "orientation_axes") ok = ParseAxisMap(value, cfg.orientationAxes);
                else if (key == "sensor_debug") ok = ParseBool(value, cfg.sensorLog);
                else if (key == "swap_moves") ok = ParseBool(value, cfg.swapMoves);
                else if (key == "tracking") {
                    ok = value == "move" || value == "pad";
                    if (ok) cfg.trackWithMove = value == "move";
                } else if (key == "tracking_pitch_offset_deg") {
                    float degrees = 0.0f;
                    ok = ParseFloatStrict(value, degrees) && degrees >= -180.0f && degrees <= 180.0f;
                    if (ok) cfg.trackingPitchOffsetDeg = degrees;
                }
                else if (key == "move_user_id") {
                    std::int32_t id = -1;
                    ok = ParseInt32Strict(value, id) && id >= -1;
                    if (ok) cfg.moveUserId = id;
                } else if (key == "accel_sign") {
                    if (value == "1" || value == "+1") cfg.fusion.accelSign = 1.0f;
                    else if (value == "-1") cfg.fusion.accelSign = -1.0f;
                    else ok = false;
                } else if (key == "fusion_gain") {
                    (void)ApplyRanged(value, "fusion_gain", 0.0f, 20.0f, cfg.fusion.accelGain, warnings, lineNo);
                } else {
                    warnings.Add(lineNo, "unknown key '%.*s'", static_cast<int>(key.size()), key.data());
                    break;
                }
                if (!ok) warnings.Add(lineNo, "bad value for '%.*s'", static_cast<int>(key.size()), key.data());
                break;
            }
            case Section::Locomotion:
                if (key == "walk_direction") {
                    if (value == "head") cfg.walkDirection = WalkDirection::Head;
                    else if (value == "head_mirrored") cfg.walkDirection = WalkDirection::HeadMirrored;
                    else if (value == "game") cfg.walkDirection = WalkDirection::Game;
                    else warnings.Add(lineNo, "'walk_direction' expects head, head_mirrored or game");
                    break;
                }
                (void)ApplyLocomotionKey(cfg.swing, key, value, warnings, lineNo);
                break;
            case Section::Primary:
            case Section::Secondary: {
                ControllerProfile& profile = cfg.profiles[section == Section::Primary ? 0 : 1];
                (void)ApplyProfileKey(profile, key, value, warnings, lineNo);
                break;
            }
        }
    }

    // Cross-key check, reported once at the end because the two keys can appear in any order.
    if (cfg.swing.fullRadPerSec < cfg.swing.minRadPerSec + 0.1f) {
        warnings.Add(0, "swing_full_rad_s must exceed swing_min_rad_s by at least 0.1, using %g",
                     static_cast<double>(cfg.swing.minRadPerSec + 0.1f));
        cfg.swing.fullRadPerSec = cfg.swing.minRadPerSec + 0.1f;
    }
    return result;
}

}  // namespace hm
