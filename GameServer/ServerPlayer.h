#pragma once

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

        /**
         * @brief 現在座標からコライダーを更新する。
         *        PlayerInput 受信後に毎回呼ぶ。
         */
        void UpdateColliders();
    };