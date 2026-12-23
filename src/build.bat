@echo off
setlocal
cd /d "%~dp0"
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo Failed to initialize MSVC environment.
    exit /b 1
)

rc /nologo /fo "%TEMP%\ClipboardFirstSaverNative.res" app.rc
if errorlevel 1 (
    echo Build failed: resource.
    exit /b 1
)

cl /nologo /std:c++17 /utf-8 /O2 /MT /EHsc /DUNICODE /D_UNICODE /Fo"%TEMP%\ClipboardFirstSaverNative.obj" main.cpp "%TEMP%\ClipboardFirstSaverNative.res" /Fe:"..\ClipboardFirstSaver.exe" /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED user32.lib gdi32.lib shell32.lib advapi32.lib comctl32.lib ole32.lib
if errorlevel 1 (
    echo Build failed.
    exit /b 1
)

del "%TEMP%\ClipboardFirstSaverNative.obj" >nul 2>nul
del "%TEMP%\ClipboardFirstSaverNative.res" >nul 2>nul
if exist "..\ClipboardFirstSaver.exe.manifest" del "..\ClipboardFirstSaver.exe.manifest" >nul 2>nul
echo Build succeeded: ..\ClipboardFirstSaver.exe
exit /b 0
