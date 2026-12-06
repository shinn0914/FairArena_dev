#include "Network/DemoFile.h"
#include <chrono>
#include <cstring>
#include "Net/Packets.h"
#include "App/Debug.h"

namespace
{
    const char MAGIC[4] = { 'F', 'A', 'D', 'M' };

    double NowMs()
    {
        using namespace std::chrono;
        return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
    }

    /// @brief 記録する種類か。試合を流し直すのに要るものだけ（表示名・接続の知らせなどは入れない）
    bool Wanted(PacketType t)
    {
        switch (t)
        {
        case PacketType::MapData:
        case PacketType::GameStart:
        case PacketType::GameState:
        case PacketType::HitResult:
        case PacketType::RoundEnd:
        case PacketType::RoundStart:
        case PacketType::GameEnd:
            return true;
        default:
            return false;
        }
    }
}

bool DemoFile::Load(const std::string& path, std::vector<Packet>& out)
{
    out.clear();
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) return false;

    char magic[4] = {};
    uint32_t version = 0;
    bool ok = fread(magic, 1, 4, f) == 4 && std::memcmp(magic, MAGIC, 4) == 0
        && fread(&version, sizeof(version), 1, f) == 1 && version == VERSION;
    while (ok)
    {
        Packet p;
        uint16_t size = 0;
        if (fread(&p.timeMs, sizeof(p.timeMs), 1, f) != 1) break;   // 終わり
        if (fread(&size, sizeof(size), 1, f) != 1 || size == 0) { ok = false; break; }
        p.data.resize(size);
        if (fread(p.data.data(), 1, size, f) != size) { ok = false; break; }
        out.push_back(std::move(p));
    }
    fclose(f);

    if (!ok) out.clear();
    return !out.empty();
}

void DemoRecorder::Record(const uint8_t* data, size_t size)
{
    if (base.empty() || size == 0 || size > 0xFFFF) return;
    const PacketType type = (PacketType)data[0];
    if (!Wanted(type)) return;

    // マップは試合の初めに届く。ここから新しいファイルにする
    if (type == PacketType::MapData)
    {
        Close();
        const std::string path = base + "_" + std::to_string(++count) + ".fadm";
        if (fopen_s(&file, path.c_str(), "wb") != 0) file = nullptr;
        if (!file)
        {
            Debug::Log("[Demo] 記録のファイルを開けません: " + path);
            return;
        }
        fwrite(MAGIC, 1, 4, file);
        fwrite(&DemoFile::VERSION, sizeof(DemoFile::VERSION), 1, file);
        startMs = NowMs();
        Debug::Log("[Demo] 記録を始めました: " + path);
    }
    if (!file) return;

    const uint32_t t = (uint32_t)(NowMs() - startMs);
    const uint16_t n = (uint16_t)size;
    fwrite(&t, sizeof(t), 1, file);
    fwrite(&n, sizeof(n), 1, file);
    fwrite(data, 1, size, file);

    if (type == PacketType::GameEnd) Close();   // 試合が終わった
}

void DemoRecorder::Close()
{
    if (!file) return;
    fclose(file);
    file = nullptr;
    Debug::Log("[Demo] 記録を閉じました");
}