@echo off
setlocal
cd /d "%~dp0"

set "PORT=COM10"
set "BAUD=921600"
if not "%~1"=="" set "PORT=%~1"
if not "%~2"=="" set "BAUD=%~2"

if "%~1"=="" (
    set /p "IN_PORT=Port COM al placii ESP32 [Enter = %PORT%]: "
    if not "%IN_PORT%"=="" set "PORT=%IN_PORT%"
)
if "%~2"=="" (
    set /p "IN_BAUD=Viteza baud (115200 / 460800 / 921600 / 1500000) [Enter = %BAUD%]: "
    if not "%IN_BAUD%"=="" set "BAUD=%IN_BAUD%"
)

set "BIN_DIR=bin"
if not exist "%BIN_DIR%\evoair_novadry_16.bin" set "BIN_DIR=build"
if not exist "%BIN_DIR%\evoair_novadry_16.bin" (
    echo [EROARE] Nu am gasit fisierele .bin nici in folderul bin\, nici in build\.
    pause
    exit /b 1
)

set "BOOT_BIN=%BIN_DIR%\bootloader.bin"
if not exist "%BOOT_BIN%" set "BOOT_BIN=%BIN_DIR%\bootloader\bootloader.bin"
set "PART_BIN=%BIN_DIR%\partition-table.bin"
if not exist "%PART_BIN%" set "PART_BIN=%BIN_DIR%\partition_table\partition-table.bin"
set "OTA_BIN=%BIN_DIR%\ota_data_initial.bin"
set "APP_BIN=%BIN_DIR%\evoair_novadry_16.bin"

set "PY=C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe"
if not exist "%PY%" set "PY=python"

"%PY%" -m esptool version >nul 2>&1
if errorlevel 1 (
    echo [INFO] esptool nu este instalat. Incerc instalarea automata ^(pip install esptool^)...
    "%PY%" -m pip install --quiet esptool
    if errorlevel 1 (
        echo [EROARE] Instaleaza Python 3 si ruleaza: pip install esptool
        pause
        exit /b 1
    )
)

echo.
echo ==================================================
echo   Evoair Novadry 16 Smart - Flash Firmware ESP32
echo   Folder: %BIN_DIR%\   Port: %PORT%   Baud: %BAUD%
echo ==================================================
echo.

for /f %%i in ('powershell -NoProfile -Command "[DateTimeOffset]::UtcNow.ToUnixTimeSeconds()"') do set "START_S=%%i"

"%PY%" -m esptool --chip esp32 -p %PORT% -b %BAUD% --before default-reset --after hard-reset write-flash --flash-mode dio --flash-freq 40m --flash-size 4MB 0x1000 "%BOOT_BIN%" 0x8000 "%PART_BIN%" 0xf000 "%OTA_BIN%" 0x20000 "%APP_BIN%"

set "EXIT_CODE=%ERRORLEVEL%"
for /f %%i in ('powershell -NoProfile -Command "[DateTimeOffset]::UtcNow.ToUnixTimeSeconds()"') do set "END_S=%%i"
set /a ELAPSED=END_S - START_S

echo.
if %EXIT_CODE%==0 (
    echo [OK] Scriere finalizata cu succes in %ELAPSED% secunde!
    echo Conecteaza telefonul la Wi-Fi "Evoair-Setup" pentru configurare.
) else (
    echo [EROARE] Scrierea a esuat ^(cod %EXIT_CODE%^) dupa %ELAPSED% secunde.
    echo Verifica portul COM in Device Manager sau incearca o viteza mai mica ^(ex. 115200^).
)
echo.
pause
