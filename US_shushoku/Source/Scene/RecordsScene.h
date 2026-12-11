#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include "Scene/Scene.h"
#include "Network/MatchRecords.h"
#include "Network/ReplayData.h"
class Graphics;

/**
 * @class RecordsScene
 * @brief 戦績の画面（R3a）。タイトルの右上の「戦績」から開き、Esc でタイトルへ戻る。
 *        左に自分のいた試合の一覧（20件ずつ。続きは「もっと見る」）、右に選んだ試合の全員の表。
 *        通信は PlayerAccount が別のスレッドで行う。表は一度読んだら覚えておき、選び直しても読み直さない。
 *        リプレイは R キーかボタンで再生の画面へ（R3b）。前に落としたものは落とし直さない
 */
class RecordsScene : public Scene
{
public:
    explicit RecordsScene(Graphics& graphics);
    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;
    bool IsFinished() const override { return finished; }
    SceneType GetNextScene() const override { return next; }

    /// @brief 再生の画面へ渡すリプレイ（GetNextScene が Replay のとき。取り出すのは1回）
    ReplayData::Match TakeReplay() { return std::move(replay); }
    /// @brief 再生する試合の表
    const MatchRecords::Detail& ReplayDetail() const { return replayDetail; }
    /// @brief 再生の画面から戻ったとき（一覧と選んでいた試合はそのまま）
    void Resume();

private:
    /// @brief 一覧の次のページを頼む
    void RequestList();
    /// @brief index 番の試合を選ぶ（一覧から見えるように送り、表がまだなら頼む）
    void Select(int index);
    /// @brief 選んでいる試合の表がまだ無く、ほかを読んでいなければ頼む
    void RequestDetailIfNeeded();
    /// @brief 選んでいる試合のリプレイを開く（前に落としたものを読み、無ければ落とす）
    void OpenReplay();
    /// @brief 読めたリプレイで、再生の画面へ
    void PlayReplay(ReplayData::Match&& m, const MatchRecords::Detail& d);
    void DrawList(Graphics& g, float mx, float my) const;
    void DrawDetail(Graphics& g, float mx, float my) const;

    std::vector<MatchRecords::Item> items;
    std::map<int64_t, MatchRecords::Detail> details;   ///< 読んだ表（試合の番号ごと）
    int selected = -1;
    int scroll = 0;              ///< 一覧の一番上に出している行
    bool hasMore = false;        ///< まだ続きがある（前のページが満杯だった）
    bool listLoaded = false;     ///< 1回目の一覧が届いた
    uint32_t listTicket = 0;     ///< 読んでいる一覧
    uint32_t detailTicket = 0;   ///< 読んでいる表
    uint32_t replayTicket = 0;   ///< 落としているリプレイ
    int64_t replayId = 0;        ///< 落としているリプレイの試合
    ReplayData::Match replay;    ///< 再生の画面へ渡すリプレイ
    MatchRecords::Detail replayDetail;
    std::string replayError;     ///< リプレイを開けなかった理由
    SceneType next = SceneType::Title;
    std::string error;
    float age = 0.0f;            ///< 開いてからの秒数（開いてすぐのクリックとキーは拾わない）
    bool finished = false;
    bool prevUp = false, prevDown = false, prevClick = false;
};
