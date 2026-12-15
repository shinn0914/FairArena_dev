/**
 * @file OptionsOverlay.h
 * @brief 試合中とタイトルで開く設定画面。感度と音量をマウスで調整し、画面に出す数字の出し方と、
 *        表示（ウィンドウ／全画面）・通信の経路（自動／いつも中継、N2b）・描画（きれい／速い）などを選ぶ。
 *        見出しのタブで「操作方法」のページに切り替えられる（タイトルにあった操作の説明を、ここへまとめた）。
 */
#pragma once

class Graphics;
class AudioManager;

/**
 * @class OptionsOverlay
 * @brief ESC で開閉するオーバーレイ。開いている間だけカーソルを解放する。
 *        オンライン対戦なのでゲームは止まらない。開いている間も相手は動く。
 */
class OptionsOverlay
{
public:
    /// @param captureWhenClosed 閉じたときにカーソルを掴み直すか（試合中は true、マウスで選ぶタイトルは false）
    explicit OptionsOverlay(bool captureWhenClosed = true) : captureWhenClosed(captureWhenClosed) {}

    /// @brief 毎フレーム呼ぶ。ESC の開閉とスライダー操作を処理する。
    /// @param audio 音量を即座に反映するために使う
    void Update(AudioManager& audio);

    /// @brief BeginHUD と EndHUD の間で呼ぶ。閉じているときは何も描かない。
    void Draw(Graphics& graphics);

    /// @brief 開いている間は移動・射撃の入力を止めるために使う。
    bool IsOpen() const { return open; }
    /// @brief ESC を押したときと同じように開く（タイトルの左上のボタン）
    void Open();
    /// @brief 「試合から抜ける」のボタンを出す（試合中だけ。版7）
    void EnableLeave(bool on) { leaveEnabled = on; }
    /// @brief 「試合から抜ける」が2回押された（1回目は確かめるだけ）。読んだら戻す
    bool TakeLeaveRequest() { const bool r = leaveRequested; leaveRequested = false; return r; }
    /// @brief 「試合から抜ける」のボタンを、この名前の、1回押すだけのボタンにする（射撃場の「タイトルへ戻る」。失うものが無いので確かめない）
    void SetLeaveLabel(const char* label) { leaveLabel = label; }

private:
    /// @brief スライダーの値を 0〜1 で取得する（0=感度, 1=音量）。
    float GetNormalized(int index) const;
    /// @brief 0〜1 の位置から実際の設定値を書き戻す。
    void  SetNormalized(int index, float t);

    bool open = false;
    int  page = 0;              ///< 見ているページ（0＝オプション、1＝操作方法）。閉じても覚えておく
    bool captureWhenClosed = true;
    bool prevEsc = true;        ///< ESC の立ち上がり検出用。作った時点で押していた ESC（マッチングを ESC でやめた直後）では開かない
    bool prevLButton = false;   ///< 左ボタンの立ち上がり検出用
    int  dragging = -1;         ///< つかんでいるスライダー番号。-1 でなし
    bool leaveEnabled = false;  ///< 「試合から抜ける」を出すか（試合中だけ）
    bool leaveRequested = false;///< 2回目が押された（GameScene が読む）
    const char* leaveLabel = nullptr;   ///< ボタンの名前を変えるとき（射撃場）。nullptr なら「試合から抜ける」で、2回押す
    unsigned long long leaveArmedUntil = 0;   ///< 1回目を押してから、2回目を受け付ける間（GetTickCount64 の ms）。0 なら押されていない
};