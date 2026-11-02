@echo off
rem Local 1v1 test loop. Starts the Debug build of the matchmaker, two game
rem servers (7800, 7801), the lobby, the STUN responder (3478, 3479) and two
rem clients.
rem   - The Map (dev) panel only exists in Debug (DEV_TOOLS = _DEBUG).
rem   - GameServer ignores MapSelect / NetSim without --allow-dev.
rem   - Two clients on one PC need separate --profile= values, or they fight
rem     over session.txt and the reconnect record breaks.
rem   - Client B runs from a renamed copy of the exe. Both windows share a title
rem     and a class, so OBS can only tell them apart by the executable name.

setlocal
set BIN=%~dp0x64\Debug

if not exist "%BIN%\GameServer.exe" (
    echo [dev_local] GameServer.exe not found in %BIN%
    echo [dev_local] Build the solution in Debug x64 first.
    pause
    exit /b 1
)

rem A server left over from an earlier run keeps its socket, and ENet lets the
rem second one bind the same port. Packets then reach an unpredictable one.
taskkill /f /im GameServer.exe >nul 2>&1
taskkill /f /im LobbyServer.exe >nul 2>&1
taskkill /f /im MatchMakingServer.exe >nul 2>&1
taskkill /f /im RelayServer.exe >nul 2>&1

rem Restarting within 60 seconds makes a client resume the previous match and
rem skip the title screen, which muddies what you are testing.
if exist "%BIN%\session_a.txt" del "%BIN%\session_a.txt"
if exist "%BIN%\session_b.txt" del "%BIN%\session_b.txt"

rem Keep the copy in step with the build.
copy /y "%BIN%\US_shushoku.exe" "%BIN%\US_shushoku_B.exe" >nul

start "MatchMaking"    /d "%BIN%" MatchMakingServer.exe
start "GameServer7800" /d "%BIN%" GameServer.exe --port=7800 --allow-dev
start "GameServer7801" /d "%BIN%" GameServer.exe --port=7801 --allow-dev
start "Lobby"          /d "%BIN%" LobbyServer.exe
start "Relay"          /d "%BIN%" RelayServer.exe

rem Give the servers a moment to open their sockets before the clients dial in.
timeout /t 2 /nobreak >nul

start "ClientA" /d "%BIN%" US_shushoku.exe   127.0.0.1 --profile=a
start "ClientB" /d "%BIN%" US_shushoku_B.exe 127.0.0.1 --profile=b

endlocal