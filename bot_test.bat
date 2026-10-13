@echo off
rem Bot check: the matchmaker, two game servers, the lobby, one bot, one client.
rem Debug build so the Sim Debug overlay is available while tuning the bot.

setlocal
set BIN=%~dp0x64\Debug

if not exist "%BIN%\LoadTestClient.exe" (
    echo [bot_test] LoadTestClient.exe not found in %BIN%
    pause
    exit /b 1
)

taskkill /f /im GameServer.exe >nul 2>&1
taskkill /f /im MatchMakingServer.exe >nul 2>&1
taskkill /f /im LobbyServer.exe >nul 2>&1
taskkill /f /im LoadTestClient.exe >nul 2>&1
if exist "%BIN%\session_a.txt" del "%BIN%\session_a.txt"

start "MatchMaking"    /d "%BIN%" MatchMakingServer.exe
start "GameServer7800" /d "%BIN%" GameServer.exe --port=7800 --allow-dev
start "GameServer7801" /d "%BIN%" GameServer.exe --port=7801 --allow-dev
start "Lobby"          /d "%BIN%" LobbyServer.exe

timeout /t 2 /nobreak >nul

start "Bot"     /d "%BIN%" LoadTestClient.exe --host=127.0.0.1 --demo
start "ClientA" /d "%BIN%" US_shushoku.exe 127.0.0.1 --profile=a

endlocal