@echo off
setlocal EnableExtensions

rem ============================================================
rem  qgame one-click build script (Qt Quick client + server + tests)
rem
rem  Usage:
rem    build.cmd            configure -> build -> test -> deploy -> SFX
rem    build.cmd clean      delete build-ui first, then full rebuild
rem    build.cmd nodeploy   build and test only (skip deploy and SFX)
rem    build.cmd clean nodeploy
rem
rem  Outputs:
rem    dist\qgame_ui\qgame_ui.exe   full folder (needs the Qt DLLs beside it)
rem    dist\QGame.exe               single-file self-extracting client
rem
rem  Edit the tool paths below if your installation differs.
rem  Note: Qt targets must be built with the Qt-bundled MinGW 15.1 g++
rem  (ABI-compatible with the Qt DLLs), not the msys64 g++.
rem ============================================================

set "QT_PREFIX=C:\Qt\6.12.1\mingw_64"
set "QT_MINGW_BIN=C:\Qt\Tools\mingw1510_64\bin"
set "CMAKE_BIN=C:\msys64\mingw64\bin\cmake.exe"
set "CTEST_BIN=C:\msys64\mingw64\bin\ctest.exe"
set "NINJA_BIN=C:\msys64\mingw64\bin\ninja.exe"
set "SEVENZ=C:\Program Files\7-Zip\7z.exe"

rem Strip the trailing backslash from %~dp0: a quoted "...\qgame\" would
rem escape the closing quote and swallow the rest of the cmake arguments.
set "ROOT=%~dp0"
if not "%ROOT:~-2%"==":\" if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
set "BUILD_DIR=%ROOT%\build-ui"
set "DIST_DIR=%ROOT%\dist\qgame_ui"
set "UI_DIR=%ROOT%\ui"
set "SFX_STUB=%ROOT%\tools\7zsfx\7zSD.sfx"
set "SFX_CFG=%ROOT%\tools\7zsfx\sfx_config.txt"
set "SFX_OUT=%ROOT%\dist\QGame.exe"

set "DO_CLEAN=0"
set "DO_DEPLOY=1"

:parse_args
if "%~1"=="" goto args_done
if /i "%~1"=="clean" (
  set "DO_CLEAN=1"
  shift
  goto parse_args
)
if /i "%~1"=="nodeploy" (
  set "DO_DEPLOY=0"
  shift
  goto parse_args
)
if /i "%~1"=="help" goto usage_ok
if /i "%~1"=="-h" goto usage_ok
if /i "%~1"=="--help" goto usage_ok
echo [error] unknown argument: %~1
goto usage_fail

:usage_ok
echo Usage: build.cmd [clean] [nodeploy]
echo   clean      delete build-ui and reconfigure from scratch
echo   nodeploy   skip deploy to dist and skip SFX packaging
exit /b 0

:usage_fail
echo Usage: build.cmd [clean] [nodeploy]
exit /b 1

:args_done

rem ---- check tools ----
for %%T in ("%CMAKE_BIN%" "%CTEST_BIN%" "%NINJA_BIN%" "%QT_MINGW_BIN%\g++.exe" "%QT_PREFIX%\bin\windeployqt.exe") do (
  if not exist "%%~T" (
    echo [error] tool not found: %%~T
    echo         please check the tool paths at the top of this script.
    exit /b 1
  )
)
if "%DO_DEPLOY%"=="1" (
  for %%T in ("%SEVENZ%" "%SFX_STUB%" "%SFX_CFG%") do (
    if not exist "%%~T" (
      echo [error] packaging file not found: %%~T
      echo         please check the tool paths at the top of this script.
      exit /b 1
    )
  )
)

rem Put the Qt toolchain (g++ 15.1, windeployqt, Qt DLLs) ahead of other g++ in PATH.
set "PATH=%QT_MINGW_BIN%;%QT_PREFIX%\bin;%PATH%"

rem ---- clean (optional) ----
if "%DO_CLEAN%"=="1" (
  if exist "%BUILD_DIR%" (
    echo [clean] removing %BUILD_DIR%
    rmdir /s /q "%BUILD_DIR%"
    if exist "%BUILD_DIR%" (
      echo [error] cannot remove %BUILD_DIR%, a process may be using it.
      exit /b 1
    )
  )
)

rem ---- 1) configure ----
echo.
echo [1/5] configuring CMake ...
"%CMAKE_BIN%" -S "%ROOT%" -B "%BUILD_DIR%" -G Ninja ^
  "-DCMAKE_BUILD_TYPE=Release" ^
  "-DCMAKE_CXX_COMPILER=%QT_MINGW_BIN:\=/%/g++.exe" ^
  "-DCMAKE_PREFIX_PATH=%QT_PREFIX:\=/%" ^
  "-DCMAKE_MAKE_PROGRAM=%NINJA_BIN:\=/%"
if errorlevel 1 goto fail

rem ---- 2) build ----
echo.
echo [2/5] building qgame_ui / qgame_server / tests ...
"%CMAKE_BIN%" --build "%BUILD_DIR%"
if errorlevel 1 goto fail

rem ---- 3) test ----
echo.
echo [3/5] running tests (ctest) ...
"%CTEST_BIN%" --test-dir "%BUILD_DIR%" --output-on-failure
if errorlevel 1 goto fail

rem ---- 4) deploy (full folder) ----
if not "%DO_DEPLOY%"=="1" (
  echo.
  echo [4/5] deploy skipped, nodeploy mode
  echo [5/5] SFX packaging skipped, nodeploy mode
  goto done
)

echo.
echo [4/5] deploying to %DIST_DIR% ...
if not exist "%DIST_DIR%" mkdir "%DIST_DIR%"
copy /y "%BUILD_DIR%\qgame_ui.exe" "%DIST_DIR%\qgame_ui.exe" >nul
if errorlevel 1 goto fail
copy /y "%BUILD_DIR%\qgame_server.exe" "%DIST_DIR%\qgame_server.exe" >nul
if errorlevel 1 goto fail
pushd "%DIST_DIR%"
"%QT_PREFIX%\bin\windeployqt.exe" --release --no-translations --no-system-d3d-compiler --no-opengl-sw --compiler-runtime --qmldir "%UI_DIR%" "%DIST_DIR%\qgame_ui.exe"
if errorlevel 1 (
  popd
  goto fail
)
popd

rem Remove stale AI payload from older builds (Node runtime / JS scripts are no longer used).
if exist "%DIST_DIR%\ai" (
  echo   removing stale AI runtime directory %DIST_DIR%\ai
  rmdir /s /q "%DIST_DIR%\ai"
)

rem ---- 5) build 7z self-extracting single file ----
echo.
echo [5/5] building self-extracting single file %SFX_OUT% ...
set "SFX_TMP=%TEMP%\qgame_sfx_build"
if exist "%SFX_TMP%" rmdir /s /q "%SFX_TMP%"
mkdir "%SFX_TMP%"
pushd "%DIST_DIR%"
"%SEVENZ%" a -t7z -mx=5 -bso0 -bsp0 -y -x!qgame_settings.ini "%SFX_TMP%\payload.7z" *
if errorlevel 1 (
  popd
  goto fail
)
popd
copy /b "%SFX_STUB%"+"%SFX_CFG%"+"%SFX_TMP%\payload.7z" "%SFX_OUT%" >nul
if errorlevel 1 goto fail
rmdir /s /q "%SFX_TMP%"
goto done

:done
echo.
echo ============================================================
echo  BUILD OK
echo    client folder : %DIST_DIR%\qgame_ui.exe
echo    single file   : %SFX_OUT%
echo    server        : %DIST_DIR%\qgame_server.exe
echo  Run: start qgame_server.exe 9000 first; then run QGame.exe
echo       (single file) or qgame_ui.exe inside the dist folder.
echo ============================================================
exit /b 0

:fail
echo.
echo [FAILED] build did not pass, see output above.
exit /b 1
