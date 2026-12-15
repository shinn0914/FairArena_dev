#include "App/AudioManager.h"
#include "App/Debug.h"
#include <algorithm>
#include <cstring>

using namespace DirectX;

bool AudioManager::Initialize()
{
    AUDIO_ENGINE_FLAGS flags = AudioEngine_Default;
#ifdef _DEBUG
    flags = flags | AudioEngine_Debug;
#endif
    try
    {
        engine = std::make_unique<AudioEngine>(flags);
    }
    catch (const std::exception& ex)
    {
        Debug::Log(std::string("[Audio] 初期化失敗（無音で継続）: ") + ex.what());
        engine.reset();
        return false;
    }

    if (!engine->IsAudioDevicePresent())
        Debug::Log("[Audio] 再生デバイスが見つかりません（無音で継続）");

    listener.SetPosition(XMFLOAT3(0, 0, 0));
    listener.SetOrientation(XMFLOAT3(0, 0, 1), XMFLOAT3(0, 1, 0));
    return true;
}

AudioManager::~AudioManager()
{
    // 鳴っている途中の効果音（Play の1回きりの音。銃声は 1.4秒ある）を残したまま SoundEffect を消すと、
    // 音のスレッドが「鳴り終わった」と知らせる先がもう無く、読み取りアクセス違反で落ちる。
    // 先にエンジンを止めると知らせが来なくなるので、後はメンバーの順（曲 → 効果音 → エンジン）で消してよい
    if (engine) engine->Suspend();
}

void AudioManager::Update(float dt)
{
    if (!engine) return;
    // 失敗しても致命的でない限り無音のまま継続する（ゲームは止めない）
    if (!engine->Update() && engine->IsCriticalError())
        Debug::Log("[Audio] クリティカルエラー");

    // 曲の音量を、向かっている音量へ近づける。下げきったら止める
    if (music)
    {
        if (musicVolume < musicTarget) musicVolume = (std::min)(musicTarget, musicVolume + musicRate * dt);
        else musicVolume = (std::max)(musicTarget, musicVolume - musicRate * dt);
        music->SetVolume(musicVolume);
        if (musicTarget <= 0.0f && musicVolume <= 0.0f)
        {
            music.reset();
            musicName.clear();
        }
    }
}

bool AudioManager::Load(const std::string& name, const wchar_t* path, bool positional)
{
    if (!engine) return false;
    try
    {
        Entry e;
        e.sfx = std::make_unique<SoundEffect>(engine.get(), path);
        if (positional)
        {
            // 3D再生は Play() では鳴らせないので、使い回すインスタンスを確保しておく
            for (size_t i = 0; i < VOICES_PER_SOUND; ++i)
                e.voices.push_back(e.sfx->CreateInstance(SoundEffectInstance_Use3D));
        }
        sounds[name] = std::move(e);
        return true;
    }
    catch (const std::exception& ex)
    {
        Debug::Log("[Audio] 読み込み失敗 " + name + " : " + ex.what());
        return false;
    }
}

bool AudioManager::LoadPcm(const std::string& name, const std::vector<int16_t>& samples, int sampleRate)
{
    // 16bit・モノラルの形式を作って、LoadWave で読み込む
    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = (DWORD)sampleRate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 2;   // 1標本のバイト数（16bit × 1ch）
    wfx.nAvgBytesPerSec = (DWORD)sampleRate * 2;
    return LoadWave(name, wfx, reinterpret_cast<const uint8_t*>(samples.data()), samples.size() * sizeof(int16_t));
}

bool AudioManager::LoadWave(const std::string& name, const WAVEFORMATEX& format, const uint8_t* wave, size_t bytes)
{
    if (!engine || bytes == 0) return false;
    try
    {
        // SoundEffect には、形式（WAVEFORMATEX）と波形を1つの領域に並べて渡す（領域は SoundEffect が持ち続ける）
        auto data = std::make_unique<uint8_t[]>(sizeof(WAVEFORMATEX) + bytes);
        WAVEFORMATEX* wfx = reinterpret_cast<WAVEFORMATEX*>(data.get());
        *wfx = format;
        wfx->cbSize = 0;
        uint8_t* start = data.get() + sizeof(WAVEFORMATEX);
        memcpy(start, wave, bytes);

        Entry e;
        e.sfx = std::make_unique<SoundEffect>(engine.get(), data, wfx, start, bytes);
        sounds[name] = std::move(e);
        return true;
    }
    catch (const std::exception& ex)
    {
        Debug::Log("[Audio] メモリーの音の読み込み失敗 " + name + " : " + ex.what());
        return false;
    }
}

void AudioManager::Play(const std::string& name, float volume, float pitch)
{
    auto it = sounds.find(name);
    if (it == sounds.end() || !it->second.sfx) return;
    it->second.sfx->Play(volume, pitch, 0.0f);   // 音量、音の高さ、左右の位置
}

void AudioManager::Play3D(const std::string& name, const XMFLOAT3& pos, float volume)
{
    auto it = sounds.find(name);
    if (it == sounds.end() || it->second.voices.empty()) return;

    Entry& e = it->second;
    auto& inst = e.voices[e.next];
    e.next = (e.next + 1) % e.voices.size();   // ラウンドロビンで使い回す

    AudioEmitter emitter;
    emitter.SetPosition(pos);
    emitter.CurveDistanceScaler = DISTANCE_SCALE;

    inst->Stop();
    inst->SetVolume(volume);
    inst->Apply3D(listener, emitter, false);   // false = 左手座標系
    inst->Play();
}

void AudioManager::SetListener(const XMFLOAT3& pos, const XMFLOAT3& forward)
{
    listener.SetPosition(pos);
    listener.SetOrientation(forward, XMFLOAT3(0, 1, 0));
}

void AudioManager::SetMasterVolume(float volume)
{
    if (!engine) return;
    engine->SetMasterVolume(volume);
}

void AudioManager::PlayMusic(const std::string& name, float volume, float fadeIn)
{
    if (music && musicName == name && musicTarget > 0.0f) return;   // もう流している
    auto it = sounds.find(name);
    if (it == sounds.end() || !it->second.sfx) return;   // 曲のファイルが無いときは鳴らさない
    if (!music || musicName != name)
    {
        music = it->second.sfx->CreateInstance();
        musicName = name;
        musicVolume = 0.0f;
        music->SetVolume(0.0f);
        music->Play(true);   // true＝くり返す
    }
    // 下げている途中なら、今の音量から上げ直す
    musicTarget = volume;
    musicRate = volume / (std::max)(fadeIn, 0.01f);
}

void AudioManager::StopMusic(float fadeOut)
{
    if (!music) return;
    musicTarget = 0.0f;
    musicRate = musicVolume / (std::max)(fadeOut, 0.01f);
}
