#include "Detector.h"
#include "Link/MatchReport.h"

namespace Detect
{
    namespace
    {
        constexpr double TICK_MS = 1000.0 / 60.0;

        const KindInfo INFOS[KIND_COUNT] = {
            { "pitch",      Stage::Impossible },
            { "buttons",    Stage::Impossible },
            { "buffer",     Stage::Impossible },
            { "view_ahead", Stage::Impossible },
            { "speed",      Stage::Suspicious },
            { "old_view",   Stage::Suspicious },
            { "stuffing",   Stage::CountOnly },
        };
    }

    const KindInfo& Info(Kind k)
    {
        static const KindInfo unknown{ "unknown", Stage::CountOnly };
        const int i = (int)k;
        return (i >= 0 && i < KIND_COUNT) ? INFOS[i] : unknown;
    }

    bool PitchOutOfRange(uint16_t pitch)
    {
        const int32_t v = (int16_t)pitch;   // 符号つきに戻す（-32768〜32767）
        return v > PITCH_LIMIT || v < -PITCH_LIMIT;
    }

    bool UnusedButtons(uint8_t buttons)
    {
        return (buttons & (uint8_t)~BUTTONS_USED) != 0;
    }

    uint32_t CheckInput(const PlayerInputPacket& p, uint32_t maxBufferTicks)
    {
        uint32_t found = 0;
        for (int k = 0; k < 3; ++k)
        {
            if (PitchOutOfRange(p.pitch[k])) found |= 1u << (uint32_t)Kind::Pitch;
            if (UnusedButtons(p.buttons[k])) found |= 1u << (uint32_t)Kind::Buttons;
        }
        if (p.bufferTicks > maxBufferTicks) found |= 1u << (uint32_t)Kind::Buffer;
        return found;
    }

    bool SpeedWindow::Feed(uint32_t tick, double nowMs, double& ratio)
    {
        const double offset = (double)tick - nowMs / TICK_MS;
        if (!haveCur)
        {
            haveCur = true;
            curStartMs = nowMs;
            curMax = offset;
            return false;
        }
        if (offset > curMax) curMax = offset;
        if (nowMs - curStartMs < SPEED_WINDOW_MS) return false;

        // 窓が閉じた。前の窓の最大からの伸びが、窓の間に余分に進んだ tick
        bool judged = false;
        if (havePrev)
        {
            const double spanTicks = (curStartMs - prevStartMs) / TICK_MS;
            if (spanTicks > 0.0)
            {
                ratio = 1.0 + (curMax - prevMax) / spanTicks;
                judged = true;
            }
        }
        havePrev = true;
        prevStartMs = curStartMs;
        prevMax = curMax;
        // 次の窓はこの入力から
        curStartMs = nowMs;
        curMax = offset;
        return judged;
    }

    void WindowCount::Drop(uint32_t nowTick)
    {
        while (!hits.empty() && nowTick - hits.front() >= window) hits.pop_front();
    }

    uint32_t WindowCount::Hit(uint32_t nowTick)
    {
        Drop(nowTick);
        hits.push_back(nowTick);
        return (uint32_t)hits.size();
    }

    uint32_t WindowCount::InWindow(uint32_t nowTick)
    {
        Drop(nowTick);
        return (uint32_t)hits.size();
    }

    bool CrossesLine(Kind k, const Seat& s)
    {
        switch (k)
        {
        case Kind::Pitch:
        case Kind::Buttons:
        case Kind::Buffer:
            return s.counts[(int)k] > 0;                     // ありえない入力は1回で
        case Kind::Speed:
            return s.speedStrikes >= SPEED_STRIKE_LIMIT;     // 続けて速かった
        case Kind::OldView:
            return s.oldViewInWindow >= OLDVIEW_LIMIT;       // 窓の中で続いた
        case Kind::ViewAhead:                                // 0回と確かめるまでは記録だけ
        case Kind::Stuffing:                                 // 回線の詰まりでも起きるので数えるだけ（本人の答え）
        default:
            return false;
        }
    }

    bool ParseMode(const std::string& s, Mode& out)
    {
        if (s == "off") { out = Mode::Off; return true; }
        if (s == "record") { out = Mode::Record; return true; }
        if (s == "enforce") { out = Mode::Enforce; return true; }
        return false;
    }

    const char* ModeName(Mode m)
    {
        switch (m)
        {
        case Mode::Off: return "off";
        case Mode::Record: return "record";
        case Mode::Enforce: return "enforce";
        }
        return "?";
    }

    void FillAdmin(const Seat& s, uint32_t oldViewInWindow, AdminSeatDetect& out)
    {
        using namespace MatchReport;
        out = AdminSeatDetect{};
        for (int k = 0; k < KIND_COUNT; ++k) out.counts[k] = Sat16((double)s.counts[k]);
        out.speedLast1000 = Sat16(s.speedLastRatio * 1000.0);
        out.speedMax1000 = Sat16(s.speedMaxRatio * 1000.0);
        out.speedStrikes = Sat8((double)s.speedStrikes);
        out.oldViewInWindow = Sat8((double)oldViewInWindow);
        out.oldViewMax = Sat8((double)s.oldViewMax);
        out.line = s.overLine ? (uint8_t)((int)s.overLineKind + 1) : (uint8_t)0;
    }

    void FillRules(Mode m, AdminDetectRules& out)
    {
        out = AdminDetectRules{};
        out.mode = (uint8_t)m;
        out.speedStrikeLimit = (uint8_t)SPEED_STRIKE_LIMIT;
        out.speedLimit1000 = MatchReport::Sat16(SPEED_RATIO_LIMIT * 1000.0);
        out.oldViewLimit = (uint8_t)OLDVIEW_LIMIT;
        out.oldViewWindowS = (uint16_t)(OLDVIEW_WINDOW_TICKS / 60);
    }
}