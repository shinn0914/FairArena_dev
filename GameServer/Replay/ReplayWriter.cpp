#include "ReplayWriter.h"
#include <cinttypes>
#include <filesystem>
#include <iostream>

/// @brief 書き込み用に開く（Windows は fopen が非推奨の警告になるので fopen_s）
static FILE* OpenForWrite(const std::string& path)
{
#ifdef _WIN32
    FILE* f = nullptr;
    return fopen_s(&f, path.c_str(), "wb") == 0 ? f : nullptr;
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

ReplayWriter::~ReplayWriter()
{
    // 閉じないまま終わった（サーバーを止めた・落ちた）。途中のファイルは残さない
    if (file) Abort(nullptr);
}

bool ReplayWriter::Open(const std::string& dir, uint64_t sessionId, uint16_t port, uint16_t protocol, uint64_t minFreeBytes)
{
    if (file) Abort(nullptr);
    done = false;
    bytes = 0;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    // ディスクの空きが少ないときは書かない。試合は止めない（RS-3b。ランクサーバーは古いリプレイから消して空ける）
    if (minFreeBytes > 0)
    {
        const std::filesystem::space_info sp = std::filesystem::space(dir, ec);
        if (!ec && sp.available < minFreeBytes)
        {
            std::cout << "[Replay] ディスクの空きが少ないので、この試合のリプレイは書きません（空き "
                << sp.available / (1024 * 1024) << "MB）\n";
            return false;
        }
    }
    const std::filesystem::path base = std::filesystem::path(dir) / Replay::FileName(sessionId, port);
    finalPath = base.string();
    tmpPath = finalPath + ".tmp";
    file = OpenForWrite(tmpPath);
    if (!file)
    {
        std::cout << "[Replay] 書き始められません: " << tmpPath << "\n";
        return false;
    }
    std::setvbuf(file, nullptr, _IOFBF, 64 * 1024);
    crypto_hash_sha256_init(&state);
    sinceKey = 0;
    prevTick.clear();
    Replay::FileHead head{};
    std::memcpy(head.magic, Replay::MAGIC, sizeof(head.magic));
    head.version = Replay::FORMAT_VERSION;
    head.protocol = protocol;
    Write(&head, sizeof(head));
    return file != nullptr;
}

void ReplayWriter::Info(const Replay::Info& info)
{
    Put(Replay::Rec::Info, &info, sizeof(info));
}

void ReplayWriter::Packet(const Replay::Stamp& at, const void* data, size_t size)
{
    if (!file || size + sizeof(at) > Replay::MAX_BODY) return;
    raw.resize(sizeof(at) + size);
    std::memcpy(raw.data(), &at, sizeof(at));
    std::memcpy(raw.data() + sizeof(at), data, size);
    Put(Replay::Rec::Packet, raw.data(), raw.size());
}

void ReplayWriter::Tick(const Replay::TickHead& head, const Replay::SeatTick* seats)
{
    if (!file) return;
    raw.resize(Replay::TickSize(head.seats));
    std::memcpy(raw.data(), &head, sizeof(head));
    std::memcpy(raw.data() + sizeof(head), seats, sizeof(Replay::SeatTick) * head.seats);
    // 1秒ごとと、人数が変わったときは丸ごと。間は前の tick との違いだけ
    if (prevTick.size() != raw.size() || sinceKey >= Replay::KEY_EVERY)
    {
        Put(Replay::Rec::TickKey, raw.data(), raw.size());
        sinceKey = 1;
    }
    else
    {
        Replay::Pack(raw.data(), prevTick.data(), raw.size(), packed);
        Put(Replay::Rec::TickDelta, packed.data(), packed.size());
        ++sinceKey;
    }
    prevTick.swap(raw);
}

void ReplayWriter::Detect(const Replay::DetectRec& d)
{
    Put(Replay::Rec::Detect, &d, sizeof(d));
}

void ReplayWriter::Kick(const Replay::KickRec& k)
{
    Put(Replay::Rec::Kick, &k, sizeof(k));
}

bool ReplayWriter::Close(const Replay::EndRec& end)
{
    if (!file) return false;
    Put(Replay::Rec::End, &end, sizeof(end));
    if (!file) return false;   // 最後の記録が書けなかった
    const bool flushed = std::fflush(file) == 0;
    const bool closed = std::fclose(file) == 0;
    file = nullptr;
    if (!flushed || !closed)
    {
        std::cout << "[Replay] 書き終えられませんでした: " << tmpPath << "\n";
        std::error_code ec;
        std::filesystem::remove(tmpPath, ec);
        bytes = 0;
        return false;
    }
    crypto_hash_sha256_final(&state, sha);
    std::error_code ec;
    std::filesystem::rename(tmpPath, finalPath, ec);
    if (ec)
    {
        std::cout << "[Replay] 名前を付け直せません: " << finalPath << "（" << ec.message() << "）\n";
        std::filesystem::remove(tmpPath, ec);
        bytes = 0;
        return false;
    }
    done = true;
    return true;
}

void ReplayWriter::Put(Replay::Rec kind, const void* body, size_t size)
{
    if (!file || size > Replay::MAX_BODY) return;
    const uint8_t head[Replay::RECORD_HEAD] = { (uint8_t)kind, (uint8_t)(size & 0xFF), (uint8_t)(size >> 8) };
    Write(head, sizeof(head));
    Write(body, size);
}

void ReplayWriter::Write(const void* data, size_t size)
{
    if (!file || size == 0) return;
    if (std::fwrite(data, 1, size, file) != size)
    {
        Abort("書けません（ディスクがいっぱいかもしれません）");
        return;
    }
    crypto_hash_sha256_update(&state, (const unsigned char*)data, size);
    bytes += size;
}

void ReplayWriter::Abort(const char* why)
{
    if (why) std::cout << "[Replay] " << why << "。この試合のリプレイはやめます: " << tmpPath << "\n";
    if (file) std::fclose(file);
    file = nullptr;
    std::error_code ec;
    std::filesystem::remove(tmpPath, ec);
    bytes = 0;
}