# Jembatan RS485 Waveshare ESP32-S3-Relay-1CH (flow meter MV145)

Dipakai sejak 8 Des 2026. Port RS485 onboard KhursLabs **tidak** terisolasi dan tidak ada
proteksi surja; kabel MV145 10 m dari luar ruangan masuk lewat port RS485 Waveshare yang
terisolasi (B0505S + isolator digital + TVS SM712 + PTC + SP3485). Waveshare hanya
**meneruskan byte** dua arah. Modbus master tetap KhursLabs (`firmware-flow/`, rev 2).

```
MV145 (ID 4, 19200 8N1, baterai)
  │ A+/B-/GND
  ▼
SPD Helox RS-24V/2S  (di dekat MV145, PE ke bar arde lokal)
  │ kabel RS485 twisted pair + shield, ±10 m
  ▼
[ruang panel]  (opsional: SPD ke-2 di pintu masuk panel)
  ▼
Waveshare ESP32-S3-Relay-1CH   A+ / B- / SGND   (sisi terisolasi)
  │ IO1 (TX) / IO2 (RX) / GND   UART 3,3 V, kabel < 30 cm
  ▼
KhursLabs ESP32-S3  SERIAL1  GPIO18 (RX) / GPIO17 (TX) / GND
  │ LAN, Modbus TCP :502 (peta register tidak berubah)
  ▼
FUXA PC#2
```

## Wiring

### 1. MV145 → SPD → Waveshare (RS485)
| MV145 | SPD Helox (sisi lapangan → sisi terlindung) | Kabel 10 m | Waveshare |
|---|---|---|---|
| A / D+ / "+" | jalur 1 | pasangan twisted, kawat 1 | **A+** |
| B / D− / "−" | jalur 2 | pasangan twisted, kawat 2 | **B-** |
| GND / COM RS485 (kalau ada) | jalur referensi / lewat | kawat ke-3 | **SGND** (ground sisi terisolasi) |
| — | **PE SPD → bar arde**, kabel ≤ 0,5 m, lurus | shield: arde di **satu ujung saja** (sisi panel) | — |

- Penamaan A/B antarmerek tidak seragam. Kalau tidak ada balasan sama sekali, tukar A dan B
  (aman, tidak merusak).
- **SGND jangan disambung ke GND logika / GND KhursLabs.** Isolasi Waveshare hanya berguna bila
  sisi lapangan dan sisi logika tetap terpisah.
- Terminasi 120 Ω (jumper di Waveshare): kabel 10 m di 19200 baud **tidak butuh** terminasi.
  Biarkan **lepas**; pasang hanya bila log menunjukkan CRC salah berulang. Terminasi tanpa
  resistor bias bisa membuat jalur mengambang saat diam.
- SPD harus jenis untuk jalur data/sinyal (bukan SPD daya). Hubungkan sesuai label IN (lapangan)
  dan OUT (terlindung) di badan SPD.

### 2. Waveshare → KhursLabs (UART TTL 3,3 V, silang)
| Waveshare (header GPIO, 3,3 V) | KhursLabs terminal "SERIAL 1" |
|---|---|
| **IO1** = GPIO1 = TX jembatan | **GPIO18** = RX (U1RXD) |
| **IO2** = GPIO2 = RX jembatan | **GPIO17** = TX (U1TXD) |
| **GND** | **GND** |
| 3V3 | **jangan disambung** (dua regulator saling melawan) |

- Kabel ≤ 30 cm, jauh dari kabel daya/relay. Kedua board di panel yang sama.
- Kalau label TX/RX di casing KhursLabs terbalik dari tabel ini, tukar dua kabel IO1/IO2 atau
  tukar `MB_TX_PIN`/`MB_RX_PIN` di `firmware-flow/include/config.h`.

### 3. Catu
- Waveshare: **5 V DC** saja (terminal 5 V atau USB-C). Port RS485-nya dicatu isolasi onboard.
- KhursLabs: seperti sekarang.
- Relay Waveshare tidak dipakai; firmware tidak menyentuh pin relay.

## Baud / format (semua harus sama)
| Titik | Setelan | Di mana |
|---|---|---|
| MV145 | ID 4, 19200, parity NO (8N1) | menu alat (terbaca 4 Des 2026) |
| Waveshare sisi RS485 | `RS485_BAUD 19200`, `SERIAL_8N1` | `firmware-bridge/include/config.h` |
| Waveshare sisi UART | `LINK_BAUD 19200`, `SERIAL_8N1` | `firmware-bridge/include/config.h` |
| KhursLabs | `MB_BAUD 19200`, `SERIAL_8N1`, `MV145_ID 4` | `firmware-flow/include/config.h` |

Jembatan tidak mengubah apa pun di Modbus; kalau baud MV145 diganti, ubah ketiga baris tabel.

## ⚠ Sebelum flash: cek pin RS485 Waveshare di skema
Pin di `config.h` (TX 17, RX 18, EN 21 sebagai RTS) **belum diverifikasi dari skema resmi**:
dari sini skema PDF hanya terbaca teksnya (net `RS485_TXD`, `RS485_RXD`, `RS485_EN`, SP3485EN,
isolator π131M31), tanpa garis penghubungnya ke GPIO. Sumbernya: wiki Waveshare
ESP32-S3-Relay-6CH (TXD 17 / RXD 18) dan artikel pihak ketiga untuk 1CH (TX 17, RX 18, EN 21).
Buka https://files.waveshare.com/wiki/ESP32-S3-Relay-1CH/ESP32-S3-Relay-1CH-schematic.pdf, lihat
pin modul U2 yang berlabel `RS485_TXD`, `RS485_RXD`, `RS485_EN`, dan samakan dengan `config.h`.
Kalau `RS485_EN` ternyata tidak ke GPIO (arah otomatis), set `RS485_EN_PIN -1`.
Juga cek IO1/IO2 benar GPIO1/GPIO2.

## Build & flash
```
cd firmware-bridge
pio run
pio run -t upload        # USB-C Waveshare
pio device monitor       # 115200
```
Compile bersih 8 Des 2026 di arduino-esp32 4.0.0 (RAM 7,1 %, flash 25,1 %). **Belum pernah jalan
di board.** Board Waveshare baru, jadi tidak perlu backup flash (firmware pabrik ada di wiki).

## Commissioning (urut, supaya masalah terpisah)
1. **Waveshare saja ke MV145.** Monitor serial Waveshare, ketik `t`:
   - `[TEST] OK, CRC benar. flow % = ...` → kabel lapangan, SPD, pin RS485, baud **benar**.
   - `[TEST] GAGAL: tidak ada balasan` → tukar A/B; cek SPD (lihat catatan di bawah); cek pin.
   - `EXCEPTION n` → jalur benar, alat menolak register (bukan masalah kabel).
2. **Sambung IO1/IO2/GND ke KhursLabs**, flash `firmware-flow` rev 2. Tunggu ±20 s:
   - KhursLabs: `[MV145] OK flow=...` → selesai.
   - Waveshare: `[BRIDGE] KhursLabs->MV145 16 byte/2 frame | MV145->KhursLabs 68 byte/2 frame`.
   - KhursLabs `GAGAL err=1` dan Waveshare tidak menghitung byte KhursLabs->MV145 → TX/RX di
     kabel pendek tertukar, atau GND belum tersambung.
   - Waveshare menghitung kedua arah tapi KhursLabs `err=2` → baud UART beda di salah satu sisi.
3. FUXA: tidak ada perubahan (alamat 192.168.1.50:502, peta register sama).

**Catatan SPD:** 4 Des 2026 MV145 baru terbaca setelah SPD Helox di jalur RS485 **dilepas**.
Penyebabnya belum diketahui. Kalau langkah 1 gagal dengan SPD terpasang, coba sekali dengan SPD
dilewati (bypass) untuk memastikan; kalau langsung jalan, periksa arah IN/OUT, pasangan jalur,
dan tipe SPD (tegangan kerja / impedansi seri untuk RS485) sebelum dipasang lagi.
