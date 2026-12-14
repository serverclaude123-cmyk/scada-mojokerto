@echo off
rem ================================================================
rem  PC#2: BATALKAN pc2-tailscale-mtu.cmd (TS_DEBUG_MTU=1200 membuat Tailscale tidak mau start:
rem  "503 no backend", 14 Des 2026). Mengembalikan Tailscale ke setelan bawaan.
rem  Jalankan: klik kanan -> Run as administrator.
rem ================================================================
net session >nul 2>&1
if errorlevel 1 (
  echo.
  echo  HARUS dijalankan sebagai administrator: klik kanan file ini -^> Run as administrator.
  echo.
  pause
  exit /b 1
)
del /f /q "%ProgramData%\Tailscale\tailscaled-env.txt" 2>nul
reg delete HKLM\SYSTEM\CurrentControlSet\Services\Tailscale /v Environment /f 2>nul
reg query HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment /v TS_DEBUG_MTU >nul 2>&1 && reg delete "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment" /v TS_DEBUG_MTU /f
net stop Tailscale
net start Tailscale
echo Menunggu Tailscale tersambung lagi...
timeout /t 25 /nobreak >nul
"C:\Program Files\Tailscale\tailscale.exe" status
echo.
echo Kalau di atas muncul daftar perangkat (pc1monitor dst.), Tailscale sudah normal lagi.
pause
