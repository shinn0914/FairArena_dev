/**
 * @file TitleSounds.h
 * @brief タイトルの演出の効果音。音のファイルは使わず、正弦波とノイズを重ねてプログラムで作る。
 *        曲（BGM）だけはフリーの素材を使い、tools/pack_bgm.ps1 で、そのままでは聞けない .dat にして読む。
 */
#pragma once

class AudioManager;

namespace TitleSounds
{
    // AudioManager で鳴らすときの名前
    constexpr const char* PING = "title_ping";         ///< ピッ。サーバーの呼びかけ（低くして）と、入力がサーバーに着いたとき
    constexpr const char* CONNECT = "title_connect";   ///< ピピッ。端末がつながったとき
    constexpr const char* SYNC = "title_sync";         ///< ポロン。全員の入力がそろって一斉に返すとき・モードを決めたとき
    constexpr const char* WHOOSH = "title_whoosh";     ///< シュー。ロゴの粒が噴き出すとき・カメラが降りるとき（低くして）
    constexpr const char* CHIME = "title_chime";       ///< キーン。ロゴができたとき・光の帯が横切るとき（高くして）
    constexpr const char* CLICK = "title_click";       ///< カチッ。モードのカードを選び直したとき

    constexpr const char* MUSIC = "title_bgm";   ///< 曲（assets/Sound/title_bgm.dat）
    constexpr float MUSIC_VOLUME = 0.5f;         ///< 曲の大きさ（タイトルの音の主役。背景の試合の音はこの奥でうっすら）
    constexpr float MUSIC_FADE_IN = 3.0f;        ///< 曲を上げていく秒数
    constexpr float MUSIC_FADE_OUT = 1.5f;       ///< 試合へ行くときに、曲を下げていく秒数

    /// @brief 効果音を作り、曲と一緒に AudioManager へ読み込む。起動したときに1回呼ぶ
    void Load(AudioManager& audio);
}
