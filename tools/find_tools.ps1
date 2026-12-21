# Cat Simulator - dynamic tool discovery (no hardcoded user paths).
# Prints   UE_ROOT=<dir>   and   BLENDER=<exe>   (empty when not found) for build_project.bat / run_game.bat.
#
# Unreal Engine 5.9 search order:
#   1. $env:UE5_ROOT
#   2. Epic Games Launcher manifest  %ProgramData%\Epic\UnrealEngineLauncher\LauncherInstalled.dat
#   3. Registry  HKLM\SOFTWARE\EpicGames\Unreal Engine\5.9 (InstalledDirectory)  and  HKCU\Software\Epic Games\Unreal Engine\Builds
#   4. Standard install folders on every fixed drive and under the current user's profile
# Blender search order:
#   1. $env:BLENDER_EXE   2. Get-Command blender   3. %ProgramFiles%\Blender Foundation\Blender *\blender.exe (newest)
param([string]$EngineVersion = "5.9")

$ErrorActionPreference = "SilentlyContinue"

function Test-UERoot([string]$Dir) {
    if ([string]::IsNullOrWhiteSpace($Dir)) { return $false }
    return (Test-Path (Join-Path $Dir "Engine\Build\BatchFiles\Build.bat")) -and
           (Test-Path (Join-Path $Dir "Engine\Binaries\Win64\UnrealEditor-Cmd.exe"))
}

function Find-UERoot {
    $candidates = New-Object System.Collections.Generic.List[string]
    if ($env:UE5_ROOT) { $candidates.Add($env:UE5_ROOT.TrimEnd('\', '/')) }

    $dat = Join-Path $env:ProgramData "Epic\UnrealEngineLauncher\LauncherInstalled.dat"
    if (Test-Path $dat) {
        $json = Get-Content $dat -Raw | ConvertFrom-Json
        foreach ($inst in $json.InstallationList) {
            if ($inst.AppName -eq "UE_$EngineVersion" -or $inst.InstallLocation -like "*UE_$EngineVersion*") {
                $candidates.Add($inst.InstallLocation)
            }
        }
    }

    $key = Get-ItemProperty "HKLM:\SOFTWARE\EpicGames\Unreal Engine\$EngineVersion"
    if ($key -and $key.InstalledDirectory) { $candidates.Add($key.InstalledDirectory) }
    $key = Get-ItemProperty "HKLM:\SOFTWARE\WOW6432Node\EpicGames\Unreal Engine\$EngineVersion"
    if ($key -and $key.InstalledDirectory) { $candidates.Add($key.InstalledDirectory) }
    $builds = Get-Item "HKCU:\Software\Epic Games\Unreal Engine\Builds"
    if ($builds) {
        foreach ($name in $builds.GetValueNames()) {
            $dir = $builds.GetValue($name)
            if ($name -eq $EngineVersion -or $dir -like "*$EngineVersion*") { $candidates.Add($dir) }
        }
    }

    $rel = @("Epic Games\UE_$EngineVersion", "Program Files\Epic Games\UE_$EngineVersion", "UnrealEngine\UE_$EngineVersion", "UE_$EngineVersion")
    if ($env:ProgramFiles) { $candidates.Add((Join-Path $env:ProgramFiles "Epic Games\UE_$EngineVersion")) }
    if ($env:USERPROFILE) { $candidates.Add((Join-Path $env:USERPROFILE "Epic Games\UE_$EngineVersion")) }
    foreach ($drive in [System.IO.DriveInfo]::GetDrives()) {
        if ($drive.DriveType -ne "Fixed" -or -not $drive.IsReady) { continue }
        foreach ($r in $rel) { $candidates.Add((Join-Path $drive.RootDirectory.FullName $r)) }
    }

    foreach ($c in $candidates) {
        if (Test-UERoot $c) { return (Resolve-Path $c).Path.TrimEnd('\') }
    }
    return ""
}

function Get-FolderVersion([string]$Name) {
    # "Blender 5.1" -> [version]5.1 ; anything unparsable sorts last
    if ($Name -match '(\d+)\.(\d+)') { return [version]("{0}.{1}" -f $Matches[1], $Matches[2]) }
    return [version]"0.0"
}

function Find-Blender {
    if ($env:BLENDER_EXE -and (Test-Path $env:BLENDER_EXE)) { return $env:BLENDER_EXE }
    $cmd = Get-Command blender -CommandType Application | Select-Object -First 1
    if ($cmd) { return $cmd.Source }
    $roots = @($env:ProgramFiles, ${env:ProgramFiles(x86)}) | Where-Object { $_ }
    foreach ($root in $roots) {
        $base = Join-Path $root "Blender Foundation"
        if (-not (Test-Path $base)) { continue }
        $found = Get-ChildItem $base -Directory | Where-Object { Test-Path (Join-Path $_.FullName "blender.exe") } |
            Sort-Object { Get-FolderVersion $_.Name } -Descending |
            Select-Object -First 1
        if ($found) { return (Join-Path $found.FullName "blender.exe") }
    }
    return ""
}

Write-Output ("UE_ROOT=" + (Find-UERoot))
Write-Output ("BLENDER=" + (Find-Blender))
