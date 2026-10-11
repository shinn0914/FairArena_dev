<#
  Rebuild US_shushoku\hud.spritefont from the strings in US_shushoku\UiText.h.
  Run it again whenever UiText.h changes. A character missing from the font
  is drawn as '?' and the game logs "[Font] missing glyph" for it.

    .\tools\make_hud_font.ps1
    .\tools\make_hud_font.ps1 -Tool "D:\somewhere\MakeSpriteFont.exe"

  Font: Noto Sans JP Bold (SIL OFL 1.1, installed with Windows).
  Size 32 keeps the em size of the old Consolas font, so the scale factors
  the screens pass to HudText still fit. Lines get taller (50 -> 62 px).
  Only the characters inside string literals are taken, so comments in
  UiText.h do not add glyphs. ASCII 0x20-0x7E is always included.
#>
param(
    [string]$Tool = "$env:USERPROFILE\Desktop\HAL\MakeSpriteFont.exe",
    [string]$Source = (Join-Path $PSScriptRoot '..\US_shushoku\Source\UI\UiText.h'),
    [string]$Out = (Join-Path $PSScriptRoot '..\US_shushoku\assets\Fonts\hud.spritefont'))
$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $Tool)) { throw "MakeSpriteFont.exe not found: $Tool (pass -Tool)" }
$src = (Resolve-Path -LiteralPath $Source).Path
$text = [System.IO.File]::ReadAllText($src, [System.Text.Encoding]::UTF8)

$chars = New-Object 'System.Collections.Generic.SortedSet[int]'
foreach ($m in [regex]::Matches($text, '"((?:[^"\\]|\\.)*)"')) {
    foreach ($c in $m.Groups[1].Value.ToCharArray()) {
        if ([int]$c -ge 0x80) { [void]$chars.Add([int]$c) }
    }
}

$toolArgs = @('Noto Sans JP', $Out, '/FontSize:32', '/FontStyle:Bold',
    '/DefaultCharacter:63', '/CharacterRegion:0x20-0x7e')
foreach ($c in $chars) { $toolArgs += ('/CharacterRegion:0x{0:x4}' -f $c) }

& $Tool @toolArgs
if ($LASTEXITCODE -ne 0) { throw "MakeSpriteFont failed (exit $LASTEXITCODE)" }
"glyphs: 95 ASCII + $($chars.Count) others -> $Out"
