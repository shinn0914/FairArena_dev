<#
  Deploy the servers to EC2: copy the sources, build them there with g++,
  restart the services and show their first log lines.

    .\tools\deploy_ec2.ps1                 # both servers
    .\tools\deploy_ec2.ps1 -Target Game    # GameServer only
    .\tools\deploy_ec2.ps1 -DryRun         # print the commands, touch nothing

  Layout on EC2 mirrors the repo, so the same #include "Sim/..." / "Net/..."
  paths work with -I../Shared:
    ~/Shared/Sim  ~/Shared/Net  ~/GameServer  ~/MatchMakingServer

  Every run also deletes the old per-server copies of the shared headers.
  g++ looks in the including file's own folder first, so a stale
  ~/GameServer/Packets.h would silently win over ~/Shared/Net/Packets.h.
#>
param(
    [ValidateSet('All', 'Game', 'Match')][string]$Target = 'All',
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

# Relative paths only: scp mishandles the Japanese folder name in absolute paths
Push-Location -LiteralPath $root
try {
    $game = $Target -in 'All', 'Game'
    $match = $Target -in 'All', 'Match'

    "== prepare folders"
    Run 'ssh' @('-i', $Key, $remote, 'mkdir -p ~/Shared/Sim ~/Shared/Net ~/GameServer ~/MatchMakingServer')

    "== copy sources"
    $sim = @(Get-ChildItem -LiteralPath 'Shared\Sim' -File -Filter *.h | ForEach-Object { "Shared/Sim/$($_.Name)" })
    $net = @(Get-ChildItem -LiteralPath 'Shared\Net' -File -Filter *.h | ForEach-Object { "Shared/Net/$($_.Name)" })
    Run 'scp' (@('-i', $Key) + $sim + @("${remote}:~/Shared/Sim/"))
    Run 'scp' (@('-i', $Key) + $net + @("${remote}:~/Shared/Net/"))
    if ($game) {
        $gs = @(Get-ChildItem -LiteralPath 'GameServer' -File | Where-Object { $_.Extension -in '.cpp', '.h' } | ForEach-Object { "GameServer/$($_.Name)" })
        Run 'scp' (@('-i', $Key) + $gs + @("${remote}:~/GameServer/"))
    }
    if ($match) {
        Run 'scp' @('-i', $Key, 'MatchMakingServer/MatchMakingServer.cpp', "${remote}:~/MatchMakingServer/")
    }

    "== build and restart on EC2"
    # One command per statement: under set -e a failure inside "a && b" does
    # not stop the script, so a failed build would restart the old binary.
    $cmd = @(
        'set -e'
        'cd ~/GameServer'
        'rm -f Fixed.h FixedMath.h MoveSim.h WeaponSim.h NetRand.h DeterminismTest.h Hitbox.h Packets.h'
        'cd ~/MatchMakingServer'
        'rm -f MatchPackets.h MatchPacketType.h'
    )
    if ($game) {
        $cmd += 'cd ~/GameServer'
        $cmd += 'g++ -std=c++17 -O2 -I../Shared GameServer.cpp GameSession.cpp ServerPlayer.cpp -o GameServer.new -lenet'
        $cmd += 'mv -f GameServer.new GameServer'
        $cmd += 'sudo systemctl restart gameserver'
    }
    if ($match) {
        $cmd += 'cd ~/MatchMakingServer'
        $cmd += 'g++ -std=c++17 -O2 -I../Shared MatchMakingServer.cpp -o MatchMakingServer.new -lenet -lpthread'
        $cmd += 'mv -f MatchMakingServer.new MatchMakingServer'
        $cmd += 'sudo systemctl restart matchmakingserver'
    }
    $cmd += 'sleep 2'
    if ($game) { $cmd += "sudo journalctl -u gameserver --no-pager -o cat --since '-1 min' | tail -n 4" }
    if ($match) { $cmd += "sudo journalctl -u matchmakingserver --no-pager -o cat --since '-1 min' | tail -n 2" }
    Run 'ssh' @('-i', $Key, $remote, ($cmd -join '; '))
    "== done. GameServer should print [DetTest] hash=618BD479."
}
finally { Pop-Location }
