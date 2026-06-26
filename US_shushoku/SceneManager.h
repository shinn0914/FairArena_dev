/**
 * @file SceneManager.h
 * @brief シーンの生成・切り替え・更新・描画を管理するクラス。
 */
#pragma once
#include<memory>
#include<string>
#include"SceneType.h"
#include"NetworkManager.h"

class Scene;
class Graphics;
class NetworkManager;

/**
 * @class SceneManager
 * @brief アクティブなシーンを保持し、更新・描画・遷移を管理する。
 */

class SceneManager
{
private:
	std::unique_ptr<Scene> currentScene;

	ResultType resultType = ResultType::Clear;
	NetworkManager* network = nullptr;
	std::string serverIp = "127.0.0.1"; ///< マッチメイキングサーバーIP
public:

	SceneManager();
	~SceneManager();   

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

	/**
	 * @brief シーンを切り替える（ロビー・ゲーム遷移用）。
	 * @param type  遷移先シーン
	 * @param g     グラフィクス参照
	 * @param net   NetworkManager 参照
	 * @param role  ネットワークロール
	 */
	void ChangeScene(SceneType type, Graphics& g,
		NetworkManager& net, NetworkRole role);

	/// @brief 現在のシーンポインタを返す。
	Scene* GetCurrentScene();
};

