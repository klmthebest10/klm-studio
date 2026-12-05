# Layar TV Masjid — pasang ke banyak TV / Android box sekaligus + meringankan box.
# Dijalankan oleh PASANG-TV.bat. Tiap box: pasang aplikasi, beri nama TV & ruangan,
# nonaktifkan aplikasi bawaan yang tidak dipakai, matikan animasi/screensaver, batasi aplikasi latar,
# jadikan layar utama & buka otomatis. Semua bisa dikembalikan dengan pulihkan-box.bat.
param([string]$Root = $PSScriptRoot)
$ErrorActionPreference = 'Continue'
if (-not $Root) { $Root = (Get-Location).Path }
$Root = $Root.TrimEnd('\'); try { $Root = (Resolve-Path -LiteralPath $Root).Path.TrimEnd('\') } catch { }
Set-Location -LiteralPath $Root
$Host.UI.RawUI.WindowTitle = 'Layar TV Masjid - Pasang ke Android box (KLM)'
$log = "$Root\pasang-tv-log.txt"
function Info($t) { Write-Host $t -ForegroundColor Cyan; Add-Content $log $t }
function Ok($t) { Write-Host "  [OK] $t" -ForegroundColor Green; Add-Content $log "  [OK] $t" }
function Warn($t) { Write-Host "  [!] $t" -ForegroundColor Yellow; Add-Content $log "  [!] $t" }
Add-Content $log ("`n===== " + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss') + " =====")
$pkg = 'com.klm.masjidtv'
$act = "$pkg/com.sayyidinabilal.tv.MainActivity"   # komponen aplikasi Layar TV Masjid

# ---------- ADB ----------
Info '== Menyiapkan ADB'
$adb = $null
foreach ($c in @("$Root\platform-tools\adb.exe", "$Root\adb.exe")) { if (Test-Path $c) { $adb = $c; break } }
if (-not $adb) { $g = Get-Command adb -ErrorAction SilentlyContinue; if ($g) { $adb = $g.Source } }
if (-not $adb) {
  Write-Host '  Mengunduh Android platform-tools dari Google (sekali saja, ±7 MB)...'
  try {
    [Net.ServicePointManager]::SecurityProtocol = 'Tls12'
    Invoke-WebRequest 'https://dl.google.com/android/repository/platform-tools-latest-windows.zip' -OutFile "$Root\pt.zip" -UseBasicParsing
    Expand-Archive "$Root\pt.zip" -DestinationPath $Root -Force; Remove-Item "$Root\pt.zip"
    $adb = "$Root\platform-tools\adb.exe"
  } catch { Write-Host '  Gagal mengunduh platform-tools. Periksa internet PC.' -ForegroundColor Red; Read-Host 'Tekan Enter'; exit 1 }
}
& $adb start-server *> $null
Ok "ADB siap"

# ---------- APK terbaru (sekali untuk semua box) ----------
Info '== Mengambil aplikasi Layar TV Masjid terbaru'
$apk = "$Root\Layar-TV-Masjid.apk"; $loc = ''
try { $loc = (Get-Content "$Root\Layar-TV-Masjid.versi.txt" -Raw).Trim() } catch { }
try {
  [Net.ServicePointManager]::SecurityProtocol = 'Tls12'
  $rel = Invoke-RestMethod 'https://api.github.com/repos/klmthebest10/klm-studio/releases/latest' -UseBasicParsing -Headers @{ 'User-Agent' = 'klm-pasang-tv' }
  if (-not (Test-Path $apk) -or $rel.tag_name -ne $loc) {
    Write-Host '  Mengunduh aplikasi (±5 MB)...'
    Invoke-WebRequest 'https://github.com/klmthebest10/klm-studio/releases/latest/download/Layar-TV-Masjid.apk' -OutFile "$apk.new" -UseBasicParsing; Move-Item "$apk.new" $apk -Force
    Set-Content "$Root\Layar-TV-Masjid.versi.txt" $rel.tag_name; $loc = $rel.tag_name
  }
} catch { Warn 'Tidak bisa memeriksa versi terbaru, memakai APK yang ada di folder ini.' }
if (-not (Test-Path $apk)) { Write-Host '  File Layar-TV-Masjid.apk tidak ada & tidak bisa diunduh. Periksa internet PC.' -ForegroundColor Red; Read-Host 'Tekan Enter'; exit 1 }
Ok "Aplikasi $loc siap"

# ---------- alamat website masjid (sekali, disimpan di situs.txt) ----------
$situs = ''
try { $situs = (Get-Content "$Root\situs.txt" -TotalCount 1).Trim() } catch { }
if (-not $situs) {
  Write-Host ''
  $situs = (Read-Host 'Alamat website masjid Anda (mis. masjidku.com)').Trim()
  if ($situs) { Set-Content "$Root\situs.txt" $situs }
}
$situs = ($situs -replace '^https?://', '').TrimEnd('/')
if ($situs) { Ok "Website masjid: $situs (layar: https://$situs/tv/)" } else { Warn 'Alamat website kosong: isi nanti di layar TV saat aplikasi pertama dibuka.' }
$offList = @()
if (Test-Path "$Root\daftar-nonaktif.txt") { $offList = Get-Content "$Root\daftar-nonaktif.txt" }
elseif ($DEFAULT_OFF) { $offList = $DEFAULT_OFF -split "`n" }
$offList = $offList | ForEach-Object { $_.Trim() } | Where-Object { $_ -and -not $_.StartsWith('#') }

# ---------- cari box di jaringan (port ADB 5555) ----------
function Find-Boxes {
  $mine = Get-NetIPAddress -AddressFamily IPv4 | Where-Object { $_.IPAddress -match '^(192\.168\.|10\.|172\.(1[6-9]|2\d|3[01])\.)' }
  $c = @(); foreach ($m in $mine) { $pre = ($m.IPAddress -split '\.')[0..2] -join '.'; foreach ($n in 1..254) { $a = "$pre.$n"; if ($a -ne $m.IPAddress) { $c += $a } } }
  $c = $c | Select-Object -Unique; $found = @()
  Write-Host ("  Memindai " + $c.Count + " alamat...")
  for ($k = 0; $k -lt $c.Count; $k += 64) {
    $chunk = $c[$k..([Math]::Min($k + 63, $c.Count - 1))]
    $t = foreach ($a in $chunk) { $cl = New-Object Net.Sockets.TcpClient; [pscustomobject]@{ ip = $a; c = $cl; t = $cl.ConnectAsync($a, 5555) } }
    Start-Sleep -Milliseconds 800
    foreach ($x in $t) { if ($x.t.IsCompleted -and -not $x.t.IsFaulted -and $x.c.Connected) { $found += $x.ip }; $x.c.Close() }
  }
  return $found
}

# Salinan tampilan di dalam APK bisa lebih lama dari versi di situs. Setelah dibuka pertama kali,
# aplikasi mengunduh tampilan terbaru di latar; buka ulang sekali agar box langsung memakai versi terbaru.
function Fresh-Start([string]$serial) {
  Write-Host '  Mengunduh tampilan & pengaturan terbaru dari situs (±30 dtk)...'
  Start-Sleep 30
  & $adb -s $serial shell am force-stop $pkg *> $null
  & $adb -s $serial shell am start -n $act *> $null
  Start-Sleep 3
  Ok 'Aplikasi dibuka ulang dengan tampilan & pengaturan terbaru'
}

# ---------- satu box ----------
function Setup-Box([string]$serial, [string]$name, [string]$room, [bool]$lite = $true, [bool]$clean = $false) {
  function Sh([string]$c) { (& $adb -s $serial shell $c 2>$null) -join "`n" }
  function MemFree { $m = Sh 'cat /proc/meminfo'; if ($m -match 'MemAvailable:\s+(\d+)') { [int]($matches[1] / 1024) } else { 0 } }
  $model = Sh 'getprop ro.product.model'; $ver = Sh 'getprop ro.build.version.release'
  $before = MemFree
  Info "== Box: $model (Android $ver) [$serial] · $name $room"
  if ($clean) {
    # Mulai dari nol: hapus aplikasi lama beserta SEMUA datanya (salinan layar, cache, antrean offline, PIN LAN)
    & $adb -s $serial shell am force-stop $pkg *> $null
    & $adb -s $serial shell pm clear $pkg *> $null
    $u = (& $adb -s $serial uninstall $pkg 2>&1) -join ' '
    & $adb -s $serial shell pm trim-caches 999G *> $null
    if ($u -match 'Success') { Ok 'Aplikasi lama & seluruh datanya dihapus (mulai bersih)' } else { Ok 'Belum ada aplikasi lama (mulai bersih)' }
  }
  $r = (& $adb -s $serial install -r -g $apk 2>&1) -join ' '
  if ($r -match 'Success') { Ok 'Aplikasi terpasang' } else { Warn "Pemasangan: $r" }
  $inst = (Sh 'pm list packages') -split "`n" | ForEach-Object { $_.Trim() -replace '^package:', '' }
  if (-not $lite) {
    $sa = @('-s', $serial, 'shell', 'am', 'start', '-n', $act)
    if ($situs) { $sa += @('--es', 'url', "'" + ($situs -replace "'", '') + "'") }
    if ($name) { $sa += @('--es', 'name', "'" + ($name -replace "'", '') + "'") }
    if ($room) { $sa += @('--es', 'room', "'" + ($room -replace "'", '') + "'") }
    & $adb @sa *> $null
    Fresh-Start $serial
    Ok 'Mode pasang saja: pengaturan sistem box tidak diubah'
    return $true
  }
  $n = 0; foreach ($p in $offList) { if ($inst -contains $p) { & $adb -s $serial shell pm disable-user --user 0 $p *> $null; & $adb -s $serial shell am force-stop $p *> $null; $n++ } }
  Ok "$n aplikasi bawaan dinonaktifkan"
  foreach ($c in @(
    'settings put global window_animation_scale 0', 'settings put global transition_animation_scale 0', 'settings put global animator_duration_scale 0',
    'settings put system screen_off_timeout 2147483647', 'settings put secure sleep_timeout -1', 'settings put global stay_on_while_plugged_in 7',
    'settings put secure screensaver_enabled 0', 'settings put secure screensaver_activate_on_sleep 0', 'settings put secure screensaver_activate_on_dock 0',
    'settings put global wifi_sleep_policy 2', 'settings put global wifi_scan_always_enabled 0', 'settings put global ble_scan_always_enabled 0', 'settings put global wifi_networks_available_notification_on 0', 'cmd wifi force-low-latency-mode enabled', 'settings put global auto_time 1', 'settings put global ota_disable_automatic_update 1',
    'device_config set_sync_disabled_for_tests persistent', 'device_config put activity_manager max_cached_processes 8', 'settings put global cached_apps_freezer enabled')) { & $adb -s $serial shell $c *> $null }
  Ok 'Tanpa animasi & screensaver, layar selalu menyala, maks. 8 aplikasi di latar'
  & $adb -s $serial shell cmd package set-home-activity $act *> $null
  & $adb -s $serial shell appops set $pkg SYSTEM_ALERT_WINDOW allow *> $null
  & $adb -s $serial shell appops set $pkg RUN_IN_BACKGROUND allow *> $null
  & $adb -s $serial shell dumpsys deviceidle whitelist +$pkg *> $null
  & $adb -s $serial shell am set-standby-bucket $pkg active *> $null
  $hm = Sh 'cmd package resolve-activity --brief -c android.intent.category.HOME -a android.intent.action.MAIN | tail -1'
  if ($hm -match $pkg) { Ok 'Layar utama box = Layar TV Masjid (langsung tampil saat box menyala)' } else { Warn "Layar utama masih $hm — tekan HOME di remote, pilih Layar TV Masjid > Selalu" }
  $wv = @('com.google.android.webview', 'com.android.webview') | Where-Object { $inst -contains $_ }
  foreach ($p in @($pkg) + $wv) { & $adb -s $serial shell cmd package compile -m speed -f $p *> $null }
  & $adb -s $serial shell pm trim-caches 999G *> $null
  $sa = @('-s', $serial, 'shell', 'am', 'start', '-n', $act)
  if ($situs) { $sa += @('--es', 'url', "'" + ($situs -replace "'", '') + "'") }
    if ($name) { $sa += @('--es', 'name', "'" + ($name -replace "'", '') + "'") }
  if ($room) { $sa += @('--es', 'room', "'" + ($room -replace "'", '') + "'") }
  & $adb @sa *> $null
  Fresh-Start $serial
  Ok ("RAM bebas: $before MB -> " + (MemFree) + ' MB')
  return $true
}

# ---------- sambungkan satu alamat → serial ----------
function Connect-Box([string]$t) {
  if ($t) { $r = (& $adb connect $t 2>&1) -join ' '; Write-Host "  $r" }
  for ($i = 0; $i -lt 45; $i++) {
    $lines = (& $adb devices) -split "`n" | Select-Object -Skip 1 | Where-Object { $_ -match '\S' }
    foreach ($l in $lines) { $p = $l.Trim() -split '\s+'
      if ($p[1] -eq 'device' -and $p[0] -notmatch '^(emulator-|127\.0\.0\.1:|localhost:)' -and ((-not $t) -or $p[0] -eq $t) -and ($done -notcontains $p[0])) { return $p[0] } }
    if ($i % 5 -eq 0) { Write-Host '  Menunggu box / izin debugging di layar TV...' }; Start-Sleep 2
  }
  return $null
}
# Android 11+ "Wireless debugging": pasangkan dengan kode 6 digit (sekali per box)
function Pair-Box {
  Write-Host '  Di box: Opsi developer > Wireless debugging > "Pasangkan perangkat dengan kode pairing".' -ForegroundColor Yellow
  $pa = Read-Host '  Alamat pairing yang tampil (mis. 192.168.45.188:37421)'
  $code = Read-Host '  Kode pairing 6 digit'
  $r = (& $adb pair $pa $code 2>&1) -join ' '; Write-Host "  $r"
  if ($r -notmatch 'Success') { Warn 'Pairing gagal — cek alamat & kode (kode berganti tiap dibuka).'; return $null }
  Ok 'Pairing berhasil'
  $ca = Read-Host '  Alamat & port koneksi di layar Wireless debugging (mis. 192.168.45.188:41235)'
  return $ca
}
$done = @()

# ---------- mode daftar: tv-list.txt (tanpa pertanyaan) ----------
# Baris:  IP ; Nama TV ; Ruangan ; lengkap|pasang|bersih      (baris diawali # diabaikan)
#   bersih = hapus aplikasi lama + semua datanya dulu, lalu pasang lengkap dari nol
if (Test-Path "$Root\tv-list.txt") {
  Info '== Memakai daftar tv-list.txt'
  foreach ($ln in (Get-Content "$Root\tv-list.txt")) {
    $ln = $ln.Trim(); if (-not $ln -or $ln.StartsWith('#')) { continue }
    $c = $ln -split ';' | ForEach-Object { $_.Trim() }
    $t = $c[0]; if ($t -and $t -notmatch ':') { $t = "${t}:5555" }
    $serial = Connect-Box $t
    if (-not $serial) { Warn "Box $t tidak terhubung (cek IP & ADB/Network debugging)."; continue }
    $full = -not ($c.Count -gt 3 -and $c[3] -match '^pasang')
    $clean = ($c.Count -gt 3 -and $c[3] -match '^bersih')
    if (Setup-Box $serial $c[1] $c[2] $full $clean) { $done += $serial }
  }
  Info ("Selesai: " + $done.Count + " box dari tv-list.txt.")
  Write-Host "Catatan lengkap: $log"
  Start-Sleep 8
  exit 0
}

# ---------- loop banyak box ----------
Write-Host ''
Write-Host 'Di tiap box: Pengaturan > Tentang > klik "Build" 7x > Opsi developer > aktifkan USB debugging' -ForegroundColor Yellow
Write-Host 'dan (untuk Wi-Fi) "ADB/Network debugging". Bila muncul "Izinkan debugging?" di TV, pilih Selalu > OK.' -ForegroundColor Yellow
while ($true) {
  Write-Host ''
  $ip = Read-Host 'IP box (mis. 192.168.45.188) · CARI = cari otomatis · PAIR = Wireless debugging (kode) · kosong = kabel USB · SELESAI'
  if ($ip -match '^(selesai|s|q|exit)$') { break }
  $targets = @()
  if ($ip -match '^pair$') { $ca = Pair-Box; if (-not $ca) { continue }; $targets = @($ca) }
  elseif ($ip -match '^cari$') {
    $f = Find-Boxes; if (-not $f) { Warn 'Tidak ada box dengan ADB jaringan aktif ditemukan.'; continue }
    Ok ('Ditemukan: ' + ($f -join ', ')); $targets = $f | ForEach-Object { "${_}:5555" }
  } elseif ($ip) { if ($ip -notmatch ':') { $ip = "${ip}:5555" }; $targets = @($ip) } else { $targets = @('') }
  foreach ($t in $targets) {
    $serial = Connect-Box $t
    if (-not $serial) { Warn "Box $t tidak terhubung (cek IP/kabel & izin debugging)."; continue }
    $model = (& $adb -s $serial shell getprop ro.product.model) -join ''
    Write-Host "  Box ditemukan: $model [$serial]" -ForegroundColor Green
    $name = Read-Host '  Nama TV (mis. TV Mihrab, TV Serambi)'
    $room = Read-Host '  Ruangan (mis. Lantai 1, Aula) - boleh kosong'
    $md = Read-Host '  Ringankan box juga? (Y = pasang + ringankan, n = pasang aplikasi saja)'
    $cl = Read-Host '  Hapus aplikasi lama & semua datanya dulu (mulai bersih)? (y/N)'
    if (Setup-Box $serial $name $room ($md -ne 'n' -and $md -ne 'N') ($cl -eq 'y' -or $cl -eq 'Y')) { $done += $serial }
    $rb = Read-Host '  Mulai ulang box ini sekarang? (Y/n)'
    if ($rb -ne 'n' -and $rb -ne 'N') { & $adb -s $serial reboot; Ok 'Box dimulai ulang — layar masjid tampil sendiri setelah menyala.' }
  }
}
Write-Host ''
Info ("Selesai: " + $done.Count + " box. Lihat & atur semua TV di aplikasi Admin (https://$situs/tv/admin.html) > TV & Perangkat.")
Write-Host "Catatan lengkap: $log"
Read-Host 'Tekan Enter untuk menutup'
