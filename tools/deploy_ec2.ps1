<#
  サーバーを EC2 へ入れる：ソースと deploy/（systemd の単位と、EC2 で動かす
  スクリプト）を送り、EC2 で remote_deploy.sh を動かす。先に全部を g++ でビルドし、
  ビルドが全部通ったときだけ、変わったものだけを入れ替える。ゲームサーバーを入れるときは
  自己試験（GameServerTests）もビルドして走らせ、通らなければ何も入れ替えない。

    .\tools\deploy_ec2.ps1                  # 全部
    .\tools\deploy_ec2.ps1 -Target Game     # ゲームサーバーだけ（Match / Lobby / Relay / Rank も指定できる）
    .\tools\deploy_ec2.ps1 -Force           # 下の説明を参照
    .\tools\deploy_ec2.ps1 -Restart         # 変わっていないものも入れ替える
    .\tools\deploy_ec2.ps1 -DryRun          # コマンドを出すだけで、何も触らない

  ゲームサーバーは試合を切らずに入れ替える（青緑デプロイ）。7800〜7801 と 7802〜7803 の
  2組のポートを交互に使う：新しい版を空いている組で起動し、マッチメイカーに登録されたら
  古い組に停止を伝える。古い組は新しい試合を受けず、最後の試合が終わったら終了する
  （最長15分）。起動する組が前のデプロイの試合をまだ終えていなければ、スクリプトは
  そこで止まる。-Force を付けると、その試合を切って進める。
  ロビーとマッチメイカーは1〜2秒で起動し直り、列に並んでいた人は自分で
  繋ぎ直して並び直す。通り道の係（STUN の受け口と 443番の中継）は、中身が変わったときだけ
  起動し直す。中継で遊んでいるプレイヤーは切れるが、A2 の再接続で戻る。

  EC2 では:
    lobbyserver                       UDP 7778   （クライアントが最初に来る所）
    matchmakingserver                 TCP 7790   （127.0.0.1 だけ）
    gameserver@7800, @7801 か @7802, @7803
    relayserver                       UDP 3478・3479（STUN。接続診断で使う）
                                      TCP 7810（127.0.0.1 だけ。443番の中継。外からは nginx の /relay） 
    rankserver                        TCP 8080・7791（127.0.0.1 だけ。管理ページと各サーバーの数字。外からは nginx の 8443）                                         
  どちらの組が今の組か、何がまだ止まりかけかは .\tools\ec2_status.ps1 で見られる。

  EC2 のフォルダーの並びはリポジトリと同じなので、#include "Sim/..." / "Net/..." / "Link/..."
  は -I../Shared で通る:
    ~/Shared/{Sim,Net,Link}  ~/GameServer(/Rules,/Fps,/Replay)  ~/GameServerTests  ~/MatchMakingServer  ~/LobbyServer
    ~/RelayServer  ~/US_shushoku/thirdparty/libjuice/{include,src}  ~/US_shushoku/thirdparty/httplib  ~/deploy(/postgres)
    ~/RankServer(/web.new/vendor)  ~/RankServerTests  ~/US_shushoku/thirdparty/{json/nlohmann,qrcodegen}
  ランクサーバーはビルドした後 /opt/fairarena/rank に入れ、OS の利用者 fairrank で動かす（DB は同じ EC2 の PostgreSQL）。
#>
param(
    [ValidateSet('All', 'Game', 'Match', 'Lobby', 'Relay', 'Rank')][string]$Target = 'All',
    [switch]$Force,
    [switch]$Restart,
    [string]$HostName = '35.75.139.198',
    [string]$User = 'ec2-user',
    [string]$Key = "$env:USERPROFILE\Desktop\HAL\us-shushoku-key.pem",
    [switch]$DryRun
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not (Test-Path -LiteralPath $Key)) { throw "SSH key not found: $Key" }
$remote = "$User@$HostName"

function Run([string]$exe, [string[]]$argv) {
    if ($DryRun) { "  $exe $($argv -join ' ')"; return }
    & $exe @argv
    if ($LASTEXITCODE -ne 0) { throw "$exe failed (exit $LASTEXITCODE)" }
}

# サーバーのログは日本語（UTF-8）。これが無いと、コンソールは CP932 として表示してしまう。
$oldEncoding = [Console]::OutputEncoding
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

# 相対パスだけを使う：scp は絶対パスの中の日本語のフォルダー名を正しく扱えない
Push-Location -LiteralPath $root
try {
    $game = $Target -in 'All', 'Game'
    $match = $Target -in 'All', 'Match'
    $lobby = $Target -in 'All', 'Lobby'
    $relay = $Target -in 'All', 'Relay'
    $rank = $Target -in 'All', 'Rank'    

    "== prepare folders"
    Run 'ssh' @('-i', $Key, $remote, 'mkdir -p ~/Shared/Sim ~/Shared/Net ~/Shared/Link ~/GameServer/Rules ~/GameServer/Fps ~/GameServer/Replay ~/GameServerTests ~/MatchMakingServer ~/LobbyServer ~/RelayServer ~/US_shushoku/thirdparty/libjuice/include/juice ~/US_shushoku/thirdparty/libjuice/src ~/US_shushoku/thirdparty/httplib ~/deploy/postgres ~/RankServer/web.new/vendor ~/RankServerTests ~/US_shushoku/thirdparty/json/nlohmann ~/US_shushoku/thirdparty/qrcodegen && rm -rf ~/RankServer/web.new/*.* ~/RankServer/web.new/vendor/*')

    "== copy sources"
    foreach ($dir in 'Sim', 'Net', 'Link') {
        $files = @(Get-ChildItem -LiteralPath "Shared\$dir" -File -Filter *.h | ForEach-Object { "Shared/$dir/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $files + @("${remote}:~/Shared/$dir/"))
    }
    if ($game) {
        $gs = @(Get-ChildItem -LiteralPath 'GameServer' -File | Where-Object { $_.Extension -in '.cpp', '.h' } | ForEach-Object { "GameServer/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $gs + @("${remote}:~/GameServer/"))
        # 試合のルールは専用のフォルダーにある（S2c）
        $rules = @(Get-ChildItem -LiteralPath 'GameServer\Rules' -File | Where-Object { $_.Extension -in '.cpp', '.h' } | ForEach-Object { "GameServer/Rules/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $rules + @("${remote}:~/GameServer/Rules/"))
        # 弾の当たり判定（step2b）と、デプロイの前に走らせる自己試験
        $fps = @(Get-ChildItem -LiteralPath 'GameServer\Fps' -File | Where-Object { $_.Extension -in '.cpp', '.h' } | ForEach-Object { "GameServer/Fps/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $fps + @("${remote}:~/GameServer/Fps/"))
        # 試合のリプレイを書く係（R1）
        $replay = @(Get-ChildItem -LiteralPath 'GameServer\Replay' -File | Where-Object { $_.Extension -in '.cpp', '.h' } | ForEach-Object { "GameServer/Replay/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $replay + @("${remote}:~/GameServer/Replay/"))        
        $tests = @(Get-ChildItem -LiteralPath 'GameServerTests' -File | Where-Object { $_.Extension -in '.cpp', '.h' } | ForEach-Object { "GameServerTests/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $tests + @("${remote}:~/GameServerTests/"))
    }
    if ($match) { Run 'scp' @('-i', $Key, 'MatchMakingServer/MatchMakingServer.cpp', "${remote}:~/MatchMakingServer/") }
    if ($lobby) { Run 'scp' @('-i', $Key, 'LobbyServer/LobbyServer.cpp', "${remote}:~/LobbyServer/") }
    if ($relay) {
        Run 'scp' @('-i', $Key, 'RelayServer/RelayServer.cpp', "${remote}:~/RelayServer/")
        # STUN の受け口の部品（libjuice）。EC2 で同じソースを gcc でビルドする
        $juice = 'US_shushoku/thirdparty/libjuice'
        Run 'scp' @('-i', $Key, "$juice/include/juice/juice.h", "${remote}:~/$juice/include/juice/")
        $juiceSrc = @(Get-ChildItem -LiteralPath "$juice\src" -File | Where-Object { $_.Extension -in '.c', '.h' } | ForEach-Object { "$juice/src/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $juiceSrc + @("${remote}:~/$juice/src/"))
        # 443番の中継の WebSocket の部品（cpp-httplib、ヘッダー1つ）
        Run 'scp' @('-i', $Key, 'US_shushoku/thirdparty/httplib/httplib.h', "${remote}:~/US_shushoku/thirdparty/httplib/")        
    }
        if ($rank) {
        # ランクサーバーと自己試験（自己試験は GameServerTests の TestCheck.h も使う）
        $rs = @(Get-ChildItem -LiteralPath 'RankServer' -File | Where-Object { $_.Extension -in '.cpp', '.h' } | ForEach-Object { "RankServer/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $rs + @("${remote}:~/RankServer/"))
        $rt = @(Get-ChildItem -LiteralPath 'RankServerTests' -File | Where-Object { $_.Extension -in '.cpp', '.h' } | ForEach-Object { "RankServerTests/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $rt + @("${remote}:~/RankServerTests/"))
        Run 'ssh' @('-i', $Key, $remote, 'mkdir -p ~/GameServerTests')
        Run 'scp' @('-i', $Key, 'GameServerTests/TestCheck.h', "${remote}:~/GameServerTests/")
        # 管理ページのファイル（EC2 で web.new から web へ入れ替える）
        $web = @(Get-ChildItem -LiteralPath 'RankServer\web' -File | ForEach-Object { "RankServer/web/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $web + @("${remote}:~/RankServer/web.new/"))
        Run 'scp' @('-i', $Key, 'RankServer/web/vendor/chart.umd.min.js', "${remote}:~/RankServer/web.new/vendor/")
        # 部品（JSON・QR・cpp-httplib）
        $tp = 'US_shushoku/thirdparty'
        Run 'scp' @('-i', $Key, "$tp/json/nlohmann/json.hpp", "${remote}:~/$tp/json/nlohmann/")
        Run 'scp' @('-i', $Key, "$tp/qrcodegen/qrcodegen.cpp", "$tp/qrcodegen/qrcodegen.hpp", "${remote}:~/$tp/qrcodegen/")
        Run 'scp' @('-i', $Key, "$tp/httplib/httplib.h", "${remote}:~/$tp/httplib/")
    }
    $dep = @(Get-ChildItem -LiteralPath 'deploy' -File | Where-Object { $_.Extension -in '.service', '.sh', '.conf' } | ForEach-Object { "deploy/$($_.Name)" })
    Run 'scp' (@('-i', $Key) + $dep + @("${remote}:~/deploy/"))
    # PostgreSQL の設定と、切り替え・移す道具（B2-0。remote_deploy.sh も rank-admin と view_grants.sql を使う）
    $pg = @(Get-ChildItem -LiteralPath 'deploy\postgres' -File | ForEach-Object { "deploy/postgres/$($_.Name)" })
    Run 'scp' (@('-i', $Key) + $pg + @("${remote}:~/deploy/postgres/"))

    "== build and swap on EC2"
    # Windows の Git はスクリプトを CRLF で取り出すので、そのままでは bash で動かない
    $remoteArgs = $Target
    if ($Force) { $remoteArgs += ' --force' }
    if ($Restart) { $remoteArgs += ' --restart' }
    Run 'ssh' @('-i', $Key, $remote, ('sed -i ''1s/^\xEF\xBB\xBF//; s/\r$//'' ~/deploy/*.sh ~/deploy/postgres/* && bash ~/deploy/remote_deploy.sh ' + $remoteArgs))

    # Amazon Linux の新しい版（脆弱性の修正を含む）が出ているかを出すだけ。上げるのは手で行う
    # （sudo dnf upgrade --releasever=latest。何も出なければ今の版が最新）
    "== Amazon Linux release check"
    Run 'ssh' @('-i', $Key, $remote, 'dnf check-release-update 2>&1 | head -12')
    "== done. New game servers should print [DetTest] hash=618BD479 and register with the matchmaker."
    if ($rank) { "== The rank server should print 起動完了 (admin page: https://$($HostName):8443/admin/ after tools\setup_admin_ec2.ps1)." }    
}
finally {
    Pop-Location
    [Console]::OutputEncoding = $oldEncoding
}
