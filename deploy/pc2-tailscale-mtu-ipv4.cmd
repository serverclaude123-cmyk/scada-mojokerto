@echo off
rem ================================================================
rem  PC#2: perkecil MTU IPv4 adapter Tailscale menjadi 1200 (IPv6 tetap 1280, Tailscale TIDAK restart).
rem  14 Des 2026: jalur internet PC#2 -> PC#1 membuang paket > ~1330 byte di kabel; paket Tailscale
rem  penuh (MTU 1280) = ~1360 byte -> hilang, viewer PC#1 berputar / merayap.
rem  MTU IPv4 1200 -> TCP ke 100.x memakai segmen <= 1160 byte -> paket di kabel ~1240 byte -> lolos.
rem  (TS_DEBUG_MTU=1200 TIDAK boleh: Tailscale gagal start "no backend".)
rem
rem  Tailscale menyetel ulang MTU saat restart/boot -> tugas terjadwal "SCADA Tailscale MTU" memasang
rem  ulang tiap startup (+2 menit) dan tiap 30 menit.
rem
rem  Jalankan: klik kanan -> Run as administrator.
rem  Batalkan: schtasks /delete /tn "SCADA Tailscale MTU" /f
rem            netsh interface ipv4 set subinterface "Tailscale" mtu=1280
rem ================================================================
net session >nul 2>&1
if errorlevel 1 (
  echo.
  echo  HARUS dijalankan sebagai administrator: klik kanan file ini -^> Run as administrator.
  echo.
  pause
  exit /b 1
)
netsh interface ipv4 set subinterface "Tailscale" mtu=1200 store=active
schtasks /create /tn "SCADA Tailscale MTU" /ru SYSTEM /rl HIGHEST /sc onstart /delay 0002:00 /f /tr "netsh interface ipv4 set subinterface Tailscale mtu=1200 store=active"
schtasks /create /tn "SCADA Tailscale MTU 30m" /ru SYSTEM /rl HIGHEST /sc minute /mo 30 /f /tr "netsh interface ipv4 set subinterface Tailscale mtu=1200 store=active"
echo.
echo === MTU IPv4 (Tailscale harus 1200) ===
netsh interface ipv4 show subinterfaces | findstr /I "MTU Tailscale"
echo.
echo Selesai. Di PC#1: tutup lalu buka lagi shortcut SCADA Mojokerto.
pause
