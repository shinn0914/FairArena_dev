<#
  クライアントの Release を静的な実行時ライブラリ（/MT）でビルドするため、クライアントが使う部品を
  /MT の Release でビルドし直し、US_shushoku\thirdparty\<部品>\lib\MT に置く。
  サーバーと、クライアントの Debug は、今までどおり lib の直下の /MD・/MDd のものを使う。
    ENet・zlib・assimp : build_thirdparty.ps1 と同じ版・同じパッチ・同じ設定
    libsodium          : build_libsodium.ps1 と同じコミット・同じ構成（ReleaseLIB）
    DirectXTK          : NuGet の directxtk_desktop_win10 2026.5.8.1 と同じ may2026（コミット 5a8f5d0）。
                         ヘッダーは NuGet のものをそのまま使う（may2026 のソースと1つ残らず同じ）。
                         NuGet の lib（/MD）と取り違えないよう、名前を DirectXTK_MT.lib にする

    .\tools\build_thirdparty_mt.ps1

  上の2つの台本で部品の版を上げたときは、こちらも同じ版に直す。
  取ってくるファイルは -Work の dl に置き（ほかの台本と同じ場所。取ってあれば使い回す）、
  SHA-256 が合わなければ止まる。ビルドは -Work の mt の中で行い、リポジトリには lib だけを書く。
  要るもの：Visual Studio 2022（C++ と CMake）、git（パッチを当てる）。
#>
param(
    [string]$Work = (Join-Path $env:LOCALAPPDATA 'fa_thirdparty'))
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'   # 進み具合の表示を出すと取ってくるのが遅くなる

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$third = Join-Path $repo 'US_shushoku\thirdparty'

# DirectXTK は 2026-12-04 に2回取って、同じ SHA-256 になることを確かめた。ほかは上の2つの台本と同じ値
$enetCommit = '5a9c537fd464b3c6d3c55e1d3bd47588faf71b42'
$sodiumCommit = 'e85990784cacc03a5909f73114e4ae378a342772'
$dxtkCommit = '5a8f5d01cc1328e6451b588617c9985fa5a2a8ab'
# Dir は展開先のフォルダーの名前。短くしておく（libsodium はソースのパスが長く、260文字を超えるとビルドできない）
$files = @(
    @{ Name = "enet-$enetCommit.zip"; Dir = 'enet'; Sha256 = 'f01da8ea686147d04bb8524d580dc26b44015b9b7f0ddde012a357e2e3a35fde'
       Url = "https://github.com/lsalzman/enet/archive/$enetCommit.zip" },
    @{ Name = 'zlib-1.3.2.tar.gz'; Dir = 'zlib'; Sha256 = 'bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16'
       Url = 'https://github.com/madler/zlib/releases/download/v1.3.2/zlib-1.3.2.tar.gz' },
    @{ Name = 'assimp-6.0.5.zip'; Dir = 'assimp'; Sha256 = '89e477e89df739ecc7dd21874897ac2e70c8944eb1074fbdbbdbf4dd2de6a403'
       Url = 'https://github.com/assimp/assimp/archive/refs/tags/v6.0.5.zip' },
    @{ Name = '3347c45.patch'; Dir = ''; Sha256 = '6832b7c5a09ac0ab36b431fa1b297fb1cd0b440409a4805d04f30573c1fbf576'
       Url = 'https://github.com/assimp/assimp/commit/3347c45.patch' },
    @{ Name = "libsodium-$sodiumCommit.tar.gz"; Dir = 'sodium'; Sha256 = '54779b792b48232c5b759f1acb78c0c7b7871255667187b84c4f54594e9d5a40'
       Url = "https://github.com/jedisct1/libsodium/archive/$sodiumCommit.tar.gz" },
    @{ Name = "DirectXTK-$dxtkCommit.zip"; Dir = 'dxtk'; Sha256 = '778b4665157da645664fe4f03e450b2b95005ca077f765c5b989a1caa15fe1ea'
       Url = "https://github.com/microsoft/DirectXTK/archive/$dxtkCommit.zip" })

# 外のコマンドを動かし、失敗したら止める
function Invoke-Tool([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "failed ($LASTEXITCODE): $Exe $($Arguments -join ' ')" }
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
if (-not $vs) { throw 'Visual Studio (C++) not found' }
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$msbuild = Join-Path $vs 'MSBuild\Current\Bin\MSBuild.exe'
foreach ($p in $cmake, $msbuild) { if (-not (Test-Path -LiteralPath $p)) { throw "not found: $p" } }
$git = (Get-Command git).Source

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
$mt = Join-Path $Work 'mt'
if (Test-Path -LiteralPath $mt) { Remove-Item -LiteralPath $mt -Recurse -Force }
$src = Join-Path $mt 'src'
$build = Join-Path $mt 'build'
foreach ($f in $files | Where-Object { $_.Dir }) {
    $dir = Join-Path $src $f.Dir
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    # 圧縮ファイルの中のいちばん上のフォルダー（enet-5a9c537… など）は外して、Dir の直下に出す
    Invoke-Tool "$env:SystemRoot\System32\tar.exe" @('-xf', (Join-Path $dl $f.Name), '-C', $dir, '--strip-components=1')
}
$enetSrc = Join-Path $src 'enet'
$zlibSrc = Join-Path $src 'zlib'
$assimpSrc = Join-Path $src 'assimp'
$sodiumSrc = Join-Path $src 'sodium'
$dxtkSrc = Join-Path $src 'dxtk'

# ===== CMake の部品（ENet・zlib・assimp）=====
# 実行時ライブラリを /MT にして、Release だけを作る
$cmakeArgs = @('-G', 'Visual Studio 17 2022', '-A', 'x64', '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded')

$enetBuild = Join-Path $build 'enet'
Invoke-Tool $cmake (@('-S', $enetSrc, '-B', $enetBuild) + $cmakeArgs)
Invoke-Tool $cmake @('--build', $enetBuild, '--config', 'Release')

$zlibBuild = Join-Path $build 'zlib'
$zlibOut = Join-Path $build 'zlib-Release'
Invoke-Tool $cmake (@('-S', $zlibSrc, '-B', $zlibBuild) + $cmakeArgs + @('-DZLIB_BUILD_SHARED=OFF', '-DZLIB_BUILD_TESTING=OFF'))
Invoke-Tool $cmake @('--build', $zlibBuild, '--config', 'Release')
Invoke-Tool $cmake @('--install', $zlibBuild, '--config', 'Release', '--prefix', $zlibOut)

Invoke-Tool $git @('-C', $assimpSrc, 'apply', '--verbose', (Join-Path $dl '3347c45.patch'))
$assimpBuild = Join-Path $build 'assimp'
Invoke-Tool $cmake (@('-S', $assimpSrc, '-B', $assimpBuild) + $cmakeArgs + @(
    '-DBUILD_SHARED_LIBS=OFF',
    '-DASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT=OFF', '-DASSIMP_BUILD_GLTF_IMPORTER=ON', '-DASSIMP_BUILD_OBJ_IMPORTER=ON',
    '-DASSIMP_NO_EXPORT=ON', '-DASSIMP_INSTALL_PDB=OFF',
    '-DASSIMP_BUILD_ZLIB=OFF', "-DZLIB_INCLUDE_DIR=$zlibOut\include", "-DZLIB_LIBRARY_REL=$zlibOut\lib\zs.lib",
    '-DASSIMP_BUILD_TESTS=OFF', '-DASSIMP_BUILD_ASSIMP_TOOLS=OFF', '-DASSIMP_BUILD_SAMPLES=OFF',
    '-DASSIMP_INSTALL=OFF', '-DASSIMP_WARNINGS_AS_ERRORS=OFF', '-DASSIMP_BUILD_USE_CCACHE=OFF',
    '-DASSIMP_IGNORE_GIT_HASH=ON'))
Invoke-Tool $cmake @('--build', $assimpBuild, '--config', 'Release')

# ===== MSBuild の部品（libsodium・DirectXTK）=====
# 上流の .vcxproj の Release を、実行時ライブラリだけ /MT に替えて作る。
# デバッグ情報は入れない（.pdb が無いと、リンクのたびに警告が出るため）
$props = Join-Path $mt 'static_crt.props'
Set-Content -LiteralPath $props -Encoding utf8 -Value @'
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemDefinitionGroup>
    <ClCompile>
      <RuntimeLibrary>MultiThreaded</RuntimeLibrary>
      <DebugInformationFormat>None</DebugInformationFormat>
    </ClCompile>
  </ItemDefinitionGroup>
</Project>
'@
$msbuildArgs = @('/p:Platform=x64', "/p:ForceImportBeforeCppTargets=$props", '/m', '/v:minimal', '/nologo')
Invoke-Tool $msbuild (@((Join-Path $sodiumSrc 'builds\msvc\vs2022\libsodium\libsodium.vcxproj'),
    '/p:Configuration=ReleaseLIB') + $msbuildArgs)
Invoke-Tool $msbuild (@((Join-Path $dxtkSrc 'DirectXTK_Desktop_2022_Win10.vcxproj'),
    '/p:Configuration=Release') + $msbuildArgs)

# ===== リポジトリへ置く =====
$copies = [ordered]@{
    'enet\lib\MT\enet.lib'               = Join-Path $enetBuild 'Release\enet.lib'
    'assimp\lib\MT\assimp-vc143-mt.lib'  = Join-Path $assimpBuild 'lib\Release\assimp-vc143-mt.lib'
    'assimp\lib\MT\zlib.lib'             = Join-Path $zlibOut 'lib\zs.lib'
    'libsodium\lib\MT\libsodium.lib'     = Join-Path $sodiumSrc 'bin\x64\Release\v143\static\libsodium.lib'
    'directxtk\lib\MT\DirectXTK_MT.lib'  = Join-Path $dxtkSrc 'Bin\Desktop_2022_Win10\x64\Release\DirectXTK.lib'
    'directxtk\LICENSE.txt'              = Join-Path $dxtkSrc 'LICENSE'
}
foreach ($to in $copies.Keys) {
    $dest = Join-Path $third $to
    New-Item -ItemType Directory -Force -Path (Split-Path $dest) | Out-Null
    Copy-Item -LiteralPath $copies[$to] -Destination $dest -Force
}

Write-Host 'done:'
foreach ($to in $copies.Keys) {
    $item = Get-Item -LiteralPath (Join-Path $third $to)
    Write-Host "  $($item.FullName)  $($item.Length) bytes"
}
