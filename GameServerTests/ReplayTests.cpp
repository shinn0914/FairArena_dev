#include "Replay/ReplayWriter.h"
#include "Net/ReplayFile.h"
#include "Link/AdminMessages.h"
#include "TestCheck.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

/**
 * @file ReplayTests.cpp
 * @brief リプレイの自己試験（R1）。縮めて戻せるか、書いた物を頭から読めるか、指紋が合うか、壊れた物を断るか。
 *        一時フォルダーに書いて、終わったら消す
 */
namespace ReplayTest
{
    using Test::Result;
    using Test::Check;
    namespace fs = std::filesystem;

    std::vector<uint8_t> ReadAll(const std::string& path)
    {
        std::ifstream in(path, std::ios::binary);
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    /// @brief 縮めて戻す
    void TestPack(Result& r)
    {
        std::vector<uint8_t> prev(300), cur(300), out, back(300);
        for (size_t i = 0; i < prev.size(); ++i) prev[i] = (uint8_t)(i * 7);
        cur = prev;
        Replay::Pack(cur.data(), prev.data(), cur.size(), out);
        Check(r, out.size() <= 3, "replay: 同じ tick は、0 の続きだけ（数バイト）になる");
        Check(r, Replay::Unpack(out.data(), out.size(), prev.data(), prev.size(), back.data()) && back == cur,
            "replay: 同じ tick を戻せる");

        // ばらばらに違う所（1つだけの 0・長いそのままの続き・最後の1バイト）
        for (size_t i = 0; i < cur.size(); i += 3) cur[i] ^= 0x5A;
        for (size_t i = 100; i < 260; ++i) cur[i] ^= 0x11;
        cur[299] ^= 1;
        Replay::Pack(cur.data(), prev.data(), cur.size(), out);
        Check(r, Replay::Unpack(out.data(), out.size(), prev.data(), prev.size(), back.data()) && back == cur,
            "replay: ばらばらに違う tick も戻せる");

        // 壊れた物は断る（長さが足りない・余る）
        Check(r, !Replay::Unpack(out.data(), out.size() - 1, prev.data(), prev.size(), back.data()),
            "replay: 途中で切れた差分は断る");
        const uint8_t tooLong[] = { 0xFF, 0xFF, 0xFF };   // 0 を 384 個（300 より多い）
        Check(r, !Replay::Unpack(tooLong, sizeof(tooLong), prev.data(), prev.size(), back.data()),
            "replay: tick より長い差分は断る");
    }

    /// @brief 書いて、頭から読む
    void TestWriteRead(Result& r)
    {
        const fs::path dir = fs::temp_directory_path() / ("fa_replay_test_" + std::to_string(randombytes_random()));
        std::string path;
        {
            ReplayWriter w;
            Check(r, w.Open(dir.string(), 0xABCDull, 7800, PROTOCOL_VERSION), "replay: 書き始められる（フォルダーも作る）");
            Replay::Info info{};
            info.sessionId = 0xABCD;
            info.port = 7800;
            info.seats = 2;
            info.team[1] = 1;
            w.Info(info);
            HitResultPacket hit{};
            hit.shooterID = 0;
            hit.targetID = 1;
            hit.damage = 25;
            w.Packet(Replay::Stamp{ 10, 5 }, &hit, sizeof(hit));

            // 2人で130 tick、そのあと4人で10 tick（人数が変わったら丸ごと）
            for (uint32_t t = 0; t < 140; ++t)
            {
                Replay::TickHead h{};
                h.at.ms = 1000 + t * 16;
                h.at.tick = 100 + t;
                h.roundRemainTicks = (uint16_t)(3600 - t);
                h.seats = t < 130 ? 2 : 4;
                Replay::SeatTick s[MAX_PLAYERS] = {};
                for (int i = 0; i < h.seats; ++i)
                {
                    s[i].view.x = 1.0f + 0.05f * (float)t * (float)(i + 1);
                    s[i].view.hp = (uint8_t)(100 - (t / 10));
                    s[i].ammo = (uint8_t)(30 - (t % 30));
                    s[i].viewBack = i == 0 ? Replay::NO_VIEW : (uint16_t)(t * 3);
                }
                w.Tick(h, s);
            }
            Replay::DetectRec d{};
            d.seat = 1;
            d.kind = 3;
            d.stage = 1;
            d.flags = DETECT_LINE;
            d.count = 1;
            w.Detect(d);
            Replay::KickRec k{};
            k.seat = 1;
            w.Kick(k);
            Replay::EndRec end{};
            end.winnerTeam = MATCH_VOID;
            end.endReason = END_VOID;
            Check(r, w.Close(end) && w.Done(), "replay: 閉じて名前を付け直せる（出来上がりの印も立つ）");
            path = w.Path();
            Check(r, fs::exists(path) && !fs::exists(path + ".tmp"), "replay: 出来上がりだけが残り、.tmp は残らない");
            Check(r, path.size() > 26 && path.substr(path.size() - 26) == "000000000000abcd_7800.farp",
                "replay: 名前は sessionID（16桁の16進）_ポート.farp");

            const std::vector<uint8_t> file = ReadAll(path);
            Check(r, file.size() == w.Bytes(), "replay: 数えた大きさとファイルの大きさが同じ");
            uint8_t sha[crypto_hash_sha256_BYTES];
            crypto_hash_sha256(sha, file.data(), file.size());
            Check(r, std::memcmp(sha, w.Sha256(), sizeof(sha)) == 0, "replay: 書きながら数えた SHA-256 がファイルと同じ");
            Check(r, file.size() < 140 * Replay::TickSize(2), "replay: 縮めた（毎 tick を丸ごと書くより小さい）");

            // 頭から読む
            int infos = 0, packets = 0, ticks = 0, detects = 0, kicks = 0, ends = 0;
            bool ticksOk = true, packetOk = false, endOk = false;
            const bool ok = Replay::Read(file.data(), file.size(), [&](Replay::Rec kind, const uint8_t* body, size_t len) {
                switch (kind)
                {
                case Replay::Rec::Info: ++infos; break;
                case Replay::Rec::Packet:
                {
                    ++packets;
                    HitResultPacket h{};
                    packetOk = len == sizeof(Replay::Stamp) + sizeof(h);
                    if (packetOk) std::memcpy(&h, body + sizeof(Replay::Stamp), sizeof(h));
                    packetOk = packetOk && h.damage == 25 && h.targetID == 1;
                    break;
                }
                case Replay::Rec::TickKey:
                {
                    Replay::TickHead h{};
                    std::memcpy(&h, body, sizeof(h));
                    const uint32_t t = (uint32_t)ticks;
                    Replay::SeatTick s1{};
                    if (len != Replay::TickSize(h.seats) || h.seats < 2) { ticksOk = false; break; }
                    std::memcpy(&s1, body + sizeof(h) + sizeof(Replay::SeatTick), sizeof(s1));
                    if (h.at.tick != 100 + t || h.at.ms != 1000 + t * 16 || h.seats != (t < 130 ? 2 : 4) ||
                        s1.view.x != 1.0f + 0.05f * (float)t * 2.0f || s1.viewBack != (uint16_t)(t * 3) || s1.ammo != (uint8_t)(30 - (t % 30)))
                        ticksOk = false;
                    ++ticks;
                    break;
                }
                case Replay::Rec::Detect: ++detects; break;
                case Replay::Rec::Kick: ++kicks; break;
                case Replay::Rec::End:
                {
                    ++ends;
                    Replay::EndRec e{};
                    endOk = len == sizeof(e);
                    if (endOk) std::memcpy(&e, body, sizeof(e));
                    endOk = endOk && e.winnerTeam == MATCH_VOID && e.endReason == END_VOID;
                    break;
                }
                default: break;
                }
                });
            Check(r, ok, "replay: 書いた物を頭から読める");
            Check(r, infos == 1 && packets == 1 && detects == 1 && kicks == 1 && ends == 1 && packetOk && endOk,
                "replay: 試合の情報・パケット・検知・外した・終わりが1つずつ、中身も同じ");
            Check(r, ticks == 140 && ticksOk, "replay: 毎 tick を全部、同じ値に戻せる（丸ごとの間の差分も、人数が変わったときも）");

            // 壊れた物は断る
            std::vector<uint8_t> bad = file;
            bad[0] = 'X';
            Check(r, !Replay::Read(bad.data(), bad.size(), [](Replay::Rec, const uint8_t*, size_t) {}), "replay: 印が違う物は断る");
            bad = file;
            bad.resize(bad.size() - 2);
            Check(r, !Replay::Read(bad.data(), bad.size(), [](Replay::Rec, const uint8_t*, size_t) {}), "replay: 途中で切れた物は断る");
        }

        // 閉じないまま捨てたら（サーバーを止めた）、途中のファイルは残らない
        {
            ReplayWriter w;
            w.Open(dir.string(), 0x99, 7801, PROTOCOL_VERSION);
            Replay::Info info{};
            w.Info(info);
        }
        Check(r, !fs::exists(dir / "0000000000000099_7801.farp.tmp") && !fs::exists(dir / "0000000000000099_7801.farp"),
            "replay: 閉じずに終わった試合のファイルは残さない");

        // ディスクの空きが下限を切っていたら書かない（RS-3b）。試合は続くので、Close も何もしない
        {
            ReplayWriter w;
            Check(r, !w.Open(dir.string(), 0x98, 7801, PROTOCOL_VERSION, ~0ull) && !w.IsOpen() && !w.Done(),
                "replay: 空きが下限を切っていたら書き始めない");
            Replay::EndRec end{};
            Check(r, !w.Close(end) && w.Bytes() == 0 && !fs::exists(dir / Replay::FileName(0x98, 7801)),
                "replay: 書かなかった試合は、大きさ 0 でファイルも無い");
        }
        Check(r, Replay::FileName(0x1234ABCDull, 7803) == "000000001234abcd_7803.farp", "replay: 名前の形（ランクサーバーも同じ関数で探す）");

        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    /// @brief プレイヤーに配る版（R3c）：検知の記録だけを抜き、検知のモードを伏せる。tick の差分は抜いた後も同じに読める
    void TestForPlayers(Result& r)
    {
        const fs::path dir = fs::temp_directory_path() / ("fa_replay_players_" + std::to_string(randombytes_random()));
        ReplayWriter w;
        w.Open(dir.string(), 0x77, 7800, PROTOCOL_VERSION);
        Replay::Info info{};
        info.seats = 2;
        info.detectMode = 2;
        w.Info(info);
        for (uint32_t t = 0; t < 90; ++t)
        {
            Replay::TickHead h{};
            h.at.ms = t * 16;
            h.at.tick = t;
            h.seats = 2;
            Replay::SeatTick s[MAX_PLAYERS] = {};
            s[1].view.x = 0.1f * (float)t;
            s[1].viewBack = (uint16_t)(t * 5);
            w.Tick(h, s);
            if (t == 70)   // 丸ごと（60）と次の丸ごとの間の、差分の途中に検知と外した
            {
                Replay::DetectRec d{};
                d.seat = 1;
                d.kind = 5;
                d.count = 3;
                w.Detect(d);
                Replay::KickRec k{};
                k.seat = 1;
                w.Kick(k);
            }
        }
        Replay::EndRec end{};
        w.Close(end);
        const std::vector<uint8_t> raw = ReadAll(w.Path());
        const std::string file(raw.begin(), raw.end());

        // 読んだ物を種類ごとに数え、tick の中身はつなげて比べる
        struct Seen { int detects = 0, kicks = 0, ticks = 0; uint8_t mode = 0; std::string tickBytes; };
        auto scan = [](const std::string& s, Seen& out) {
            return Replay::Read((const uint8_t*)s.data(), s.size(), [&](Replay::Rec kind, const uint8_t* body, size_t len) {
                if (kind == Replay::Rec::Info && len >= sizeof(Replay::Info)) out.mode = body[offsetof(Replay::Info, detectMode)];
                if (kind == Replay::Rec::Detect) ++out.detects;
                if (kind == Replay::Rec::Kick) ++out.kicks;
                if (kind == Replay::Rec::TickKey) { ++out.ticks; out.tickBytes.append((const char*)body, len); }
                });
            };
        std::string sent;
        Seen before, after;
        Check(r, Replay::ForPlayers(file, sent) && scan(file, before) && scan(sent, after), "replay: プレイヤーに配る版を作れて、読める");
        Check(r, before.detects == 1 && after.detects == 0 && after.kicks == 1 && before.mode == 2 && after.mode == Replay::DETECT_MODE_HIDDEN,
            "replay: 配る版は検知の記録が無く、検知のモードは伏せてある（外したは残る）");
        Check(r, after.ticks == 90 && after.tickBytes == before.tickBytes, "replay: 検知を抜いても、差分の tick は全部同じに戻せる");
        Check(r, sent.size() == file.size() - Replay::RECORD_HEAD - sizeof(Replay::DetectRec), "replay: 抜いたのは検知の記録だけ");
        std::string again;
        Check(r, Replay::ForPlayers(sent, again) && again == sent, "replay: 配る版をもう一度通しても変わらない");
        std::string cut = file.substr(0, file.size() - 2), bad = file;
        bad[0] = 'X';
        Check(r, !Replay::ForPlayers(cut, again) && !Replay::ForPlayers(bad, again) && !Replay::ForPlayers("FA", again),
            "replay: 途中で切れた物・印が違う物は断る");
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
}

/// @brief リプレイの自己試験を全部走らせる
void RunReplayTests(Test::Result& r)
{
    ReplayTest::TestPack(r);
    ReplayTest::TestWriteRead(r);
    ReplayTest::TestForPlayers(r);
}