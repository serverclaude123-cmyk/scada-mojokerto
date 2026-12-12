@echo off
rem ================================================================
rem  PC#2 server SCADA: abaikan tombol power/sleep casing + matikan hibernate
rem  12 Des 2026. Event log menunjukkan sinyal "sleep/power button" masuk sendiri
rem  beberapa kali sehari (tombol/kabel PWR_SW casing bermasalah) -> PC shutdown
rem  atau hibernate macet lalu mati paksa. Server harus selalu hidup.
rem
rem  Jalankan: klik kanan -> Run as administrator.
rem  Mematikan PC tetap bisa lewat Start -> Power -> Shut down.
rem  Tombol power yang DITAHAN 4-5 detik tetap mematikan paksa (itu fungsi hardware).
rem
rem  Kembalikan seperti semula:
rem    powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS PBUTTONACTION 3
rem    powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS SBUTTONACTION 1
rem    powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS LIDACTION 1
rem    powercfg /setactive SCHEME_CURRENT
rem    powercfg /hibernate on
rem ================================================================
net session >nul 2>&1
if errorlevel 1 (
  echo.
  echo  HARUS dijalankan sebagai administrator: klik kanan file ini -^> Run as administrator.
  echo.
  pause
  exit /b 1
)

echo === Sebelum ===
powercfg /qh SCHEME_CURRENT SUB_BUTTONS PBUTTONACTION | findstr /C:"Current AC"
powercfg /qh SCHEME_CURRENT SUB_BUTTONS SBUTTONACTION | findstr /C:"Current AC"

rem 0 = Do nothing (AC = listrik PLN, DC = baterai/UPS laptop; diset dua-duanya)
for %%S in (PBUTTONACTION SBUTTONACTION LIDACTION) do (
  powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS %%S 0
  powercfg /setdcvalueindex SCHEME_CURRENT SUB_BUTTONS %%S 0
)
rem Tidak pernah sleep/hibernate otomatis
powercfg /setacvalueindex SCHEME_CURRENT SUB_SLEEP STANDBYIDLE 0
powercfg /setacvalueindex SCHEME_CURRENT SUB_SLEEP HIBERNATEIDLE 0
powercfg /setactive SCHEME_CURRENT
rem Hibernate mati total (sinyal sleep tidak bisa lagi memicu hibernate yang macet)
powercfg /hibernate off

echo.
echo === Sesudah (harus 0x00000000) ===
powercfg /qh SCHEME_CURRENT SUB_BUTTONS PBUTTONACTION | findstr /C:"Current AC"
powercfg /qh SCHEME_CURRENT SUB_BUTTONS SBUTTONACTION | findstr /C:"Current AC"
powercfg /qh SCHEME_CURRENT SUB_BUTTONS LIDACTION | findstr /C:"Current AC"
echo.
powercfg /a | findstr /I /C:"Hibernate"
echo.
echo Selesai. Tidak perlu restart.
pause
