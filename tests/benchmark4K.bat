@echo off
echo === BENCHMARK GAUSS (Filter 2) ===
for %%t in (1 2 4 8) do (
    echo.
    echo --- Threads: %%t ---
    ImageClient.exe 4k.jpg 2 %%t out_%%t.png
    ImageClient.exe 4k.jpg 2 %%t out_%%t.png
    ImageClient.exe 4k.jpg 2 %%t out_%%t.png
)
pause