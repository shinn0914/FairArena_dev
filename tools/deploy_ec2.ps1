<#
  Deploy the servers to EC2: copy the sources and deploy/ (systemd units and
  the scripts that run there), then run remote_deploy.sh on EC2. It builds
  everything with g++ first and swaps in only what changed, and only when
  every build has passed.

    .\tools\deploy_ec2.ps1                  # everything
    .\tools\deploy_ec2.ps1 -Target Game     # game servers only (also Match / Lobby)
    .\tools\deploy_ec2.ps1 -Force           # see below
    .\tools\deploy_ec2.ps1 -Restart         # swap even what did not change
    .\tools\deploy_ec2.ps1 -DryRun          # print the commands, touch nothing

  Game servers swap without cutting matches (blue/green). They use two sets
  of ports, 7800-7801 and 7802-7803, in turn: the new build starts on the
  idle set, and once it has registered with the matchmaker the old set is
  told to stop. It takes no new matches and exits when its last match ends
  (up to 15 minutes). If the set to start is still finishing matches from
  the previous deploy, the script stops; -Force cuts those matches instead.
  The lobby and the matchmaker restart in a second or two, and players in
  the queue reconnect and queue again on their own.

  On EC2:
    lobbyserver                       UDP 7778   (clients come here first)
    matchmakingserver                 TCP 7790   (127.0.0.1 only)
    gameserver@7800, @7801 or @7802, @7803
  .\tools\ec2_status.ps1 shows which set is live and what is still stopping.

  Layout on EC2 mirrors the repo, so #include "Sim/..." / "Net/..." / "Link/..."
  work with -I../Shared:
    ~/Shared/{Sim,Net,Link}  ~/GameServer(/Rules)  ~/MatchMakingServer  ~/LobbyServer  ~/deploy
#>
param(
    [ValidateSet('All', 'Game', 'Match', 'Lobby')][string]$Target = 'All',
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

# The servers log in Japanese (UTF-8). Without this the console shows it as CP932.
$oldEncoding = [Console]::OutputEncoding
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

# Relative paths only: scp mishandles the Japanese folder name in absolute paths
Push-Location -LiteralPath $root
try {
    $game = $Target -in 'All', 'Game'
    $match = $Target -in 'All', 'Match'
    $lobby = $Target -in 'All', 'Lobby'

    "== prepare folders"
    Run 'ssh' @('-i', $Key, $remote, 'mkdir -p ~/Shared/Sim ~/Shared/Net ~/Shared/Link ~/GameServer/Rules ~/MatchMakingServer ~/LobbyServer ~/deploy')

    "== copy sources"
    foreach ($dir in 'Sim', 'Net', 'Link') {
        $files = @(Get-ChildItem -LiteralPath "Shared\$dir" -File -Filter *.h | ForEach-Object { "Shared/$dir/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $files + @("${remote}:~/Shared/$dir/"))
    }
    if ($game) {
        $gs = @(Get-ChildItem -LiteralPath 'GameServer' -File | Where-Object { $_.Extension -in '.cpp', '.h' } | ForEach-Object { "GameServer/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $gs + @("${remote}:~/GameServer/"))
        # The match rules live in their own folder (S2c)
        $rules = @(Get-ChildItem -LiteralPath 'GameServer\Rules' -File | Where-Object { $_.Extension -in '.cpp', '.h' } | ForEach-Object { "GameServer/Rules/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $rules + @("${remote}:~/GameServer/Rules/"))
    }
    if ($match) { Run 'scp' @('-i', $Key, 'MatchMakingServer/MatchMakingServer.cpp', "${remote}:~/MatchMakingServer/") }
    if ($lobby) { Run 'scp' @('-i', $Key, 'LobbyServer/LobbyServer.cpp', "${remote}:~/LobbyServer/") }
    $dep = @(Get-ChildItem -LiteralPath 'deploy' -File | Where-Object { $_.Extension -in '.service', '.sh' } | ForEach-Object { "deploy/$($_.Name)" })
    Run 'scp' (@('-i', $Key) + $dep + @("${remote}:~/deploy/"))

    "== build and swap on EC2"
    # Git on Windows checks the scripts out with CRLF, which bash cannot run
    $remoteArgs = $Target
    if ($Force) { $remoteArgs += ' --force' }
    if ($Restart) { $remoteArgs += ' --restart' }
    Run 'ssh' @('-i', $Key, $remote, ('sed -i ''s/\r$//'' ~/deploy/*.sh && bash ~/deploy/remote_deploy.sh ' + $remoteArgs))
    "== done. New game servers should print [DetTest] hash=618BD479 and register with the matchmaker."
}
finally {
    Pop-Location
    [Console]::OutputEncoding = $oldEncoding
}
