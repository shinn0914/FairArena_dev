#include "Net/Migrate.h"
#include "Net/SignKeys.h"
#include "TestCheck.h"
#include <cstring>

/**
 * @file MigrateTests.cpp
 * @brief 引っ越し（N3）の自己試験。パケットの見分け・鍵・印・番号・問いと答え・住所の確かめを、ENet を動かさずに確かめる。
 */
namespace MigrateTest
{
    using Test::Result;
    using Test::Check;
    using V = MigrateVerdict;

    const uint32_t HOST_A = 0x0100007F;   ///< 127.0.0.1（通信の並び）
    const uint32_t HOST_B = 0x0200007F;   ///< 127.0.0.2
    const uint64_t SID = 0x1122334455667788ull;
    const uint8_t  SLOT = 1;

    /// @brief 開発用の鍵のサーバーと、それを信じるクライアントで握手する（S と同じ手順）
    bool Handshake(SecureChannel& client, SecureChannel& server)
    {
        SignKeyPair devKey{};
        if (!SignKeyFromSeed(DEV_SIGN_SEED, devKey)) return false;
        uint8_t trusted[MAX_TRUSTED_SIGN_KEYS][32];
        const size_t count = CollectTrustedSignKeys(true, trusted, MAX_TRUSTED_SIGN_KEYS);
        ClientHelloPacket ch{};
        if (!client.BeginClient(ch)) return false;
        ServerHelloPacket sh{};
        if (server.AcceptClient((const uint8_t*)&ch, sizeof(ch), devKey, sh) != SecureChannel::HelloResult::Ok) return false;
        return client.FinishClient((const uint8_t*)&sh, sizeof(sh), trusted, count) == SecureChannel::HelloResult::Ok;
    }

    /// @brief クライアントの引っ越しの進み方（時刻だけで確かめる）と、サーバーとの往復
    void RunClient(Result& r, const uint8_t* kc, const uint8_t* ks)
    {
        MigrateClientState cl;
        MigrateClientActions a = StepMigrateClient(cl, 5000.0, 0.0);
        Check(r, !a.started && !a.sendRequest, "N3: 試合の前（席が無い）は引っ越しを始めない");

        cl.Begin(kc, SID, SLOT);
        a = StepMigrateClient(cl, 1000.0, 500.0);
        Check(r, !a.started && !cl.active, "N3: ENet の返事が届いていれば始めない");
        const double t0 = 1500.0 + MIGRATE_SILENCE_MS;
        a = StepMigrateClient(cl, t0, 1500.0);
        Check(r, a.started && a.sendRequest && a.request.counter == 1 && cl.active,
            "N3: 返事が1秒止まったら始めて、すぐ申し出を送る");
        Check(r, VerifyMigrate(a.request, ks) && a.request.sessionID == SID && a.request.slot == SLOT,
            "N3: 申し出には、サーバーと同じ鍵の印と自分の席が入る");
        a = StepMigrateClient(cl, t0 + 100.0, 1500.0);
        Check(r, !a.sendRequest && !a.kick, "N3: 申し出は 250ms あけて送り直す");
        a = StepMigrateClient(cl, t0 + MIGRATE_RESEND_MS, 1500.0);
        Check(r, a.sendRequest && a.request.counter == 2, "N3: 送り直すたびに番号を増やす");
        cl.received = true;
        a = StepMigrateClient(cl, t0 + 300.0, 1500.0);
        Check(r, a.kick, "N3: 引っ越しの途中に試合のパケットが届いたら、送り直しの待ちを縮める");
        cl.received = true;
        a = StepMigrateClient(cl, t0 + 350.0, 1500.0);
        Check(r, !a.kick, "N3: 送り直しの待ちを縮めるのは 200ms に1回まで");

        MigrateChallengePacket ch{};
        ch.sessionID = SID;
        ch.slot = SLOT;
        ch.challenge[0] = 7;
        MigrateResponsePacket resp{};
        Check(r, AnswerMigrateChallenge(cl, ch, resp) && VerifyMigrate(resp, ks) && resp.challenge[0] == 7,
            "N3: 自分あての問いに、印を付けて答える");
        MigrateChallengePacket other = ch;
        other.slot = SLOT + 1;
        Check(r, !AnswerMigrateChallenge(cl, other, resp), "N3: ほかの席あての問いには答えない");
        a = StepMigrateClient(cl, t0 + 400.0, t0 + 380.0);
        Check(r, a.recovered && a.kick && !cl.active, "N3: ENet の返事が届いたら、送り直しの待ちを縮めて終わる");
        Check(r, !AnswerMigrateChallenge(cl, ch, resp), "N3: 引っ越しの途中でなければ問いに答えない");

        const double t1 = t0 + 5400.0;
        a = StepMigrateClient(cl, t1, t0 + 380.0);
        Check(r, a.started && a.request.counter == 3, "N3: 次の引っ越しでは番号の続きから送る");
        a = StepMigrateClient(cl, t1 + MIGRATE_PROBE_MS, t0 + 380.0);
        Check(r, a.gaveUp && !cl.active, "N3: 3秒で返事が戻らなければ諦める（A2 の再接続へ）");

        MigrateClientState c2;
        c2.Begin(kc, SID, SLOT);
        c2.requested = true;
        a = StepMigrateClient(c2, 1000.0, 990.0);
        Check(r, a.started && a.sendRequest, "N3: ネットワークが変わった・中継を開き直したときは、返事が止まる前でも確かめる");

        // 往復：申し出 → 問い → 答え → サーバーが住所を書き換える
        MigratePeerState sv;
        sv.ready = true;
        std::memcpy(sv.key, ks, MIGRATE_KEY_BYTES);
        MigrateClientState c3;
        c3.Begin(kc, SID, SLOT);
        a = StepMigrateClient(c3, 3000.0, 1000.0);
        MigrateChallengePacket q{};
        bool ok = a.sendRequest && OnMigrateRequest(sv, a.request, HOST_B, 6000, HOST_A, 5000, 3000.0, q) == V::SendChallenge;
        ok = ok && AnswerMigrateChallenge(c3, q, resp) && OnMigrateResponse(sv, resp, HOST_B, 6000, 3050.0) == V::Switch;
        Check(r, ok, "N3: クライアントとサーバーの往復で、住所を書き換えられる");

        // 返事が止まって始めた引っ越しの途中で、中継を開き直した（頼まれた）。終わった後に、もう一度は始めない
        MigrateClientState c4;
        c4.Begin(kc, SID, SLOT);
        a = StepMigrateClient(c4, 3000.0, 1000.0);
        bool okReq = a.started && !a.byRequest;
        c4.requested = true;
        StepMigrateClient(c4, 3100.0, 1000.0);
        a = StepMigrateClient(c4, 3200.0, 3150.0);
        okReq = okReq && a.recovered;
        a = StepMigrateClient(c4, 3300.0, 3150.0);
        Check(r, okReq && !a.started, "N3: 引っ越しの途中に頼まれた分は、終わった後にもう一度始めない");
        c4.requested = true;
        a = StepMigrateClient(c4, 3400.0, 3350.0);
        Check(r, a.started && a.byRequest, "N3: 頼まれて始めたときは、そうと分かる（ログの言葉を分ける）");

        cl.Reset();
        Check(r, !cl.ready && !cl.active && cl.counter == 0, "N3: Reset で鍵と番号を消す（クライアント）");
    }

    void Run(Result& r)
    {
        // --- 見分け ---
        const MigrateRequestPacket q{};
        const MigrateChallengePacket c{};
        const MigrateResponsePacket a{};
        Check(r, ClassifyMigrate(&q, sizeof(q)) == MigrateKind::Request, "N3: 申し出を見分ける");
        Check(r, ClassifyMigrate(&c, sizeof(c)) == MigrateKind::Challenge, "N3: 問いを見分ける");
        Check(r, ClassifyMigrate(&a, sizeof(a)) == MigrateKind::Response, "N3: 答えを見分ける");
        Check(r, ClassifyMigrate(&q, sizeof(q) - 1) == MigrateKind::None, "N3: 大きさが違えば引っ越しではない（ENet に渡す）");
        {
            MigrateRequestPacket x{};
            x.magic[3] = 'C';   // 問いの印で、申し出の大きさ
            Check(r, ClassifyMigrate(&x, sizeof(x)) == MigrateKind::None, "N3: 印と大きさが合わなければ引っ越しではない");
            x = MigrateRequestPacket{};
            x.version = MIGRATE_VERSION + 1;
            Check(r, ClassifyMigrate(&x, sizeof(x)) == MigrateKind::None, "N3: 版が違えば引っ越しではない");
        }
        const uint8_t zeros[64] = {};
        Check(r, ClassifyMigrate(zeros, 20) == MigrateKind::None && ClassifyMigrate(zeros, 56) == MigrateKind::None,
            "N3: 接続診断の問い合わせや ENet のパケットを引っ越しと取り違えない");

        // --- 鍵 ---
        if (sodium_init() < 0) { Check(r, false, "N3: libsodium の初期化"); return; }
        SecureChannel client, server;
        uint8_t kc[MIGRATE_KEY_BYTES] = {}, ks[MIGRATE_KEY_BYTES] = {};
        Check(r, !client.MigrateKey(kc), "N3: 握手の前は引っ越しの鍵を作らない");
        Check(r, Handshake(client, server), "N3: 握手が済む");
        Check(r, client.MigrateKey(kc) && server.MigrateKey(ks) && std::memcmp(kc, ks, sizeof(kc)) == 0,
            "N3: クライアントとサーバーで同じ引っ越しの鍵になる");
        SecureChannel client2, server2;
        uint8_t k2[MIGRATE_KEY_BYTES] = {};
        Handshake(client2, server2);
        client2.MigrateKey(k2);
        Check(r, std::memcmp(kc, k2, sizeof(kc)) != 0, "N3: 握手ごとに違う引っ越しの鍵になる");

        // --- 申し出 ---
        MigratePeerState st;
        MigrateChallengePacket out{};
        Check(r, OnMigrateRequest(st, MakeMigrateRequest(SID, SLOT, 1, kc), HOST_B, 6000, HOST_A, 5000, 0.0, out) == V::BadMac,
            "N3: 握手の前の接続には引っ越させない");
        st.ready = true;
        std::memcpy(st.key, ks, sizeof(ks));

        Check(r, OnMigrateRequest(st, MakeMigrateRequest(SID, SLOT, 0, kc), HOST_B, 6000, HOST_A, 5000, 0.0, out) == V::OldCounter,
            "N3: 番号は 1 から");
        const MigrateRequestPacket req1 = MakeMigrateRequest(SID, SLOT, 1, kc);
        Check(r, OnMigrateRequest(st, req1, HOST_A, 5000, HOST_A, 5000, 0.0, out) == V::SameAddress,
            "N3: 住所が同じなら問いを送らない（送り直しの待ちだけ縮める）");
        Check(r, OnMigrateRequest(st, req1, HOST_A, 5000, HOST_A, 5000, 10.0, out) == V::OldCounter,
            "N3: 同じ番号の送り直しは断る");
        {
            MigrateRequestPacket x = MakeMigrateRequest(SID, SLOT, 2, kc);
            x.counter = 3;
            Check(r, OnMigrateRequest(st, x, HOST_B, 6000, HOST_A, 5000, 20.0, out) == V::BadMac,
                "N3: 印を付けた後で番号を書き換えたら断る");
            x = MakeMigrateRequest(SID, SLOT, 2, kc);
            x.slot = 2;
            Check(r, OnMigrateRequest(st, x, HOST_B, 6000, HOST_A, 5000, 20.0, out) == V::BadMac,
                "N3: 印を付けた後で席を書き換えたら断る");
            Check(r, OnMigrateRequest(st, MakeMigrateRequest(SID, SLOT, 2, k2), HOST_B, 6000, HOST_A, 5000, 20.0, out) == V::BadMac,
                "N3: 別の接続の鍵の印は断る");
        }

        // --- 住所が変わった：問い → 答え ---
        const MigrateRequestPacket req2 = MakeMigrateRequest(SID, SLOT, 2, kc);
        Check(r, OnMigrateRequest(st, req2, HOST_B, 6000, HOST_A, 5000, 100.0, out) == V::SendChallenge,
            "N3: 住所が変わっていれば問いを送る");
        Check(r, out.sessionID == SID && out.slot == SLOT && ClassifyMigrate(&out, sizeof(out)) == MigrateKind::Challenge,
            "N3: 問いにセッション ID と席が入る");
        const MigrateChallengePacket first = out;
        Check(r, OnMigrateRequest(st, MakeMigrateRequest(SID, SLOT, 3, kc), HOST_B, 6000, HOST_A, 5000, 350.0, out) == V::SendChallenge
            && std::memcmp(first.challenge, out.challenge, sizeof(out.challenge)) == 0,
            "N3: 同じ住所からの申し出の送り直しには、同じ問いを返す");

        const MigrateResponsePacket ans = MakeMigrateResponse(first, kc);
        Check(r, OnMigrateResponse(st, ans, HOST_B, 6001, 400.0) == V::WrongAddress,
            "N3: 問いを送った住所と違う所からの答えは断る");
        {
            MigrateChallengePacket fake = first;
            fake.challenge[0] ^= 1;
            Check(r, OnMigrateResponse(st, MakeMigrateResponse(fake, kc), HOST_B, 6000, 400.0) == V::WrongChallenge,
                "N3: 問いの中身が違う答えは断る");
            MigrateResponsePacket x = ans;
            x.challenge[0] ^= 1;
            Check(r, OnMigrateResponse(st, x, HOST_B, 6000, 400.0) == V::BadMac,
                "N3: 印を付けた後で問いを書き換えた答えは断る");
        }
        Check(r, OnMigrateResponse(st, ans, HOST_B, 6000, 400.0) == V::Switch, "N3: 答えが合えば住所を書き換える");
        Check(r, OnMigrateResponse(st, ans, HOST_B, 6000, 410.0) == V::NoProbe, "N3: 済んだ後の同じ答えは断る");
        Check(r, OnMigrateRequest(st, MakeMigrateRequest(SID, SLOT, 3, kc), HOST_B, 6000, HOST_B, 6000, 420.0, out) == V::OldCounter,
            "N3: 済んだ引っ越しの申し出の送り直しは断る");
        Check(r, OnMigrateRequest(st, req2, HOST_A, 5000, HOST_B, 6000, 420.0, out) == V::OldCounter,
            "N3: 盗み見た古い申し出で、元の住所へ戻させない");

        // --- 期限 ---
        Check(r, OnMigrateRequest(st, MakeMigrateRequest(SID, SLOT, 4, kc), HOST_A, 7000, HOST_B, 6000, 1000.0, out) == V::SendChallenge,
            "N3: 次の引っ越しも受ける");
        Check(r, OnMigrateResponse(st, MakeMigrateResponse(out, kc), HOST_A, 7000, 1000.0 + MIGRATE_PROBE_MS) == V::Expired,
            "N3: 期限の切れた問いへの答えは断る");

        // --- 別の住所からの申し出で、問いが新しくなる ---
        MigrateChallengePacket c5{}, c6{};
        OnMigrateRequest(st, MakeMigrateRequest(SID, SLOT, 5, kc), HOST_A, 7000, HOST_B, 6000, 5000.0, c5);
        OnMigrateRequest(st, MakeMigrateRequest(SID, SLOT, 6, kc), HOST_A, 7100, HOST_B, 6000, 5100.0, c6);
        Check(r, std::memcmp(c5.challenge, c6.challenge, sizeof(c5.challenge)) != 0, "N3: 住所が違えば別の問いにする");
        Check(r, OnMigrateResponse(st, MakeMigrateResponse(c5, kc), HOST_A, 7000, 5200.0) == V::WrongAddress,
            "N3: 問いは最後に申し出た住所の分だけ生きる");
        Check(r, OnMigrateResponse(st, MakeMigrateResponse(c6, kc), HOST_A, 7100, 5200.0) == V::Switch,
            "N3: 最後の住所からの答えで引っ越す");
        Check(r, st.lastCounter == 6, "N3: 済んだら、もとの申し出の番号まで使った扱いにする");

        // --- 数える ---
        MigrateStats stats;
        stats.Count(V::SameAddress);
        stats.Count(V::WrongAddress);
        stats.Count(V::Expired);
        Check(r, stats.Any() && stats.sameAddress == 1 && stats.badAnswer == 2, "N3: 断った理由を数える");

        st.Reset();
        Check(r, !st.ready && st.lastCounter == 0 && !st.probing, "N3: Reset で鍵と番号を消す");

        RunClient(r, kc, ks);
    }
}

void RunMigrateTests(Test::Result& r) { MigrateTest::Run(r); }
