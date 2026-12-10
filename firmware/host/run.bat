@echo off
REM The game on the PC: autopilot + checks.  Needs gcc (MinGW) on PATH.
pushd "%~dp0"
if not exist out mkdir out
gcc -std=c11 -O2 -Wall -Wextra -I.. -I..\lib -o out\test_jumper.exe test_jumper.c ..\jumper.c ..\screens.c ..\lib\oled.c ..\lib\proto.c ..\lib\mirror.c
if errorlevel 1 (popd ^& exit /b 1)
out\test_jumper.exe
set RC=%ERRORLEVEL%
popd
exit /b %RC%
