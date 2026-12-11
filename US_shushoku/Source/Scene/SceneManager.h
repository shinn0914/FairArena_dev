/**
 * @file SceneManager.h
 * @brief シーンの生成・切り替え・更新・描画を管理するクラス。
 */
#pragma once
#include<memory>
#include<string>
#include"Scene/SceneType.h"
#include"Network/NetworkManager.h"
#include"App/AudioManager.h"
#include"Net/GameMode.h"

class Scene;
class TitleStage;
class Graphics;
class NetworkManager;

/**
 * @class SceneManager
 * @brief アクティブなシーンを保持し、更新・描画・遷移を管理する。
 */

class SceneManager
{
private:
	AudioManager audio;   ///< アプリで1つ。シーンより長生きさせる
	std::unique_ptr<Scene> currentScene;
	std::unique_ptr<Scene> parkedRecords;   ///< 再生を見ている間、置いておく戦績の画面（R3b）
	/// @brief タイトルの背景で流す試合。初めてタイトルを開いたときに作り、その後は使い回す（モデルと記録を読み直さない）
	std::unique_ptr<TitleStage> titleStage;

	MatchSummary summary{};   ///< GameScene から ResultScene へ渡す
	NetworkManager* network = nullptr;
	std::string serverIp = "127.0.0.1"; ///< マッチメイキングサーバーIP

	bool resumeNextGame = false;
	/// @brief タイトルで選んだモード。アプリを起動している間だけ覚える（起動し直すと1対1、step3）
	GameMode selectedMode = GameMode::Duel;
	/// @brief 次の接続診断を、つながらなかったので自動で開く（タイトルのボタンからなら false）
	bool diagAutomatic = false;
public:

	SceneManager();
	~SceneManager();   

	/// @brief 音源など、ウィンドウ生成後でないと安全でない初期化を行う。
	void InitializeAudio();

	/// @brief シーンを直接セットする。
	void SetScene(std::unique_ptr<Scene> scene);

	/// @brief 毎フレームの更新。シーン終了時に自動遷移する。
	void Update(float dt, Graphics& g);

	/// @brief 現在シーンの描画。
	void Draw(Graphics& g);

	/**
	 * @brief シーンを切り替える（ネットワークなし）。
	 * @param type  遷移先シーン
	 * @param g     グラフィクス参照
	 */
	void ChangeScene(SceneType type,Graphics& g);

	/**
	 * @brief シーンを切り替える（ネットワークあり・初回起動用）。
	 * @param type      遷移先シーン
	 * @param g         グラフィクス参照
	 * @param net       NetworkManager 参照
	 * @param serverIp  マッチメイキングサーバーIP
	 */
	void ChangeScene(SceneType type, Graphics& g, NetworkManager& net, const std::string& serverIp);

	/// @brief 起動の引数 --replay=<ファイル> のリプレイを開く（R3c。管理ページで落とした物）。読めなければ false
	bool OpenReplayFile(const std::string& path, Graphics& g, NetworkManager& net, const std::string& serverIp);

	/// @brief 現在のシーンポインタを返す。
	Scene* GetCurrentScene();

	/// @brief 次に作る GameScene を復帰モードで開始する。
	void SetResumeNextGame(bool v) { resumeNextGame = v; }

	/// @brief 次のマッチングで使うモード。開発用の --quick で、タイトルを飛ばすときに使う
	void SetSelectedMode(GameMode m) { selectedMode = m; }
};

