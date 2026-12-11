# タイトルの曲（BGM）を、ゲームが読む形（US_shushoku\assets\Sound\title_bgm.dat）にする。
# 素材の規約（OpenTracks）で、ゲームから音のファイルとして簡単に取り出せないようにするため、
# ffmpeg で 44.1kHz・ステレオ・16bit の波形に直し、鍵を XOR で重ねて書き出す（戻すのは TitleSounds.cpp の LoadMusic）。
# 使い方（リポジトリの一番上で）：pwsh -File tools\pack_bgm.ps1 -In "ダウンロードした曲.mp3"
param([Parameter(Mandatory)][string]$In)
$ErrorActionPreference = 'Stop'

$out = Join-Path $PSScriptRoot '..\US_shushoku\assets\Sound\title_bgm.dat'
$raw = [IO.Path]::GetTempFileName()
try {
    # 頭の情報を付けない、生の 16bit の波形にする
    ffmpeg -hide_banner -loglevel error -y -i $In -ar 44100 -ac 2 -f s16le $raw
    if ($LASTEXITCODE -ne 0) { throw 'ffmpeg が失敗しました' }
    $wave = [IO.File]::ReadAllBytes($raw)
}
finally {
    Remove-Item $raw -ErrorAction SilentlyContinue
}

# 鍵を重ねる（TitleSounds.cpp の MUSIC_KEY と同じ鍵）。PowerShell の繰り返しだと遅いので C# で
if (-not ('BgmPack' -as [type])) {
    Add-Type -TypeDefinition 'public static class BgmPack { public static void Xor(byte[] d, byte[] k) { for (int i = 0; i < d.Length; i++) d[i] ^= k[i % k.Length]; } }'
}
[BgmPack]::Xor($wave, [Text.Encoding]::ASCII.GetBytes('FAIR ARENA'))

# 頭の 12 バイト：「FAM1」・1秒あたりの標本の数・チャンネルの数・0
$header = [byte[]]::new(12)
[Text.Encoding]::ASCII.GetBytes('FAM1').CopyTo($header, 0)
[BitConverter]::GetBytes([uint32]44100).CopyTo($header, 4)
[BitConverter]::GetBytes([uint16]2).CopyTo($header, 8)
$fs = [IO.File]::Create($out)
try {
    $fs.Write($header, 0, $header.Length)
    $fs.Write($wave, 0, $wave.Length)
}
finally {
    $fs.Close()
}
'{0} を作りました（{1:N1} MB）' -f (Resolve-Path $out), ((Get-Item $out).Length / 1MB)