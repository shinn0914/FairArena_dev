#pragma once
#include <Audio.h>
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <map>

/**
 * @class AudioManager
 * @brief 効果音の再生を管理する（DirectXTK / XAudio2）。
 *        2D（自分の音・UI）と 3D 定位（相手の銃声・足音）の両方に対応する。
 */
class AudioManager
{
public:
    /// @brief 音のエンジンを先に止めてから、音を消す（鳴っている途中の効果音を残したまま消すと落ちる）
    ~AudioManager();

    bool Initialize();
    /// @brief 毎フレーム呼ぶ。デバイスロストの検知と、曲の音量を少しずつ変えるのも行う。
    void Update(float dt);

    /// @brief wav を名前付きで読み込む。
    /// @param positional true にすると3D再生用のインスタンスを確保する（モノラル必須）
    bool Load(const std::string& name, const wchar_t* path, bool positional = false);
    /// @brief プログラムで作った波形（16bit・モノラル）を名前付きで読み込む。タイトルの効果音に使う
    bool LoadPcm(const std::string& name, const std::vector<int16_t>& samples, int sampleRate);
    /// @brief メモリーの上の波形（形式は format）を名前付きで読み込む。波形は写して持つ。タイトルの曲に使う
    bool LoadWave(const std::string& name, const WAVEFORMATEX& format, const uint8_t* wave, size_t bytes);

    /// @brief 2D再生（自分の銃声・UI音など）。pitch は音の高さ（-1〜1。1 で1オクターブ上がり、長さは半分になる）
    void Play(const std::string& name, float volume = 1.0f, float pitch = 0.0f);
    /// @brief 3D再生（相手の銃声・足音）。事前に SetListener を呼んでおくこと。
    void Play3D(const std::string& name, const DirectX::XMFLOAT3& pos, float volume = 1.0f);

    /// @brief 聞き手（自分）の位置と向きを更新する。毎フレーム呼ぶ。
    void SetListener(const DirectX::XMFLOAT3& pos, const DirectX::XMFLOAT3& forward);

    /// @brief マスター音量(0.0〜1.0)。オプション画面から呼ぶ。
    void SetMasterVolume(float volume);

    /// @brief 曲をくり返し流す（BGM）。同じ曲を流していれば何もしない。fadeIn 秒かけて volume まで上げる
    void PlayMusic(const std::string& name, float volume, float fadeIn);
    /// @brief 流している曲を fadeOut 秒かけて下げ、止める
    void StopMusic(float fadeOut);

private:
    /// @brief 1音源ぶん。3D再生は再生中インスタンスを保持する必要があるのでプールする。
    struct Entry
    {
        std::unique_ptr<DirectX::SoundEffect> sfx;
        std::vector<std::unique_ptr<DirectX::SoundEffectInstance>> voices;
        size_t next = 0;
    };

    std::unique_ptr<DirectX::AudioEngine> engine;
    std::map<std::string, Entry> sounds;
    DirectX::AudioListener listener;

    // 曲（BGM）。sounds の音から作るので、sounds より後に置く（先に消えるように）
    std::unique_ptr<DirectX::SoundEffectInstance> music;
    std::string musicName;      ///< 流している曲の名前
    float musicVolume = 0.0f;   ///< 今の音量
    float musicTarget = 0.0f;   ///< 向かっている音量。0 なら、下げきったところで止める
    float musicRate = 0.0f;     ///< 1秒あたりに変える音量

    static constexpr size_t VOICES_PER_SOUND = 4;   ///< 同じ音の同時発音数
    static constexpr float  DISTANCE_SCALE = 20.0f; ///< 減衰が効き始める距離の目安(単位)
};