@echo off
cd /d "%~dp0"

set TARGET_DIR=..\x64\Release
if not exist "%TARGET_DIR%\ImageClient.exe" (
    set TARGET_DIR=..\ImageClient\x64\Release
)

if not exist "%TARGET_DIR%\ImageClient.exe" (
    echo [ERROR] ImageClient.exe not found!
    pause
    exit /b 1
)

echo Target dir: %TARGET_DIR%

for %%f in (0 1 2 3 4) do (
    echo.
    echo --- Filter: %%f - 32 threads ---
    "%TARGET_DIR%\ImageClient.exe" 4k.jpg %%f 32 4Kout_%%f.png
    "%TARGET_DIR%\ImageClient.exe" fullHD.jpg %%f 32 HDout_%%f.png
)
pause