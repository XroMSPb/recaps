param(
    [ValidateSet('Win32', 'x64')]
    [string]$Platform = 'x64'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$install = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$install) { throw 'MSVC C++ build tools were not found.' }
$vcvars = Join-Path $install 'VC\Auxiliary\Build\vcvarsall.bat'
$arch = if ($Platform -eq 'Win32') { 'x86' } else { 'x64' }
$out = Join-Path $root "obj\tests\$Platform"
New-Item -ItemType Directory -Force -Path $out | Out-Null
$batch = Join-Path $out 'run.cmd'
@(
    '@echo off'
    ('call "{0}" {1} >nul' -f $vcvars, $arch)
    'if errorlevel 1 exit /b 1'
    'pushd "%~dp0"'
    ('cl /nologo /EHsc /std:c++17 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX "{0}\tests\reliability.cpp" "{0}\settings_ui.cpp" "{0}\indicator.cpp" "{0}\trayicon.cpp" "{0}\utils.cpp" /Fe:reliability.exe /link /SUBSYSTEM:CONSOLE user32.lib gdi32.lib advapi32.lib ole32.lib oleaut32.lib uuid.lib shlwapi.lib shell32.lib comdlg32.lib' -f $root)
    'if errorlevel 1 exit /b 1'
    'reliability.exe'
) | Set-Content -LiteralPath $batch -Encoding Ascii
& $batch
exit $LASTEXITCODE
