<#
  libjuice（STUN の部品）を上流のソースから用意し、US_shushoku\thirdparty\libjuice に置く。
  接続診断（ネットワーク設計書の N1）で、RelayServer の STUN の受け口（juice_server）に使う。
  クライアントの STUN の問い合わせは、Binding だけを Shared/Net/Stun.h に書いてある（libjuice は使わない）。
    libjuice : 1.7.5（2026-11-20 のリリース、コミット 4fa015b）
  EC2 では同じソースを gcc でビルドするので（remote_deploy.sh）、ソース（include と src）も
  リポジトリに置く。中身は書き換えない。手元の RelayServer 用の静的ライブラリ（/MD・/MDd）も、ここで作る。

    .\tools\build_libjuice.ps1

  取ってくるファイルは -Work の dl に置き、SHA-256 が合わなければ止まる。
  GitHub のコミットのアーカイブを使う（中身が変わらない）。上げるときは下の2つを直す。
  ビルドも -Work の中で行い、リポジトリにはヘッダー・ソース・ライブラリ・ライセンスだけを書く。
  要るもの：Visual Studio 2022（C++ と、一緒に入る「C++ CMake tools for Windows」）。
#>
param(
    [string]$Work = (Join-Path $env:LOCALAPPDATA 'fa_thirdparty'))
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'   # 進み具合の表示を出すと取ってくるのが遅くなる

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$out = Join-Path $repo 'US_shushoku\thirdparty\libjuice'

# 1.7.5 のリリースのコミット。2026-12-07 に2回取って、同じ SHA-256 になることを確かめた
$commit = '4fa015bb029c254443e01f1ead24360df40ceb2e'
$file = @{ Name = "libjuice-$commit.tar.gz"
           Sha256 = '0178a47ffd103cc8735b8927a10af2d4ce25c2fb426b27af4bfe417b76c07485'
           Url = "https://github.com/paullouisageneau/libjuice/archive/$commit.tar.gz" }

# 外のコマンドを動かし、失敗したら止める
function Invoke-Tool([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "failed ($LASTEXITCODE): $Exe $($Arguments -join ' ')" }
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
if (-not $vs) { throw 'Visual Studio (C++) not found' }
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (-not (Test-Path -LiteralPath $cmake)) { throw "cmake.exe not found: $cmake (install 'C++ CMake tools for Windows')" }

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
$src = Join-Path $Work 'src-libjuice'
$build = Join-Path $Work 'build-libjuice'
foreach ($d in $src, $build) { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force } }
New-Item -ItemType Directory -Force -Path $src | Out-Null
Invoke-Tool "$env:SystemRoot\System32\tar.exe" @('-xf', $archive, '-C', $src)
$juiceSrc = Join-Path $src "libjuice-$commit"

# ===== ビルド =====
# 上流の CMake の静的ライブラリ（juice-static）を使う。実行時ライブラリは CMake の既定の /MD・/MDd。
# Debug のデバッグ情報は .lib に埋め込む（/Z7）。.pdb を別に持たずに済む。
# 1.7.5 から上流の CMake の決まりが新しくなり、/Z7 を書いても .pdb に出す指定（/Zi）が勝つので、
# CMAKE_MSVC_DEBUG_INFORMATION_FORMAT でも埋め込みを指定する（Debug だけ。Release にはデバッグ情報を入れない）
Invoke-Tool $cmake @('-S', $juiceSrc, '-B', $build, '-G', 'Visual Studio 17 2022', '-A', 'x64',
    '-DBUILD_SHARED_LIBS=OFF', '-DNO_TESTS=ON', '-DCMAKE_C_FLAGS_DEBUG=/MDd /Z7 /Ob0 /Od /RTC1',
    '-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=$<$<CONFIG:Debug>:Embedded>')
foreach ($config in 'Release', 'Debug') {
    Invoke-Tool $cmake @('--build', $build, '--config', $config, '--target', 'juice-static', '--', '/m', '/v:minimal', '/nologo')
}

# ===== リポジトリへ置く =====
# ヘッダー（include）と、EC2 でビルドするソース（src の .c と .h）。test・fuzzer・cmake は置かない
foreach ($d in 'include', 'src', 'lib') {
    $p = Join-Path $out $d
    if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Recurse -Force }
}
New-Item -ItemType Directory -Force -Path (Join-Path $out 'include\juice'), (Join-Path $out 'src'), (Join-Path $out 'lib') | Out-Null
Copy-Item -LiteralPath (Join-Path $juiceSrc 'include\juice\juice.h') -Destination (Join-Path $out 'include\juice')
Copy-Item -Path (Join-Path $juiceSrc 'src\*.c'), (Join-Path $juiceSrc 'src\*.h') -Destination (Join-Path $out 'src')
Copy-Item -LiteralPath (Join-Path $build 'Release\juice-static.lib') -Destination (Join-Path $out 'lib\juice.lib')
Copy-Item -LiteralPath (Join-Path $build 'Debug\juice-static.lib') -Destination (Join-Path $out 'lib\juiced.lib')
Copy-Item -LiteralPath (Join-Path $juiceSrc 'LICENSE') -Destination (Join-Path $out 'LICENSE.txt') -Force

Write-Host 'done:'
Get-ChildItem -LiteralPath (Join-Path $out 'lib') | ForEach-Object { Write-Host "  $($_.FullName)  $($_.Length) bytes" }
Write-Host "  $((Get-ChildItem -LiteralPath (Join-Path $out 'src')).Count) source files"