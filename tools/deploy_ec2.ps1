<#
  Deploy the servers to EC2: copy the sources and deploy/ (systemd units and
  remote_deploy.sh), then run remote_deploy.sh there. It builds everything
  with g++ first and swaps in the new binaries only when every build has
  passed, installs the units, restarts the services and shows where they
  stand.

    .\tools\deploy_ec2.ps1                  # everything
    .\tools\deploy_ec2.ps1 -Target Game     # game servers only (also Match / Lobby)
    .\tools\deploy_ec2.ps1 -DryRun          # print the commands, touch nothing

  On EC2:
    lobbyserver                UDP 7778   (clients come here first)
    matchmakingserver          TCP 7790   (127.0.0.1 only)
    gameserver@7800, @7801     UDP 7800, 7801
  Open UDP 7800-7805 in the security group before the first run.

  Layout on EC2 mirrors the repo, so #include "Sim/..." / "Net/..." / "Link/..."
  work with -I../Shared:
    ~/Shared/{Sim,Net,Link}  ~/GameServer  ~/MatchMakingServer  ~/LobbyServer  ~/deploy

  The first run after S1c also moves the old file logs (September load tests)
  off the server: they are packed, downloaded to -LogBackup and only then
  deleted there.
#>
param(
    [ValidateSet('All', 'Game', 'Match', 'Lobby')][string]$Target = 'All',
    [int[]]$GamePorts = @(7800, 7801),
    [string]$HostName = '35.75.139.198',
    [string]$User = 'ec2-user',
    [string]$Key = "$env:USERPROFILE\Desktop\HAL\us-shushoku-key.pem",
    [string]$LogBackup = "$env:USERPROFILE\Desktop\HAL\ec2_logs_2026-09.tar.gz",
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
    Run 'ssh' @('-i', $Key, $remote, 'mkdir -p ~/Shared/Sim ~/Shared/Net ~/Shared/Link ~/GameServer ~/MatchMakingServer ~/LobbyServer ~/deploy')

    # Old file logs from before the services wrote to journald. Keep a copy
    # here, then delete them on the server. Nothing is deleted unless the
    # download arrived. Later runs find nothing.
    "== old logs"
    $logs = 'GameServer/*.log* MatchMakingServer/*.log*'
    if ($DryRun) { "  (would pack $logs into $LogBackup, then delete them on EC2)" }
    else {
        $found = & ssh -i $Key $remote ('ls -d ' + $logs + ' 2>/dev/null')
        if ($found) {
            $found | ForEach-Object { "  $_" }
            $dest = $LogBackup
            if (Test-Path -LiteralPath $dest) { $dest = $dest -replace '\.tar\.gz$', "_$(Get-Date -Format yyyyMMddHHmmss).tar.gz" }
            Run 'ssh' @('-i', $Key, $remote, ('shopt -s nullglob; tar czf old_logs.tar.gz ' + $logs))
            Run 'scp' @('-i', $Key, "${remote}:old_logs.tar.gz", $dest)
            if (-not (Test-Path -LiteralPath $dest) -or (Get-Item -LiteralPath $dest).Length -eq 0) { throw "download failed, nothing deleted: $dest" }
            "  saved to $dest ($([math]::Round((Get-Item -LiteralPath $dest).Length / 1MB, 1)) MB)"
            Run 'ssh' @('-i', $Key, $remote, ('shopt -s nullglob; rm -f old_logs.tar.gz ' + $logs))
        }
        else { "  none" }
    }

    "== copy sources"
    foreach ($dir in 'Sim', 'Net', 'Link') {
        $files = @(Get-ChildItem -LiteralPath "Shared\$dir" -File -Filter *.h | ForEach-Object { "Shared/$dir/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $files + @("${remote}:~/Shared/$dir/"))
    }
    if ($game) {
        $gs = @(Get-ChildItem -LiteralPath 'GameServer' -File | Where-Object { $_.Extension -in '.cpp', '.h' } | ForEach-Object { "GameServer/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $gs + @("${remote}:~/GameServer/"))
    }
    if ($match) { Run 'scp' @('-i', $Key, 'MatchMakingServer/MatchMakingServer.cpp', "${remote}:~/MatchMakingServer/") }
    if ($lobby) { Run 'scp' @('-i', $Key, 'LobbyServer/LobbyServer.cpp', "${remote}:~/LobbyServer/") }
    $dep = @(Get-ChildItem -LiteralPath 'deploy' -File | Where-Object { $_.Extension -in '.service', '.sh' } | ForEach-Object { "deploy/$($_.Name)" })
    Run 'scp' (@('-i', $Key) + $dep + @("${remote}:~/deploy/"))

    "== build, install and restart on EC2"
    # Git on Windows checks the script out with CRLF, which bash cannot run
    $ports = $GamePorts -join ' '
    Run 'ssh' @('-i', $Key, $remote, ('sed -i ''s/\r$//'' ~/deploy/remote_deploy.sh && bash ~/deploy/remote_deploy.sh ' + $Target + ' ' + $ports))
    "== done. Each game server should print [DetTest] hash=618BD479 and register with the matchmaker."
}
finally {
    Pop-Location
    [Console]::OutputEncoding = $oldEncoding
}
