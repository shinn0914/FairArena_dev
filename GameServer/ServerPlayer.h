#pragma once
#include<cstdint>

/**
 * @struct PositionSnapshot
 * @brief ラグコンペンセーション用の位置履歴エントリ。
 */
struct PositionSnapshot
{
    float x, y, z;
    uint32_t timestamp; ///< クライアント送信時刻（ms）
};

/**
 * @struct AABB
 * @brief 軸平行境界ボックス。レイとの交差判定に使用する。
 */
    struct AABB
{
    float minX, minY, minZ; ///< 最小座標
    float maxX, maxY, maxZ; ///< 最大座標

    /**
     * @brief レイと AABB の交差判定（スラブ法）
     * @param ox レイ始点 X
     * @param oy レイ始点 Y
     * @param oz レイ始点 Z
     * @param dx レイ方向 X（正規化済み）
     * @param dy レイ方向 Y（正規化済み）
     * @param dz レイ方向 Z（正規化済み）
     * @param maxDist 判定する最大距離
     * @return 交差している場合 true
     */
    bool Intersects(float ox, float oy, float oz,
        float dx, float dy, float dz,
        float maxDist) const;
};

/**
 * @struct ServerPlayer
 * @brief サーバー上のプレイヤー状態。位置・HP・コライダーを保持する。
 */
    struct ServerPlayer
    {
        float x = 0.0f; ///< ワールド座標 X
        float y = 0.0f; ///< ワールド座標 Y
        float z = 0.0f; ///< ワールド座標 Z
        int   hp = 100;  ///< 現在 HP
        bool  alive = true; ///< 生存フラグ

        uint32_t lastSeq = 0; ///< 最後に処理した PlayerInput のシーケンス番号

        AABB bodyAabb{}; ///< 胴体コライダー
        AABB headAabb{}; ///< 頭部コライダー

        /// @brief 位置履歴リングバッファ（ラグコンペンセーション用）
        static constexpr int HISTORY_SIZE = 20;
        PositionSnapshot history[HISTORY_SIZE]{};
        int historyHead = 0;
        int historyCount = 0;

        void UpdateColliders();

       /// @brief 現在位置を履歴に保存する。
       /// @param timestamp クライアント送信時刻（ms）
       void SaveHistory(uint32_t timestamp);

        /// @brief 指定時刻に最も近い位置スナップショットを返す。
        /// @param timestamp 巻き戻したい時刻（ms）
        PositionSnapshot GetPositionAt(uint32_t timestamp) const;
    };