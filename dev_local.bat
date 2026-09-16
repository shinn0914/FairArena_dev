@echo off
rem Local 1v1 test loop. Starts the Debug build of both servers and two clients.
rem   - The Map (dev) panel only exists in Debug (DEV_TOOLS = _DEBUG).
rem   - GameServer ignores MapSelect / NetSim without --allow-dev.
rem   - Two clients on one PC need separate --profile= values, or they fight
rem     over session.txt and the reconnect record breaks.

setlocal
set BIN=%~dp0x64\Debug

if not exist "%BIN%\GameServer.exe" (
    echo [dev_local] GameServer.exe not found in %BIN%
    echo [dev_local] Build the solution in Debug x64 first.
    pause
    exit /b 1
)

start "MatchMaking" /d "%BIN%" MatchMakingServer.exe
start "GameServer"  /d "%BIN%" GameServer.exe --allow-dev

rem Give the servers a moment to open their sockets before the clients dial in.
timeout /t 2 /nobreak >nul

start "ClientA" /d "%BIN%" US_shushoku.exe 127.0.0.1 --profile=a
start "ClientB" /d "%BIN%" US_shushoku.exe 127.0.0.1 --profile=b

endlocal