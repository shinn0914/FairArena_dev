/**
 * @file DevTools.h
 * @brief 開発用機能の有効/無効を1箇所で切り替える。
 *        ImGui のデバッグパネル、NetSim（遅延・ロス注入）、
 *        セッション保存先のプロファイル指定が対象。
 *        NetSim は製品に残ると相手の回線を任意に劣化させられるので必ず塞ぐ。
 */
#pragma once

#if defined(_DEBUG)
#define DEV_TOOLS 1
#else
#define DEV_TOOLS 0
#endif