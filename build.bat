@echo off
setlocal
rem Builds foo_screendimmer.dll (x64).
rem Usage: build.bat <path-to-extracted-foobar2000-sdk> [platform-toolset]
rem The SDK static libraries are built automatically if missing.

set "SDK=%~1"
if "%SDK%"=="" (
  echo Usage: build.bat ^<path-to-extracted-foobar2000-sdk^> [platform-toolset]
  exit /b 1
)
set "TOOLSET=%~2"
if "%TOOLSET%"=="" set "TOOLSET=v143"

set "ROOT=%~dp0"
set "OUT=%ROOT%bin"
if not exist "%OUT%" mkdir "%OUT%"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
  echo Visual Studio Installer ^(vswhere.exe^) not found.
  exit /b 1
)
set "VSINSTALL="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL (
  echo Visual Studio C++ build tools not found.
  exit /b 1
)

call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
  echo Failed to initialize MSVC environment.
  exit /b 1
)

if not exist "%SDK%\pfc\x64\Release\pfc.lib" (
  set "MSBUILD=%VSINSTALL%\MSBuild\Current\Bin\amd64\MSBuild.exe"
  echo Building foobar2000 SDK static libraries...
  "%MSBUILD%" "%SDK%\pfc\pfc.vcxproj" /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=%TOOLSET% /m /v:m /nologo || exit /b 1
  "%MSBUILD%" "%SDK%\foobar2000\SDK\foobar2000_SDK.vcxproj" /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=%TOOLSET% /m /v:m /nologo || exit /b 1
  "%MSBUILD%" "%SDK%\foobar2000\foobar2000_component_client\foobar2000_component_client.vcxproj" /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=%TOOLSET% /m /v:m /nologo || exit /b 1
)

cl /nologo /std:c++20 /EHsc /O2 /MD /DNDEBUG /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /I "%SDK%\foobar2000" /I "%SDK%" /c "%ROOT%src\foo_screendimmer.cpp" /Fo:"%OUT%\foo_screendimmer.obj"
if errorlevel 1 exit /b 1

link /nologo /DLL /OUT:"%OUT%\foo_screendimmer.dll" "%OUT%\foo_screendimmer.obj" ^
  "%SDK%\foobar2000\foobar2000_component_client\x64\Release\foobar2000_component_client.lib" ^
  "%SDK%\foobar2000\SDK\x64\Release\foobar2000_SDK.lib" ^
  "%SDK%\pfc\x64\Release\pfc.lib" ^
  "%SDK%\foobar2000\shared\shared-x64.lib" ^
  dxva2.lib wbemuuid.lib ole32.lib oleaut32.lib user32.lib gdi32.lib advapi32.lib shell32.lib comctl32.lib shlwapi.lib dbghelp.lib uuid.lib
if errorlevel 1 exit /b 1

echo Built %OUT%\foo_screendimmer.dll
