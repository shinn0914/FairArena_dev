#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include "Scene/Scene.h"
#include "Network/MatchRecords.h"
class Graphics;

/**
 * @class RecordsScene
 * @brief 戦績の画面（R3a）。タイトルの右上の「戦績」から開き、Esc でタイトルへ戻る。
 *        左に自分のいた試合の一覧（20件ずつ。続きは「もっと見る」）、右に選んだ試合の全員の表。
 *        通信は PlayerAccount が別のスレッドで行う。表は一度読んだら覚えておき、選び直しても読み直さない。
 *        リプレイの再生は R3b で、この画面から開けるようにする
 */
class RecordsScene : public Scene
{
public:
    explicit RecordsScene(Graphics& graphics);
    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;
    bool IsFinished() const override { return finished; }
    SceneType GetNextScene() const override { return SceneType::Title; }

private:
    /// @brief 一覧の次のページを頼む
    void RequestList();
    /// @brief index 番の試合を選ぶ（一覧から見えるように送り、表がまだなら頼む）
    void Select(int index);
    /// @brief 選んでいる試合の表がまだ無く、ほかを読んでいなければ頼む
    void RequestDetailIfNeeded();
    void DrawList(Graphics& g, float mx, float my) const;
    void DrawDetail(Graphics& g) const;

    std::vector<MatchRecords::Item> items;
    std::map<int64_t, MatchRecords::Detail> details;   ///< 読んだ表（試合の番号ごと）
    int selected = -1;
    int scroll = 0;              ///< 一覧の一番上に出している行
    bool hasMore = false;        ///< まだ続きがある（前のページが満杯だった）
    bool listLoaded = false;     ///< 1回目の一覧が届いた
    uint32_t listTicket = 0;     ///< 読んでいる一覧
    uint32_t detailTicket = 0;   ///< 読んでいる表
    std::string error;
    float age = 0.0f;            ///< 開いてからの秒数（開いてすぐのクリックとキーは拾わない）
    bool finished = false;
    bool prevUp = false, prevDown = false, prevClick = false;
};
