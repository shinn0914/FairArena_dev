#include "App/AudioManager.h"
#include "App/Debug.h"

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

void AudioManager::Update()
{
    if (!engine) return;
    // 失敗しても致命的でない限り無音のまま継続する（ゲームは止めない）
    if (!engine->Update() && engine->IsCriticalError())
        Debug::Log("[Audio] クリティカルエラー");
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

void AudioManager::Play(const std::string& name, float volume)
{
    auto it = sounds.find(name);
    if (it == sounds.end() || !it->second.sfx) return;
    it->second.sfx->Play(volume, 0.0f, 0.0f);   // volume, pitch, pan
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
