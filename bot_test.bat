@echo off
rem Bot check: the rank server, the matchmaker, two game servers, the lobby, demo bots, one client.
rem Demo bots: one waits for 1v1, three for 2v2 and three for free-for-all,
rem so a single player can start any mode. Their windows start minimized.
rem Debug build so the Sim Debug overlay is available while tuning the bot.
rem Admin page: http://127.0.0.1:8080/admin/ (local only, no client certificate).

setlocal
set BIN=%~dp0x64\Debug

if not exist "%BIN%\LoadTestClient.exe" (
    echo [bot_test] LoadTestClient.exe not found in %BIN%
    pause
    exit /b 1
)

taskkill /f /im GameServer.exe >nul 2>&1
taskkill /f /im RankServer.exe >nul 2>&1
taskkill /f /im MatchMakingServer.exe >nul 2>&1
taskkill /f /im LobbyServer.exe >nul 2>&1
taskkill /f /im LoadTestClient.exe >nul 2>&1
if exist "%BIN%\session_a.txt" del "%BIN%\session_a.txt"

start "RankServer"     /d "%~dp0RankServer" "%BIN%\RankServer.exe" --dev-no-cert
start "MatchMaking"    /d "%BIN%" MatchMakingServer.exe
start "GameServer7800" /d "%BIN%" GameServer.exe --port=7800 --allow-dev
start "GameServer7801" /d "%BIN%" GameServer.exe --port=7801 --allow-dev
start "Lobby"          /d "%BIN%" LobbyServer.exe

timeout /t 2 /nobreak >nul

start "Bot 1v1" /min /d "%BIN%" LoadTestClient.exe --host=127.0.0.1 --demo
start "Bot 2v2" /min /d "%BIN%" LoadTestClient.exe --host=127.0.0.1 --demo --game-mode=team --count=3
start "Bot FFA" /min /d "%BIN%" LoadTestClient.exe --host=127.0.0.1 --demo --game-mode=ffa --count=3
start "ClientA" /d "%BIN%" US_shushoku.exe 127.0.0.1 --profile=a

endlocal