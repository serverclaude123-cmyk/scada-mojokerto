# Gateway flow meter MV145 di Waveshare ESP32-S3-Relay-1CH (WiFi)

Rantai (12 Des 2026, KhursLabs tidak dipakai lagi):

```
ISOIL MV145 --RS485--> Waveshare ESP32-S3-Relay-1CH --WiFi (Modbus TCP :502)--> FUXA PC#2
 (ID 4, 19200 8N1)      RS485 terisolasi + TVS          IP statis 192.168.1.51
```

- Baca MV145 (FC04) tiap **900 s** (hemat baterai MV145), 4× percobaan. MV145 baterai biasanya
  tidak menjawab permintaan pertama (baru bangun), lalu menjawab permintaan kedua.
- Peta register Modbus TCP **sama dengan `firmware-flow/README.md`** (reg 0..30), ditambah
  **reg 31 = RSSI WiFi (dBm, int16)**. Slave id bebas (FUXA pakai 1).
- Tulis reg 27 = periode (detik, min 60); tulis reg 30 = 1 = baca sekarang.

## Wiring

| MV145 (board X003) | Waveshare (terminal RS485) |
|---|---|
| 23 = A | A+ |
| 24 = B | B− |
| 25 = 0V | GND RS485 (opsional) |

Daya Waveshare: **5 V** di terminal DC (atau USB-C). Relay GPIO47 tidak dipakai (dibiarkan mati).

## Build / flash

- `include/secrets.h` (TIDAK di-commit; salin dari `secrets.example.h`): SSID, password WiFi, password OTA.
- USB (pertama kali): `pio run -e waveshare-relay1ch-bridge -t upload --upload-port COM3`.
- Lewat WiFi (OTA) — env `ota` PlatformIO kadang mencoba mengunduh paket; lebih andal memanggil espota langsung:
  `C:\pio\penv\Scripts\python.exe C:\pio\packages\framework-arduinoespressif32\tools\espota.py -i 192.168.1.51 -p 3232 -a <OTA_PASS> -f .pio\build\waveshare-relay1ch-bridge\firmware.bin -r`

## Diagnosa

- Log: TCP **192.168.1.51 port 23** (mis. `telnet 192.168.1.51 23` atau skrip PowerShell TcpClient).
  Baris `[NET] wifi=... rssi=... | MV145 ok= err= last= age= next=` tiap 10 s.
  Ketik `t` = baca uji langsung ke MV145, `r` = jalankan siklus baca sekarang.
- Tes lapangan 12 Des 2026: pintu panel tertutup RSSI −34..−37 dBm, MV145 15/15 terbaca;
  baca pertama gateway: 208,03 l/s, 24,76 %, 0,876 m/s.
- WiFi putus > 10 menit -> ESP32 restart sendiri.
