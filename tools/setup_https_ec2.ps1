<#
  EC2 に HTTPS（nginx と Let's Encrypt の IP 証明書）を入れる（N2a）。deploy/https/ を送り、
  EC2 で setup_https.sh を動かす。何度動かしてもよい（nginx の設定や Certbot の版を変えたら、もう一度動かす）。
  先にセキュリティグループで TCP 80・443 を開けておくこと（80 は Let's Encrypt の確認が来るので、どこからでも）。

    .\tools\setup_https_ec2.ps1 -Email you@example.com    # 初めて（Let's Encrypt のアカウントを作る）
    .\tools\setup_https_ec2.ps1                           # 連絡先なしで作る／2回目から

  初めて動かすと、Let's Encrypt の利用規約（Subscriber Agreement）に同意したことになる。
  証明書は 160 時間しかもたないので、EC2 の certbot-renew.timer が1日2回取り直しを確かめる。
  残りの時間は .\tools\ec2_status.ps1 で見られる。
#>
param(
    [string]$Email = '',
    [string]$HostName = '35.75.139.198',
    [string]$User = 'ec2-user',
    [string]$Key = "$env:USERPROFILE\Desktop\HAL\us-shushoku-key.pem"
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Key)) { throw "SSH key not found: $Key" }
# EC2 のコマンドの行にそのまま入るので、メールアドレスに使う文字だけを通す
if ($Email -and $Email -notmatch '^[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+$') { throw "Not an email address: $Email" }
$remote = "$User@$HostName"
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

function Run([string]$exe, [string[]]$argv) {
    & $exe @argv
    if ($LASTEXITCODE -ne 0) { throw "$exe failed (exit $LASTEXITCODE)" }
}

# 台本の出力は日本語（UTF-8）
$oldEncoding = [Console]::OutputEncoding
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
# 相対パスだけを使う：scp は絶対パスの中の日本語のフォルダー名を正しく扱えない
Push-Location -LiteralPath $root
try {
    Run 'ssh' @('-i', $Key, $remote, 'mkdir -p ~/deploy/https')
    $files = @(Get-ChildItem -LiteralPath 'deploy/https' -File | ForEach-Object { "deploy/https/$($_.Name)" })
    Run 'scp' (@('-i', $Key) + $files + @("${remote}:~/deploy/https/"))
    # 状態の表示（証明書の残りの時間）も新しくしておく
    Run 'scp' @('-i', $Key, 'deploy/remote_status.sh', "${remote}:~/deploy/")

    # Windows の Git はファイルを CRLF で取り出し、エディターによっては頭に BOM を付ける。
    # nginx も bash もどちらも読めないので、落としてから動かす
    Run 'ssh' @('-i', $Key, $remote, "sed -i '1s/^\xEF\xBB\xBF//; s/\r$//' ~/deploy/https/* ~/deploy/remote_status.sh && bash ~/deploy/https/setup_https.sh '$Email'")
}
finally {
    Pop-Location
    [Console]::OutputEncoding = $oldEncoding
}