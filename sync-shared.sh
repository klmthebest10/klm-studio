#!/bin/sh
# salin berkas bersama ke tiap aplikasi desktop (dipanggil sebelum build)
cd "$(dirname "$0")"
for a in utc-acara utc-score klmcam; do cp shared/shell.js shared/qr.js shared/connect.js shared/preload.js $a/; mkdir -p $a/build; cp shared/installer.nsh $a/build/; done
