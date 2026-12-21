@echo off
rem Cat Simulator - launch /Game/Maps/MainHouse7931 in standalone game mode on DX12 (hardware ray tracing).
rem Extra arguments are passed through, e.g.  run_game.bat -windowed -ResX=1920 -ResY=1080
setlocal EnableExtensions
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
set "UE_ROOT="
for /f "usebackq tokens=1,* delims==" %%A in (`powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\tools\find_tools.ps1"`) do if "%%A"=="UE_ROOT" set "UE_ROOT=%%B"
if not defined UE_ROOT (
    echo [run] ERROR: Unreal Engine 5.9 not found. Set UE5_ROOT to the folder that contains Engine\.
    exit /b 1
)
if not exist "%ROOT%\UnrealCatSim\Content\Maps\MainHouse7931.umap" (
    echo [run] ERROR: map not built yet - run build_project.bat first.
    exit /b 1
)
start "" "%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor.exe" "%ROOT%\UnrealCatSim\CatSimulator.uproject" /Game/Maps/MainHouse7931 -game -dx12 %*
exit /b 0
