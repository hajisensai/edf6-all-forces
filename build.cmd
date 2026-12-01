@echo off
setlocal
call "%~dp0tools\msvc-x64-env.cmd"
if errorlevel 1 exit /b 1
set VSLANG=1033
cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo %*
if errorlevel 1 exit /b 1
rem tools/check.py configures with this, then builds only what its tests need
if "%EDF6_CONFIGURE_ONLY%"=="1" exit /b 0
rem idle priority, off the game's cores while it runs (tools/gentle.py)
python "%~dp0tools\gentle.py" cmake --build "%~dp0build"
exit /b %errorlevel%
