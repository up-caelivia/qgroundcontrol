@echo off
setlocal

if not defined QGC_SOURCE_DIR set "QGC_SOURCE_DIR=C:\workspaces\qgroundcontrol"
if not defined QGC_BUILD_DIR set "QGC_BUILD_DIR=C:\workspace-build"
if not defined QGC_BUILD_JOBS set "QGC_BUILD_JOBS=4"

if not exist "%QGC_SOURCE_DIR%\qgroundcontrol.pro" (
    echo QGroundControl source is not mounted at %QGC_SOURCE_DIR%.
    exit /b 1
)

call C:\BuildTools\Common7\Tools\VsDevCmd.bat -arch=x64 -host_arch=x64
if errorlevel 1 exit /b 1

set "PATH=C:\Qt\5.15.2\msvc2019_64\bin;C:\jom;C:\Program Files\Git\cmd;%PATH%"
set "GIT_CONFIG_COUNT=1"
set "GIT_CONFIG_KEY_0=safe.directory"
set "GIT_CONFIG_VALUE_0=*"

if not exist "%QGC_BUILD_DIR%" mkdir "%QGC_BUILD_DIR%"
if not exist "%QGC_BUILD_DIR%" exit /b 1
cd /d "%QGC_BUILD_DIR%"
if errorlevel 1 exit /b 1

qmake -r "%QGC_SOURCE_DIR%\qgroundcontrol.pro" CONFIG+=release CONFIG+=StableBuild
if errorlevel 1 exit /b 1

jom -j %QGC_BUILD_JOBS%
if errorlevel 1 exit /b 1

echo Build output is in %QGC_BUILD_DIR%\staging.
