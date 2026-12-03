param()
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) { throw 'vswhere not found: install Visual Studio with C++ tools' }
$installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$installation) { throw 'Visual Studio C++ toolset not found' }
$vcvars = Join-Path $installation 'VC\Auxiliary\Build\vcvars64.bat'
if (!(Test-Path -LiteralPath $vcvars)) { throw "not found: $vcvars" }

$bin = Join-Path $root 'bin'
$obj = Join-Path $root 'obj'
New-Item -ItemType Directory -Path $bin -Force | Out-Null
New-Item -ItemType Directory -Path $obj -Force | Out-Null

$flags = '/nologo /utf-8 /std:c++17 /EHsc /O2 /MT /D_CRT_SECURE_NO_WARNINGS /D_WINSOCK_DEPRECATED_NO_WARNINGS'
$bat = @(
    '@echo off',
    "call `"$vcvars`" >nul || exit /b 1",
    "cd /d `"$root`" || exit /b 1",
    "msbuild Server\Server.vcxproj /nologo /v:minimal /p:Configuration=Release /p:Platform=x64 /p:OutDir=..\bin\ /p:IntDir=..\obj\Server\ || exit /b 2",
    "cl $flags /Fe:bin\Client.exe /Fo:obj\ Client\main.cpp Client\CheckConnection.cpp Common\Tls.cpp ws2_32.lib || exit /b 3",
    'exit /b 0'
)
$batPath = Join-Path $obj 'build.bat'
Set-Content -LiteralPath $batPath -Value $bat -Encoding ascii

Write-Host '正在编译 ...'
& cmd /c $batPath
if ($LASTEXITCODE) { throw "编译失败，退出码 $LASTEXITCODE" }
Write-Host ''
Write-Host "编译完成: $bin\Server.exe  $bin\Client.exe"
