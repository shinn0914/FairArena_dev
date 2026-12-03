<#
  EC2 に管理ページの 8443 番を入れる（管理と検知の段 M2d）。管理者の PC の認証局の証明書と CRL、
  deploy/https/ の nginx-admin.conf と setup_admin.sh を送り、EC2 で setup_admin.sh を動かす。
  何度動かしてもよい。機器の証明書を取り消したとき（admin_ca.ps1 -Revoke）と、CRL を作り直したとき
  （admin_ca.ps1 -Crl）も、これで新しい CRL を送る。

    .\tools\setup_admin_ec2.ps1

  先に済ませておくこと：
    ・tools\setup_https_ec2.ps1（443 番と Let's Encrypt の証明書）
    ・tools\admin_ca.ps1 -Init（認証局）
    ・セキュリティグループで TCP 8443 を、管理する場所の IP にだけ開ける（AWS のコンソールで手作業）
  送るのは認証局の「証明書」と CRL だけ。認証局の秘密鍵（ca.key）は管理者の PC から出さない。
#>
param(
    [string]$CaDir = "$env:USERPROFILE\FairArenaCA",
    [string]$HostName = '35.75.139.198',
    [string]$User = 'ec2-user',
    [string]$Key = "$env:USERPROFILE\Desktop\HAL\us-shushoku-key.pem"
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Key)) { throw "SSH key not found: $Key" }
foreach ($f in 'ca.crt', 'crl.pem') {
    if (-not (Test-Path -LiteralPath (Join-Path $CaDir $f))) { throw "$f not found in $CaDir (run tools\admin_ca.ps1 -Init first)" }
}
$remote = "$User@$HostName"
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

function Run([string]$exe, [string[]]$argv) {
    & $exe @argv
    if ($LASTEXITCODE -ne 0) { throw "$exe failed (exit $LASTEXITCODE)" }
}

# 台本の出力は日本語（UTF-8）
$oldEncoding = [Console]::OutputEncoding
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
try {
    Run 'ssh' @('-i', $Key, $remote, 'mkdir -p ~/deploy/https ~/admin-ca')
    # 認証局のフォルダーは英字だけの場所にあるので、そこへ移って相対パスで送る
    Push-Location -LiteralPath $CaDir
    try { Run 'scp' @('-i', $Key, 'ca.crt', 'crl.pem', "${remote}:~/admin-ca/") } finally { Pop-Location }
    # リポジトリの中は日本語のフォルダー名を含むので、相対パスだけを使う（scp は絶対パスの日本語を正しく扱えない）
    Push-Location -LiteralPath $root
    try { Run 'scp' @('-i', $Key, 'deploy/https/nginx-admin.conf', 'deploy/https/setup_admin.sh', "${remote}:~/deploy/https/") } finally { Pop-Location }
    # Windows の Git は CRLF で取り出し、エディターによっては頭に BOM を付ける。落としてから動かす
    Run 'ssh' @('-i', $Key, $remote, "sed -i '1s/^\xEF\xBB\xBF//; s/\r$//' ~/deploy/https/nginx-admin.conf ~/deploy/https/setup_admin.sh && bash ~/deploy/https/setup_admin.sh")
}
finally {
    [Console]::OutputEncoding = $oldEncoding
}