# Builds the 32-bit dinput8.dll proxy into .\build
$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'MSVC C++ tools not found' }
$root = $PSScriptRoot
New-Item -ItemType Directory -Force "$root\build" | Out-Null
$cmd = "`"$vs\VC\Auxiliary\Build\vcvarsall.bat`" x86 >nul && cd /d `"$root\build`" && " +
       "cl /nologo /O2 /W3 /EHsc /MT /LD `"$root\src\dllmain.cpp`" /Fe:dinput8.dll " +
       "/link /DEF:`"$root\src\dinput8.def`" user32.lib dxguid.lib"
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }
# release zip: the DLL, install notes and license
New-Item -ItemType Directory -Force "$root\dist" | Out-Null
$stage = "$root\build\release"
Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
New-Item -ItemType Directory $stage | Out-Null
Copy-Item "$root\build\dinput8.dll", "$root\INSTALL.txt" $stage
Copy-Item "$root\LICENSE" "$stage\LICENSE.txt"
Compress-Archive -Path "$stage\*" -DestinationPath "$root\dist\EmpireUnitControl.zip" -Force
Get-Item "$root\build\dinput8.dll", "$root\dist\EmpireUnitControl.zip"
