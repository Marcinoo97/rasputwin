@echo off
REM RasPutWin Live Driver, Config & Firmware Updater (Version: 1.1.0)
setlocal
set "SCRIPT_DIR=%~dp0"

set "DRV_DIR="
if exist "%SCRIPT_DIR%Drivers" set "DRV_DIR=%SCRIPT_DIR%Drivers"
if not defined DRV_DIR if exist "%SCRIPT_DIR%..\drivers_os" set "DRV_DIR=%SCRIPT_DIR%..\drivers_os"
if not defined DRV_DIR if exist "%SCRIPT_DIR%ga_bundle\drivers_os" set "DRV_DIR=%SCRIPT_DIR%ga_bundle\drivers_os"

if not defined DRV_DIR (
    echo ERROR: Could not find Drivers or drivers_os folder near %SCRIPT_DIR%
    exit /b 1
)

echo === Updating RasPutWin Drivers from %DRV_DIR% ===
pnputil /add-driver "%DRV_DIR%\*.inf" /subdirs /install

set "TOOLS_DIR="
if exist "%SCRIPT_DIR%Tools\rasputwin_config.exe" set "TOOLS_DIR=%SCRIPT_DIR%Tools"
if not defined TOOLS_DIR if exist "%SCRIPT_DIR%rasputwin_config.exe" set "TOOLS_DIR=%SCRIPT_DIR:~0,-1%"
if not defined TOOLS_DIR if exist "%SCRIPT_DIR%ga_bundle\tools\rasputwin_config.exe" set "TOOLS_DIR=%SCRIPT_DIR%ga_bundle\tools"

echo.
echo === Installing RasPutWin Tools ===
if defined TOOLS_DIR (
    if not exist "C:\Program Files\RasPutWin" mkdir "C:\Program Files\RasPutWin"
    if exist "%TOOLS_DIR%\rasputwin_config.exe" copy /Y "%TOOLS_DIR%\rasputwin_config.exe" "C:\Program Files\RasPutWin\rasputwin_config.exe" >nul
    if exist "%TOOLS_DIR%\rasputwin_diag.exe" copy /Y "%TOOLS_DIR%\rasputwin_diag.exe" "C:\Program Files\RasPutWin\rasputwin_diag.exe" >nul
)

set "FW_DIR="
if exist "%SCRIPT_DIR%Firmware\RPI_EFI.fd" set "FW_DIR=%SCRIPT_DIR%Firmware"
if not defined FW_DIR if exist "%SCRIPT_DIR%..\uefi\RPI_EFI.fd" set "FW_DIR=%SCRIPT_DIR%..\uefi"
if not defined FW_DIR if exist "%SCRIPT_DIR%ga_bundle\uefi\RPI_EFI.fd" set "FW_DIR=%SCRIPT_DIR%ga_bundle\uefi"

echo.
echo === Syncing RPI_EFI.fd to System ESP ===
if defined FW_DIR (
    mountvol S: /S >nul 2>&1
    if exist "S:\EFI" (
        if exist "%FW_DIR%\RPI_EFI.fd" copy /Y "%FW_DIR%\RPI_EFI.fd" "S:\RPI_EFI.fd" >nul
        if exist "%FW_DIR%\config.txt" copy /Y "%FW_DIR%\config.txt" "S:\config.txt" >nul
        if exist "%FW_DIR%\bcm2712-rpi-5-b.dtb" copy /Y "%FW_DIR%\bcm2712-rpi-5-b.dtb" "S:\bcm2712-rpi-5-b.dtb" >nul
        if exist "%FW_DIR%\bcm2712d0-rpi-5-b.dtb" copy /Y "%FW_DIR%\bcm2712d0-rpi-5-b.dtb" "S:\bcm2712d0-rpi-5-b.dtb" >nul
        mountvol S: /D >nul 2>&1
        echo Synced RPI_EFI.fd and DTBs onto ESP.
    )
)

echo.
echo === Renewing Ethernet DHCP ===
ipconfig /renew Ethernet >nul 2>&1

echo.
echo Done! Reboot once ("shutdown /r /t 0") to activate updated drivers and firmware.
endlocal
exit /b 0
