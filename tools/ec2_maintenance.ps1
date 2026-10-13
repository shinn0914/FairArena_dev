<#
  Stop or resume taking new players on EC2. The matchmaker checks for
  maintenance.flag next to its executable once a second: while it is there,
  players in the queue and new ones get Rejected (reason 3, maintenance).
  Matches already running, and matches being placed, go on.

    .\tools\ec2_maintenance.ps1 -On     # stop taking new players
    .\tools\ec2_maintenance.ps1 -Off    # take them again
    .\tools\ec2_maintenance.ps1         # show the current state only
#>
param(
    [switch]$On,
    [switch]$Off,
    [string]$HostName = '35.75.139.198',
    [string]$User = 'ec2-user',
    [string]$Key = "$env:USERPROFILE\Desktop\HAL\us-shushoku-key.pem"
)
$ErrorActionPreference = 'Stop'
if ($On -and $Off) { throw 'Pick one of -On and -Off.' }
if (-not (Test-Path -LiteralPath $Key)) { throw "SSH key not found: $Key" }
$remote = "$User@$HostName"
$flag = '~/MatchMakingServer/maintenance.flag'

$cmd = @()
if ($On) { $cmd += "touch $flag" }
if ($Off) { $cmd += "rm -f $flag" }
if ($On -or $Off) {
    # Wait for the matchmaker's once-a-second check, then show what it said
    $cmd += 'sleep 2'
    $cmd += "sudo journalctl -u matchmakingserver --since '-5 sec' --no-pager -o cat | grep -v 'STAT\]' | tail -n 2"
}
$cmd += "if [ -e $flag ]; then echo 'maintenance: ON (new players are turned away)'; else echo 'maintenance: OFF'; fi"

# The matchmaker logs in Japanese (UTF-8)
$oldEncoding = [Console]::OutputEncoding
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
try {
    & ssh -i $Key $remote ($cmd -join '; ')
    if ($LASTEXITCODE -ne 0) { throw "ssh failed (exit $LASTEXITCODE)" }
}
finally { [Console]::OutputEncoding = $oldEncoding }
