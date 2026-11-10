/**
 * @file main.cpp
 * @brief ランクサーバーの自己試験を全部走らせる。最後に通った数と通らなかった数を出し、
 *        1つでも通らなければ 1 を返す（デプロイの台本で使う）。
 */
#include "Crypto.h"
#include "../GameServerTests/TestCheck.h"
#include <cstdio>

void RunDbTests(Test::Result& r);
void RunDbWorkerTests(Test::Result& r);
void RunHttpTests(Test::Result& r);
void RunCryptoTests(Test::Result& r);
void RunAdminTests(Test::Result& r);

int main()
{
    if (!Crypto::Init())
    {
        std::printf("[Test] libsodium を使えるようにできません\n");
        return 1;
    }
    Test::Result r;
    RunDbTests(r);
    RunDbWorkerTests(r);
    RunHttpTests(r);
    RunCryptoTests(r);
    RunAdminTests(r);
    std::printf("[Test] ok=%d ng=%d\n", r.pass, r.fail);
    return r.fail == 0 ? 0 : 1;
}
