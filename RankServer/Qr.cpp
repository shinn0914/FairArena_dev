/**
 * @file Qr.cpp
 * @brief 文字列を、端末に描ける QR の文字の絵にする（Nayuki の QR Code generator を使う）。
 */
#include "Qr.h"
#include "qrcodegen.hpp"
#include <exception>

std::string Qr::ToText(const std::string& text)
{
    try
    {
        // 誤り訂正は M（約15% まで読める）。画面の写りが悪くても読めるように
        const qrcodegen::QrCode qr = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
        const int size = qr.getSize();
        const int quiet = 2;   // 周りの余白（マス）。端末の外側の暗さで足りない分を補う
        // 白いマスか（余白も白）。QR の「黒いマス」は端末の背景（黒）のまま残す
        auto light = [&](int x, int y) {
            if (x < 0 || y < 0 || x >= size || y >= size) return true;
            return !qr.getModule(x, y);
            };

        std::string out;
        for (int y = -quiet; y < size + quiet; y += 2)
        {
            for (int x = -quiet; x < size + quiet; ++x)
            {
                const bool top = light(x, y);
                const bool bottom = light(x, y + 1);   // 行の数が奇数のときの最後の下半分も、余白（白）にする
                if (top && bottom) out += "\xE2\x96\x88";        // █
                else if (top)      out += "\xE2\x96\x80";        // ▀
                else if (bottom)   out += "\xE2\x96\x84";        // ▄
                else               out += " ";
            }
            out += "\n";
        }
        return out;
    }
    catch (const std::exception&)
    {
        return std::string();   // 長すぎるなど
    }
}