<#
  試験用の HTTP プロキシ（CONNECT だけを通す）。学校・会社の「外へはプロキシを通した 443 だけ出られる」回線のまね（N2b）。
  クライアントや LoadTestClient を --proxy=127.0.0.1:3128 で起動すると、中継の WebSocket がここを通る。
  Windows のプロキシの設定は変えない。

    .\tools\test_proxy.ps1                  # 127.0.0.1:3128 で待つ。宛先は TCP 443 だけ通す
    .\tools\test_proxy.ps1 -Port 8080       # 待つポートを変える
    .\tools\test_proxy.ps1 -AnyPort         # 443 以外の宛先も通す（手元の RelayServer 7810 を試すとき）

  つないだ先と、閉じたとき（続いた時間）を1行ずつ出す。Ctrl+C で止める。
#>
param(
    [int]$Port = 3128,
    [switch]$AnyPort
)
$ErrorActionPreference = 'Stop'

# 要求の頭（空行まで）を読む。8KB を超えたり 5 秒で来なかったりしたら、あきらめる
function Read-Head([System.Net.Sockets.NetworkStream]$s) {
    $s.ReadTimeout = 5000
    $bytes = New-Object System.Collections.Generic.List[byte]
    while ($bytes.Count -lt 8192) {
        $b = $s.ReadByte()
        if ($b -lt 0) { return $null }
        $bytes.Add([byte]$b)
        $n = $bytes.Count
        if ($n -ge 4 -and $bytes[$n - 4] -eq 13 -and $bytes[$n - 3] -eq 10 -and $bytes[$n - 2] -eq 13 -and $bytes[$n - 1] -eq 10) {
            return [Text.Encoding]::ASCII.GetString($bytes.ToArray())
        }
    }
    return $null
}

function Send-Text([System.Net.Sockets.NetworkStream]$s, [string]$text) {
    $b = [Text.Encoding]::ASCII.GetBytes($text)
    $s.Write($b, 0, $b.Length)
}

$listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $Port)
$listener.Start()
"[proxy] 127.0.0.1:$Port で待っています（宛先: $(if ($AnyPort) { 'どこでも' } else { 'TCP 443 だけ' })）。Ctrl+C で止める"
$tunnels = New-Object System.Collections.Generic.List[object]
$nextId = 1
try {
    while ($true) {
        # 終わったトンネルを片付ける（両方向のどちらかが終わったら、両方閉じる）
        for ($i = $tunnels.Count - 1; $i -ge 0; $i--) {
            $t = $tunnels[$i]
            if ($t.Up.IsCompleted -or $t.Down.IsCompleted) {
                $t.Client.Close(); $t.Server.Close()
                "[proxy] #$($t.Id) 閉じました $($t.Target)（$([int]((Get-Date) - $t.Start).TotalSeconds) 秒）"
                $tunnels.RemoveAt($i)
            }
        }
        if (-not $listener.Pending()) { Start-Sleep -Milliseconds 20; continue }

        $client = $listener.AcceptTcpClient()
        $client.NoDelay = $true   # 小さなパケットをまとめて待たない（中継の遅れを増やさない）
        $cs = $client.GetStream()
        try {
            $head = Read-Head $cs
            $line = if ($head) { ($head -split "`r`n")[0] } else { '' }
            if ($line -notmatch '^CONNECT ([^\s:]+):(\d+) HTTP/1\.[01]$') {
                Send-Text $cs "HTTP/1.1 405 Method Not Allowed`r`nConnection: close`r`n`r`n"
                "[proxy] 断りました（CONNECT ではない）: $line"
                $client.Close(); continue
            }
            $target = "$($Matches[1]):$($Matches[2])"
            if (-not $AnyPort -and $Matches[2] -ne '443') {
                Send-Text $cs "HTTP/1.1 403 Forbidden`r`nConnection: close`r`n`r`n"
                "[proxy] 断りました（443 ではない）: $target"
                $client.Close(); continue
            }
            $server = [System.Net.Sockets.TcpClient]::new()
            $server.NoDelay = $true
            $server.Connect($Matches[1], [int]$Matches[2])
            Send-Text $cs "HTTP/1.1 200 Connection Established`r`n`r`n"
            $cs.ReadTimeout = [System.Threading.Timeout]::Infinite
            $ss = $server.GetStream()
            # 両方向の写しは .NET のスレッドで動く（ここでは待たない）
            $tunnels.Add([pscustomobject]@{
                Id = $nextId; Target = $target; Start = Get-Date
                Client = $client; Server = $server
                Up = $cs.CopyToAsync($ss); Down = $ss.CopyToAsync($cs)
            })
            "[proxy] #$nextId つなぎました $target"
            $nextId++
        }
        catch {
            "[proxy] 失敗しました: $($_.Exception.Message)"
            try { Send-Text $cs "HTTP/1.1 502 Bad Gateway`r`nConnection: close`r`n`r`n" } catch { }
            $client.Close()
        }
    }
}
finally {
    $listener.Stop()
    foreach ($t in $tunnels) { $t.Client.Close(); $t.Server.Close() }
}