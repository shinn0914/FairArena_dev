<#
  管理ページのクライアント証明書の認証局（管理者の PC で動かす。管理と検知の段 M2d）。
  OpenSSL は Git for Windows に入っている物を使う。鍵は ECDSA P-256（Windows・Edge・Chrome・WinHTTP で使える）。

    .\tools\admin_ca.ps1 -Init            # 認証局を作る（5年）。秘密鍵は合言葉（AES-256）で守る。CRL（1年）も作る
    .\tools\admin_ca.ps1 -Issue pc1       # 機器 pc1 の証明書（1年）を出し、この PC の Windows の証明書の置き場（個人）に入れる
    .\tools\admin_ca.ps1 -Revoke pc1      # 機器 pc1 の証明書を取り消し、CRL を作り直す（この PC の置き場からも消す）
    .\tools\admin_ca.ps1 -Crl             # CRL を作り直す（期限の1年が来る前に。切れると nginx がどの機器も断る）
    .\tools\admin_ca.ps1                  # 認証局・CRL・機器の証明書の期限を見る

  認証局のフォルダー（既定は %USERPROFILE%\FairArenaCA）はリポジトリの外に置き、コミットしない。
  秘密鍵（ca.key）はこの PC から出さない。EC2 へ送るのは ca.crt と crl.pem だけ（tools\setup_admin_ec2.ps1）。
  合言葉は OpenSSL がその場で聞く（コマンドの行や履歴に残さない）。試験で自動で動かすときだけ、
  環境変数 FA_CA_PASS（認証局の合言葉）と FA_PFX_PASS（PFX の合言葉）から読む。
#>
param(
    [switch]$Init,
    [string]$Issue,
    [string]$Revoke,
    [switch]$Crl,
    [switch]$NoImport,   # -Issue で、Windows の証明書の置き場に入れない（ほかの PC に PFX を持っていくとき）
    [string]$CaDir = "$env:USERPROFILE\FairArenaCA",
    [string]$OpenSsl = "$env:ProgramFiles\Git\mingw64\bin\openssl.exe"
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $OpenSsl)) { throw "OpenSSL not found: $OpenSsl (Git for Windows)" }

# 認証局の設定（ファイルの場所は、認証局のフォルダーからの相対）
$Config = @'
[ ca ]
default_ca = admin_ca

[ admin_ca ]
dir              = .
database         = $dir/index.txt
new_certs_dir    = $dir/newcerts
certificate      = $dir/ca.crt
private_key      = $dir/ca.key
serial           = $dir/serial
crlnumber        = $dir/crlnumber
default_md       = sha256
default_days     = 365
default_crl_days = 365
policy           = policy_any
unique_subject   = no
copy_extensions  = none

[ policy_any ]
commonName = supplied

[ req ]
distinguished_name = req_dn
prompt             = no

[ req_dn ]
CN = FAIR ARENA Admin CA

[ v3_ca ]
basicConstraints     = critical, CA:true, pathlen:0
keyUsage             = critical, keyCertSign, cRLSign
subjectKeyIdentifier = hash

[ client_cert ]
basicConstraints       = critical, CA:false
keyUsage               = critical, digitalSignature
extendedKeyUsage       = clientAuth
subjectKeyIdentifier   = hash
authorityKeyIdentifier = keyid
'@

function Ossl([string[]]$argv) {
    & $OpenSsl @argv
    if ($LASTEXITCODE -ne 0) { throw "openssl $($argv[0]) failed (exit $LASTEXITCODE)" }
}

# 認証局の合言葉：試験のときだけ環境変数から。ふだんは OpenSSL がその場で聞く。
# dir は 'in'（-passin）か、genpkey の '' （-pass）
function CaPass([string]$dir) {
    if ($env:FA_CA_PASS) { return @("-pass$dir", 'env:FA_CA_PASS') }
    return @()
}

function CheckName([string]$name) {
    if ($name -notmatch '^[A-Za-z0-9_.-]{1,32}$') { throw "Device name must be 1-32 chars of A-Z a-z 0-9 _ . - : $name" }
}

# 証明書の SHA-1 の指紋（nginx の $ssl_client_fingerprint・Windows の拇印と同じ値）を、16進の小文字で
function Fingerprint([string]$crt) {
    $line = & $OpenSsl x509 -in $crt -noout -fingerprint -sha1
    if ($LASTEXITCODE -ne 0) { throw "cannot read $crt" }
    return (($line -split '=', 2)[1] -replace ':', '').ToLower()
}

function WriteText([string]$path, [string]$text) {
    # 改行は LF だけ、BOM なし（OpenSSL が読むファイル）
    [IO.File]::WriteAllText($path, ($text -replace "`r`n", "`n"))
}

# 台本の出力は日本語（UTF-8）
$oldEncoding = [Console]::OutputEncoding
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
try {
    if ($Init) {
        if (Test-Path -LiteralPath (Join-Path $CaDir 'ca.key')) { throw "CA already exists in $CaDir" }
        foreach ($d in $CaDir, "$CaDir\newcerts", "$CaDir\certs", "$CaDir\work") { New-Item -ItemType Directory -Force $d | Out-Null }
        WriteText "$CaDir\openssl.cnf" $Config
        WriteText "$CaDir\index.txt" ''
        WriteText "$CaDir\serial" "1000`n"
        WriteText "$CaDir\crlnumber" "1000`n"
        Push-Location -LiteralPath $CaDir
        try {
            '== 認証局の秘密鍵（ECDSA P-256、AES-256 で守る）。合言葉を決めて2回入れてください'
            '   忘れると、証明書を出すことも取り消すこともできなくなります（作り直しになる）'
            Ossl (@('genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-aes-256-cbc', '-out', 'ca.key') + (CaPass ''))
            '== 認証局の証明書（5年）。合言葉を入れてください'
            Ossl (@('req', '-config', 'openssl.cnf', '-new', '-x509', '-key', 'ca.key', '-days', '1825', '-extensions', 'v3_ca', '-out', 'ca.crt') + (CaPass 'in'))
            '== CRL（1年）。合言葉を入れてください'
            Ossl (@('ca', '-config', 'openssl.cnf', '-gencrl', '-out', 'crl.pem') + (CaPass 'in'))
        }
        finally { Pop-Location }
        "できました：$CaDir\ca.crt と crl.pem。次は .\tools\admin_ca.ps1 -Issue <機器の名前>"
        return
    }

    if (-not (Test-Path -LiteralPath (Join-Path $CaDir 'ca.key'))) { throw "No CA in $CaDir (run -Init first)" }

    if ($Issue) {
        CheckName $Issue
        if (Test-Path -LiteralPath "$CaDir\certs\$Issue.crt") { throw "Certificate $Issue already exists (revoke it first, or use another name)" }
        Push-Location -LiteralPath $CaDir
        try {
            "== 機器 $Issue の鍵と証明書（1年）"
            Ossl @('genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', "work\$Issue.key")
            Ossl @('req', '-config', 'openssl.cnf', '-new', '-key', "work\$Issue.key", '-subj', "/CN=$Issue", '-out', "work\$Issue.csr")
            '   認証局の合言葉で署名します'
            Ossl (@('ca', '-config', 'openssl.cnf', '-batch', '-notext', '-extensions', 'client_cert', '-days', '365',
                    '-in', "work\$Issue.csr", '-out', "certs\$Issue.crt") + (CaPass 'in'))

            # Windows に取り込むための包み（PFX）。合言葉を決めてもらい、OpenSSL には環境変数で渡す
            if ($env:FA_PFX_PASS) { $pfxPass = ConvertTo-SecureString $env:FA_PFX_PASS -AsPlainText -Force; $setEnv = $false }
            else {
                $pfxPass = Read-Host -AsSecureString 'PFX（証明書と鍵の包み）の合言葉を決めて入れてください'
                $env:FA_PFX_PASS = [Runtime.InteropServices.Marshal]::PtrToStringBSTR([Runtime.InteropServices.Marshal]::SecureStringToBSTR($pfxPass))
                $setEnv = $true
            }
            try {
                Ossl @('pkcs12', '-export', '-inkey', "work\$Issue.key", '-in', "certs\$Issue.crt", '-name', "FAIR ARENA admin $Issue",
                       '-passout', 'env:FA_PFX_PASS', '-out', "certs\$Issue.pfx")
            }
            finally { if ($setEnv) { Remove-Item Env:FA_PFX_PASS } }
            Remove-Item -LiteralPath "work\$Issue.key", "work\$Issue.csr"   # 鍵は PFX の中（合言葉つき）にだけ残す

            $fp = Fingerprint "certs\$Issue.crt"
            if (-not $NoImport) {
                # 鍵は取り出せない形で入れる（Import-PfxCertificate の既定）
                $cert = Import-PfxCertificate -FilePath "certs\$Issue.pfx" -CertStoreLocation Cert:\CurrentUser\My -Password $pfxPass
                "この PC の証明書の置き場（個人）に入れました：$($cert.Subject)（期限 $($cert.NotAfter)）"
            }
            else {
                "PFX を作りました（置き場には入れていません）：$CaDir\certs\$Issue.pfx"
            }
            ''
            'EC2 で、この機器を登録してください（ssh でつないで）：'
            "  cd ~/RankServer && ./RankServer --db=data/rank.db --add-device=$Issue --fingerprint=$fp"
        }
        finally { Pop-Location }
        return
    }

    if ($Revoke) {
        CheckName $Revoke
        $crt = "$CaDir\certs\$Revoke.crt"
        if (-not (Test-Path -LiteralPath $crt)) { throw "Certificate $Revoke not found in $CaDir\certs" }
        $fp = Fingerprint $crt
        Push-Location -LiteralPath $CaDir
        try {
            "== 機器 $Revoke の証明書を取り消します。認証局の合言葉を入れてください"
            Ossl (@('ca', '-config', 'openssl.cnf', '-revoke', "certs\$Revoke.crt") + (CaPass 'in'))
            '== CRL を作り直します。もう一度、合言葉を入れてください'
            Ossl (@('ca', '-config', 'openssl.cnf', '-gencrl', '-out', 'crl.pem') + (CaPass 'in'))
            # 同じ名前でまた出せるように、取り消した物は名前を変えて残す
            $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
            Move-Item -LiteralPath "certs\$Revoke.crt" "certs\$Revoke.revoked-$stamp.crt"
            if (Test-Path -LiteralPath "certs\$Revoke.pfx") { Remove-Item -LiteralPath "certs\$Revoke.pfx" }
        }
        finally { Pop-Location }
        $mine = @(Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Thumbprint -eq $fp.ToUpper() })
        foreach ($c in $mine) { Remove-Item -LiteralPath $c.PSPath; 'この PC の証明書の置き場からも消しました' }
        ''
        '次に：'
        '  1. .\tools\setup_admin_ec2.ps1 で、新しい CRL を EC2 の nginx に送る'
        "  2. EC2 で cd ~/RankServer && ./RankServer --db=data/rank.db --revoke-device=$Revoke"
        return
    }

    if ($Crl) {
        Push-Location -LiteralPath $CaDir
        try {
            '== CRL を作り直します（1年）。認証局の合言葉を入れてください'
            Ossl (@('ca', '-config', 'openssl.cnf', '-gencrl', '-out', 'crl.pem') + (CaPass 'in'))
        }
        finally { Pop-Location }
        '次に .\tools\setup_admin_ec2.ps1 で EC2 に送ってください'
        return
    }

    # 引数なし：期限を見る
    Push-Location -LiteralPath $CaDir
    try {
        '== 認証局'
        & $OpenSsl x509 -in ca.crt -noout -subject -enddate
        '== CRL（切れると nginx がどの機器も断る。切れる前に -Crl）'
        & $OpenSsl crl -in crl.pem -noout -nextupdate
        '== 機器の証明書'
        foreach ($f in Get-ChildItem -LiteralPath certs -Filter *.crt) {
            $end = (& $OpenSsl x509 -in $f.FullName -noout -enddate) -replace '^notAfter=', ''
            "  $($f.BaseName)  期限 $end  指紋 $(Fingerprint $f.FullName)"
        }
    }
    finally { Pop-Location }
}
finally {
    [Console]::OutputEncoding = $oldEncoding
}