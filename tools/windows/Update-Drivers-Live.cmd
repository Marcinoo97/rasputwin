@echo off
REM RasPutWin Live Driver, Config & Firmware Updater (Version: 1.0.0)
setlocal
set "SCRIPT_DIR=%~dp0"
echo === Updating RasPutWin Drivers from %SCRIPT_DIR%Drivers ===
if exist "%SCRIPT_DIR%Drivers" (
    pnputil /add-driver "%SCRIPT_DIR%Drivers\*.inf" /subdirs /install
) else (
    echo ERROR: Could not find %SCRIPT_DIR%Drivers
    exit /b 1
)

echo.
echo === Installing RasPutWin Config ===
if exist "%SCRIPT_DIR%Tools\rasputwin_config.exe" (
    if not exist "C:\Program Files\RasPutWin" mkdir "C:\Program Files\RasPutWin"
    copy /Y "%SCRIPT_DIR%Tools\rasputwin_config.exe" "C:\Program Files\RasPutWin\rasputwin_config.exe" >nul
)

echo.
echo === Syncing RPI_EFI.fd to System ESP ===
mountvol S: /S >nul 2>&1
if exist "S:\EFI" (
    if exist "%SCRIPT_DIR%Firmware\RPI_EFI.fd" copy /Y "%SCRIPT_DIR%Firmware\RPI_EFI.fd" "S:\RPI_EFI.fd" >nul
    if exist "%SCRIPT_DIR%Firmware\config.txt" copy /Y "%SCRIPT_DIR%Firmware\config.txt" "S:\config.txt" >nul
    if exist "%SCRIPT_DIR%Firmware\bcm2712-rpi-5-b.dtb" copy /Y "%SCRIPT_DIR%Firmware\bcm2712-rpi-5-b.dtb" "S:\bcm2712-rpi-5-b.dtb" >nul
    mountvol S: /D >nul 2>&1
    echo Synced RPI_EFI.fd onto ESP.
)

echo.
echo === Renewing Ethernet DHCP ===
ipconfig /renew Ethernet

echo.
echo Done! Ethernet should have an IP now; reboot once ("shutdown /r /t 0") to bring up Wi-Fi POR in OOBE.
endlocal
