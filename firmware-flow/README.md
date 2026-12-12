# Gateway flow meter MV145 → Modbus TCP (ESP32 KhursLabs)

**Kenapa:** 4 Des 2026 terbukti MV145 (catu baterai saja) di bus RS485 PLC membuat semua VSD timeout.
Sekarang MV145 punya jalur RS485 **sendiri** ke ESP32 ini, dan FUXA membaca ESP32 lewat LAN.
PLC tidak lagi menyentuh flow meter (rev15: `%M91 = 0`; rev16 nanti menghapus device flow dari IOScanner).

```
MV145 (ID 4, 19200 8N1) --RS485--> Waveshare ESP32-S3-Relay-1CH --UART TTL--> KhursLabs ESP32-S3 (192.168.1.50) --LAN Modbus TCP :502--> FUXA (PC#2)
                                   (RS485 terisolasi + TVS,          (SERIAL 1 17/18)
                                    firmware-flow-ws/ = jembatan)
```
**12 Des 2026:** Waveshare dipasang di depan karena RS485-nya terisolasi (DC-DC B0505S + isolator digital
π131M31) dan diproteksi TVS SM712 + SMF12CA + PTC 0,5 A (skematik resmi). KhursLabs tidak punya proteksi itu.
Waveshare hanya meneruskan byte; semua logika Modbus tetap di KhursLabs. `LINK_VIA_WAVESHARE 0` di
`config.h` = kembali ke RS485 KhursLabs sendiri.

### Wiring Waveshare ↔ KhursLabs (kabel pendek di panel yang sama, maks. ±1 m)
| Waveshare | KhursLabs | Keterangan |
|---|---|---|
| VCC (DC 5V) | VOUT 5V **+** | Waveshare HANYA 5 V. VOUT 5V KhursLabs cukup (Waveshare < 0,5 A tanpa relay) |
| GND | VOUT 5V **−** | ground bersama (sisi RS485 Waveshare tetap terisolasi) |
| header IO1 (TX) | SERIAL 1 **18** | UART 3,3 V (urutan 17/18 boleh tertukar, auto-swap) |
| header IO2 (RX) | SERIAL 1 **17** | UART 3,3 V |
| A+ / B− | — | ke MV145 A / B. Terminasi 120 Ω Waveshare lewat jumper (default lepas) |

Header Waveshare urutannya GND / 3V3 / IO2 / IO1. **Pin 3V3 jangan disambung** ke mana pun.
Kalau 17/18 tertukar, firmware KhursLabs mencoba menukar TX/RX sendiri sesudah timeout (`[LINK]` di log serial).
Earth/PE panel ke kaki Earth proteksi Waveshare kalau ada titiknya (TVS SM712 dibuang ke Earth).

Diagnosa log USB Waveshare tiap 10 s: `ke MV145 N byte, dari MV145 M byte`.
N tetap 0 → tidak ada data dari KhursLabs (kabel UART). N naik tapi M 0 → MV145 tidak menjawab
(A/B tertukar, baud/ID MV145, baterai).

## Perilaku
- Membaca MV145 **sekali tiap 15 menit** (`READ_PERIOD_S 900`), pertama 10 s sesudah boot. Hemat baterai.
  Nilai flow MV145 = rata-rata sejak pembacaan Modbus terakhir, jadi tampil sebagai debit rata-rata 15 menit.
- Satu siklus = FC04 alamat 2 ×19 register + FC04 alamat 27 ×10 register. Gagal → coba ulang 3× (jeda 2 s).
- Gagal total → `comm_lost = 1`, nilai terakhir **tetap** ditampilkan; `age_s` terus naik.
- Server Modbus TCP port 502, slave ID bebas (FUXA pakai 1), FC03 dan FC04 sama isinya.
  Tulis (FC06/FC16) hanya ke reg 27 (periode, min 60 s) dan reg 30 (tulis 1 = baca sekarang).
- Ethernet mati > 10 menit → ESP32 restart sendiri.

## Peta register (0-based; 32-bit = word RENDAH dulu → tipe FUXA `Float32MLE` / `UInt32MLE`)
| Reg | Isi | Reg | Isi |
|---|---|---|---|
| 0-1 | flow l/s (float) | 17 | comm_ok (1 = pembacaan terakhir sukses) |
| 2-3 | flow % skala | 18 | comm_lost |
| 4-5 | kecepatan m/s | 19 | pipa kosong |
| 6-7 | flow (unit alat) | 20 | coil error |
| 8-9 | totalizer T+ (uint32) | 21 | alarm MIN |
| 10 | info T+ | 22 | alarm MAX |
| 11-12 | totalizer T− | 23 | umur data, detik (65535 = belum pernah terbaca) |
| 13 | info T− | 24 / 25 | jumlah baca sukses / gagal |
| 14 | flag MV145 (reg 20 alat) | 26 | kode error terakhir (1 timeout, 2 CRC, 3 frame, 100+n exception n) |
| 15 | baterai % | 27 | periode baca, s (**bisa ditulis**) |
| 16 | jumlah alarm | 28 / 29 / 30 | uptime menit / versi FW / baca-sekarang (**tulis 1**) |

Di FUXA (`fuxa/make_project_plc.js`) device **Flow ESP32** `192.168.1.50:502`; nama tag flow sama dengan dulu,
jadi tampilan dan riwayat DAQ tetap. Ada alarm `AL_FLOW_GW` kalau ESP32 tidak terhubung.

## Wiring lama (tanpa Waveshare, `LINK_VIA_WAVESHARE 0`)
- **RS485:** terminal A+/B− board → MV145 A/B (pasangan twisted, shield ke PE satu sisi saja).
  Kalau tidak ada jawaban sama sekali (`last_err = 1`), tukar A/B dulu.
  Terminasi 120 Ω hanya di dua ujung; jalur pendek satu slave biasanya tidak perlu.
- **Proteksi:** board ini tidak punya surge RS485. Pasang SPD RS485 **tegangan rendah** (data line, mis. 6–12 V)
  dengan PE ditanam benar, atau isolator RS485. Jangan pakai lagi SPD yang dulu membuat MV145 tidak terbaca.
- **Catu:** 24 VDC (atau 12 V sesuai label board) dari catu panel; LAN ke switch yang sama dengan PLC.
- Pin (sudah terbukti di board ini, lihat `include/config.h`): RS485 TX15/RX16 auto-direction,
  W5500 CS5 MOSI11 SCK12 MISO13 RST21, **INT −1 (polling)**.

## Compile & flash
Butuh PlatformIO (ada di PC#1, core di `C:\pio`; PC#2 belum ada).
```
cd firmware-flow
pio run
pio run -t upload --upload-port COMx
pio device monitor -b 115200
```
Waveshare sama: `cd firmware-flow-ws`, `pio run -t upload --upload-port COMy` (USB-C native; kalau port
tidak muncul, tahan BOOT sambil colok USB). Flash dua board **satu per satu** dengan hanya satu USB tercolok,
supaya tidak salah port.
Sebelum menimpa board yang dulu dipakai gateway VSD: backup flash dulu (`esptool read_flash`), lihat CLAUDE.md.
Log serial tiap 10 s: status Ethernet, umur data, jumlah sukses/gagal, error terakhir.

## Uji tanpa FUXA
Dari PC di LAN, baca holding 0..30 slave 1 di `192.168.1.50:502` (Modbus Poll / skrip PowerShell Read-Mb).
Tulis reg 30 = 1 untuk memaksa baca sekarang.
