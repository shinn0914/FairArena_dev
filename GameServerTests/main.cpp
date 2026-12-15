/**
 * @file main.cpp
 * @brief ゲームサーバーの自己試験。試合のルール・弾の当たり判定・マップ・通信の暗号化・接続診断を、ENet もシムも
 *        動かさずに確かめる。全部通れば 0、1つでも通らなければ 1 で終わる。
 *
 *        実際のゲーム開発に合わせて、試験はサーバー本体に入れず、別の実行ファイルにしてある。
 *        通らなければ先へ進めない：
 *          - Visual Studio：ビルドの後に自動で走り、通らなければビルドが失敗する
 *          - EC2：デプロイのときに走り、通らなければ何も入れ替えない（remote_deploy.sh）
 */
#include <cstdio>
#include <iostream>
#include "TestCheck.h"
#ifdef _WIN32
#include <windows.h>
#endif

void RunRulesTests(Test::Result& r);
void RunShotJudgeTests(Test::Result& r);
void RunMapTests(Test::Result& r);
void RunSecureTests(Test::Result& r);
void RunDiagTests(Test::Result& r);
void RunRelayTests(Test::Result& r);
void RunMigrateTests(Test::Result& r);
void RunTickClockTests(Test::Result& r);
void RunClientStatsTests(Test::Result& r);
void RunMatchReportTests(Test::Result& r);
void RunDetectorTests(Test::Result& r);
void RunMatchStatsTests(Test::Result& r);
void RunReplayTests(Test::Result& r);
void RunMoveSimTests(Test::Result& r);

int main()
{
#ifdef _WIN32
    // NG の文は日本語（UTF-8、/utf-8 でビルド）。Windows のコンソールの既定は CP932 なので合わせる
    SetConsoleOutputCP(CP_UTF8);
#endif
    // ルールは試合のログ（[GameSession] round time up など）を std::cout に出す。
    // 試験では邪魔なので止める。結果は printf で出すので影響しない
    std::cout.setstate(std::ios_base::failbit);

    Test::Result r;
    RunRulesTests(r);
    RunShotJudgeTests(r);
    RunMapTests(r);
    RunSecureTests(r);
    RunDiagTests(r);
    RunRelayTests(r);
    RunMigrateTests(r);
    RunTickClockTests(r);
    RunClientStatsTests(r);
    RunMatchReportTests(r);
    RunDetectorTests(r);
    RunMatchStatsTests(r);
    RunReplayTests(r);
    RunMoveSimTests(r);

    std::printf("[Test] ok=%d ng=%d\n", r.pass, r.fail);
    return (r.fail == 0) ? 0 : 1;
}