@echo off
rem Builds CineLens. Double-click, or run from a terminal: build.bat [Release|RelWithDebInfo|Debug]
setlocal
set CONFIG=%1
if "%CONFIG%"=="" set CONFIG=RelWithDebInfo

set PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;D:\dev\cmake\bin;D:\dev\ninja;%PATH%
call D:\dev\VSBuildTools\VC\Auxiliary\Build\vcvars64.bat >nul || goto :fail

cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% ^
      -DCMAKE_PREFIX_PATH=D:/dev/Qt/6.11.3/msvc2022_64 %CINELENS_CMAKE_ARGS% || goto :fail
cmake --build "%~dp0build" || goto :fail

echo.
echo Build finished: %~dp0build\CineLens.exe
exit /b 0

:fail
echo.
echo BUILD FAILED
if "%CINELENS_NO_PAUSE%"=="" pause
exit /b 1
