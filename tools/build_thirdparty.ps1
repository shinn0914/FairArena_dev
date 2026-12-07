<#
  ENet・zlib・assimp を上流のソースからビルドし直し、US_shushoku\thirdparty に置く。
  どれも脆弱性の修正が入った版で使うため（ネットワーク設計書の「使う部品・版・費用」）。
    ENet   : master の 5a9c537（EC2 の ~/enet と同じコミット）
    zlib   : 1.4（assimp に同梱の 1.2.13 には、1.3.2・1.4 で直った問題が残っているので使わない）
    assimp : 6.0.6（6.0.5 に当てていた上流の修正 3347c45（CVE-2026-10200）は、6.0.6 に入った）。
             読み込みは glTF2 と OBJ だけ。上の zlib を使い、静的ライブラリにする

    .\tools\build_thirdparty.ps1

  取ってくるファイルは -Work の dl に置き、SHA-256 が合わなければ止まる。
  ビルドも -Work の中で行い、リポジトリにはヘッダー・ライブラリ・ライセンスだけを書く。
  要るもの：Visual Studio 2022（C++ と CMake）。
#>
param(
    [string]$Work = (Join-Path $env:LOCALAPPDATA 'fa_thirdparty'))
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'   # 進み具合の表示を出すと取ってくるのが遅くなる

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$third = Join-Path $repo 'US_shushoku\thirdparty'

# 取ってくるファイルと SHA-256（ENet は 2026-10-30、zlib と assimp は 2026-12-07 に2回取って同じ値になることを
# 確かめた。zlib は zlib.net に載っている値とも一致）
$enetCommit = '5a9c537fd464b3c6d3c55e1d3bd47588faf71b42'
$files = @(
    @{ Name = "enet-$enetCommit.zip"; Sha256 = 'f01da8ea686147d04bb8524d580dc26b44015b9b7f0ddde012a357e2e3a35fde'
       Url = "https://github.com/lsalzman/enet/archive/$enetCommit.zip" },
    @{ Name = 'zlib-1.4.tar.gz'; Sha256 = '02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584'
       Url = 'https://github.com/madler/zlib/releases/download/v1.4/zlib-1.4.tar.gz' },
    @{ Name = 'assimp-6.0.6.zip'; Sha256 = '951667a2d0f2068456a34ef017645d82e0f3d0eabc36440384fbe3054f665407'
       Url = 'https://github.com/assimp/assimp/archive/refs/tags/v6.0.6.zip' })

# 外のコマンドを動かし、失敗したら止める
function Invoke-Tool([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "failed ($LASTEXITCODE): $Exe $($Arguments -join ' ')" }
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -property installationPath
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (-not (Test-Path -LiteralPath $cmake)) { throw "cmake.exe not found: $cmake" }
$generator = @('-G', 'Visual Studio 17 2022', '-A', 'x64')

# ===== 取ってくる・確かめる =====
$dl = Join-Path $Work 'dl'
New-Item -ItemType Directory -Force -Path $dl | Out-Null
foreach ($f in $files) {
    $path = Join-Path $dl $f.Name
    if (-not (Test-Path -LiteralPath $path)) {
        Write-Host "download $($f.Url)"
        Invoke-WebRequest -Uri $f.Url -OutFile $path
    }
    $hash = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLower()
    if ($hash -ne $f.Sha256) {
        Remove-Item -LiteralPath $path
        throw "SHA-256 mismatch: $($f.Name) ($hash)"
    }
}

# ===== 展開する（前のビルドは消してからやり直す） =====
$src = Join-Path $Work 'src'
$build = Join-Path $Work 'build'
foreach ($d in $src, $build) { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force } }
New-Item -ItemType Directory -Force -Path $src | Out-Null
foreach ($f in $files) {
    Invoke-Tool "$env:SystemRoot\System32\tar.exe" @('-xf', (Join-Path $dl $f.Name), '-C', $src)
}
$enetSrc = Join-Path $src "enet-$enetCommit"
$zlibSrc = Join-Path $src 'zlib-1.4'
$assimpSrc = Join-Path $src 'assimp-6.0.6'

# ===== ENet =====
# Debug のデバッグ情報は .lib に埋め込む（/Z7）。.pdb を別に持たずに済む
$enetBuild = Join-Path $build 'enet'
Invoke-Tool $cmake (@('-S', $enetSrc, '-B', $enetBuild) + $generator + @('-DCMAKE_C_FLAGS_DEBUG=/Z7 /Ob0 /Od /RTC1'))
foreach ($cfg in 'Debug', 'Release') { Invoke-Tool $cmake @('--build', $enetBuild, '--config', $cfg) }

# ===== zlib =====
# 静的ライブラリだけを作り、構成ごとに別のフォルダーへ入れる（assimp はここから使う）。
# zlib の CMake は新しい決まりなので、/Z7 を書いても .pdb に出す指定（/Zi）が勝つ。
# CMAKE_MSVC_DEBUG_INFORMATION_FORMAT でも、Debug のデバッグ情報を .lib に埋め込むよう指定する
$zlibBuild = Join-Path $build 'zlib'
Invoke-Tool $cmake (@('-S', $zlibSrc, '-B', $zlibBuild) + $generator + @(
    '-DZLIB_BUILD_SHARED=OFF', '-DZLIB_BUILD_TESTING=OFF', '-DCMAKE_C_FLAGS_DEBUG=/Z7 /Ob0 /Od /RTC1',
    '-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=$<$<CONFIG:Debug>:Embedded>'))
$zlibDebug = Join-Path $build 'zlib-Debug'
$zlibRelease = Join-Path $build 'zlib-Release'
foreach ($cfg in 'Debug', 'Release') {
    Invoke-Tool $cmake @('--build', $zlibBuild, '--config', $cfg)
    Invoke-Tool $cmake @('--install', $zlibBuild, '--config', $cfg, '--prefix', (Join-Path $build "zlib-$cfg"))
}

# ===== assimp =====
$assimpBuild = Join-Path $build 'assimp'
Invoke-Tool $cmake (@('-S', $assimpSrc, '-B', $assimpBuild) + $generator + @(
    '-DBUILD_SHARED_LIBS=OFF',
    '-DASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT=OFF', '-DASSIMP_BUILD_GLTF_IMPORTER=ON', '-DASSIMP_BUILD_OBJ_IMPORTER=ON',
    '-DASSIMP_NO_EXPORT=ON', '-DASSIMP_INSTALL_PDB=OFF',
    # assimp は自前の FindZLIB（cmake-modules）で探すので、その名前で渡す
    '-DASSIMP_BUILD_ZLIB=OFF',
    "-DZLIB_INCLUDE_DIR=$zlibRelease\include",
    "-DZLIB_LIBRARY_REL=$zlibRelease\lib\libzs.lib",
    "-DZLIB_LIBRARY_DBG=$zlibDebug\lib\libzsd.lib",
    '-DASSIMP_BUILD_TESTS=OFF', '-DASSIMP_BUILD_ASSIMP_TOOLS=OFF', '-DASSIMP_BUILD_SAMPLES=OFF',
    '-DASSIMP_INSTALL=OFF', '-DASSIMP_WARNINGS_AS_ERRORS=OFF', '-DASSIMP_BUILD_USE_CCACHE=OFF',
    '-DASSIMP_IGNORE_GIT_HASH=ON'))
# assimp の Debug 版は、デバッグ情報を入れずに小さく最適化する（assimp の中は追わない）。
# デバッグ情報を入れると .lib が 100MB を超え、GitHub に置けない。ランタイムは Debug 用のまま（/MDd）
$props = Join-Path $Work 'assimp_debug.props'
Set-Content -LiteralPath $props -Encoding utf8 -Value @'
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemDefinitionGroup>
    <ClCompile>
      <DebugInformationFormat>None</DebugInformationFormat>
      <Optimization>MinSpace</Optimization>
      <BasicRuntimeChecks>Default</BasicRuntimeChecks>
    </ClCompile>
  </ItemDefinitionGroup>
</Project>
'@
Invoke-Tool $cmake @('--build', $assimpBuild, '--config', 'Debug', '--', "/p:ForceImportBeforeCppTargets=$props")
Invoke-Tool $cmake @('--build', $assimpBuild, '--config', 'Release')

# ===== リポジトリへ置く =====
$enetInc = Join-Path $third 'enet\include\enet'
$enetLib = Join-Path $third 'enet\lib'
Remove-Item -Path (Join-Path $enetInc '*') -Force
Copy-Item -Path (Join-Path $enetSrc 'include\enet\*.h') -Destination $enetInc
Copy-Item -LiteralPath (Join-Path $enetBuild 'Release\enet.lib') -Destination (Join-Path $enetLib 'enet.lib') -Force
Copy-Item -LiteralPath (Join-Path $enetBuild 'Debug\enet.lib') -Destination (Join-Path $enetLib 'enetd.lib') -Force

$assimpInc = Join-Path $third 'assimp\include'
$assimpLib = Join-Path $third 'assimp\lib'
Remove-Item -LiteralPath $assimpInc, $assimpLib -Recurse -Force
New-Item -ItemType Directory -Force -Path $assimpInc, $assimpLib | Out-Null
Copy-Item -LiteralPath (Join-Path $assimpSrc 'include\assimp') -Destination $assimpInc -Recurse
# ビルドで作られるヘッダー（config.h など）を上に重ねる
Copy-Item -Path (Join-Path $assimpBuild 'include\assimp\*') -Destination (Join-Path $assimpInc 'assimp') -Recurse -Force
Remove-Item -Path (Join-Path $assimpInc 'assimp\*.in') -Force
foreach ($cfg in 'Debug', 'Release') {
    Copy-Item -Path (Join-Path $assimpBuild "lib\$cfg\*.lib") -Destination $assimpLib
}
# assimp を使う側は zlib も一緒にリンクする（zlib 1.4 から MSVC の静的ライブラリの名前は libzs.lib）
Copy-Item -LiteralPath (Join-Path $zlibRelease 'lib\libzs.lib') -Destination (Join-Path $assimpLib 'zlib.lib')
Copy-Item -LiteralPath (Join-Path $zlibDebug 'lib\libzsd.lib') -Destination (Join-Path $assimpLib 'zlibd.lib')

# 6.0.6 には当てるパッチが無い。6.0.5 のときに置いたパッチ（3347c45）が残っていれば消す
$patches = Join-Path $third 'assimp\patches'
if (Test-Path -LiteralPath $patches) { Remove-Item -LiteralPath $patches -Recurse -Force }

# assimp と、assimp の静的ライブラリに一緒に入る部品のライセンスの全文（THIRD_PARTY_NOTICES.txt から指す）
$licenses = Join-Path $third 'assimp\licenses'
if (Test-Path -LiteralPath $licenses) { Remove-Item -LiteralPath $licenses -Recurse -Force }
New-Item -ItemType Directory -Force -Path $licenses | Out-Null
$contrib = Join-Path $assimpSrc 'contrib'
$licenseFiles = [ordered]@{
    'assimp.txt'        = Join-Path $assimpSrc 'LICENSE'
    'zlib.txt'          = Join-Path $zlibSrc 'LICENSE'
    'clipper.txt'       = Join-Path $contrib 'clipper\License.txt'
    'openddlparser.txt' = Join-Path $contrib 'openddlparser\LICENSE'
    'poly2tri.txt'      = Join-Path $contrib 'poly2tri\LICENSE'
    'pugixml.txt'       = Join-Path $contrib 'pugixml\LICENSE.md'
    'rapidjson.txt'     = Join-Path $contrib 'rapidjson\license.txt'
}
foreach ($name in $licenseFiles.Keys) {
    Copy-Item -LiteralPath $licenseFiles[$name] -Destination (Join-Path $licenses $name)
}
# ライセンスがソースのコメントにしか無い部品は、そのコメントを抜き出す
$headerLicenses = [ordered]@{
    'open3dgc.txt'  = @{ Path = Join-Path $contrib 'Open3DGC\o3dgcCommon.h'; Pattern = '^.*?\*/' }
    'minizip.txt'   = @{ Path = Join-Path $contrib 'unzip\unzip.h'; Pattern = '^.*?\*/' }
    'utf8cpp.txt'   = @{ Path = Join-Path $contrib 'utf8cpp\source\utf8.h'; Pattern = '^.*?\*/' }
    'stb_image.txt' = @{ Path = Join-Path $contrib 'stb\stb_image.h'; Pattern = 'This software is available under 2 licenses.*?\*/' }
}
foreach ($name in $headerLicenses.Keys) {
    $h = $headerLicenses[$name]
    $m = [regex]::Match([System.IO.File]::ReadAllText($h.Path), $h.Pattern, 'Singleline')
    if (-not $m.Success) { throw "license comment not found: $($h.Path)" }
    Set-Content -LiteralPath (Join-Path $licenses $name) -Value $m.Value -Encoding utf8
}

Write-Host 'done:'
Get-ChildItem -LiteralPath $enetLib, $assimpLib, $licenses | ForEach-Object { Write-Host "  $($_.FullName)" }
