@echo off
rem Relaunch client B only, for filming the reconnect.
rem Do NOT run dev_local.bat again: it kills the servers and ends the match.
start "ClientB" /d "%~dp0x64\Debug" US_shushoku_B.exe 127.0.0.1 --profile=b