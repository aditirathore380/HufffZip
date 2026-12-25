@echo off
REM Quick end-to-end demo (run from the project root after build.bat).
if not exist huffzip.exe ( echo Run build.bat first. & exit /b 1 )
if exist demo_out rmdir /S /Q demo_out
if exist demo.hz del demo.hz

echo === 1. Analyze a text file ===
huffzip analyze samples\sample_text.txt
echo.
echo === 2. Pack the whole samples folder ===
huffzip add demo.hz samples
echo.
echo === 3. List ===
huffzip list demo.hz
echo.
echo === 4. Verify ===
huffzip test demo.hz
echo.
echo === 5. Extract and compare ===
huffzip extract demo.hz -o demo_out
fc /B samples\sample_text.txt demo_out\samples\sample_text.txt >nul && echo sample_text.txt identical after round trip
