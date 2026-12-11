#Requires -Version 7.2
<#
  鍵と設定の控え（R2c、RS-1c）。EC2 にしか無い鍵と設定と、この PC にしか無い管理ページの認証局を、
  合言葉で暗号化した1つのファイルにする。平文はディスクに書かない（メモリーの中で zip にして暗号化する）。
  EC2 が丸ごと無くなっても、この控えと、スナップショット・S3 の DB の控えがあれば、クライアントを配り直さずに戻せる。

    pwsh -File .\tools\backup_keys.ps1                                  # 控えを作る（合言葉を2回聞く）
    pwsh -File .\tools\backup_keys.ps1 -Verify <控え>                   # 合言葉で開けるか確かめ、中の名前を出す（何も書かない）
    pwsh -File .\tools\backup_keys.ps1 -Restore <控え> -To <フォルダー> # 開いて keys.zip を書く（戻すときだけ）
    pwsh -File .\tools\backup_keys.ps1 -DryRun                          # EC2 で集める物の名前と大きさだけを出す（鍵は送らない）
    pwsh -File .\tools\backup_keys.ps1 -SelfTest                        # 暗号化と取り出しの自己試験（EC2 にはつながない）

  入る物：
    ec2.tar.gz    /etc/fairarena/ticket_sign.der（参加券の署名の鍵）、/etc/fairarena/backup.env（控えのバケットの設定）、
                  /home/ec2-user/keys/server_sign.der（ロビーとゲームサーバーの署名の鍵。公開の半分はクライアントに入っている）、
                  /etc/letsencrypt（443 と 8443 の証明書。作り直せるが、出してもらえる回数に決まりがあるので一緒に）
    FairArenaCA/  この PC の %USERPROFILE%\FairArenaCA（管理ページの機器の証明書を出す認証局。秘密鍵はここにしか無い）
  戻し方：ec2.tar.gz を EC2 へ送って sudo tar xzf ec2.tar.gz -C /（持ち主と権限もそのまま戻る）。
          FairArenaCA は %USERPROFILE%\FairArenaCA へ。
  形：先頭 "FAKB" と版（1）、PBKDF2-SHA256 の回数（u32）・塩（16B）・nonce（12B）・タグ（16B）・AES-256-GCM の暗号文。
  控えは、この PC とは別の所（USB メモリーやクラウドのドライブ）にも置く。暗号化してあるので、見られても中身は読めない。
  合言葉を忘れたら誰にも開けない。合言葉はパスワードの管理の道具などに残しておく。
#>
param(
    [string]$Out = (Join-Path $env:USERPROFILE ("Desktop\HAL\fairarena_keys_{0}.fakb" -f (Get-Date -Format 'yyyyMMdd'))),
    [string]$Verify,
    [string]$Restore,
    [string]$To,
    [switch]$DryRun,
    [switch]$SelfTest,
    [string]$HostName = '35.75.139.198',
    [string]$User = 'ec2-user',
    [string]$Key = "$env:USERPROFILE\Desktop\HAL\us-shushoku-key.pem",
    [string]$CaDir = "$env:USERPROFILE\FairArenaCA"
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression

$Magic = [byte[]](0x46, 0x41, 0x4B, 0x42, 0x01)   # "FAKB" と版1。暗号の付け足しのデータ（AAD）にも使う
$Iterations = 600000
$RemoteFiles = 'etc/fairarena/ticket_sign.der etc/fairarena/backup.env home/ec2-user/keys/server_sign.der etc/letsencrypt'

function Read-Passphrase([string]$Prompt) {
    $s = Read-Host -AsSecureString $Prompt
    $p = [Runtime.InteropServices.Marshal]::SecureStringToGlobalAllocUnicode($s)
    try { $text = [Runtime.InteropServices.Marshal]::PtrToStringUni($p) }
    finally { [Runtime.InteropServices.Marshal]::ZeroFreeGlobalAllocUnicode($p) }
    return , [Text.Encoding]::UTF8.GetBytes($text)
}

function Get-Passphrase([bool]$Confirm) {
    $a = Read-Passphrase '合言葉（12文字以上）'
    if ($a.Length -lt 12) { throw '合言葉は12文字以上にしてください' }
    if ($Confirm) {
        $b = Read-Passphrase 'もう一度'
        if ([Convert]::ToBase64String($a) -ne [Convert]::ToBase64String($b)) { throw '2回の合言葉が合いません' }
        [Array]::Clear($b, 0, $b.Length)
    }
    return , $a
}

function Get-Slice([byte[]]$A, [int]$Offset, [int]$Length) {
    $r = [byte[]]::new($Length)
    [Array]::Copy($A, $Offset, $r, 0, $Length)
    return , $r
}

function Protect-Bytes([byte[]]$Plain, [byte[]]$Pass) {
    $salt = [Security.Cryptography.RandomNumberGenerator]::GetBytes(16)
    $nonce = [Security.Cryptography.RandomNumberGenerator]::GetBytes(12)
    $k = [Security.Cryptography.Rfc2898DeriveBytes]::Pbkdf2($Pass, $salt, $Iterations, [Security.Cryptography.HashAlgorithmName]::SHA256, 32)
    $cipher = [byte[]]::new($Plain.Length)
    $tag = [byte[]]::new(16)
    $aes = [Security.Cryptography.AesGcm]::new($k, 16)
    try { $aes.Encrypt($nonce, $Plain, $cipher, $tag, $Magic) }
    finally { $aes.Dispose(); [Array]::Clear($k, 0, $k.Length) }
    $ms = [IO.MemoryStream]::new()
    $ms.Write($Magic, 0, $Magic.Length)
    $ms.Write([BitConverter]::GetBytes([uint32]$Iterations), 0, 4)
    foreach ($b in @($salt, $nonce, $tag, $cipher)) { $ms.Write($b, 0, $b.Length) }
    return , $ms.ToArray()
}

function Unprotect-Bytes([byte[]]$Blob, [byte[]]$Pass) {
    $h = $Magic.Length
    if ($Blob.Length -lt $h + 4 + 16 + 12 + 16) { throw '控えの形ではありません' }
    for ($i = 0; $i -lt $h; ++$i) { if ($Blob[$i] -ne $Magic[$i]) { throw '控えの形ではありません（印か版が違う）' } }
    $iter = [BitConverter]::ToUInt32($Blob, $h)
    $salt = Get-Slice $Blob ($h + 4) 16
    $nonce = Get-Slice $Blob ($h + 20) 12
    $tag = Get-Slice $Blob ($h + 32) 16
    $cipher = Get-Slice $Blob ($h + 48) ($Blob.Length - $h - 48)
    $k = [Security.Cryptography.Rfc2898DeriveBytes]::Pbkdf2($Pass, $salt, [int]$iter, [Security.Cryptography.HashAlgorithmName]::SHA256, 32)
    $plain = [byte[]]::new($cipher.Length)
    $aes = [Security.Cryptography.AesGcm]::new($k, 16)
    try { $aes.Decrypt($nonce, $cipher, $tag, $plain, $Magic) }
    catch { throw '合言葉が違うか、控えが壊れています' }
    finally { $aes.Dispose(); [Array]::Clear($k, 0, $k.Length) }
    return , $plain
}

function New-KeysZip([byte[]]$Ec2Tar, [string]$Ca) {
    $ms = [IO.MemoryStream]::new()
    $zip = [IO.Compression.ZipArchive]::new($ms, [IO.Compression.ZipArchiveMode]::Create, $true)
    try {
        $add = {
            param($name, [byte[]]$bytes)
            $s = $zip.CreateEntry($name).Open()
            try { $s.Write($bytes, 0, $bytes.Length) } finally { $s.Dispose() }
        }
        & $add 'ec2.tar.gz' $Ec2Tar
        if (Test-Path -LiteralPath $Ca) {
            foreach ($f in Get-ChildItem -LiteralPath $Ca -Recurse -File) {
                $rel = 'FairArenaCA/' + [IO.Path]::GetRelativePath($Ca, $f.FullName).Replace('\', '/')
                & $add $rel ([IO.File]::ReadAllBytes($f.FullName))
            }
        }
        else { Write-Warning "認証局のフォルダーがありません: $Ca（EC2 の分だけ控えます）" }
    }
    finally { $zip.Dispose() }
    return , $ms.ToArray()
}

function Get-ZipNames([byte[]]$Zip) {
    $ms = [IO.MemoryStream]::new($Zip)
    $archive = [IO.Compression.ZipArchive]::new($ms, [IO.Compression.ZipArchiveMode]::Read)
    try { return @($archive.Entries | ForEach-Object { '{0}（{1} バイト）' -f $_.FullName, $_.Length }) }
    finally { $archive.Dispose() }
}

function Get-Ec2Tar {
    if (-not (Test-Path -LiteralPath $Key)) { throw "SSH の鍵がありません: $Key" }
    # base64 にして文字で受け取る（PowerShell の管は、そのままのバイトを崩すことがある）
    $b64 = & ssh -o ConnectTimeout=15 -o BatchMode=yes -i $Key "$User@$HostName" "sudo tar czf - -C / $RemoteFiles | base64 -w0"
    if ($LASTEXITCODE -ne 0 -or -not $b64) { throw "EC2 から集められませんでした（exit $LASTEXITCODE）" }
    return , [Convert]::FromBase64String(($b64 -join ''))
}

if ($SelfTest) {
    $ok = 0; $ng = 0
    $check = { param($cond, $what) if ($cond) { $script:ok++ } else { $script:ng++; Write-Host "[Test] NG: $what" } }
    $plain = [Security.Cryptography.RandomNumberGenerator]::GetBytes(50000)
    $pass = [Text.Encoding]::UTF8.GetBytes('self-test-passphrase-' + [guid]::NewGuid())
    $blob = Protect-Bytes $plain $pass
    & $check ([Convert]::ToBase64String((Unprotect-Bytes $blob $pass)) -eq [Convert]::ToBase64String($plain)) '暗号化して同じ物に戻せる'
    $bad = [byte[]]$blob.Clone(); $bad[$bad.Length - 1] = $bad[$bad.Length - 1] -bxor 1
    try { Unprotect-Bytes $bad $pass | Out-Null; & $check $false '壊れた控えは断る' } catch { & $check $true '' }
    try { Unprotect-Bytes $blob ([Text.Encoding]::UTF8.GetBytes('wrong-passphrase!!')) | Out-Null; & $check $false '違う合言葉は断る' } catch { & $check $true '' }
    $hdr = [byte[]]$blob.Clone(); $hdr[4] = 2
    try { Unprotect-Bytes $hdr $pass | Out-Null; & $check $false '版の違う控えは断る' } catch { & $check $true '' }
    $zip = New-KeysZip ([byte[]](1, 2, 3)) (Join-Path $env:TEMP ('no_ca_' + [guid]::NewGuid())) 3>$null
    & $check (@(Get-ZipNames $zip)[0] -like 'ec2.tar.gz*') 'zip に EC2 の分が入る'
    Write-Host "[Test] ok=$ok ng=$ng"
    exit ([int]($ng -gt 0))
}

if ($DryRun) {
    if (-not (Test-Path -LiteralPath $Key)) { throw "SSH の鍵がありません: $Key" }
    Write-Host '== EC2 で集める物（名前と大きさだけ。鍵は送らない）'
    & ssh -o ConnectTimeout=15 -o BatchMode=yes -i $Key "$User@$HostName" "sudo tar czf - -C / $RemoteFiles | tar tzvf - | awk '{print `$3, `$6}'"
    Write-Host "== この PC の認証局（$CaDir）"
    if (Test-Path -LiteralPath $CaDir) { Get-ChildItem -LiteralPath $CaDir -Recurse -File | ForEach-Object { '{0} {1}' -f $_.Length, [IO.Path]::GetRelativePath($CaDir, $_.FullName) } }
    else { Write-Host '  ありません' }
    exit 0
}

if ($Verify -or $Restore) {
    $path = if ($Verify) { $Verify } else { $Restore }
    $pass = Get-Passphrase $false
    $zip = Unprotect-Bytes ([IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $path).Path)) $pass
    [Array]::Clear($pass, 0, $pass.Length)
    Write-Host '開けました。中身：'
    Get-ZipNames $zip | ForEach-Object { "  $_" }
    if ($Restore) {
        if (-not $To) { throw '-To に書き出すフォルダーを指定してください' }
        New-Item -ItemType Directory -Force $To | Out-Null
        $dest = Join-Path $To 'keys.zip'
        [IO.File]::WriteAllBytes($dest, $zip)
        Write-Host "書きました: $dest（鍵がそのまま入っています。戻し終えたら消してください）"
    }
    [Array]::Clear($zip, 0, $zip.Length)
    exit 0
}

# 控えを作る。リポジトリの中には書かない（公開しているため）
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$outFull = [IO.Path]::GetFullPath($Out)
if ($outFull.StartsWith($repo, [StringComparison]::OrdinalIgnoreCase)) { throw "リポジトリの中には書きません: $outFull" }
Write-Host '== EC2 から鍵と設定を集める'
$tar = Get-Ec2Tar
Write-Host ('  {0} バイト' -f $tar.Length)
$zip = New-KeysZip $tar $CaDir
[Array]::Clear($tar, 0, $tar.Length)
Write-Host '== 合言葉で暗号化する'
$pass = Get-Passphrase $true
$blob = Protect-Bytes $zip $pass
# 書く前に、同じ合言葉で開けることを確かめる
$back = Unprotect-Bytes $blob $pass
[Array]::Clear($pass, 0, $pass.Length)
if ([Convert]::ToBase64String($back) -ne [Convert]::ToBase64String($zip)) { throw '暗号化して戻した物が合いません。何も書いていません' }
New-Item -ItemType Directory -Force (Split-Path $outFull) | Out-Null
[IO.File]::WriteAllBytes($outFull, $blob)
Write-Host "書きました: $outFull（$($blob.Length) バイト）"
Write-Host ('  SHA-256: {0}' -f (Get-FileHash -LiteralPath $outFull -Algorithm SHA256).Hash.ToLower())
Get-ZipNames $zip | ForEach-Object { "  $_" }
[Array]::Clear($zip, 0, $zip.Length); [Array]::Clear($back, 0, $back.Length)
Write-Host 'この控えを、この PC とは別の所（USB メモリーやクラウドのドライブ）にも置いてください。'