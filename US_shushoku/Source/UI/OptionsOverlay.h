/**
 * @file OptionsOverlay.h
 * @brief 試合中とタイトルで開く設定画面。感度と音量をマウスで調整し、画面に出す数字の出し方と、
 *        表示（ウィンドウ／全画面）と、通信の経路（自動／いつも中継、N2b）を選ぶ。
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

private:
    /// @brief スライダーの値を 0〜1 で取得する（0=感度, 1=音量）。
    float GetNormalized(int index) const;
    /// @brief 0〜1 の位置から実際の設定値を書き戻す。
    void  SetNormalized(int index, float t);

    bool open = false;
    bool captureWhenClosed = true;
    bool prevEsc = true;        ///< ESC の立ち上がり検出用。作った時点で押していた ESC（マッチングを ESC でやめた直後）では開かない
    bool prevLButton = false;   ///< 左ボタンの立ち上がり検出用
    int  dragging = -1;         ///< つかんでいるスライダー番号。-1 でなし
};