/**
 * @file DemoFile.h
 * @brief 試合の記録（デモ）。サーバーから届いた試合のパケットを、届いた時刻と一緒にファイルへ並べる。
 *        タイトルの背景で、サーバーが判定した本物の試合をそのまま流すのに使う。
 *        形式：先頭に "FADM" と版（uint32）。その後に「届いた時刻(ms, uint32)・長さ(uint16)・中身」をくり返す。
 *        記録するのは試合の流れに要る種類だけ（マップ・開始・状態・命中・ラウンド・終了）。表示名などは入れない
 */
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace DemoFile
{
    constexpr uint32_t VERSION = 1;

    /// @brief 記録した1つのパケット
    struct Packet
    {
        uint32_t timeMs = 0;          ///< 記録を始めてからの時刻(ms)
        std::vector<uint8_t> data;    ///< パケットの中身（先頭の1バイトが PacketType）
    };

    /// @brief 記録を読む。読めなければ false（out は空）
    bool Load(const std::string& path, std::vector<Packet>& out);
}

/**
 * @class DemoRecorder
 * @brief 試合のパケットを記録する（開発用の --record=名前）。
 *        マップが届くたびに新しいファイル（名前_1.fadm、名前_2.fadm …）を開き、試合の終わりで閉じる。
 *        何試合か撮って、いちばん良いものを assets/Demo に置く
 */
class DemoRecorder
{
public:
    ~DemoRecorder() { Close(); }

    /// @brief 記録するファイルの名前の頭。空なら記録しない
    void SetBase(const std::string& name) { base = name; }

    /// @brief 届いたパケットを渡す（NetworkManager::DispatchPacket から）
    void Record(const uint8_t* data, size_t size);

private:
    void Close();

    std::string base;
    FILE* file = nullptr;
    int    count = 0;        ///< 開いたファイルの数（名前の番号）
    double startMs = 0.0;    ///< 今のファイルを開いた時刻
};
