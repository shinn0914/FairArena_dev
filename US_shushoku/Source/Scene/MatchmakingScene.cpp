/**
 * @file MatchmakingScene.cpp
 * @brief MatchmakingScene：相手を探し、ゲームサーバーに繋ぐか、タイトルへ戻る。
 */
#include "Scene/MatchmakingScene.h"
#include "Scene/RangeScene.h"
#include "Scene/TitleSounds.h"
#include "Render/Graphics.h"
#include "App/Input.h"
#include "App/Debug.h"
#include "App/AudioManager.h"
#include "App/PerfLog.h"
#include "Network/SessionStore.h"
#include "Network/RelayRoute.h"
#include "Network/PlayerAccount.h"
#include "UI/UiParts.h"
#include"UI/UiText.h"
#include <string>

MatchmakingScene::MatchmakingScene(
    Graphics& graphics,
    NetworkManager& net,
    AudioManager& audioRef,
    const std::string& serverIp,
    GameMode m)
    : network(net)
    , audio(audioRef)
    , serverIp(serverIp)
    , mode(m)
    , state(MatchmakingState::Idle)
{
    matchClient.onMatchFound = [this](const MatchFoundPacket& pkt)
        {
            foundPacket = pkt;
            pendingDisconnect = true;
        };
    // 断られた（版・モード・空き・メンテナンス）。理由ごとに言葉を分けて出す（step3）。
    // ENet の受信処理の中ではホストを壊せないので、ここでは覚えるだけにして Update で畳む
    matchClient.onRejected = [this](uint8_t reason, uint16_t minVer, uint16_t maxVer)
        {
            pendingReject = true;
            rejectReason = reason;
            serverMinVer = minVer;
            serverMaxVer = maxVer;
        };
}

// RangeScene の中身が要るので、ヘッダーではなくここに書く
MatchmakingScene::~MatchmakingScene() = default;

void MatchmakingScene::Update(float dt, Graphics& g)
{
    // 待っている間は、F で射撃場に入れる。探すのは裏で続ける（ロビーとのやり取りは、UpdateState が今までどおり回す）
    const bool waiting = state == MatchmakingState::Ticket || state == MatchmakingState::Searching;
    const bool rangeKey = Input::KeyDown('F') && GetForegroundWindow() == Input::GetWindow();
    if (waiting && !range && rangeKey && !prevRangeKey)
    {
        audio.StopMusic(TitleSounds::MUSIC_FADE_OUT);   // タイトルの曲は、射撃場に入ったら下げて止める
        range = std::make_unique<RangeScene>(g, audio);
        Debug::Log("[MatchmakingScene] waiting in the range");
    }
    prevRangeKey = rangeKey;

    UpdateState(dt);

    if (!range) return;
    // 射撃場は、待っている間だけ。決まった・やめた・失敗したら、ここで片づける。
    // 次の画面（GameScene）ができてから消えると、GameScene が掛けたマウスの固定を外してしまう
    if (finished || (state != MatchmakingState::Ticket && state != MatchmakingState::Searching))
    {
        const double start = PerfLog::NowMs();
        range.reset();
        PerfLog::Took("射撃場を片づける", PerfLog::NowMs() - start);
        return;
    }
    range->SetBanner(WaitingText(), (int)elapsed % 4);
    range->Update(dt, g);
}

std::string MatchmakingScene::WaitingText() const
{
    // 参加券を待つ間（B2c）も同じ並びで出し、文だけ替える（すぐ終わるので、画面が跳ねないように）
    return (state == MatchmakingState::Ticket)
        ? std::string(UiText::ModeName(mode)) + "：" + UiText::TICKET_WAITING : UiText::SearchingFor(mode);
}

void MatchmakingScene::UpdateState(float dt)
{
    switch (state)
    {
    case MatchmakingState::Idle:
        // すぐに探し始める。タイトルでもうキーを押してもらっているので、
        // ここでもう一度求めると、来場者を待たせるだけだった。
        // ログインしていれば、先に参加券をもらう（B2c）。ゲストはそのまま探す
        if (PlayerAccount::Get().LoggedIn())
        {
            ticketRequest = PlayerAccount::Get().RequestJoinTicket(mode);
            ticketElapsed = 0.0f;
            state = MatchmakingState::Ticket;
        }
        else StartMatching();
        break;

    case MatchmakingState::Ticket:
    {
        // 参加券を待つ（B2c）。もらえたら付けて並ぶ。試合中と断られたら並ばない。ほかの理由・待ちすぎはゲストで探す
        ticketElapsed += dt;
        // 射撃場にいる間は、ESC は設定画面を開く。やめるのは、その中の「マッチングをやめる」
        if (range ? range->IsFinished() : Input::KeyDown(VK_ESCAPE))
        {
            toTitle = true;
            finished = true;
            break;
        }
        PlayerAccount::Result res;
        if (PlayerAccount::Get().TakeResult(ticketRequest, res))
        {
            if (res.ok)
            {
                matchClient.SetTicket(res.ticket);
                Debug::Log("[MatchmakingScene] got a join ticket");
                StartMatching();
            }
            else if (res.inMatch)
            {
                failReason = FailReason::InMatch;
                state = MatchmakingState::Failed;
                Debug::Log("[MatchmakingScene] the account is still in a match");
            }
            else if (!PlayerAccount::Get().LoggedIn())
            {
                // ログインが切れた・別の場所でログインした。タイトルへ戻って知らせを出す（B2c）
                toTitle = true;
                finished = true;
                Debug::Log("[MatchmakingScene] logged out while asking for a join ticket");
            }
            else
            {
                ticketNotice = UiText::TicketNotice(res.message);
                Debug::Log("[MatchmakingScene] no join ticket; searching as a guest");
                StartMatching();
            }
        }
        else if (ticketElapsed >= TICKET_WAIT)
        {
            ticketNotice = UiText::TicketNotice(UiText::TICKET_TIMEOUT);
            Debug::Log("[MatchmakingScene] join ticket timed out; searching as a guest");
            StartMatching();
        }
        break;
    }

    case MatchmakingState::Searching:
        elapsed += dt;
        // ESC：探すのをやめてタイトルへ戻る。これが無いと、相手がいないときに
        // 探している画面のまま抜け出せなかった。
        // 射撃場にいる間は、ESC は設定画面を開く。やめるのは、その中の「マッチングをやめる」
        if (range ? range->IsFinished() : Input::KeyDown(VK_ESCAPE))
        {
            matchClient.Disconnect();
            network.DestroyMatchmakingHost();
            pendingDisconnect = false;
            toTitle = true;
            finished = true;
            Debug::Log("[MatchmakingScene] matching cancelled");
            break;
        }
        // 誰も来なかった。デモのボットがいつも並んでいるので、これはサーバーが
        // 落ちているということ。いつまでも探さずに、そう知らせる。
        if (elapsed >= (RuleOf(mode).players > 2 ? SEARCH_TIMEOUT_FOUR : SEARCH_TIMEOUT))
        {
            matchClient.Disconnect();
            network.DestroyMatchmakingHost();
            pendingDisconnect = false;
            failReason = FailReason::NoOpponent;   // サーバーには繋がっていた。相手がいなかった
            state = MatchmakingState::Failed;
            Debug::Log("[MatchmakingScene] matching timed out");
            break;
        }
        matchClient.Update();

        if (pendingReject)
        {
            // ロビーに断られた。ENet の受信処理の中ではホストを壊せないので、ここで畳む
            pendingReject = false;
            pendingDisconnect = false;
            matchClient.Disconnect();
            network.DestroyMatchmakingHost();
            failReason = FailFromReject();
            state = MatchmakingState::Failed;
            Debug::Log("[MatchmakingScene] rejected by the lobby (reason " + std::to_string(rejectReason) + ")");
            break;
        }

        // まだロビーとの握手が済んでいない。画面を止めずに待ち、UDP がだめなら中継へ（N2b）
        if (!joined)
        {
            UpdateConnecting(dt);
            break;
        }

        // ロビーとの接続が切れた（ロビーの再起動など）。10秒の間は繋ぎ直して、並び直す。
        // 断られたときは上で畳んでいるので、ここに来るのは理由を告げられない切断だけ。
        // 待ち時間（elapsed）は戻さない。ロビーが落ち続けても30秒で諦められるように
        if (!pendingDisconnect && !matchClient.IsConnected())
        {
            if (!lobbyLost)
            {
                lobbyLost = true;
                lobbyLostElapsed = 0.0f;
                // 並び直すときの参加券を、今のうちにもらい直す（前の券は使ったか、期限が切れている。B2c）
                ticketRequest = PlayerAccount::Get().LoggedIn() ? PlayerAccount::Get().RequestJoinTicket(mode) : 0;
                Debug::Log("[MatchmakingScene] lost the lobby, reconnecting");
            }
            lobbyLostElapsed += dt;
            if (lobbyLostElapsed >= LOBBY_RETRY_WINDOW)
            {
                matchClient.Disconnect();
                network.DestroyMatchmakingHost();
                failReason = FailReason::Unreachable;   // 「サーバーに接続できませんでした」を出す
                state = MatchmakingState::Failed;
                Debug::Log("[MatchmakingScene] could not reach the lobby again");
                break;
            }
            // 前の試みが届かずに終わっていれば、次を出す
            if (!matchClient.IsConnecting()) matchClient.Reconnect();
            break;
        }
        if (lobbyLost)
        {
            lobbyLost = false;
            // もらい直した参加券が届いていれば付ける。届いていない・断られたらゲストとして並び直す（B2c）
            PlayerAccount::Result res;
            const bool came = ticketRequest != 0 && PlayerAccount::Get().TakeResult(ticketRequest, res);
            matchClient.SetTicket(came && res.ok ? res.ticket : std::vector<uint8_t>());
            if (came && res.ok) ticketNotice.clear();
            else if (ticketRequest != 0) ticketNotice = UiText::TicketNotice(came ? res.message : std::string(UiText::TICKET_TIMEOUT));
            ticketRequest = 0;
            matchClient.JoinQueue(mode);
            Debug::Log("[MatchmakingScene] back in the queue after "
                + std::to_string((int)(lobbyLostElapsed * 1000.0f)) + "ms");
        }

        if (pendingDisconnect)
        {
            pendingDisconnect = false;

            // ゲームサーバーに繋ぐ前に、マッチング用のホストを手放す
            matchClient.Disconnect();
            network.DestroyMatchmakingHost();

            // 繋ぐゲームサーバー。住所が 0 ならロビーと同じマシン
            std::string gameHost = serverIp;
            if (foundPacket.gameHost != 0)
            {
                ENetAddress a{};
                a.host = foundPacket.gameHost;
                char buf[64] = {};
                if (enet_address_get_host_ip(&a, buf, sizeof(buf)) == 0) gameHost = buf;
            }

            // ゲームサーバーが確かめる鍵と、それを使う先を渡す
            network.SetSessionKey(foundPacket.sessionID, foundPacket.sessionToken,
                gameHost, foundPacket.gamePort);

            // 落ちても次の起動で戻れるように、鍵を取っておく
            SessionStore::Save(foundPacket.sessionID, foundPacket.sessionToken,
                gameHost, foundPacket.gamePort, mode);

            if (!network.ConnectToGameServer())
            {
                Debug::Log("[MatchmakingScene] could not connect to the GameServer");
                SessionStore::Clear();   // 戻る先は無い
                state = MatchmakingState::Failed;
                return;
            }

            Debug::Log("[MatchmakingScene] connecting to GameServer: " + gameHost
                + ":" + std::to_string(foundPacket.gamePort));
            state = MatchmakingState::Found;
            finished = true;
        }
        break;

    case MatchmakingState::Failed:
        failTimer += dt;
        // このゲームの ver が古いときは、自分ではタイトルへ戻らない。更新が要ることを
        // 読んでもらうため、キーを押すまで出しておく（ほかの理由は数秒で戻る）。試合中の案内も同じ（B2c）
        if (failReason == FailReason::ClientTooOld || failReason == FailReason::InMatch)
        {
            if (failGate.Update(dt, UiParts::ConfirmHeld()))
            {
                toTitle = true;
                finished = true;
            }
            break;
        }
        if (failTimer >= FAIL_SHOW)
        {
            // サーバーに届かなかったときは、タイトルへ戻る代わりに回線を調べる（N1）
            if (failReason == FailReason::Unreachable) toDiag = true;
            else toTitle = true;
            finished = true;
        }
        break;

    case MatchmakingState::Found:
        break;
    }
}

void MatchmakingScene::Draw(Graphics& g)
{
    using namespace UiParts;
    // 射撃場で待っている間は、射撃場が画面を描く（「探しています」は射撃場の上に出る）
    if (range)
    {
        range->Draw(g);
        return;
    }
    g.BeginHUD();

    switch (state)
    {
    case MatchmakingState::Idle:
    case MatchmakingState::Ticket:
    case MatchmakingState::Searching:
    {
        // 1秒ごとに点を1つ増やし、探している途中と固まった画面を見分けられるようにする。
        // 文字の幅がそろっていないフォントなので、空白で幅を合わせると左右に揺れる。
        // 点が3つのときの幅で左端を決めて固定する
        // 頭に、選んだモードを付ける（「1対1：対戦相手を探しています...」）
        const float scale = 1.3f;
        int dots = (int)elapsed % 4;
        const std::string text = WaitingText();
        std::string full = text + "...";
        float left = (SCREEN_W - g.HudMeasure(full, scale).x) * 0.5f;
        g.HudText(text + std::string(dots, '.'), left, 110.0f,
            Rgba(1.0f, 1.0f, 1.0f, 1.0f), scale);
        ControlsPanel(g, 230.0f);
        // 2対2・4人戦は、人数がそろうまで始まらないことを伝える（step4c）
        if (RuleOf(mode).players > 2)
            CenterText(g, UiText::PlayersNeeded(RuleOf(mode).players), 520.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 0.65f);
        CenterText(g, UiText::SEARCH_CANCEL, 560.0f, Rgba(0.6f, 0.65f, 0.75f, 1.0f), 0.75f);
        // 参加券をもらえずゲストで探しているときは、そう伝える（B2c）
        if (!ticketNotice.empty()) CenterText(g, ticketNotice, 192.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 0.55f);
        // 443番の中継を通しているときは、そう伝える（N2b）。この画面で切り替えたなら理由も
        if (RelayRoute::UseRelay(RelayRoute::Target::Lobby))
            CenterText(g, switchedToRelay ? UiText::RELAY_SWITCHING : UiText::RELAY_ACTIVE,
                612.0f, Rgba(0.55f, 0.8f, 1.0f, 1.0f), 0.6f);
        // 待っている間に射撃場へ入れることを伝える
        CenterText(g, UiText::SEARCH_RANGE, 652.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 0.6f);
        break;
    }
    case MatchmakingState::Found:
        CenterText(g, UiText::MATCH_FOUND, 300.0f, Rgba(1.0f, 0.85f, 0.4f, 1.0f), 1.6f);
        break;
    case MatchmakingState::Failed:
    {
        const auto warn = Rgba(1.0f, 0.5f, 0.3f, 1.0f);
        const auto white = Rgba(1.0f, 1.0f, 1.0f, 1.0f);
        const auto gray = Rgba(0.6f, 0.65f, 0.75f, 1.0f);
        const std::string ver = UiText::VerInfo(serverMinVer, serverMaxVer, PROTOCOL_VERSION);

        if (failReason == FailReason::ClientTooOld)
        {
            // 更新が要る。読み終わるまでタイトルへ戻らないので、戻り方も出す
            CenterText(g, UiText::VER_CLIENT_OLD, 220.0f, warn, 1.1f);
            CenterText(g, UiText::VER_UPDATE, 300.0f, white, 0.9f);
            CenterText(g, ver, 370.0f, gray, 0.8f);
            CenterText(g, UiText::RESULT_CONFIRM, 520.0f, gray, 0.75f);
            break;
        }
        if (failReason == FailReason::InMatch)
        {
            // 前の試合がまだ続いている（B2c）。参加券を断られたので並んでいない
            CenterText(g, UiText::TICKET_IN_MATCH, 260.0f, warn, 1.1f);
            CenterText(g, UiText::TICKET_IN_MATCH_NOTE, 340.0f, white, 0.7f);
            CenterText(g, UiText::TICKET_IN_MATCH_GUEST, 390.0f, white, 0.7f);
            CenterText(g, UiText::RESULT_CONFIRM, 520.0f, gray, 0.75f);
            break;
        }    
        if (failReason == FailReason::Duplicate)
        {
            // 同じアカウントがほかの場所で並んだ（B2c）。こちらは列から外された
            CenterText(g, UiText::DUPLICATE_QUEUE, 260.0f, warn, 1.1f);
            CenterText(g, UiText::DUPLICATE_QUEUE_NOTE, 340.0f, white, 0.8f);
            CenterText(g, UiText::RETURNING_TO_TITLE, 420.0f, gray, 0.8f);
            break;
        }
        if (failReason == FailReason::ServerTooOld)
        {
            CenterText(g, UiText::VER_SERVER_OLD, 220.0f, warn, 1.1f);
            CenterText(g, UiText::TRY_LATER, 300.0f, white, 0.9f);
            CenterText(g, ver, 370.0f, gray, 0.8f);
            CenterText(g, UiText::RETURNING_TO_TITLE, 450.0f, gray, 0.8f);
            break;
        }

        const char* msg =
            failReason == FailReason::NoOpponent ? UiText::NO_OPPONENT :
            failReason == FailReason::Maintenance ? UiText::MAINTENANCE :
            failReason == FailReason::ModeClosed ? UiText::MODE_CLOSED :
            failReason == FailReason::NoFreeServer ? UiText::NO_FREE_SERVER :
            UiText::SERVER_UNREACHABLE;
        CenterText(g, msg, 280.0f, warn, 1.3f);
        float y = 350.0f;
        // 待てば直るもの（メンテナンス・空きが無い）は、そう伝える
        if (failReason == FailReason::Maintenance || failReason == FailReason::NoFreeServer)
        {
            CenterText(g, UiText::TRY_LATER, y, white, 0.8f);
            y += 60.0f;
        }
        CenterText(g, failReason == FailReason::Unreachable ? UiText::DIAG_STARTING : UiText::RETURNING_TO_TITLE,
            y, gray, 0.8f);
        break;
    }
    }

    g.EndHUD();
}

bool MatchmakingScene::IsFinished() const
{
    return finished;
}

SceneType MatchmakingScene::GetNextScene() const
{
    // 取りやめた・失敗した探索は、試合ではなくタイトルへ戻る。サーバーに届かなかったときは接続診断へ
    if (toDiag) return SceneType::Diagnostics;
    return toTitle ? SceneType::Title : SceneType::Game;
}

MatchmakingScene::FailReason MatchmakingScene::FailFromReject() const
{
    switch (rejectReason)
    {
    case REJECT_VERSION:
        // サーバーが受け付ける ver より、このゲームが古ければこちらの更新が要る。
        // 新しい、または分からない（サーバーが古くて ver を送ってこない）ならサーバーが古い
        return (serverMaxVer != 0 && PROTOCOL_VERSION < serverMinVer)
            ? FailReason::ClientTooOld : FailReason::ServerTooOld;
    case REJECT_MODE:        return FailReason::ModeClosed;
    case REJECT_NO_SERVER:   return FailReason::NoFreeServer;
    case REJECT_MAINTENANCE: return FailReason::Maintenance;
    case REJECT_DUPLICATE:   return FailReason::Duplicate;
    default:                 return FailReason::Unreachable;
    }
}

void MatchmakingScene::StartMatching()
{
    lobbyHost = network.CreateMatchmakingHost();
    if (!lobbyHost)
    {
        Debug::Log("[MatchmakingScene] could not create the ENet host");
        state = MatchmakingState::Failed;
        return;
    }

    // 待たずにつなぎ始める。握手が済むまでは UpdateConnecting で待つ（画面を止めない。N2b）
    if (!matchClient.BeginConnect(lobbyHost, serverIp, MATCH_PORT))
    {
        Debug::Log("[MatchmakingScene] could not connect to the matchmaking server");
        network.DestroyMatchmakingHost();
        state = MatchmakingState::Failed;
        return;
    }

    state = MatchmakingState::Searching;
    elapsed = 0.0f;
    connectElapsed = 0.0f;
    joined = false;
    Debug::Log(std::string("[MatchmakingScene] connecting to the lobby")
        + (RelayRoute::UseRelay(RelayRoute::Target::Lobby) ? " through the relay" : ""));
}

void MatchmakingScene::UpdateConnecting(float dt)
{
    connectElapsed += dt;
    if (matchClient.IsConnected())
    {
        matchClient.JoinQueue(mode);   // タイトルで選んだモード
        joined = true;
        elapsed = 0.0f;   // 探している時間は、並んでから数える
        Debug::Log("[MatchmakingScene] matching started after "
            + std::to_string((int)(connectElapsed * 1000.0f)) + "ms");
        return;
    }

    const bool relay = RelayRoute::UseRelay(RelayRoute::Target::Lobby);
    if (!relay && connectElapsed >= RELAY_SWITCH_SEC)
    {
        // UDP で3秒つながらない。443番の中継でつなぎ直す（UDP を塞ぐ回線・プロキシの回線）
        RelayRoute::SwitchToRelay(RelayRoute::Target::Lobby);
        switchedToRelay = true;
        connectElapsed = 0.0f;
        if (matchClient.BeginConnect(lobbyHost, serverIp, MATCH_PORT)) return;
    }
    else if (connectElapsed < (relay ? RELAY_CONNECT_TIMEOUT : RELAY_SWITCH_SEC))
    {
        return;   // まだ待つ
    }

    // 中継でもつながらない。回線を調べる画面へ（中継の行に理由が出る）
    Debug::Log("[MatchmakingScene] could not reach the lobby (relay: " + RelayRoute::LastError() + ")");
    matchClient.Disconnect();
    network.DestroyMatchmakingHost();
    failReason = FailReason::Unreachable;
    state = MatchmakingState::Failed;
}