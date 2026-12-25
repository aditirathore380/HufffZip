@echo off
REM HuffZip build script for Windows 11.
REM   build.bat          -> builds huffzip.exe
REM   build.bat test     -> builds and runs the unit tests
REM Works with MinGW-w64 (g++) or Visual Studio (run from "Developer Command Prompt").
setlocal
set CORE=src\crc32.cpp src\huffman.cpp src\archive.cpp src\utils.cpp

where g++ >nul 2>nul
if %errorlevel%==0 goto gcc
where cl >nul 2>nul
if %errorlevel%==0 goto msvc
echo [ERROR] No C++ compiler found.
echo   Install one of:  winget install BrechtSanders.WinLibs.POSIX.UCRT   (g++)
echo               or:  Visual Studio Build Tools ("Desktop development with C++")
exit /b 1

:gcc
echo Building with g++ ...
g++ -std=c++17 -O2 -Wall -Wextra -Iinclude %CORE% src\main.cpp -o huffzip.exe -static || exit /b 1
echo Built huffzip.exe
if /I "%1"=="test" (
  g++ -std=c++17 -O2 -Wall -Wextra -Iinclude %CORE% tests\test_main.cpp -o huffzip_tests.exe -static || exit /b 1
  huffzip_tests.exe
)
exit /b %errorlevel%

:msvc
echo Building with MSVC ...
cl /nologo /std:c++17 /EHsc /O2 /W4 /utf-8 /Iinclude %CORE% src\main.cpp /Fe:huffzip.exe || exit /b 1
echo Built huffzip.exe
if /I "%1"=="test" (
  cl /nologo /std:c++17 /EHsc /O2 /W4 /utf-8 /Iinclude %CORE% tests\test_main.cpp /Fe:huffzip_tests.exe || exit /b 1
  huffzip_tests.exe
)
exit /b %errorlevel%
