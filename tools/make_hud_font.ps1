<#
  US_shushoku\Source\UI\UiText.h と Shared\Net\RelayBridge.h（中継が開けなかった理由。接続診断に出す、N2b）
  の文字列から、US_shushoku\assets\Fonts\hud.spritefont を作り直す。どちらかを変えたら、そのたびに実行する。
  フォントに無い文字は '?' で描かれ、ゲームはその文字について "[Font] missing glyph" とログに出す。

    .\tools\make_hud_font.ps1
    .\tools\make_hud_font.ps1 -Tool "D:\somewhere\MakeSpriteFont.exe"

  フォント：Noto Sans JP Bold（SIL OFL 1.1、Windows に入っている）。
  大きさ 32 で前の Consolas と em の大きさがそろうので、各画面が HudText に渡す
  倍率はそのまま合う。行の高さは高くなる（50 → 62 px）。
  拾うのは文字列リテラルの中の文字だけなので、UiText.h のコメントは字を増やさない。
  ASCII の 0x20〜0x7E はいつも入れる。
#>
param(
    [string]$Tool = "$env:USERPROFILE\Desktop\HAL\MakeSpriteFont.exe",
    [string[]]$Source = @(
        (Join-Path $PSScriptRoot '..\US_shushoku\Source\UI\UiText.h'),
        (Join-Path $PSScriptRoot '..\Shared\Net\RelayBridge.h')),
    [string]$Out = (Join-Path $PSScriptRoot '..\US_shushoku\assets\Fonts\hud.spritefont'))
$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $Tool)) { throw "MakeSpriteFont.exe not found: $Tool (pass -Tool)" }

$chars = New-Object 'System.Collections.Generic.SortedSet[int]'
foreach ($file in $Source) {
    $src = (Resolve-Path -LiteralPath $file).Path
    $text = [System.IO.File]::ReadAllText($src, [System.Text.Encoding]::UTF8)
    foreach ($m in [regex]::Matches($text, '"((?:[^"\\]|\\.)*)"')) {
        foreach ($c in $m.Groups[1].Value.ToCharArray()) {
            if ([int]$c -ge 0x80) { [void]$chars.Add([int]$c) }
        }
    }
}

$toolArgs = @('Noto Sans JP', $Out, '/FontSize:32', '/FontStyle:Bold',
    '/DefaultCharacter:63', '/CharacterRegion:0x20-0x7e')
foreach ($c in $chars) { $toolArgs += ('/CharacterRegion:0x{0:x4}' -f $c) }

& $Tool @toolArgs
if ($LASTEXITCODE -ne 0) { throw "MakeSpriteFont failed (exit $LASTEXITCODE)" }
"glyphs: 95 ASCII + $($chars.Count) others -> $Out"
