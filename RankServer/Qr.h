#pragma once
#include <string>

/**
 * @file Qr.h
 * @brief 文字列を QR にして、端末に描ける文字（▀▄█ と空白）にする。管理者を作るときに、
 *        TOTP の登録の文字列（otpauth://…）をスマホや PC の認証アプリで読み取ってもらうため。
 *
 *        1文字で縦2マスを描くので、ほぼ正方形になる。黒い背景の端末（Windows Terminal・PowerShell の既定）で
 *        ふつうの QR に見えるよう、白いマス（周りの余白を含む）を █ で描く。
 */
namespace Qr
{
    /// @brief QR の文字の絵。1行ごとに \n で区切る。作れなければ空の文字列
    std::string ToText(const std::string& text);
}
