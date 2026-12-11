#pragma once
#include "Net/ReplayFile.h"
#include "Net/SecureChannel.h"   // libsodium（Windows で静的ライブラリを使う決まりもここ）
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

/**
 * @class ReplayWriter
 * @brief 1試合のリプレイを書く（R1）。試合中に少しずつ書き、終わったら名前を付け直して出来上がりにする。
 *        書いている間は「名前.tmp」なので、途中のファイルを出来上がりと取り違えない。
 *        書いた中身の SHA-256 も書きながら数える（試合の要約に載せて、ランクサーバーが確かめる）。
 *        書けない（ディスクがいっぱいなど）ときは、ログを1回出して書くのをやめる。試合は止めない
 */
class ReplayWriter
{
public:
    ~ReplayWriter();

    /// @brief dir の中に「sessionID（16桁の16進）_ポート.farp」を書き始める。dir が無ければ作る。
    ///        ディスクの空きが minFreeBytes を切っていたら書かない（RS-3b。0 なら見ない）
    bool Open(const std::string& dir, uint64_t sessionId, uint16_t port, uint16_t protocol, uint64_t minFreeBytes = 0);

    void Info(const Replay::Info& info);
    /// @brief 全員に配ったパケットを、そのまま残す
    void Packet(const Replay::Stamp& at, const void* data, size_t size);
    /// @brief 毎 tick。seats は head.seats 人分
    void Tick(const Replay::TickHead& head, const Replay::SeatTick* seats);
    void Detect(const Replay::DetectRec& d);
    void Kick(const Replay::KickRec& k);

    /// @brief 終わりを書いて閉じ、名前を付け直す。書けていなければ false（途中のファイルは消す）
    bool Close(const Replay::EndRec& end);

    bool IsOpen() const { return file != nullptr; }
    /// @brief Close で出来上がった（Bytes と Sha256 が使える）
    bool Done() const { return done; }
    /// @brief Close の後：出来上がったファイルの大きさ（バイト）と SHA-256
    uint64_t Bytes() const { return bytes; }
    const uint8_t* Sha256() const { return sha; }
    const std::string& Path() const { return finalPath; }

private:
    void Put(Replay::Rec kind, const void* body, size_t size);
    void Write(const void* data, size_t size);
    void Abort(const char* why);

    FILE* file = nullptr;
    std::string tmpPath, finalPath;
    crypto_hash_sha256_state state{};
    uint8_t sha[crypto_hash_sha256_BYTES] = {};
    uint64_t bytes = 0;
    bool done = false;
    std::vector<uint8_t> raw, prevTick, packed;
    int sinceKey = 0;
};
