@echo off
REM Mengembalikan aplikasi bawaan, animasi & screensaver seperti semula.
cd /d "%~dp0"
set ADB=adb
if exist platform-tools\adb.exe set ADB=platform-tools\adb.exe
set /p IP=IP box (kosongkan bila pakai kabel USB): 
if not "%IP%"=="" %ADB% connect %IP%:5555
%ADB% wait-for-device
for /f "usebackq eol=# tokens=1" %%p in ("daftar-nonaktif.txt") do %ADB% shell pm enable %%p >nul 2>&1
%ADB% shell settings put global window_animation_scale 1
%ADB% shell settings put global transition_animation_scale 1
%ADB% shell settings put global animator_duration_scale 1
%ADB% shell settings put global wifi_scan_always_enabled 1
%ADB% shell settings put global ble_scan_always_enabled 1
%ADB% shell settings put secure screensaver_enabled 1
%ADB% shell settings put global ota_disable_automatic_update 0
%ADB% shell device_config delete activity_manager max_cached_processes
%ADB% shell device_config set_sync_disabled_for_tests none
%ADB% shell cmd package set-home-activity com.google.android.tvlauncher/.MainActivity >nul 2>&1
echo Dipulihkan. Bila box masih membuka Layar TV Masjid saat menyala: tekan HOME di remote, pilih launcher lama, lalu "Selalu".
echo Menghapus aplikasinya sekalian: %ADB% uninstall com.klm.masjidtv
pause
