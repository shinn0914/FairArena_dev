/**
 * @file NetStatusHud.h
 * @brief 回線とフレームの状態の表示（H。H2 で VALORANT に合わせた）。
 *        ・数字：VALORANT の Settings > Video > Stats と同じ項目に Fairness Delay と Encryption（S）を足した9つ。
 *          項目ごとに 出さない／文字／グラフ／両方 を選べる（GameSettings::statMode。Encryption は文字だけ）
 *        ・警告：VALORANT の Instability Indicators と同じ4つ（High Average Ping・Network Problem・
 *          Low Client FPS・Low Server FPS）。警告（黄）と深刻（赤）の2段階
 *        ・中継の印：443番の中継を通っている間は、設定によらずいつも出す（N2b）
 *        右上はキルの表示が使っているので、どれも左上に置く。キルの表示と同じ高さから
 *        中継の印、数字、その下に警告。画面を見やすくするため、キルの表示より小さくした。
 */
#pragma once
#include "Network/NetworkManager.h"
#include "App/GameSettings.h"

class Graphics;

class NetStatusHud
{
public:
    /// @brief 毎フレーム呼ぶ。警告の段階を決め、グラフの点を足す
    /// @param live 試合の状態が届くはずの間か（ラウンド中で、相手の切断で止まっていない）。
    ///        この間に1秒届かなければ、待たずに Network Problem を深刻にする
    void Update(float dt, const NetworkManager::NetStats& stats, bool live);

    /// @brief BeginHUD と EndHUD の間で呼ぶ
    /// @param modes 項目ごとの出し方（GameSettings::statMode）
    void Draw(Graphics& g, const unsigned char* modes) const;

private:
    enum Warn { WARN_PING, WARN_NETWORK, WARN_CLIENT_FPS, WARN_SERVER_FPS, WARN_COUNT };

    /// @brief 項目の今の値
    double StatValue(int stat) const;
    /// @brief 値が目安に当たるか（0=なし、1=警告、2=深刻）。警告の無い項目は 0
    static int StatLevel(int stat, double value);
    /// @brief グラフの上端の値
    static float GraphMax(int stat);
    /// @brief 文字がいちばん長くなる値。文字の列の幅を決めるのに使う
    static double WidestValue(int stat);
    /// @brief 「名前: 値」の文字を作る
    static void FormatStat(int stat, double value, char* buf, size_t size);
    /// @brief 直近15秒の棒グラフ（左が古い）
    void DrawGraph(Graphics& g, int stat, float x, float y) const;

    NetworkManager::NetStats stats{};
    int   shown[WARN_COUNT] = {};      ///< 出している段階（0=なし、1=警告、2=深刻）
    float raiseSec[WARN_COUNT] = {};   ///< 出しているより上の段階が続いている時間(s)
    float lowerSec[WARN_COUNT] = {};   ///< 出しているより下の段階が続いている時間(s)
    double liveMs = 0.0;               ///< live が続いている時間(ms)。明けた直後に「届かない」と数えないため

    static constexpr int   HISTORY = 45;          ///< グラフの点の数
    static constexpr float SAMPLE_SEC = 1.0f / 3; ///< 点の間隔（45点で15秒）
    static constexpr float GRAPH_W = HISTORY * 2.0f, GRAPH_H = 12.0f;
    float history[GameSettings::STAT_COUNT][HISTORY] = {};
    int   historyHead = 0;                        ///< 次に書く場所（いちばん古い点）
    float sampleSec = 0.0f;

    // 置き場所と大きさ（HUD は 1280x720 基準）
    static constexpr float LEFT = 20.0f, TOP = 16.0f;   ///< 上はキルの表示と同じ高さ
    static constexpr float STAT_SCALE = 0.36f, STAT_ROW_H = 19.0f;
    static constexpr float STAT_PAD = 5.0f;             ///< 数字の下地の内側の余白
    static constexpr float STAT_GAP = 10.0f;            ///< 文字とグラフの間
    static constexpr float WARN_SCALE = 0.4f, WARN_H = 24.0f, WARN_STEP = 28.0f;

    static constexpr float SHOW_AFTER_SEC = 2.0f; ///< 上の段階がこれだけ続いたら上げる
    static constexpr float HIDE_AFTER_SEC = 3.0f; ///< 下の段階がこれだけ続いたら下げる（点滅させない）
    // 目安。VALORANT は数字を公開していないので、このゲームで決めた値
    static constexpr double PING_WARN_MS = 100.0, PING_CRIT_MS = 200.0;
    static constexpr double LOSS_WARN_PCT = 2.0, LOSS_CRIT_PCT = 10.0;
    static constexpr double CLIENT_FPS_WARN = 60.0, CLIENT_FPS_CRIT = 30.0;
    static constexpr double SERVER_TICK_WARN = 55.0, SERVER_TICK_CRIT = 45.0;   ///< サーバーは毎秒60 tick
    static constexpr double STALL_CRIT_MS = 1000.0;   ///< ラウンド中にこれだけ届かなければ Network Problem を深刻に
};