# Firmware KhursLabs → flow meter MV145 (Modbus TCP untuk FUXA)

Dipakai sejak 7 Des 2026. MV145 tidak lagi di bus RS485 PLC (membuat 4 VSD timeout, lapangan
4 Des 2026). Sekarang:

```
MV145 (ID 4, 19200 8N1) --RS485 + SPD--> Waveshare ESP32-S3-Relay-1CH (port terisolasi, jembatan)
  --UART 3,3 V--> KhursLabs SERIAL1 GPIO17/18 --LAN, Modbus TCP :502--> FUXA (PC#2)
```

**Rev 2 (8 Des 2026):** MV145 tidak lagi di port RS485 onboard (TX 15 / RX 16), tetapi lewat
jembatan Waveshare ke terminal SERIAL 1: `MB_TX_PIN 17`, `MB_RX_PIN 18`. Wiring, SPD, arde,
baud dan urutan commissioning: [`../firmware-bridge/README.md`](../firmware-bridge/README.md).
Tanpa jembatan (langsung ke port onboard) -> set `MB_TX_PIN 15`, `MB_RX_PIN 16`.

W5500 (INT -1, 8 MHz) dan IP statis 192.168.1.50 sama dengan `firmware/` lama yang terbukti di
board ini. Tidak ada MQTT, tidak ada `secrets.h`. Peta register Modbus TCP tidak berubah
(hanya `FW_REV` di alamat 112 jadi 2).

## Build & flash
```
cd firmware-flow
pio run                      # compile
pio run -t upload            # flash lewat USB-C (COM3 di PC kantor)
pio device monitor           # 115200
```
Compile bersih diuji 7 Des 2026 (rev 1) dan 8 Des 2026 (rev 2) di arduino-esp32 4.0.0
(RAM 10,2 %, flash 46,1 %).
**Belum pernah jalan di board.** Ingat backup flash dulu kalau isi board belum ada di repo
(lihat CLAUDE.md, `esptool read_flash`).

Log serial yang diharapkan:
```
[ETH] IP 192.168.1.50
[TCP] Modbus TCP server di port 502
[MV145] OK flow=180.25 l/s (...) T+=... batt=..% flags=0x....      <- +-20 s sesudah boot
[NET] eth=UP link=yes ip=192.168.1.50 klien=1 req=... | [MV145] comm=1 umur=...s berikut=...s
```
`[MV145] GAGAL err=1` = tidak ada balasan (TX/RX/GND kabel pendek ke Waveshare, A/B, ID, baud). `err=2` = CRC/format.
`err=10x` = exception Modbus n dari alat.

## Modbus RTU lewat USB-C (`USB_MODBUS_RTU 1`)
FUXA di PC yang mencolok board membaca lewat port COM USB: device **Modbus RTU**, port COMx,
115200 8N1, slave ID 1, FC03, alamat sama dengan tabel di bawah (100 COMM_OK, 40..49 data tes ABB).
Selama mode ini log serial **tidak** keluar di USB (pindah ke UART0). Untuk diagnosa pakai
`USB_MODBUS_RTU 0`. Jaringan (WiFi/Ethernet) tetap jalan berdampingan.

## Mode tes lewat WiFi (`NET_USE_WIFI 1`, default saat ini)
Untuk tes di PC kantor: board masuk WiFi kantor (DHCP), W5500 tidak dinyalakan. Salin
`include/wifi_secrets.example.h` -> `include/wifi_secrets.h` (di-gitignore) dan isi SSID/password.
IP muncul di log: `[WIFI] IP 192.168.18.x`. Modbus TCP, port dan peta register sama.
**Set `NET_USE_WIFI 0` untuk produksi** (Ethernet, IP statis 192.168.1.50).

## Mode tes dengan VSD ABB (`TEST_WITH_ABB_DRIVE 1`, default saat ini)
Untuk uji rantai Waveshare -> KhursLabs -> FUXA sebelum MV145 lapangan dipasang. Drive ABB
(ACS350 + FMBA-01 / ACS310 / ACS550) diberi ID = `MV145_ID` (4), 19200 8N1. Firmware membaca
FC03 par 0103..0111 -> bank **40..48** (40 freq 0,1 Hz, 41 arus 0,1 A, 44 DC bus V, 48 EXT REF1)
dan Status Word -> bank **49**, tiap 10 s. Bank 0..36 tetap 0. Log: `[TES-ABB] OK freq=...`.
**Set `TEST_WITH_ABB_DRIVE 0` lalu flash ulang sebelum dipasang ke MV145.**

## Jadwal baca
MV145 dicatu **baterai** → dibaca tiap **900 s** (`READ_PERIOD_S`), sama dengan PLC rev14.
Nilai flow MV145 = rata-rata sejak pembacaan terakhir → debit rata-rata 15 menit. Gagal → coba
lagi tiap 60 s. Kalau MV145 sudah dicatu 24 V, `READ_PERIOD_S` boleh diturunkan (mis. 10).

## Peta register Modbus TCP (unit ID 1, FC03 = FC04, alamat 0-based)
| Alamat | Isi |
|---|---|
| 0–36 | salinan mentah input register MV145 (alamat sama, word tinggi dulu). 2-3 flow %, 4-5 flow, 6-7 m/s, 8-9 T+, 10 T+ info, 14-15 T−, 20 flag 1/2, 27 baterai %, 34 jumlah alarm, 35-36 flow l/s |
| 100 | COMM_OK (pembacaan terakhir sukses, umur < 2×900+120 s) |
| 101 | COMM_LOST (sudah dicoba dan COMM_OK = 0) |
| 102 / 103 | pipa kosong (flag 2 b0) / coil error (flag 2 b1) |
| 104 / 105 | alarm MIN (flag 1 b7) / MAX (flag 1 b6) |
| 106 / 107 | detik sejak baca sukses / detik ke baca berikutnya |
| 108 / 109 / 110 | jumlah OK / jumlah gagal / kode error terakhir |
| 111 / 112 | uptime menit / revisi firmware |

Tulis ditolak (exception 01). Uji cepat dari PC#2 (Python + `pymodbus`, atau Modbus Poll:
TCP 192.168.1.50:502, ID 1, FC03, alamat 0, jumlah 113).

Catatan: selama satu pembacaan RS485 (maks ±6 s bila MV145 tidak menjawab) server TCP tidak
dilayani; FUXA bisa melihat satu-dua polling timeout tiap 15 menit. Itu wajar.
