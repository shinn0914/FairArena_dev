#include "Scene/TitleLogo.h"
#include <algorithm>
#include <cstring>
#include "Render/Graphics.h"
#include "UI/UiText.h"
#include "App/AudioManager.h"
#include "Scene/TitleSounds.h"

namespace
{
    constexpr float SCALE = 2.6f;           ///< ロゴの大きさ（イントロの最後の大きさと同じ）
    constexpr float CYCLE = 8.0f;           ///< 光と波をくり返す間隔（秒）
    constexpr float SHINE_AT = 0.4f;        ///< 一回りの中で、光の帯が横切り始める時刻
    constexpr float SHINE_TIME = 1.2f;      ///< 帯が左から右へ渡りきる秒数
    constexpr float SHINE_MARGIN = 120.0f;  ///< 帯は、字の左右の端よりこれだけ外から外まで動く
    constexpr float WAVE_AT = 4.5f;         ///< 波を始める時刻
    constexpr float WAVE_STEP = 0.07f;      ///< 隣の字をはじくまでの間（左から右へ波が進む速さ）
    constexpr float KICK = 230.0f;          ///< はじくときの上向きの速さ（HUD の画素/秒）
    constexpr float SPRING = 260.0f;        ///< バネの強さ（元の位置へ引き戻す）
    constexpr float DAMPING = 9.0f;         ///< 揺れを止める強さ
    constexpr float STEP = 1.0f / 120.0f;   ///< バネを進める刻み
    constexpr float GLINT_VOLUME = 0.12f;   ///< 光の帯の音の大きさ（くり返すので小さく）
}

void TitleLogo::Update(float dt, AudioManager& audio)
{
    dt = (std::min)(dt, 0.1f);
    if (letters.empty()) letters.resize(strlen(UiText::GAME_TITLE));

    const float prev = time;
    time += dt;
    // 光の帯が横切り始めたら、1オクターブ上げた「キーン」を小さく
    if (prev < SHINE_AT && time >= SHINE_AT) audio.Play(TitleSounds::CHIME, GLINT_VOLUME, 1.0f);
    if (time >= CYCLE)   // 一回りしたら、次の波のために「はじいた」の印を消す
    {
        time -= CYCLE;
        for (Letter& l : letters) l.kicked = false;
    }

    // 波：左の字から順に、少しずつ遅らせて上へはじく
    for (size_t i = 0; i < letters.size(); ++i)
        if (!letters[i].kicked && time >= WAVE_AT + WAVE_STEP * i)
        {
            letters[i].speed -= KICK;
            letters[i].kicked = true;
        }

    // バネ：元の位置へ引き戻す力と、揺れを止める力で、1/120 秒ずつ進める
    stepLeft += dt;
    while (stepLeft >= STEP)
    {
        for (Letter& l : letters)
        {
            l.speed += (-SPRING * l.lift - DAMPING * l.speed) * STEP;
            l.lift += l.speed * STEP;
        }
        stepLeft -= STEP;
    }
}

void TitleLogo::Draw(Graphics& g, float y, DirectX::XMVECTORF32 color)
{
    const float w = g.HudMeasure(UiText::GAME_TITLE, SCALE).x;
    const float x = (Graphics::HUD_W - w) * 0.5f;
    std::vector<float> lifts;
    for (const Letter& l : letters) lifts.push_back(l.lift);

    // 光の帯：SHINE_AT から SHINE_TIME 秒かけて、字の左の外から右の外へ（動き始めと終わりはゆっくり）
    const float p = (time - SHINE_AT) / SHINE_TIME;
    float shineX = 0.0f, shine = 0.0f;
    if (p > 0.0f && p < 1.0f)
    {
        const float e = p * p * (3.0f - 2.0f * p);
        shineX = x - SHINE_MARGIN + (w + SHINE_MARGIN * 2.0f) * e;
        shine = color.f[3];
    }
    g.HudLogoText(UiText::GAME_TITLE, x, y, color, SCALE, lifts, shineX, shine);
}