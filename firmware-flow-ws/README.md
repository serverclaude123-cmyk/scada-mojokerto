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

## Relay = tombol power PC#2 + watchdog (FW 4)

PC#2 sering mati/hang tanpa orang di lokasi dan BIOS ITX-H81D tidak punya "Restore on AC Power Loss".
Relay CH1 (GPIO47) dipakai sebagai "jari" penekan tombol power.

| Waveshare relay | PC#2 motherboard |
|---|---|
| COM | PWR_SW (pin 1) — paralel dengan kabel tombol casing |
| NO | PWR_SW (pin 2) |
| NC | **kosong** (kalau dipakai, tombol power "tertekan" terus) |

Kabel 2 inti (1 pasang UTP), polaritas bebas, jangan sejalur dengan kabel daya VSD/motor.

Register tambahan (0-based):

| Reg | Isi |
|---|---|
| 32 | PC#2 hidup (1), tidak menjawab (0), belum dicek (2) |
| 33 | detik PC#2 tidak menjawab |
| 34 | watchdog aktif (rw, tersimpan di flash). **Default 0** |
| 35 | tulis 1 = tekan 0,5 s, 2 = tahan 6 s, 3 = tahan 6 s + tekan 0,5 s (manual, selalu boleh) |
| 36 | jumlah aksi relay sejak boot |
| 37 | status: 0 mati, 1 memantau, 2 tunggu setelah tekan, 3 tunggu boot, 4 menyerah, 5 LAN bermasalah, 6 relay sibuk |

Logika watchdog (cek tiap 30 s):
- PC#2 dianggap hidup bila ICMP ping, TCP 1881 (FUXA) atau TCP 1883 (Mosquitto) menjawab.
- Tidak menjawab ≥ 10 menit **dan** LAN sehat (PLC 192.168.1.113:502 atau router menjawab):
  1. tekan 0,5 s (menyalakan PC yang mati normal), tunggu 3 menit;
  2. masih mati → tahan 6 s (matikan paksa PC hang), jeda 10 s, tekan 0,5 s, beri 10 menit boot;
  3. langkah 2 maksimal 3× berturut-turut, lalu menyerah sampai PC hidup lagi.
- Tidak bertindak 5 menit pertama setelah Waveshare boot, dan tidak saat WiFi/LAN bermasalah.
- Maintenance PC#2 (sengaja dimatikan lama): matikan watchdog dulu (`wd off` / reg 34 = 0).

Perintah baris di TCP 23 (akhiri Enter): `status`, `press`, `hold`, `cycle`, `wd on`, `wd off`, `t`, `r`.

Commissioning setelah kabel terpasang: PC#2 dimatikan normal → `press` → PC harus menyala.
Lalu `wd on`. Pastikan PC#2 sudah menjalankan `deploy/pc2-abaikan-tombol-power.cmd`
(tekan singkat diabaikan Windows, jadi `press` tidak mematikan PC yang sedang hidup).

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
