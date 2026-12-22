@echo off
rem Runs ONE application with Vulkan13Emu enabled. Nothing is installed: no registry
rem keys, no driver files. Close the application and the layer is gone.
rem usage: run-with-v13e.bat x64^|x86 "C:\path\app.exe" [up to 8 arguments]
setlocal
if "%~2"=="" (
    echo usage: %~nx0 x64^|x86 "C:\path\app.exe" [arguments]
    exit /b 1
)
set "V13E_DIR=%~dp0..\dist\%~1"
if not exist "%V13E_DIR%\VkLayer_Vulkan13Emu.dll" (
    echo VkLayer_Vulkan13Emu.dll not found in "%V13E_DIR%" - build and install it first, see docs\BUILD_WINDOWS.md
    exit /b 1
)
set "VK_LAYER_PATH=%V13E_DIR%"
set "VK_INSTANCE_LAYERS=VK_LAYER_V13E_compat"
if not defined V13E_LOG set "V13E_LOG=info"
if not defined V13E_LOG_FILE set "V13E_LOG_FILE=%~dp0..\v13e.log"
pushd "%~dp2"
"%~f2" %3 %4 %5 %6 %7 %8 %9
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
