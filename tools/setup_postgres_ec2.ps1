<#
  B2-0：EC2 に PostgreSQL 18 を入れてランクサーバー用に設定する（deploy/postgres/setup_postgres.sh）。
  -Cutover を付けると、ランクサーバーを SQLite から PostgreSQL に切り替える（deploy/postgres/cutover.sh、1回だけ）。
  どちらも deploy/postgres/ を送ってから、EC2 で sudo を使って動かす。

    .\tools\setup_postgres_ec2.ps1             # 1. PostgreSQL を入れる（何度動かしてもよい）
    .\tools\deploy_ec2.ps1 -Target Rank        # 2. 新しいランクサーバーのビルドと自己試験（まだ入れ替わらない）
    .\tools\setup_postgres_ec2.ps1 -Cutover    # 3. 切り替える（SQLite の中身を写して、件数を突き合わせる）

  先に済ませておくこと：Amazon Linux を PostgreSQL 18.7 の入った版に上げる（sudo dnf upgrade --releasever=latest）
#>
param(
    [switch]$Cutover,
    [string]$HostName = '35.75.139.198',
    [string]$User = 'ec2-user',
    [string]$Key = "$env:USERPROFILE\Desktop\HAL\us-shushoku-key.pem"
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Key)) { throw "SSH key not found: $Key" }
$remote = "$User@$HostName"
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

function Run([string]$exe, [string[]]$argv) {
    & $exe @argv
    if ($LASTEXITCODE -ne 0) { throw "$exe failed (exit $LASTEXITCODE)" }
}

# 台本の出力は日本語（UTF-8）
$oldEncoding = [Console]::OutputEncoding
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
# リポジトリの中は日本語のフォルダー名を含むので、相対パスだけを使う（scp は絶対パスの日本語を正しく扱えない）
Push-Location -LiteralPath $root
try {
    Run 'ssh' @('-i', $Key, $remote, 'mkdir -p ~/deploy/postgres')
    $files = @(Get-ChildItem -LiteralPath 'deploy\postgres' -File | ForEach-Object { "deploy/postgres/$($_.Name)" })
    Run 'scp' (@('-i', $Key) + $files + @("${remote}:~/deploy/postgres/"))
    $script = if ($Cutover) { 'cutover.sh' } else { 'setup_postgres.sh' }
    # Windows の Git は CRLF で取り出し、エディターによっては頭に BOM を付ける。落としてから動かす
    Run 'ssh' @('-i', $Key, $remote, "sed -i '1s/^\xEF\xBB\xBF//; s/\r$//' ~/deploy/postgres/* && bash ~/deploy/postgres/$script")
}
finally {
    Pop-Location
    [Console]::OutputEncoding = $oldEncoding
}
