<#
  タイトルのロゴ（US_shushoku\Source\UI\UiText.h の GAME_TITLE）の字だけを入れた大きいフォント
  US_shushoku\assets\Fonts\logo.spritefont を作る。GAME_TITLE を変えたら、そのたびに実行する。

    .\tools\make_logo_font.ps1
    .\tools\make_logo_font.ps1 -Tool "D:\somewhere\MakeSpriteFont.exe"

  HUD のフォント（make_hud_font.ps1、大きさ 32）をロゴの大きさ（2.6 倍、1920x1080 ではさらに 1.5 倍）まで
  引き伸ばすと、字の縁がぼやけてガタつく。ロゴは 128 で作っておき、Graphics::HudLogoText が
  HUD の字と同じ大きさに縮めて描く（呼ぶ側の倍率はそのまま）。
  字が少ないので、縁をきれいに残すため圧縮しない（Rgba32）。
  フォント：Noto Sans JP Bold（HUD と同じ。SIL OFL 1.1、Windows に入っている）。
#>
param(
    [string]$Tool = "$env:USERPROFILE\Desktop\HAL\MakeSpriteFont.exe",
    [string]$Source = (Join-Path $PSScriptRoot '..\US_shushoku\Source\UI\UiText.h'),
    [string]$Out = (Join-Path $PSScriptRoot '..\US_shushoku\assets\Fonts\logo.spritefont'))
$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $Tool)) { throw "MakeSpriteFont.exe not found: $Tool (pass -Tool)" }

$text = [System.IO.File]::ReadAllText((Resolve-Path -LiteralPath $Source).Path, [System.Text.Encoding]::UTF8)
$m = [regex]::Match($text, 'GAME_TITLE\s*=\s*"([^"]*)"')
if (-not $m.Success) { throw "GAME_TITLE not found: $Source" }

# ロゴの字と、フォントに無い字の代わりに描く '?'
$chars = New-Object 'System.Collections.Generic.SortedSet[int]'
foreach ($c in ($m.Groups[1].Value + '?').ToCharArray()) { [void]$chars.Add([int]$c) }

$toolArgs = @('Noto Sans JP', $Out, '/FontSize:128', '/FontStyle:Bold',
    '/DefaultCharacter:63', '/TextureFormat:Rgba32')
foreach ($c in $chars) { $toolArgs += ('/CharacterRegion:0x{0:x4}' -f $c) }

& $Tool @toolArgs
if ($LASTEXITCODE -ne 0) { throw "MakeSpriteFont failed (exit $LASTEXITCODE)" }
"glyphs: $($chars.Count) -> $Out"