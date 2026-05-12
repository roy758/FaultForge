@echo off
:: ESP32 Gateway - Start Mosquitto MQTT Broker
:: Run as Administrator (right-click -> Run as administrator)

set MOSQUITTO="C:\Program Files\Mosquitto\mosquitto.exe"
set CONF=%~dp0mosquitto.conf

echo [1/3] Stopping existing Mosquitto instance...
taskkill /F /IM mosquitto.exe >nul 2>&1
timeout /t 1 /nobreak >nul

echo [2/3] Checking config: %CONF%
if not exist %CONF% (
    echo [ERROR] Config file not found: tools\mosquitto.conf
    pause
    exit /b 1
)

echo [3/3] Starting Mosquitto on 0.0.0.0:1883 ...
%MOSQUITTO% -c %CONF% -v

if errorlevel 1 (
    echo [ERROR] Mosquitto failed to start. Make sure to run as Administrator.
    pause
)