// Membuat satu file "klik sekali": Pasang-Layar-TV-Masjid.bat (skrip PowerShell + daftar aplikasi bawaan di dalamnya).
// node masjid-tv/tools/buat-bat.mjs [folder-keluaran]
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
const dir = path.dirname(fileURLToPath(import.meta.url));
const out = path.resolve(process.argv[2] || path.join(dir, '..', '..'));
const ps = fs.readFileSync(path.join(dir, 'pasang-tv.ps1'), 'utf8').replace(/^﻿/, '').replace(/\r\n/g, '\n');
const off = fs.readFileSync(path.join(dir, 'daftar-nonaktif.txt'), 'utf8').replace(/\r\n/g, '\n').replace(/'@/g, "'");
const nl = ps.indexOf('\n', ps.indexOf('param('));
const body = ps.slice(0, nl + 1) + "$DEFAULT_OFF = @'\n" + off.trimEnd() + "\n'@\n" + ps.slice(nl + 1);
const bat = ['@echo off',
  'REM ================================================================',
  'REM  LAYAR TV MASJID - PASANG KE ANDROID BOX (klik dua kali)',
  'REM  Memasang aplikasi Layar TV Masjid ke Android box lewat ADB (Wi-Fi atau kabel USB),',
  'REM  menjadikannya LAYAR UTAMA box (langsung tampil saat box menyala), mengisi alamat',
  'REM  website masjid, memberi nama TV & ruangan, dan meringankan box.',
  'REM  Banyak box tanpa pertanyaan: buat tv-list.txt di folder yang sama, tiap baris:',
  'REM      192.168.1.21;TV Mihrab;Lantai 1;lengkap',
  'REM      192.168.1.22;TV Serambi;Teras;pasang     (pasang = aplikasi saja)',
  'REM      192.168.1.23;TV Aula;Belakang;bersih     (bersih = hapus app lama + datanya dulu)',
  'REM  Alamat website disimpan di situs.txt. ADB & aplikasi terbaru diunduh otomatis.',
  'REM  Catatan: pasang-tv-log.txt',
  'REM ================================================================',
  'cd /d "%~dp0"',
  'powershell -NoProfile -ExecutionPolicy Bypass -Command "$f=[IO.File]::ReadAllText(\'%~f0\',[Text.Encoding]::UTF8);$i=$f.IndexOf(\'#\'+\'#PS#\'+\'#\');& ([scriptblock]::Create($f.Substring($i))) -Root \'%~dp0.\'"',
  'pause',
  'exit /b',
  '##PS##', body].join('\n').replace(/\n/g, '\r\n');
fs.writeFileSync(path.join(out, 'Pasang-Layar-TV-Masjid.bat'), bat);
fs.copyFileSync(path.join(dir, 'PETUNJUK.txt'), path.join(out, 'Petunjuk-Pasang-Layar-TV-Masjid.txt'));
console.log('Pasang-Layar-TV-Masjid.bat', (bat.length / 1024).toFixed(1), 'KB');
