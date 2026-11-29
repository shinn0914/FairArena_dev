/**
 * @file TextField.h
 * @brief 1行の入力欄（B2b のログイン・登録の画面）と、クリップボードの読み書き。
 *        字は Input::TextEvents（WM_CHAR と、字にならないキー）から受け取る。受け付けるのは ASCII の英数字と記号だけ
 *        （HUD のフォントが持つ字。日本語の入力は来ても捨てる）。Backspace・Delete・← →・Home・End・Ctrl+V（貼り付け）を扱い、
 *        Tab・Enter・Esc は画面の側が扱う。パスワードの欄は * で伏せる。描く部品は Graphics::BeginHUD と EndHUD の間で呼ぶこと。
 */
#pragma once
#include <algorithm>
#include <cmath>
#include <string>
#include "Render/Graphics.h"
#include "App/Input.h"
#include "UI/UiParts.h"

namespace UiParts
{
    /// @brief クリップボードの文字（ASCII の表示できる字だけ。ほかの字は捨てる）
    inline std::string ReadClipboardAscii()
    {
        std::string out;
        if (!OpenClipboard(Input::GetWindow())) return out;
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
        {
            if (const wchar_t* p = (const wchar_t*)GlobalLock(h))
            {
                for (; *p && out.size() < 256; ++p)
                    if (*p >= 0x20 && *p <= 0x7E) out += (char)*p;
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
        return out;
    }

    /// @brief クリップボードに ASCII の文字を入れる（復旧コードのコピー）
    inline bool CopyToClipboard(const std::string& text)
    {
        if (!OpenClipboard(Input::GetWindow())) return false;
        EmptyClipboard();
        bool ok = false;
        if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t)))
        {
            if (wchar_t* p = (wchar_t*)GlobalLock(mem))
            {
                for (size_t i = 0; i < text.size(); ++i) p[i] = (wchar_t)(unsigned char)text[i];
                p[text.size()] = 0;
                GlobalUnlock(mem);
                ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;   // 通ったら、メモリはクリップボードの物になる
            }
            if (!ok) GlobalFree(mem);
        }
        CloseClipboard();
        return ok;
    }

    struct TextField
    {
        /// @brief 欄の種類。受け付ける字が違う
        enum class Kind
        {
            Name,       ///< ログイン ID・表示名：英数字と _
            Password,   ///< パスワード：空白を除く英数字と記号（* で伏せる）
            Code        ///< 復旧コード：英数字と -（小文字は大文字にして見せる）
        };

        static constexpr float HEIGHT = 44.0f;
        static constexpr float SCALE = 0.7f;
        static constexpr float PAD = 12.0f;

        Kind kind = Kind::Name;
        size_t maxLen = 16;
        std::string text;
        size_t caret = 0;
        float x = 0.0f, y = 0.0f, w = 0.0f;   ///< 箱の左上と幅（HUD の 1280x720 座標）

        void Setup(Kind k, size_t max, float bx, float by, float bw)
        {
            kind = k;
            maxLen = max;
            x = bx;
            y = by;
            w = bw;
        }

        bool Accepts(char c) const
        {
            if (kind == Kind::Password) return c >= 0x21 && c <= 0x7E;
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return true;
            return kind == Kind::Name ? c == '_' : c == '-';
        }

        /// @brief カーソルの所に入れる。受け付けない字と、長さを超える分は捨てる
        void Insert(const std::string& s)
        {
            for (char c : s)
            {
                if (kind == Kind::Code && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
                if (!Accepts(c) || text.size() >= maxLen) continue;
                text.insert(text.begin() + caret, c);
                ++caret;
            }
        }

        /// @brief 字とカーソルのキーを1つ当てる。Tab・Enter・Esc は当てない（画面の側が扱う）
        void Apply(const Input::TextEvent& e)
        {
            if (e.key == VK_LEFT) { if (caret > 0) --caret; }
            else if (e.key == VK_RIGHT) { if (caret < text.size()) ++caret; }
            else if (e.key == VK_HOME) caret = 0;
            else if (e.key == VK_END) caret = text.size();
            else if (e.key == VK_DELETE) { if (caret < text.size()) text.erase(caret, 1); }
            else if (e.ch == 0x08) { if (caret > 0) { text.erase(caret - 1, 1); --caret; } }   // Backspace
            else if (e.ch == 0x16) Insert(ReadClipboardAscii());                               // Ctrl+V
            else if (e.ch >= 0x20 && e.ch <= 0x7E) Insert(std::string(1, (char)e.ch));
        }

        /// @brief 中身を消す（パスワードが残らないよう、0 で上書きしてから）
        void Clear()
        {
            std::fill(text.begin(), text.end(), '\0');
            text.clear();
            caret = 0;
        }

        bool Contains(float mx, float my) const
        {
            return mx >= x && mx <= x + w && my >= y && my <= y + HEIGHT;
        }

        /// @brief 見出し（箱の上）・箱・中身・カーソルを描く
        void Draw(Graphics& g, const char* label, bool focused, float time) const
        {
            g.HudText(label, x, y - 34.0f, Rgba(0.6f, 0.65f, 0.75f, 1.0f), 0.55f);
            if (focused) g.HudRect(x - 2.0f, y - 2.0f, w + 4.0f, HEIGHT + 4.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f));
            g.HudRect(x, y, w, HEIGHT, Rgba(0.04f, 0.05f, 0.08f, 0.95f));

            const std::string shown = (kind == Kind::Password) ? std::string(text.size(), '*') : text;
            // 箱に入りきらないときは、カーソルが見える所まで頭を隠し、はみ出す後ろも描かない
            const float room = w - PAD * 2.0f;
            size_t start = 0;
            while (start < caret && g.HudMeasure(shown.substr(start, caret - start), SCALE).x > room) ++start;
            size_t end = start;
            while (end < shown.size() && g.HudMeasure(shown.substr(start, end + 1 - start), SCALE).x <= room) ++end;
            g.HudText(shown.substr(start, end - start), x + PAD, y + 3.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f), SCALE);

            if (focused && std::fmod(time, 1.0f) < 0.6f)
            {
                const float cx = x + PAD + g.HudMeasure(shown.substr(start, caret - start), SCALE).x;
                g.HudRect(cx, y + 9.0f, 2.0f, HEIGHT - 18.0f, Rgba(1.0f, 1.0f, 1.0f, 1.0f));
            }
        }
    };
}
