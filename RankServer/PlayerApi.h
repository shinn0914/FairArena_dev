#pragma once
#include "HttpApi.h"

/**
 * @file PlayerApi.h
 * @brief プレイヤーのアカウントの API（/api/…、B2a）の道を受け口に登録する。
 *
 *        外からは nginx の 443 番を通る（登録・ログイン・復旧は、同じ IP から1分に5回まで）。返事は JSON。
 *        ログインのトークンは Authorization: Bearer で受ける（Cookie は使わないので、ほかのサイトから送らせる攻撃に当たらない）。
 *          POST /api/register            login_id・password・display_name → recovery_code
 *          POST /api/login               login_id・password・remember → token・expires_at・display_name
 *                                        ログインは1か所だけ：前のトークンは、使うと 401 logged_in_elsewhere になる（B2c）
 *          POST /api/logout              （トークン）
 *          GET  /api/me                  （トークン）→ 表示名・シーズン・モードごとの段位（または判定中）
 *          POST /api/recover             login_id・recovery_code・new_password → 新しい recovery_code
 *          POST /api/me/display-name     （トークン）display_name
 *          POST /api/me/delete           （トークン）password
 *          POST /api/join-ticket         （トークン）mode → ticket（署名した参加券の16進）・expires_in。試合中なら in_match（B2c）
 *          GET  /api/matches             （トークン）?before=番号&limit=件数 → 自分のいた試合（新しい順、ゲストの試合は無い）（R2b）
 *          GET  /api/matches/<番号>      （トークン）→ 全員の表と結果・リプレイがあるか。その試合にいた人だけ（ほかは 404）（R2b）
 *          GET  /api/replays/<番号>      （トークン）→ リプレイのファイル（DB の大きさと指紋で確かめてから）。消えていたら replay_gone（R2b）
 */
namespace PlayerApi
{
    constexpr const char* PREFIX = "/api";

    /// @brief 道を登録する。ctx は受け口が止まるまで生きていること
    void Register(httplib::Server& svr, const HttpApi::Context& ctx);
}
