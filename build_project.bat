@echo off
rem ==========================================================================================
rem  Cat Simulator - one-shot build driver (all paths relative to this file).
rem
rem    build_project.bat [/reexport] [/noexport] [/noworld] [/reimport] [/reimportcats] [/nogame] [/test] [/verify]
rem                      [/gfxaudit] [/rerender] [/lowmem] [/nolowmem]
rem
rem    Low-memory mode (automatic with 16 GB of RAM or less; force with /lowmem, turn off with /nolowmem): the world
rem    builder runs 2 shader compilers instead of one per core minus 3, and caps the memory of Unreal's parallel mesh
rem    builds at 3 GB, and the world builder's passes (below) stop at 40 percent of the RAM instead of half (CATSIM_LOWMEM=1).
rem    Slower, but it does not run the machine (and an integrated GPU sharing its RAM) out of memory.
rem
rem    1. Blender export   tools\export_to_unreal.py  (only when RawImports is missing, or /reexport).
rem                        Models\House\house_replica.blend is opened read-only and never saved.
rem                        A fresh export always implies /reimport: the world builder otherwise keeps the
rem                        content imported from the previous export and mixes it with the new manifests.
rem    2. UBT            CatSimulatorEditor (+ CatSimulator game target unless /nogame), Win64 Development.
rem    3. World builder    tools\ue_build_world.py in UnrealEditor-Cmd (skip with /noworld,
rem                        force a fresh Interchange import with /reimport, or of only the three cats from
rem                        Models\Cats with /reimportcats). Built in passes: building meshes leaves
rem                        memory behind that only the end of the editor process frees, so once a pass holds half
rem                        the RAM it saves its work and exits, and the next pass carries on in a fresh process.
rem    4. /test            runs the CatSim.* automation tests.
rem    5. /verify          runs the in-map gameplay verification (-CatVerify) and prints the report path.
rem    6. /gfxaudit        graphics audit: Cycles ground truth for every authored camera + three-cat showcases
rem                        (tools\graphics_audit\render_cycles_reference.py; only when missing or /rerender), the same
rem                        shots captured in game in Mode 1 (path tracer) and Mode 2 (Lumen HWRT), and the comparison
rem                        report UnrealCatSim\GraphicsAudit\Report\report.html (tools\graphics_audit\compare_audit.py).
rem
rem  Tool discovery: tools\find_tools.ps1  (UE5_ROOT, Launcher manifest, registry, standard paths;
rem  BLENDER_EXE, PATH, Program Files).
rem ==========================================================================================
setlocal EnableExtensions EnableDelayedExpansion

set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
set "PROJ_DIR=%ROOT%\UnrealCatSim"
set "UPROJECT=%PROJ_DIR%\CatSimulator.uproject"
set "LOGDIR=%ROOT%\tools\logs"
if not exist "%LOGDIR%" mkdir "%LOGDIR%"

set "DO_EXPORT=auto"
set "DO_WORLD=1"
set "DO_GAME=1"
set "DO_TEST=0"
set "DO_VERIFY=0"
set "DO_GFX=0"
set "DO_RERENDER=0"
set "CATSIM_REIMPORT="
set "CATSIM_REIMPORT_CATS="
set "LOWMEM=auto"
:parse
if "%~1"=="" goto parsed
if /i "%~1"=="/reexport" set "DO_EXPORT=1"
if /i "%~1"=="/noexport" set "DO_EXPORT=0"
if /i "%~1"=="/noworld"  set "DO_WORLD=0"
if /i "%~1"=="/reimport" set "CATSIM_REIMPORT=1"
if /i "%~1"=="/reimportcats" set "CATSIM_REIMPORT_CATS=1"
if /i "%~1"=="/nogame"   set "DO_GAME=0"
if /i "%~1"=="/test"     set "DO_TEST=1"
if /i "%~1"=="/verify"   set "DO_VERIFY=1"
if /i "%~1"=="/gfxaudit" set "DO_GFX=1"
if /i "%~1"=="/rerender" set "DO_RERENDER=1"
if /i "%~1"=="/lowmem"   set "LOWMEM=1"
if /i "%~1"=="/nolowmem" set "LOWMEM=0"
shift
goto parse
:parsed

rem ---------------------------------------------------------------- tool discovery
set "UE_ROOT="
set "BLENDER="
for /f "usebackq tokens=1,* delims==" %%A in (`powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\tools\find_tools.ps1"`) do set "%%A=%%B"
if not defined UE_ROOT (
    echo [build] ERROR: Unreal Engine 5.9 not found. Set UE5_ROOT to the folder that contains Engine\.
    exit /b 1
)
echo [build] Unreal Engine : %UE_ROOT%
if not defined BLENDER echo [build] Blender       : not found
if defined BLENDER echo [build] Blender       : "%BLENDER%"

set "UBT_BUILD=%UE_ROOT%\Engine\Build\BatchFiles\Build.bat"
set "UE_CMD=%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor-Cmd.exe"
set "UE_EDITOR=%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor.exe"

rem ---------------------------------------------------------------- memory mode
set "RAM_GB="
for /f "usebackq delims=" %%M in (`powershell -NoProfile -Command "[int][math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB)"`) do set "RAM_GB=%%M"
if "%LOWMEM%"=="auto" (
    set "LOWMEM=0"
    if defined RAM_GB if !RAM_GB! LEQ 16 set "LOWMEM=1"
)
set "UE_MEM_ARGS="
set "CATSIM_LOWMEM="
if "%LOWMEM%"=="1" (
    rem Unreal starts logical cores minus NumUnusedShaderCompilingThreads shader compile workers: leave all but 2 unused.
    rem Editor.AsyncAssetCompilationMaxMemoryUsage, in GB, makes the mesh builder lower its concurrency to stay under it.
    set /a SCW_UNUSED=NUMBER_OF_PROCESSORS-2
    if !SCW_UNUSED! LSS 0 set "SCW_UNUSED=0"
    rem the world builder passes stop at 40 percent of the RAM
    set "CATSIM_LOWMEM=1"
    set "UE_MEM_ARGS=-ini:Engine:[DevOptions.Shaders]:NumUnusedShaderCompilingThreads=!SCW_UNUSED!,[ConsoleVariables]:Editor.AsyncAssetCompilationMaxMemoryUsage=3"
    echo [build] Low-memory mode ^(!RAM_GB! GB RAM^): 2 shader compilers, mesh builds capped at 3 GB - slower, but stays in memory
) else (
    echo [build] Memory      : !RAM_GB! GB RAM - full-speed build ^(use /lowmem to build with less memory^)
)

rem ---------------------------------------------------------------- 1. Blender export
if "%DO_EXPORT%"=="auto" (
    set "DO_EXPORT=0"
    if not exist "%PROJ_DIR%\RawImports\Manifests\world_layout.json" set "DO_EXPORT=1"
)
if "%DO_EXPORT%"=="1" (
    if not defined BLENDER (
        echo [build] ERROR: Blender is required to export RawImports. Set BLENDER_EXE.
        exit /b 1
    )
    echo [build] Exporting scene assets from Blender ^(read-only^) ...
    "%BLENDER%" -b "%ROOT%\Models\House\house_replica.blend" --python "%ROOT%\tools\export_to_unreal.py" -- --steps all > "%LOGDIR%\export.log" 2>&1
    if errorlevel 1 (
        echo [build] ERROR: Blender export failed, see tools\logs\export.log
        exit /b 1
    )
    set "EXPORT_WARN=0"
    for /f "delims=" %%L in ('findstr /r /c:"^\[export .*WARN" "%LOGDIR%\export.log"') do set /a EXPORT_WARN+=1
    echo [build] Export finished with !EXPORT_WARN! warning^(s^) - log: tools\logs\export.log
    rem new GLBs must replace the previously imported meshes and materials (see header)
    set "CATSIM_REIMPORT=1"
    echo [build] Fresh export - the world builder will re-import every asset
) else (
    echo [build] RawImports present - skipping Blender export ^(use /reexport to force^)
)

rem ---------------------------------------------------------------- 2. UBT
echo [build] Compiling CatSimulatorEditor Win64 Development ...
call "%UBT_BUILD%" CatSimulatorEditor Win64 Development "-Project=%UPROJECT%" -WaitMutex -FromMsBuild > "%LOGDIR%\ubt_editor.log" 2>&1
if errorlevel 1 (
    echo [build] ERROR: editor build failed, see tools\logs\ubt_editor.log
    exit /b 1
)
call :report_warnings "%LOGDIR%\ubt_editor.log"
if "%DO_GAME%"=="1" (
    echo [build] Compiling CatSimulator Win64 Development ^(game target^) ...
    call "%UBT_BUILD%" CatSimulator Win64 Development "-Project=%UPROJECT%" -WaitMutex -FromMsBuild > "%LOGDIR%\ubt_game.log" 2>&1
    if errorlevel 1 (
        echo [build] ERROR: game build failed, see tools\logs\ubt_game.log
        exit /b 1
    )
    call :report_warnings "%LOGDIR%\ubt_game.log"
)

rem ---------------------------------------------------------------- 3. World builder
if "%DO_WORLD%"=="1" (
    echo [build] Building /Game/Maps/MainHouse7931 with tools\ue_build_world.py ...
    pushd "%PROJ_DIR%"
    rem The commandlet exit code counts Interchange's informational glTF material messages as errors;
    rem success is judged from the saved map and the builder report instead.
    call :world_builder
    popd
    if not exist "%PROJ_DIR%\Content\Maps\MainHouse7931.umap" (
        echo [build] ERROR: world builder did not save the map, see tools\logs\ue_build_world.log
        exit /b 1
    )
    findstr /c:"[CatBuild] DONE" "%LOGDIR%\ue_build_world.log" > nul
    if errorlevel 1 (
        rem the builder's own errors, e.g. meshes an import did not produce, so the cause shows in this window
        findstr /l /c:"[CatBuild] ERROR" /c:"[CatBuild] FAILED" "%LOGDIR%\ue_build_world.log"
        echo [build] ERROR: world builder did not finish, see tools\logs\ue_build_world.log
        exit /b 1
    )
    for /f "usebackq delims=" %%W in (`powershell -NoProfile -Command "(Get-Content '%LOGDIR%\ue_build_report.json' -Raw | ConvertFrom-Json).warnings.Count"`) do set "WB_WARN=%%W"
    echo [build] World builder finished with !WB_WARN! warning^(s^) - report: tools\logs\ue_build_report.json
)

rem ---------------------------------------------------------------- 4. Automation tests
if "%DO_TEST%"=="1" (
    echo [build] Running CatSim automation tests ...
    "%UE_CMD%" "%UPROJECT%" -ExecCmds="Automation RunTests CatSim; Quit" -TestExit="Automation Test Queue Empty" -unattended -nosplash -nullrhi -nosound -stdout > "%LOGDIR%\automation.log" 2>&1
    findstr /c:"Test Completed. Result={Fail" "%LOGDIR%\automation.log" > nul
    if not errorlevel 1 (
        echo [build] ERROR: automation tests failed, see tools\logs\automation.log
        exit /b 1
    )
    echo [build] Automation tests passed.
)

rem ---------------------------------------------------------------- 5. In-map verification
if "%DO_VERIFY%"=="1" (
    echo [build] Running in-map verification ^(DX12, ray tracing, path tracer captures^) ...
    "%UE_EDITOR%" "%UPROJECT%" /Game/Maps/MainHouse7931 -game -dx12 -windowed -ResX=1600 -ResY=1200 -CatVerify -CatVerifyQuit -unattended -nosplash -stdout > "%LOGDIR%\verify.log" 2>&1
    findstr /c:"CATSIM_VERIFY [FAIL]" "%LOGDIR%\verify.log"
    echo [build] Report: UnrealCatSim\Saved\VerificationRenders\verification_report.json
)

rem ---------------------------------------------------------------- 6. Graphics audit
if "%DO_GFX%"=="1" (
    if not defined BLENDER (
        echo [build] ERROR: Blender is required for the graphics audit. Set BLENDER_EXE.
        exit /b 1
    )
    set "NEED_REF=%DO_RERENDER%"
    if not exist "%PROJ_DIR%\GraphicsAudit\scenes.json" set "NEED_REF=1"
    if not exist "%PROJ_DIR%\GraphicsAudit\Reference\Cam_01_Ext_Front_House.png" set "NEED_REF=1"
    if "!NEED_REF!"=="1" (
        echo [build] Rendering Cycles ground truth ^(read-only .blend, ~25 min on GPU^) ...
        "%BLENDER%" -b "%ROOT%\Models\House\house_replica.blend" --python "%ROOT%\tools\graphics_audit\render_cycles_reference.py" -- --shots all > "%LOGDIR%\gfx_reference.log" 2>&1
        if errorlevel 1 (
            echo [build] ERROR: Cycles references failed, see tools\logs\gfx_reference.log
            exit /b 1
        )
    )
    echo [build] Capturing the audit shots in game ^(Mode 2 Lumen, Mode 1 path tracer^) - leave the game window alone ...
    "%UE_EDITOR%" "%UPROJECT%" /Game/Maps/MainHouse7931 -game -dx12 -windowed -ResX=1600 -ResY=1200 -CatVerify -CatGfxAudit -CatVerifyQuit -unattended -nosplash -stdout > "%LOGDIR%\gfx_game.log" 2>&1
    findstr /c:"CATSIM_VERIFY [FAIL]" "%LOGDIR%\gfx_game.log"
    "%BLENDER%" -b --factory-startup --python "%ROOT%\tools\graphics_audit\compare_audit.py" > "%LOGDIR%\gfx_compare.log" 2>&1
    if errorlevel 1 (
        echo [build] ERROR: comparison failed, see tools\logs\gfx_compare.log
        exit /b 1
    )
    echo [build] Graphics audit report: UnrealCatSim\GraphicsAudit\Report\report.html
)

echo [build] Done.
exit /b 0

:world_builder
rem Runs the world builder in passes (separate editor processes) until one ends without "[CatBuild] CONTINUE".
rem ue_build_world.log collects every pass. Each pass first writes its own log: shader compile workers that
rem outlive a pass keep its output file open, so the next pass could not write to the same file.
set "WB_PASS=0"
if exist "%LOGDIR%\ue_build_state.json" del "%LOGDIR%\ue_build_state.json"
del "%LOGDIR%\ue_build_world_pass*.log" > nul 2>&1
type nul > "%LOGDIR%\ue_build_world.log"
:world_pass
set /a WB_PASS+=1
set "CATSIM_PASS=!WB_PASS!"
set "WB_LOG=%LOGDIR%\ue_build_world_pass!WB_PASS!.log"
"%UE_CMD%" "%UPROJECT%" -run=pythonscript -script="%ROOT%\tools\ue_build_world.py" -unattended -nosplash -AllowCommandletRendering !UE_MEM_ARGS! -stdout -FullStdOutLogOutput > "!WB_LOG!" 2>&1
type "!WB_LOG!" >> "%LOGDIR%\ue_build_world.log"
findstr /c:"[CatBuild] CONTINUE" "!WB_LOG!" > nul
if errorlevel 1 exit /b 0
if !WB_PASS! GEQ 60 (
    echo [build] ERROR: the world builder is still not done after !WB_PASS! passes
    exit /b 0
)
echo [build]   pass !WB_PASS! reached its memory budget and saved its work - continuing in a fresh editor process
goto world_pass

:report_warnings
for /f "usebackq delims=" %%L in (`findstr /r /c:"warning [A-Z][A-Z]*[0-9]" /c:"error [A-Z][A-Z]*[0-9]" "%~1"`) do echo     %%L
exit /b 0
