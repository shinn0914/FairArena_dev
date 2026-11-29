#pragma once
#include <cstdint>
#include <string>
#include "Scene/Scene.h"
#include "UI/TextField.h"

class Graphics;

/**
 * @class AccountScene
 * @brief ログイン・登録・復旧・アカウントの画面（B2b）。タイトルの右上のボタンから開き、終わったらタイトルへ戻る。
 *        ページは6つ：ログイン／新しく登録／復旧コードでパスワードを変える／復旧コードを見せる／
 *        アカウント（表示名・ログアウト・削除）／削除の確認。
 *        通信は PlayerAccount が別のスレッドで行う。画面は自分が頼んだ番号の結果だけを見るので、待っている間に ESC で閉じても困らない。
 *        登録と復旧の後は復旧コードを大きく出し、「控えた」を押すまで先へ進まない（コピーのボタンでクリップボードにも入れられる）。
 *        控えたら、入れた ID とパスワードでそのままログインする。
 */
class AccountScene : public Scene
{
public:
    explicit AccountScene(Graphics& graphics);

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;
    bool IsFinished() const override { return finished; }
    SceneType GetNextScene() const override { return SceneType::Title; }

private:
    enum class Page { Login, Register, Recover, Code, Account, Delete };
    /// @brief ボタンを押したときにすること
    enum class Action { Submit, Remember, ToLogin, ToRegister, ToRecover, Copy, Noted, Logout, ToDelete, ToAccount };
    enum class Style { Primary, Normal, Danger, Link, Check };
    enum class Tone { Info, Error, Good };
    struct Button
    {
        float x, y, w, h;
        Action action;
        Style style;
        const char* label;
    };

    Page page = Page::Login;
    bool finished = false;
    float time = 0.0f;            ///< カーソルの点滅
    float age = 0.0f;             ///< ページを開いてからの秒数（前のページのクリック・Enter を拾わない）
    bool prevClick = true;        ///< クリックは押した瞬間だけ拾う（開いたときに押したままなら、離すまで拾わない）

    UiParts::TextField loginId, displayName, password, password2, code, newName;
    bool remember = false;        ///< 「ログイン状態を保存する」（最初は外す。ランク設計 v8 の 13b）
    int focus = 0;                ///< 今のページの入力欄の何番目に字が入るか

    uint32_t ticket = 0;          ///< 待っている頼みごと（0＝無し）
    Page ticketPage = Page::Login;   ///< 頼んだときのページ（返事をどう使うか）
    std::string message;          ///< 画面に出す一言（失敗の理由など）
    Tone tone = Tone::Info;
    std::string recoveryCode;     ///< 復旧コードのページに出す（1回だけ）
    bool loginAfterCode = false;  ///< 復旧コードを控えたら、入れた ID とパスワードでログインする

    /// @brief ページを開く（入力欄の位置を決め直し、一言を消す）
    void Open(Page p);
    /// @brief 今のページの入力欄と見出し（Tab で回る順）。数を返す
    int Fields(UiParts::TextField* out[4], const char* labels[4]);
    /// @brief 今のページのボタン。数を返す
    int Buttons(Button out[6]) const;
    void Do(Action a);
    /// @brief 今のページの「送る」（ログイン・登録・復旧・表示名・削除）。形が違えば送らずに理由を出す
    void Submit();
    /// @brief 頼んだことの結果を使う
    void OnResult(bool ok, const std::string& text, const std::string& code);
    /// @brief ESC：1つ前のページかタイトルへ
    void Back();
    void Say(const std::string& text, Tone t) { message = text; tone = t; }
    /// @brief パスワード・復旧コードを消す（0 で上書きしてから）
    void ClearSecrets();
    void DrawButton(Graphics& g, const Button& b, bool hot) const;
};
