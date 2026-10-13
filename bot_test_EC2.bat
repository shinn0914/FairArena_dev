@echo off
rem Bot check against EC2. No local servers: both the bot and the client
rem talk to the deployed ones, so this exercises the real jitter path.

setlocal
set BIN=%~dp0x64\Debug
set HOST=35.75.139.198

if not exist "%BIN%\LoadTestClient.exe" (
    echo [bot_test_ec2] LoadTestClient.exe not found in %BIN%
    pause
    exit /b 1
)

rem A local server left running is only confusing here, and a stale resume
rem record would try to rejoin a session that no longer exists.
taskkill /f /im GameServer.exe >nul 2>&1
taskkill /f /im MatchMakingServer.exe >nul 2>&1
taskkill /f /im LobbyServer.exe >nul 2>&1
taskkill /f /im LoadTestClient.exe >nul 2>&1
if exist "%BIN%\session_a.txt" del "%BIN%\session_a.txt"

start "Bot"     /d "%BIN%" LoadTestClient.exe --host=%HOST% --demo
start "ClientA" /d "%BIN%" US_shushoku.exe %HOST% --profile=a

endlocal