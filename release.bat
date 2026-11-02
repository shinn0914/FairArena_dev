@echo off
rem Release capture loop. Starts the Release build of the matchmaker, two game
rem servers (7800, 7801), the lobby, the STUN responder (3478, 3479) and two
rem clients.
rem   - Release has no ImGui windows (DEV_TOOLS = _DEBUG), so the footage stays clean.
rem   - --profile= is Debug only, so both clients share session.txt. It is deleted
rem     below so neither client resumes into a stale match on start up.
rem   - Use dev_local.bat for the reconnect footage, not this one.

setlocal
set BIN=%~dp0x64\Release

if not exist "%BIN%\GameServer.exe" (
    echo [release] GameServer.exe not found in %BIN%
    echo [release] Build the solution in Release x64 first.
    pause
    exit /b 1
)

if exist "%BIN%\session.txt" del "%BIN%\session.txt"

start "MatchMaking"    /min /d "%BIN%" MatchMakingServer.exe
start "GameServer7800" /min /d "%BIN%" GameServer.exe --port=7800
start "GameServer7801" /min /d "%BIN%" GameServer.exe --port=7801
start "Lobby"          /min /d "%BIN%" LobbyServer.exe
start "Relay"          /min /d "%BIN%" RelayServer.exe

rem Give the servers a moment to open their sockets before the clients dial in.
timeout /t 2 /nobreak >nul

start "ClientA" /d "%BIN%" US_shushoku.exe 127.0.0.1
start "ClientB" /d "%BIN%" US_shushoku.exe 127.0.0.1

endlocal