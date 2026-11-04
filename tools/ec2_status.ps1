<#
  EC2 のサーバーの様子を、何も変えずに見せる：各サービスと、起動時に立ち上がるか、
  どちらのゲームサーバーの組が今の組か、デプロイの後でまだ試合を終えている組は
  どれか（残りいくつか）、開いているポート、HTTPS の証明書の残りの時間、
  マッチメイカーの最新のまとめの行、メンテナンス中かどうか。

    .\tools\ec2_status.ps1
#>
param(
    [string]$HostName = '35.75.139.198',
    [string]$User = 'ec2-user',
    [string]$Key = "$env:USERPROFILE\Desktop\HAL\us-shushoku-key.pem"
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Key)) { throw "SSH key not found: $Key" }

# 状態の行は日本語（UTF-8）
$oldEncoding = [Console]::OutputEncoding
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
try {
    # remote_status.sh はデプロイで届く。CR は写しの上で落とし、ここでは何も書き換えない。
    & ssh -i $Key "$User@$HostName" 'tr -d ''\r'' < ~/deploy/remote_status.sh | bash -s'
    if ($LASTEXITCODE -ne 0) { throw "ssh failed (exit $LASTEXITCODE)" }
}
finally { [Console]::OutputEncoding = $oldEncoding }
