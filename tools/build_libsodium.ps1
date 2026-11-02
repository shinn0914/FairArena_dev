<#
  libsodium を上流のソースから静的ライブラリにビルドし、US_shushoku\thirdparty\libsodium に置く。
  試合の通信の暗号化（ネットワーク設計書の S）で使う。
    libsodium : 1.0.22-stable（1.0.22 のリリースの後に入った修正まで含む版）。
                stable の枝のコミット e859907（2026-10-28）で固定する
  公式の Windows 用の静的ライブラリは静的な実行時ライブラリ（/MT）で作られていて、
  このプロジェクトの /MD と合わないので、実行時ライブラリだけ替えて自分でビルドする。

    .\tools\build_libsodium.ps1

  取ってくるファイルは -Work の dl に置き、SHA-256 が合わなければ止まる。
  公式の -stable の圧縮ファイルは、中身が同じでも毎日作り直されて SHA-256 が変わるので、
  GitHub のコミットのアーカイブ（中身が変わらない）を使う。このコミットのビルドに使うファイル
  （src/libsodium と builds/msvc）は、公式の署名（minisign）を確かめた -stable の圧縮ファイル
  （2026-10-31 に取ったもの）と1つ残らず同じことを確かめてある。
  上げるときは、新しいコミットについて同じ確かめ方をしてから、下の3つを直す。
  ビルドも -Work の中で行い、リポジトリにはヘッダー・ライブラリ・ライセンスだけを書く。
  要るもの：Visual Studio 2022（C++）。
#>
param(
    [string]$Work = (Join-Path $env:LOCALAPPDATA 'fa_thirdparty'))
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'   # 進み具合の表示を出すと取ってくるのが遅くなる

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$out = Join-Path $repo 'US_shushoku\thirdparty\libsodium'

# stable の枝のコミット。2026-11-02 に2回取って、同じ SHA-256 になることを確かめた
$commit = 'e85990784cacc03a5909f73114e4ae378a342772'
$file = @{ Name = "libsodium-$commit.tar.gz"
           Sha256 = '54779b792b48232c5b759f1acb78c0c7b7871255667187b84c4f54594e9d5a40'
           Url = "https://github.com/jedisct1/libsodium/archive/$commit.tar.gz" }

# 外のコマンドを動かし、失敗したら止める
function Invoke-Tool([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "failed ($LASTEXITCODE): $Exe $($Arguments -join ' ')" }
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$msbuild = & $vswhere -latest -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) { throw 'MSBuild.exe not found' }

# ===== 取ってくる・確かめる =====
$dl = Join-Path $Work 'dl'
New-Item -ItemType Directory -Force -Path $dl | Out-Null
$archive = Join-Path $dl $file.Name
if (-not (Test-Path -LiteralPath $archive)) {
    Write-Host "download $($file.Url)"
    Invoke-WebRequest -Uri $file.Url -OutFile $archive
}
$hash = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLower()
if ($hash -ne $file.Sha256) {
    Remove-Item -LiteralPath $archive
    throw "SHA-256 mismatch: $($file.Name) ($hash)"
}

# ===== 展開する（前のビルドは消してからやり直す） =====
$src = Join-Path $Work 'src-libsodium'
if (Test-Path -LiteralPath $src) { Remove-Item -LiteralPath $src -Recurse -Force }
New-Item -ItemType Directory -Force -Path $src | Out-Null
Invoke-Tool "$env:SystemRoot\System32\tar.exe" @('-xf', $archive, '-C', $src)
$sodiumSrc = Join-Path $src "libsodium-$commit"
$project = Join-Path $sodiumSrc 'builds\msvc\vs2022\libsodium\libsodium.vcxproj'

# ===== ビルド =====
# 上流の静的ライブラリの構成（ReleaseLIB・DebugLIB）を使い、実行時ライブラリを /MD・/MDd に替える。
# Debug のデバッグ情報は .lib に埋め込む（/Z7）。.pdb を別に持たずに済む
$configs = @(
    @{ Name = 'ReleaseLIB'; Runtime = 'MultiThreadedDLL'; DebugInfo = 'None'; Dir = 'Release'; Lib = 'libsodium.lib' },
    @{ Name = 'DebugLIB'; Runtime = 'MultiThreadedDebugDLL'; DebugInfo = 'OldStyle'; Dir = 'Debug'; Lib = 'libsodiumd.lib' })
foreach ($c in $configs) {
    $props = Join-Path $Work "libsodium_$($c.Dir).props"
    Set-Content -LiteralPath $props -Encoding utf8 -Value @"
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemDefinitionGroup>
    <ClCompile>
      <RuntimeLibrary>$($c.Runtime)</RuntimeLibrary>
      <DebugInformationFormat>$($c.DebugInfo)</DebugInformationFormat>
    </ClCompile>
  </ItemDefinitionGroup>
</Project>
"@
    Invoke-Tool $msbuild @($project, "/p:Configuration=$($c.Name)", '/p:Platform=x64',
        "/p:ForceImportBeforeCppTargets=$props", '/m', '/v:minimal', '/nologo')
}

# ===== リポジトリへ置く =====
# ヘッダーは sodium.h と sodium\ の直下だけ（private は libsodium の中だけで使う）
$inc = Join-Path $out 'include'
$lib = Join-Path $out 'lib'
foreach ($d in $inc, $lib) { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force } }
New-Item -ItemType Directory -Force -Path (Join-Path $inc 'sodium'), $lib | Out-Null
$srcInc = Join-Path $sodiumSrc 'src\libsodium\include'
Copy-Item -LiteralPath (Join-Path $srcInc 'sodium.h') -Destination $inc
Copy-Item -Path (Join-Path $srcInc 'sodium\*.h') -Destination (Join-Path $inc 'sodium')
foreach ($c in $configs) {
    $built = Join-Path $sodiumSrc "bin\x64\$($c.Dir)\v143\static\libsodium.lib"
    Copy-Item -LiteralPath $built -Destination (Join-Path $lib $c.Lib)
}
Copy-Item -LiteralPath (Join-Path $sodiumSrc 'LICENSE') -Destination (Join-Path $out 'LICENSE.txt') -Force

Write-Host 'done:'
Get-ChildItem -LiteralPath $lib | ForEach-Object { Write-Host "  $($_.FullName)  $($_.Length) bytes" }
