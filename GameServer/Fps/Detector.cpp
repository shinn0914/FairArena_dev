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

    void SpeedWindow::Hold(bool on, double nowMs)
    {
        if (on == held) return;
        held = on;
        if (on)
        {
            heldAtMs = nowMs;
            return;
        }
        heldMs += nowMs - heldAtMs;
        rebase = haveLast;   // 止める前に入力があれば、明けた次の入力で段差を消す
    }

    bool SpeedWindow::Feed(uint32_t tick, double nowMs, double& ratio)
    {
        if (held) return false;   // 止めている間の入力は見ない（サーバーもそもそも受け取らない）
        const double clockMs = nowMs - heldMs;   // 止めていた間を除いた時計
        double offset = (double)tick - clockMs / TICK_MS + shift;
        if (rebase)
        {
            // 明けた最初の入力：止める前の最後の入力と同じ高さにそろえる
            shift += lastOffset - offset;
            offset = lastOffset;
            rebase = false;
        }
        lastOffset = offset;
        haveLast = true;
        if (!haveCur)
        {
            haveCur = true;
            curStartMs = clockMs;
            curMax = offset;
            return false;
        }
        if (offset > curMax) curMax = offset;
        if (clockMs - curStartMs < SPEED_WINDOW_MS) return false;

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
        curStartMs = clockMs;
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
        if (merge > 0 && !hits.empty() && nowTick - hits.back() < merge) return (uint32_t)hits.size();   // 前の1回にまとめる
        hits.push_back(nowTick);
        return (uint32_t)hits.size();
    }

    uint32_t WindowCount::InWindow(uint32_t nowTick)
    {
        Drop(nowTick);
        return (uint32_t)hits.size();
    }

    void ViewLag::Feed(uint32_t inputTick, uint32_t viewTick)
    {
        // 申告が無い・初めて・入力の番号が戻った（組み直しの後など）ときは、ここから測り直す
        if (viewTick == 0 || !have || inputTick <= lastInput)
        {
            have = (viewTick != 0);
            lag = 0.0;
        }
        else
        {
            const double inputStep = (double)(inputTick - lastInput);
            double viewStep = ((double)viewTick - (double)lastView) / (double)VIEW_TICK_ONE;
            if (viewStep < 0.0) viewStep = 0.0;   // 申告が戻った分は止まりにしない（撃つときだけ古い tick を申告する改造を許さない）
            lag += inputStep - viewStep;   // 申告が入力ほど進まなかった分だけ、画面が止まっていた
            if (lag < 0.0) lag = 0.0;      // まとめて届いて今に追いついた
        }
        lastInput = inputTick;
        lastView = viewTick;
    }

    bool CrossesLine(Kind k, const Seat& s)
    {
        switch (k)
        {
        case Kind::Pitch:
        case Kind::Buttons:
        case Kind::Buffer:
        case Kind::ViewAhead:                                // 届く前の申告も、M4d の計測で正直な人は0回だったので段1に上げた
            return s.counts[(int)k] > 0;                     // ありえない入力は1回で
        case Kind::Speed:
            return s.speedStrikes >= SPEED_STRIKE_LIMIT;     // 続けて速かった
        case Kind::OldView:
            return s.oldViewInWindow >= OLDVIEW_LIMIT;       // 窓の中で続いた
        case Kind::Stuffing:                                 // 回線の詰まりでも起きるので数えるだけ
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