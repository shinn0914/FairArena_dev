#pragma once
#include<cstdint>
#include"Sim/MoveSim.h"

/**
 * @struct PositionSnapshot
 * @brief ラグコンペンセーション用の位置履歴エントリ。
 */
struct PositionSnapshot
{
    float x, y, z;
    double serverTimeMs; ///< サーバー受信時刻(ms, 単調時計)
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


        AABB bodyAabb{}; ///< 胴体コライダー
        AABB headAabb{}; ///< 頭部コライダー

        /// @brief 位置履歴リングバッファ（ラグコンペンセーション用）
        static constexpr int HISTORY_SIZE = 40;   // 20→40（約666ms分）
       
        int historyHead = 0;
        int historyCount = 0;

        void UpdateColliders();

        // Position history keyed by server sim tick (for lag compensation).
        static constexpr int HIST = 128;
        FxVec3   posHist[HIST];
        uint32_t histTick[HIST] = {};   // 保存時の serverSimTick（未保存判定用）

        void SaveHistoryTick(uint32_t serverTick, const FxVec3& p);
        FxVec3 GetPositionAtTick(uint32_t serverTick) const;
    };