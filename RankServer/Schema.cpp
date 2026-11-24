/**
 * @file Schema.cpp
 * @brief DB の表の形と、その版の更新。
 */
#include "Schema.h"
#include <string>

namespace
{
    /**
     * @brief 版ごとに当てる SQL。STEPS[0] が版1。足すときは後ろに足すだけにし、
     *        出した版の中身は変えない（もう当てた DB には二度と当たらないため）。
     *        時刻はどれも UNIX ミリ秒。STRICT で、列の型と違う値を入れたら断る。
     */
    const char* const STEPS[] = {
        // ---- 版1：管理者（M1）----
        R"SQL(
        CREATE TABLE admins (
            id             INTEGER PRIMARY KEY,
            name           TEXT    NOT NULL UNIQUE COLLATE NOCASE,
            password_hash  TEXT    NOT NULL,              -- Argon2id（libsodium の crypto_pwhash_str）
            totp_secret    BLOB    NOT NULL,              -- TOTP の秘密の値（20 バイト）
            totp_last_step INTEGER NOT NULL DEFAULT 0,    -- 最後に通した TOTP の番号（同じコードの使い回しを断る）
            created_at     INTEGER NOT NULL,
            disabled_at    INTEGER                        -- NULL＝使える
        ) STRICT;

        -- 管理ページを開いてよい機器（クライアント証明書）。指紋は nginx が渡す SHA-1 の16進（小文字）
        CREATE TABLE admin_devices (
            id          INTEGER PRIMARY KEY,
            name        TEXT    NOT NULL UNIQUE COLLATE NOCASE,
            fingerprint TEXT    NOT NULL UNIQUE,
            created_at  INTEGER NOT NULL,
            revoked_at  INTEGER                           -- NULL＝使える
        ) STRICT;

        -- ブラウザのログイン（Cookie）。DB には Cookie の値の SHA-256 だけを残す
        CREATE TABLE admin_sessions (
            token_hash   BLOB    PRIMARY KEY,
            admin_id     INTEGER NOT NULL REFERENCES admins(id),
            device_id    INTEGER REFERENCES admin_devices(id),
            created_at   INTEGER NOT NULL,
            expires_at   INTEGER NOT NULL,
            last_used_at INTEGER NOT NULL
        ) STRICT;
        CREATE INDEX admin_sessions_expires ON admin_sessions(expires_at);

        -- 専用の道具のトークン（Authorization: Bearer）。DB には SHA-256 だけを残す
        CREATE TABLE admin_tokens (
            id         INTEGER PRIMARY KEY,
            name       TEXT    NOT NULL UNIQUE COLLATE NOCASE,
            token_hash BLOB    NOT NULL UNIQUE,
            admin_id   INTEGER NOT NULL REFERENCES admins(id),
            created_at INTEGER NOT NULL,
            expires_at INTEGER NOT NULL,
            revoked_at INTEGER
        ) STRICT;

        -- ログインの記録（成功も失敗も）。管理者自身の IP は残す（入られたことに気づくため）
        CREATE TABLE admin_logins (
            id         INTEGER PRIMARY KEY,
            ts         INTEGER NOT NULL,
            admin_name TEXT    NOT NULL,                  -- 入力された名前（長さは確かめてから入れる）
            admin_id   INTEGER REFERENCES admins(id),     -- 名前が合わなければ NULL
            result     TEXT    NOT NULL,                  -- ok・bad_password・bad_code・locked・no_device など
            device_id  INTEGER REFERENCES admin_devices(id),
            ip         TEXT    NOT NULL
        ) STRICT;
        CREATE INDEX admin_logins_ts ON admin_logins(ts);

        -- 「管理者名＋IP」ごとの失敗の数。止める時間が過ぎたら行を消す
        CREATE TABLE admin_login_failures (
            admin_name   TEXT    NOT NULL COLLATE NOCASE,
            ip           TEXT    NOT NULL,
            failed_count INTEGER NOT NULL,
            locked_until INTEGER NOT NULL,
            PRIMARY KEY (admin_name, ip)
        ) STRICT;
        )SQL",

        // ---- 版2：サーバーの数字の履歴・出来事・ロビーの待ち時間（M2b）----
        R"SQL(
        -- 毎秒の値を 10 秒（2日残す）と 60 秒（30日残す）にまとめた物。値は float32 の並び
        -- （並びは Metrics::Fields。値の名前を後ろに足しても、表の形を変えずに済む）
        CREATE TABLE metrics (
            kind       INTEGER NOT NULL,   -- 0 機械・1 ゲームサーバー・2 ロビー・3 マッチメイカー・4 中継
            port       INTEGER NOT NULL,   -- 機械は 0
            res        INTEGER NOT NULL,   -- まとめた長さ（秒）：10 か 60
            ts         INTEGER NOT NULL,   -- まとめた区切りの始まり
            n          INTEGER NOT NULL,   -- まとめた毎秒の値の数
            avg_values BLOB    NOT NULL,   -- 平均
            max_values BLOB    NOT NULL,   -- 最大
            PRIMARY KEY (kind, port, res, ts)
        ) STRICT, WITHOUT ROWID;
        CREATE INDEX metrics_res_ts ON metrics(res, ts);

        -- 出来事（サービスが止まった・起動し直した・断ったパケット など）
        CREATE TABLE events (
            id     INTEGER PRIMARY KEY,
            ts     INTEGER NOT NULL,
            source TEXT    NOT NULL,   -- "gameserver:7800" など。ランクサーバー自身は "rank"
            level  INTEGER NOT NULL,   -- 0 情報・1 注意・2 警告
            code   TEXT    NOT NULL,   -- 種類（英小文字・数字・_）
            text   TEXT    NOT NULL
        ) STRICT;
        CREATE INDEX events_ts ON events(ts);

        -- ロビーで組めた人の、並んでから組めるまでの時間（中央値・95% を出すため、1人1行）
        CREATE TABLE lobby_waits (
            ts      INTEGER NOT NULL,
            port    INTEGER NOT NULL,
            wait_ms INTEGER NOT NULL
        ) STRICT;
        CREATE INDEX lobby_waits_ts ON lobby_waits(ts);
        )SQL",

            // ---- 版3：終わった試合・1人ずつの成績と回線・交戦の組・つながりの出来事（M3）----
            R"SQL(
        -- 終わった試合（ゲームサーバーの MatchSummary）。30日残す。ランクの matches の一部を先に作る
        CREATE TABLE matches (
            id          INTEGER PRIMARY KEY,
            session_id  INTEGER NOT NULL,   -- マッチメイカーが決めた 64bit（符号なしの値を同じビットの符号つきで入れる）
            port        INTEGER NOT NULL,   -- ゲームサーバーのポート
            mode        INTEGER NOT NULL,   -- 0 1対1・1 2対2・2 4人戦
            map         TEXT    NOT NULL,
            started_at  INTEGER NOT NULL,
            ended_at    INTEGER NOT NULL,
            end_reason  INTEGER NOT NULL,   -- 0 決着・1 切断の猶予切れ・2 外れた人が出て決着・3 結果なしで閉じた
            winner_team INTEGER NOT NULL,   -- 255 引き分け・254 決まらずに閉じた
            rounds      INTEGER NOT NULL,   -- 消化したラウンド
            team_rounds BLOB    NOT NULL,   -- チームごとの獲得ラウンド（4 バイト）
            atd_on      INTEGER NOT NULL,
            seats       INTEGER NOT NULL,
            UNIQUE (session_id, port)
        ) STRICT;
        CREATE INDEX matches_ended ON matches(ended_at);

        -- 1人ずつの成績と回線（ランクの match_players の一部）。平均は試合中の毎秒の値から。プレイヤーの IP は残さない
        CREATE TABLE match_players (
            match_id      INTEGER NOT NULL REFERENCES matches(id) ON DELETE CASCADE,
            seat          INTEGER NOT NULL,
            team          INTEGER NOT NULL,
            flags         INTEGER NOT NULL,   -- 1 ボット・2 中継の印・4 送り元が 127.0.0.1
            outcome       INTEGER NOT NULL,   -- 0 最後までいた・1 切れたまま終わった・2 猶予が切れて外れた
            kills         INTEGER NOT NULL,
            deaths        INTEGER NOT NULL,
            drops         INTEGER NOT NULL,
            reconnects    INTEGER NOT NULL,
            migrations    INTEGER NOT NULL,
            stall_max_ms  INTEGER NOT NULL,
            rtt_avg_ms    REAL    NOT NULL,   -- サーバーが測った往復時間
            rtt_max_ms    REAL    NOT NULL,
            up_loss_pct   REAL    NOT NULL,   -- サーバーが数えた上りのロス
            down_loss_pct REAL    NOT NULL,   -- ここから 4 つはクライアントの申告（ClientStats）の平均
            jitter_ms     REAL    NOT NULL,
            fps_avg       REAL    NOT NULL,
            fps_min       REAL    NOT NULL,
            stat_seconds  INTEGER NOT NULL,   -- 申告が届いた秒の数（0 なら上の 4 つは無い）
            down_avg_ms   REAL    NOT NULL,   -- 下りの片道（ATD の前）の平均
            atd_avg_ms    REAL    NOT NULL,   -- 交戦中の ATD の遅延の平均
            engaged_ticks INTEGER NOT NULL,
            shots         INTEGER NOT NULL,   -- 判定した射撃
            declared      INTEGER NOT NULL,   -- 申告の tick まで巻き戻した数
            clamped       INTEGER NOT NULL,   -- 申告を引き戻した数
            view_diff     REAL    NOT NULL,   -- 申告 − 推定 の巻き戻しの平均（tick）
            view_abs      REAL    NOT NULL,   -- その絶対値の平均
            rewind        BLOB    NOT NULL,   -- 巻き戻しの量の分かれ方（1 tick ずつ 16 区切り、uint32 の並び）
            guesses       INTEGER NOT NULL,   -- 入力を推測した tick
            holds         INTEGER NOT NULL,   -- 入力を待った tick
            judged        INTEGER NOT NULL,   -- 推測を採点した数
            move_miss     INTEGER NOT NULL,
            fire_miss     INTEGER NOT NULL,
            aim_miss      INTEGER NOT NULL,
            aim_err_deg   REAL    NOT NULL,
            PRIMARY KEY (match_id, seat)
        ) STRICT, WITHOUT ROWID;

        -- 交戦した2人組の、ATD の前と後の下りの遅延の差（ランクの match_atd_pairs の一部）
        CREATE TABLE match_atd_pairs (
            match_id    INTEGER NOT NULL REFERENCES matches(id) ON DELETE CASCADE,
            a           INTEGER NOT NULL,
            b           INTEGER NOT NULL,
            ticks       INTEGER NOT NULL,
            raw_diff_ms REAL    NOT NULL,
            eff_diff_ms REAL    NOT NULL,
            PRIMARY KEY (match_id, a, b)
        ) STRICT, WITHOUT ROWID;

        -- つながりの出来事（切断・A2 の復帰・猶予切れ・引っ越し）。30日残す。プレイヤーの IP は残さない
        CREATE TABLE conn_events (
            id         INTEGER PRIMARY KEY,
            ts         INTEGER NOT NULL,
            port       INTEGER NOT NULL,
            session_id INTEGER NOT NULL,
            seat       INTEGER NOT NULL,
            kind       INTEGER NOT NULL,   -- 1 切れた・2 戻った・3 外れた・4 引っ越し
            flags      INTEGER NOT NULL,   -- 1 試合を止めた・2 引っ越しで IP も変わった・4 中継の印
            value_ms   INTEGER NOT NULL    -- 切れた：猶予・戻った：切れていた長さ・引っ越し：止まっていた長さ
        ) STRICT;
        CREATE INDEX conn_events_ts ON conn_events(ts);
        CREATE INDEX conn_events_session ON conn_events(session_id);
        )SQL",

    // ---- 版4：検知（M4）----
    R"SQL(
        -- 検知（ゲームサーバーの Detection）。種類ごとに最初の数回と、外す線を越えたとき。30日残す。プレイヤーの IP は残さない
        CREATE TABLE detections (
            id         INTEGER PRIMARY KEY,
            ts         INTEGER NOT NULL,
            port       INTEGER NOT NULL,
            session_id INTEGER NOT NULL,
            seat       INTEGER NOT NULL,
            kind       INTEGER NOT NULL,   -- 0 pitch・1 buttons・2 buffer・3 view_ahead・4 speed・5 old_view・6 stuffing
            stage      INTEGER NOT NULL,   -- 1 ありえない・2 疑わしい・3 数えるだけ
            flags      INTEGER NOT NULL,   -- 1 外す線を越えた・2 外した
            seat_flags INTEGER NOT NULL,   -- 1 ボット・2 中継の印・4 送り元が 127.0.0.1
            mode       INTEGER NOT NULL,   -- 1 記録だけ・2 外す
            count      INTEGER NOT NULL,   -- その試合でのその種類の回数（この回を含む）
            detail     TEXT    NOT NULL
        ) STRICT;
        CREATE INDEX detections_ts ON detections(ts);
        CREATE INDEX detections_session ON detections(session_id);

        -- 試合の終わりの、1人ずつの検知の記録。NULL は数えていない（版2のゲームサーバー・--detect=off・表の版3で書いた行）
        ALTER TABLE match_players ADD COLUMN detect_counts BLOB;                        -- 種類ごとの回数（uint32 の並び）
        ALTER TABLE match_players ADD COLUMN speed_max REAL NOT NULL DEFAULT 0;         -- いちばん速かった窓（倍）
        ALTER TABLE match_players ADD COLUMN old_view_max INTEGER NOT NULL DEFAULT 0;   -- 窓の中の古い申告の回数の最大
        ALTER TABLE match_players ADD COLUMN detect_line INTEGER NOT NULL DEFAULT 0;    -- 外す線を越えた種類 + 1（0 は越えていない）
        )SQL",

    // ---- 版5：試合の通信量（A1）----
    R"SQL(
        -- 1人ずつの、種類ごとの通信量（ゲームサーバーの MatchTraffic）。試合と一緒に 30日で消える
        CREATE TABLE match_traffic (
            match_id     INTEGER NOT NULL REFERENCES matches(id) ON DELETE CASCADE,
            seat         INTEGER NOT NULL,
            udp_in_count INTEGER NOT NULL,   -- 届いた UDP の数（実際。ENet の確認の返事や ping も入る）
            udp_in_bytes INTEGER NOT NULL,   -- 届いた UDP の中身の合計（ENet の頭を含む。IP と UDP の頭は入らない）
            up           BLOB    NOT NULL,   -- クライアント → サーバー：種類ごとの（回数, 中身のバイト）。uint32 の組を 32 種類分
            down         BLOB    NOT NULL,   -- サーバー → クライアント：同じ形
            PRIMARY KEY (match_id, seat)
        ) STRICT, WITHOUT ROWID;
        )SQL",
    };
    static_assert(sizeof(STEPS) / sizeof(STEPS[0]) == Schema::CURRENT, "STEPS の数と CURRENT がずれている");
}

int Schema::Version(Db& db)
{
    Stmt st = db.Prepare("SELECT count(*) FROM sqlite_schema WHERE type = 'table' AND name = 'schema_version'");
    st.Step();
    if (st.Int64(0) == 0) return 0;
    Stmt v = db.Prepare("SELECT version FROM schema_version");
    return v.Step() ? (int)v.Int64(0) : 0;
}

int Schema::Migrate(Db& db)
{
    // 版の表そのものは、どの版よりも先に作る（中身は1行だけ）
    {
        Transaction tx(db);
        db.Exec("CREATE TABLE IF NOT EXISTS schema_version (version INTEGER NOT NULL) STRICT;");
        Stmt c = db.Prepare("SELECT count(*) FROM schema_version");
        c.Step();
        if (c.Int64(0) == 0) db.Exec("INSERT INTO schema_version (version) VALUES (0);");
        tx.Commit();
    }

    int v = Version(db);
    if (v > CURRENT)
        throw DbError("DB の版 " + std::to_string(v) + " は、このランクサーバー（版 " + std::to_string(CURRENT) +
            "）より新しい。古いランクサーバーで新しい DB を開かない");

    for (; v < CURRENT; ++v)
    {
        Transaction tx(db);
        db.Exec(STEPS[v]);
        db.Prepare("UPDATE schema_version SET version = ?").Bind(1, v + 1).Run();
        tx.Commit();
    }
    return v;
}