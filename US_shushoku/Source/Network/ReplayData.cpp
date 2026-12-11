/**
 * @file ReplayData.cpp
 * @brief リプレイを読む・置く（R3b）。
 */
#include "Network/ReplayData.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

namespace
{
    constexpr int KEEP_DAYS = 14;        ///< 落としたリプレイを置いておく日数（サーバーが残す期限と同じ）
    std::wstring g_server = L"default";   ///< 置き場所の箱の名前（つなぐサーバー）

    /// @brief %LOCALAPPDATA%\FairArena\replays
    fs::path Root()
    {
        wchar_t* base = nullptr;
        size_t len = 0;
        fs::path dir = L"replays";
        if (_wdupenv_s(&base, &len, L"LOCALAPPDATA") == 0 && base) dir = fs::path(base) / L"FairArena" / L"replays";
        std::free(base);
        return dir;
    }

    /// @brief 試合のリプレイの置き場所（箱が無ければ作る）
    fs::path PathOf(int64_t matchId)
    {
        const fs::path dir = Root() / g_server;
        std::error_code ec;
        fs::create_directories(dir, ec);
        return dir / (std::to_wstring(matchId) + L".farp");
    }

    /// @brief ファイルを丸ごと読んで ReplayData::Parse に渡す
    bool ReadFile(const fs::path& path, ReplayData::Match& out)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return ReplayData::Parse(bytes, out);
    }
}

namespace ReplayData
{
    size_t Match::FrameAt(uint32_t ms) const
    {
        const auto it = std::upper_bound(frames.begin(), frames.end(), ms,
            [](uint32_t v, const Frame& f) { return v < f.ms; });
        return it == frames.begin() ? 0 : (size_t)(it - frames.begin()) - 1;
    }

    size_t Match::FrameAtTick(double tick) const
    {
        const auto it = std::upper_bound(frames.begin(), frames.end(), tick,
            [](double v, const Frame& f) { return v < (double)f.tick; });
        return it == frames.begin() ? 0 : (size_t)(it - frames.begin()) - 1;
    }

    std::array<uint8_t, MAX_TEAMS> Match::ScoreAt(uint32_t ms) const
    {
        std::array<uint8_t, MAX_TEAMS> s{};
        for (const Score& sc : scores)
        {
            if (sc.ms > ms) break;
            s = sc.teamRounds;
        }
        return s;
    }

    int Match::RoundAt(uint32_t ms) const
    {
        int r = 0;
        for (int i = 0; i < (int)rounds.size(); ++i)
            if (rounds[i].startMs <= ms) r = i;
        return r;
    }

    bool Parse(const std::vector<uint8_t>& bytes, Match& out)
    {
        out = Match{};
        bool inRound = false, started = false;
        Round round;
        const bool ok = Replay::Read(bytes.data(), bytes.size(), [&](Replay::Rec kind, const uint8_t* body, size_t len) {
            switch (kind)
            {
            case Replay::Rec::Info:
                if (len >= sizeof(out.info)) std::memcpy(&out.info, body, sizeof(out.info));
                break;
            case Replay::Rec::TickKey:
            {
                Replay::TickHead head{};
                if (len < sizeof(head)) break;
                std::memcpy(&head, body, sizeof(head));
                if (head.seats > MAX_PLAYERS || len != Replay::TickSize(head.seats)) break;
                Frame f;
                f.ms = head.at.ms;
                f.tick = head.at.tick;
                f.roundRemainTicks = head.roundRemainTicks;
                f.seats = head.seats;
                std::memcpy(f.seat, body + sizeof(head), sizeof(Replay::SeatTick) * head.seats);
                // 最初のラウンドは、始まりの知らせ（GameStart は人ごとなので残らない）の代わりに最初の tick から
                if (!started)
                {
                    round = Round{ f.ms, f.ms };
                    inRound = started = true;
                }
                out.frames.push_back(f);
                break;
            }
            case Replay::Rec::Packet:
            {
                Replay::Stamp at{};
                if (len < sizeof(at) + 1) break;
                std::memcpy(&at, body, sizeof(at));
                const uint8_t* p = body + sizeof(at);
                const size_t n = len - sizeof(at);
                switch ((PacketType)p[0])
                {
                case PacketType::MapData:
                    if (n >= sizeof(out.map))
                    {
                        std::memcpy(&out.map, p, sizeof(out.map));
                        out.hasMap = true;
                    }
                    break;
                case PacketType::PlayerNames:
                {
                    PlayerNamesPacket pn{};
                    if (n >= sizeof(pn))
                    {
                        std::memcpy(&pn, p, sizeof(pn));
                        std::memcpy(out.names, pn.names, sizeof(out.names));
                    }
                    break;
                }
                case PacketType::HitResult:
                {
                    HitResultPacket h{};
                    if (n < sizeof(h)) break;
                    std::memcpy(&h, p, sizeof(h));
                    if (h.remainingHP > 0) break;
                    // 倒した1発だけ。同じ tick に重ねて当たった2発目（もう HP 0）は数えない
                    for (auto k = out.kills.rbegin(); k != out.kills.rend() && k->tick == at.tick; ++k)
                        if (k->target == h.targetID) return;
                    out.kills.push_back(Kill{ at.ms, at.tick, h.shooterID, h.targetID, h.isHeadshot });
                    break;
                }
                case PacketType::RoundStart:
                    round = Round{ at.ms, at.ms };
                    inRound = started = true;
                    break;
                case PacketType::RoundEnd:
                {
                    RoundEndPacket re{};
                    if (n < sizeof(re)) break;
                    std::memcpy(&re, p, sizeof(re));
                    if (inRound)
                    {
                        round.endMs = at.ms;
                        out.rounds.push_back(round);
                        inRound = false;
                    }
                    Score s;
                    s.ms = at.ms;
                    for (int t = 0; t < MAX_TEAMS; ++t) s.teamRounds[t] = re.teamRounds[t];
                    out.scores.push_back(s);
                    break;
                }
                case PacketType::PlayerConn:
                {
                    PlayerConnPacket pc{};
                    if (n < sizeof(pc)) break;
                    std::memcpy(&pc, p, sizeof(pc));
                    out.conns.push_back(Conn{ at.ms, pc.slot, pc.state });
                    break;
                }
                default:
                    break;
                }
                break;
            }
            case Replay::Rec::Detect:
            {
                Replay::DetectRec d{};
                if (len < sizeof(d)) break;
                std::memcpy(&d, body, sizeof(d));
                out.detections.push_back(Detection{ d.at.ms, d.seat, d.kind, d.stage, d.flags, d.count });
                break;
            }
            case Replay::Rec::End:
            {
                Replay::EndRec e{};
                if (len < sizeof(e)) break;
                std::memcpy(&e, body, sizeof(e));
                out.endMs = e.at.ms;
                out.winnerTeam = e.winnerTeam;
                out.endReason = e.endReason;
                break;
            }
            default:
                break;   // 外した（つながりの知らせの PlayerConn で分かる）、知らない種類
            }
            });
        if (!ok || out.frames.empty()) return false;
        if (inRound)
        {
            round.endMs = out.frames.back().ms;
            out.rounds.push_back(round);
        }
        out.endMs = (std::max)(out.endMs, out.frames.back().ms);
        return true;
    }

    void Start(const std::string& serverIp)
    {
        // 手元のサーバーと EC2 では試合の番号が重なるので、サーバーごとの箱に置く
        std::wstring name;
        for (char ch : serverIp) name += (std::isalnum((unsigned char)ch) || ch == '.' || ch == '-') ? (wchar_t)ch : L'_';
        if (!name.empty()) g_server = name;

        std::error_code ec;
        const auto now = fs::file_time_type::clock::now();
        for (const auto& e : fs::recursive_directory_iterator(Root(), ec))
        {
            if (!e.is_regular_file(ec)) continue;
            const auto when = fs::last_write_time(e.path(), ec);
            if (!ec && now - when > std::chrono::hours(24 * KEEP_DAYS)) fs::remove(e.path(), ec);
        }
    }

    bool Load(int64_t matchId, Match& out)
    {
        return ReadFile(PathOf(matchId), out);
    }

    bool LoadFile(const std::string& path, Match& out)
    {
        return ReadFile(fs::path(path), out);
    }

    bool Save(int64_t matchId, const std::string& bytes, Match& out)
    {
        if (!Parse(std::vector<uint8_t>(bytes.begin(), bytes.end()), out)) return false;
        // 書きかけを残さないよう .tmp に書いてから名前を変える。置けなくても再生はできる（次に見るときにもう一度落とす）
        const fs::path path = PathOf(matchId);
        fs::path tmp = path;
        tmp += L".tmp";
        std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
        file.write(bytes.data(), (std::streamsize)bytes.size());
        file.close();
        std::error_code ec;
        if (file) fs::rename(tmp, path, ec);
        if (!file || ec) fs::remove(tmp, ec);
        return true;
    }
}