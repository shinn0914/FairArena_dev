#include "Scene/TitleSounds.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <vector>
#include <DirectXMath.h>
#include "App/AudioManager.h"

namespace
{
    constexpr int RATE = 44100;   ///< 1秒あたりの標本の数

    /// @brief 音の部品1つ。正弦波（ピー）か、ノイズ（シャー）
    struct Part
    {
        bool noise;     ///< true＝ノイズ。false＝正弦波
        float at;       ///< 鳴り始める時刻（秒）
        float from;     ///< 初めの高さ（Hz）。ノイズでは、通す高さの上限（低いほどこもる）
        float to;       ///< 終わりの高さ（Hz）。attack＋decay の秒数をかけて from から動く
        float gain;     ///< 大きさ（0〜1）
        float attack;   ///< 0 からいちばん大きくなるまでの秒数（0 より大きく）
        float decay;    ///< その後に減っていく速さ（この秒数ごとに約 1/3 になる）
    };

    /// @brief 部品を足し合わせて、16bit・モノラルの波形にする
    std::vector<int16_t> Render(std::initializer_list<Part> parts)
    {
        // 長さ：いちばん遅く消える部品まで（e^-7 でほぼ無音）
        float length = 0.0f;
        for (const Part& p : parts) length = (std::max)(length, p.at + p.attack + p.decay * 7.0f);
        std::vector<float> mix((size_t)(length * RATE) + 1, 0.0f);

        uint32_t seed = 12345;
        for (const Part& p : parts)
        {
            float phase = 0.0f;   // 正弦波の位相
            float low = 0.0f;     // こもらせたノイズ（1次のローパスフィルター）
            const size_t first = (size_t)(p.at * RATE);
            for (size_t i = first; i < mix.size(); ++i)
            {
                const float t = (i - first) / (float)RATE;
                const float env = (t < p.attack) ? t / p.attack : expf(-(t - p.attack) / p.decay);
                const float hz = p.from + (p.to - p.from) * (std::min)(1.0f, t / (p.attack + p.decay));
                float v = 0.0f;
                if (p.noise)
                {
                    seed = seed * 1664525u + 1013904223u;                  // 線形合同法の乱数
                    const float white = (seed >> 8) / 8388608.0f - 1.0f;   // -1〜1
                    low += (1.0f - expf(-DirectX::XM_2PI * hz / RATE)) * (white - low);
                    v = low;
                }
                else
                {
                    phase = fmodf(phase + DirectX::XM_2PI * hz / RATE, DirectX::XM_2PI);
                    v = sinf(phase);
                }
                mix[i] += v * env * p.gain;
            }
        }

        // -1〜1 に収めて 16bit へ
        std::vector<int16_t> pcm(mix.size());
        for (size_t i = 0; i < mix.size(); ++i)
            pcm[i] = (int16_t)(std::clamp(mix[i], -1.0f, 1.0f) * 32767.0f);
        return pcm;
    }

    // 曲のファイル（tools/pack_bgm.ps1 が作る .dat）。素材の規約で、ゲームから音のファイルとして簡単に取り出せないように、
    // 16bit の波形に鍵を XOR で重ねてある。頭の 12 バイトは「FAM1」・1秒あたりの標本の数・チャンネルの数・0
    constexpr char MUSIC_MAGIC[4] = { 'F', 'A', 'M', '1' };
    constexpr size_t MUSIC_HEADER = 12;
    constexpr char MUSIC_KEY[] = "FAIR ARENA";   ///< pack_bgm.ps1 と同じ鍵
    constexpr size_t MUSIC_KEY_LEN = sizeof(MUSIC_KEY) - 1;

    /// @brief 曲のファイルを読み、鍵を外して読み込む。ファイルが無い・形が違うときは false
    bool LoadMusic(AudioManager& audio, const char* name, const wchar_t* path)
    {
        std::ifstream fs(path, std::ios::binary | std::ios::ate);
        if (!fs) return false;
        std::vector<uint8_t> bytes((size_t)fs.tellg());
        fs.seekg(0);
        fs.read(reinterpret_cast<char*>(bytes.data()), (std::streamsize)bytes.size());
        if (!fs || bytes.size() <= MUSIC_HEADER || memcmp(bytes.data(), MUSIC_MAGIC, 4) != 0) return false;

        uint32_t rate = 0;
        uint16_t channels = 0;
        memcpy(&rate, bytes.data() + 4, 4);
        memcpy(&channels, bytes.data() + 8, 2);
        for (size_t i = MUSIC_HEADER; i < bytes.size(); ++i)
            bytes[i] ^= (uint8_t)MUSIC_KEY[(i - MUSIC_HEADER) % MUSIC_KEY_LEN];

        WAVEFORMATEX wfx{};
        wfx.wFormatTag = WAVE_FORMAT_PCM;
        wfx.nChannels = channels;
        wfx.nSamplesPerSec = rate;
        wfx.wBitsPerSample = 16;
        wfx.nBlockAlign = (WORD)(channels * 2);   // 1標本のバイト数（16bit × チャンネルの数）
        wfx.nAvgBytesPerSec = rate * wfx.nBlockAlign;
        return audio.LoadWave(name, wfx, bytes.data() + MUSIC_HEADER, bytes.size() - MUSIC_HEADER);
    }
}

void TitleSounds::Load(AudioManager& audio)
{
    // ピッ：高い正弦波と、その倍の高さを少しだけ
    audio.LoadPcm(PING, Render({
        { false, 0.0f, 1760.0f, 1760.0f, 0.5f, 0.003f, 0.12f },
        { false, 0.0f, 3520.0f, 3520.0f, 0.12f, 0.003f, 0.05f } }), RATE);
    // ピピッ：短い音を2つ、上がる向きに
    audio.LoadPcm(CONNECT, Render({
        { false, 0.0f, 1318.5f, 1318.5f, 0.4f, 0.003f, 0.05f },
        { false, 0.075f, 1975.5f, 1975.5f, 0.4f, 0.003f, 0.09f } }), RATE);
    // ポロン：ド・ミ・ソ・ドの和音に、短い「シャッ」を重ねる
    audio.LoadPcm(SYNC, Render({
        { false, 0.0f, 1046.5f, 1046.5f, 0.22f, 0.004f, 0.35f },
        { false, 0.0f, 1318.5f, 1318.5f, 0.2f, 0.004f, 0.3f },
        { false, 0.0f, 1568.0f, 1568.0f, 0.2f, 0.004f, 0.3f },
        { false, 0.0f, 2093.0f, 2093.0f, 0.15f, 0.004f, 0.25f },
        { true, 0.0f, 9000.0f, 9000.0f, 0.3f, 0.001f, 0.04f } }), RATE);
    // シュー：こもったノイズが、明るくなりながら大きくなる（上がっていく低い音を少し重ねる）
    audio.LoadPcm(WHOOSH, Render({
        { true, 0.0f, 300.0f, 7000.0f, 0.9f, 1.0f, 0.3f },
        { false, 0.0f, 180.0f, 720.0f, 0.12f, 1.0f, 0.25f } }), RATE);
    // キーン：少しだけずらした2つの高い音で揺らぎを作り、1オクターブ下の音を支えにする
    audio.LoadPcm(CHIME, Render({
        { false, 0.0f, 2637.0f, 2637.0f, 0.18f, 0.004f, 1.0f },
        { false, 0.0f, 2649.0f, 2649.0f, 0.16f, 0.004f, 1.0f },
        { false, 0.0f, 3951.0f, 3951.0f, 0.08f, 0.004f, 0.5f },
        { false, 0.0f, 1318.5f, 1318.5f, 0.2f, 0.004f, 1.3f } }), RATE);
    // カチッ：とても短いノイズと、下がる高い音
    audio.LoadPcm(CLICK, Render({
        { true, 0.0f, 6000.0f, 6000.0f, 0.6f, 0.0005f, 0.008f },
        { false, 0.0f, 2400.0f, 1600.0f, 0.3f, 0.0005f, 0.015f } }), RATE);

    // 曲：フリーの素材（OpenTracks）を .dat にしたもの。ファイルが無ければ鳴らさない（公開しているリポジトリには入れない）
    LoadMusic(audio, MUSIC, L"assets/Sound/title_bgm.dat");
}