; Izin Windows Firewall agar HP (APK/browser) & PC lain di WiFi bisa tersambung ke aplikasi ini.
; Dijalankan saat pemasangan (installer meminta izin Administrator).
!macro customInstall
  nsExec::Exec 'netsh advfirewall firewall delete rule name="${PRODUCT_NAME}"'
  nsExec::Exec 'netsh advfirewall firewall add rule name="${PRODUCT_NAME}" dir=in action=allow program="$INSTDIR\${APP_EXECUTABLE_FILENAME}" enable=yes profile=any'
!macroend
!macro customUnInstall
  nsExec::Exec 'netsh advfirewall firewall delete rule name="${PRODUCT_NAME}"'
!macroend
