<#
  EC2 で新しいプレイヤーの受付を止める・再開する。マッチメイカーは1秒ごとに、
  実行ファイルの隣に maintenance.flag があるかを見る。ある間は、列に並んでいる人も
  新しく来た人も Rejected（理由 3、メンテナンス）になる。
  もう始まっている試合と、ゲームサーバーへ割り振り中の試合はそのまま続く。

    .\tools\ec2_maintenance.ps1 -On     # 新しいプレイヤーの受付を止める
    .\tools\ec2_maintenance.ps1 -Off    # 受付を再開する
    .\tools\ec2_maintenance.ps1         # 今の状態を見るだけ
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
    # マッチメイカーの1秒ごとの確認を待ってから、何と言ったかを見せる
    $cmd += 'sleep 2'
    $cmd += "sudo journalctl -u matchmakingserver --since '-5 sec' --no-pager -o cat | grep -v 'STAT\]' | tail -n 2"
}
$cmd += "if [ -e $flag ]; then echo 'maintenance: ON (new players are turned away)'; else echo 'maintenance: OFF'; fi"

# マッチメイカーのログは日本語（UTF-8）
$oldEncoding = [Console]::OutputEncoding
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
try {
    & ssh -i $Key $remote ($cmd -join '; ')
    if ($LASTEXITCODE -ne 0) { throw "ssh failed (exit $LASTEXITCODE)" }
}
finally { [Console]::OutputEncoding = $oldEncoding }
