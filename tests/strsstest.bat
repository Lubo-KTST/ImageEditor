@echo off
cd /d "%~dp0"

set TARGET_DIR=..\x64\Release
if not exist "%TARGET_DIR%\ImageClient.exe" set TARGET_DIR=..\ImageClient\x64\Release

if not exist "%TARGET_DIR%\ImageClient.exe" (
    echo [ERROR] ImageClient.exe not found!
    pause
    exit /b 1
)

if not exist "stress_out" mkdir "stress_out"
del /q "stress_out\*.png" 2>nul

echo ==============================================
echo  HARDCORE STRESS TEST - 15 CONCURRENT CLIENTS
echo ==============================================
echo Target: %TARGET_DIR%\ImageClient.exe
echo Launching 15 clients simultaneously...
echo.

:: 1-5: 4K снимки с всички филтри (вкл. тежък Gauss)
start "" /b "%TARGET_DIR%\ImageClient.exe" 4k.jpg 2 8  stress_out\c01_4k_gauss_8t.png
start "" /b "%TARGET_DIR%\ImageClient.exe" 4k.jpg 2 16 stress_out\c02_4k_gauss_16t.png
start "" /b "%TARGET_DIR%\ImageClient.exe" 4k.jpg 3 8  stress_out\c03_4k_sobel_8t.png
start "" /b "%TARGET_DIR%\ImageClient.exe" 4k.jpg 1 4  stress_out\c04_4k_laplace_4t.png
start "" /b "%TARGET_DIR%\ImageClient.exe" 4k.jpg 4 4  stress_out\c05_4k_invert_4t.png

:: 6-10: Full HD снимки с различни филтри и нишки
start "" /b "%TARGET_DIR%\ImageClient.exe" fullHD.jpg 2 32 stress_out\c06_hd_gauss_32t.png
start "" /b "%TARGET_DIR%\ImageClient.exe" fullHD.jpg 3 16 stress_out\c07_hd_sobel_16t.png
start "" /b "%TARGET_DIR%\ImageClient.exe" fullHD.jpg 1 8  stress_out\c08_hd_laplace_8t.png
start "" /b "%TARGET_DIR%\ImageClient.exe" fullHD.jpg 0 1  stress_out\c09_hd_none_1t.png
start "" /b "%TARGET_DIR%\ImageClient.exe" fullHD.jpg 4 2  stress_out\c10_hd_invert_2t.png

:: 11-15: Още една вълна тежки 4K и HD заявки за опашката на clientPool
start "" /b "%TARGET_DIR%\ImageClient.exe" 4k.jpg 2 4  stress_out\c11_4k_gauss_4t.png
start "" /b "%TARGET_DIR%\ImageClient.exe" 4k.jpg 3 32 stress_out\c12_4k_sobel_32t.png
start "" /b "%TARGET_DIR%\ImageClient.exe" 4k.jpg 0 1  stress_out\c13_4k_none_1t.png
start "" /b "%TARGET_DIR%\ImageClient.exe" fullHD.jpg 2 4 stress_out\c14_hd_gauss_4t.png
start "" /b "%TARGET_DIR%\ImageClient.exe" 4k.jpg 1 16 stress_out\c15_4k_laplace_16t.png

:wait_loop
timeout /t 1 /nobreak >nul
tasklist /fi "imagename eq ImageClient.exe" 2>nul | find /i "ImageClient.exe" >nul
if not errorlevel 1 goto wait_loop

set COUNT=0
for %%f in (stress_out\*.png) do set /a COUNT+=1

echo.
echo ==============================================
echo  FINISHED! Successful outputs: %COUNT% / 15
echo ==============================================
pause