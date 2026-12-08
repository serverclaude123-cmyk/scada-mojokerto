#pragma once
// ============================================================
//  KONFIGURASI board KhursLabs -> flow meter ISOIL MV145
//  Pin dan setelan W5500 sama persis dengan firmware/ (sudah terbukti di board ini, 1 Nov 2026).
// ============================================================

// ---------- Ethernet: W5500 (SPI) ----------
#define W5500_CS_PIN       5
#define W5500_MOSI_PIN     11
#define W5500_SCK_PIN      12
#define W5500_MISO_PIN     13
#define W5500_RST_PIN      21
#define W5500_INT_PIN      -1          // polling. INT 47 dari silkscreen SALAH (paket masuk tidak diproses)
#define W5500_SPI_MHZ      8

// IP: 1 = static, 0 = DHCP. FUXA (PC#2) memakai alamat ini -> fuxa/make_project_plc.js FLOW_ADDR.
#define USE_STATIC_IP      1
#define STATIC_IP          192, 168, 1, 50
#define STATIC_GW          192, 168, 1, 1
#define STATIC_MASK        255, 255, 255, 0
#define STATIC_DNS         8, 8, 8, 8
#define HOSTNAME           "khurslabs-flow"

// ---------- Jalur ke MV145 (Modbus RTU master) ----------
// Sejak 8 Des 2026 port RS485 onboard (TX 15 / RX 16) TIDAK dipakai. MV145 masuk lewat jembatan
// Waveshare ESP32-S3-Relay-1CH (port RS485 terisolasi, firmware-bridge/), lalu UART TTL 3,3 V
// ke terminal "SERIAL 1" board ini. GPIO17 = U1TXD, GPIO18 = U1RXD (IO MUX bawaan ESP32-S3).
// Kalau label di casing ternyata terbalik (tidak ada balasan sama sekali), tukar dua angka ini
// ATAU tukar dua kabelnya.
#define MB_TX_PIN          17          // -> IO2 Waveshare (RX jembatan)
#define MB_RX_PIN          18          // <- IO1 Waveshare (TX jembatan)
#define MB_DE_PIN          -1          // UART TTL: tidak ada arah. Arah RS485 diatur Waveshare.
// Cadangan: kembali ke port RS485 onboard tanpa jembatan -> TX 15, RX 16, DE -1.
// Setelan MV145 yang terbaca di menu alat 4 Des 2026: ID 4, 19200, parity NO, reply delay 0, char timeout 2.
#define MB_BAUD            19200       // = LINK_BAUD dan RS485_BAUD di firmware-bridge/
#define MB_FORMAT          SERIAL_8N1
#define MV145_ID           4
#define MB_TIMEOUT_MS      1000        // PLC rev14 memakai 1 s; jembatan menambah < 5 ms
#define MB_FRAME_GAP_MS    10
#define MB_RETRIES         2           // percobaan ulang per blok bila gagal

// Blok baca FC04 (input register, alamat PDU 0-based sesuai manual 145_IT_EN_IS):
//   blok A 0002..0020 (19 reg): flow %, flow, kecepatan, T+, P+, T-, P-, flag 1/2
//   blok B 0027..0036 (10 reg): baterai %, suhu, sensor test, jumlah alarm, flow l/s
// Sama dengan channel IOScanner PLC rev14 yang terbukti 4 Des 2026 (reg 0051 -> exception 2, tidak dibaca).
#define MV_BLK_A_START     2
#define MV_BLK_A_COUNT     19
#define MV_BLK_B_START     27
#define MV_BLK_B_COUNT     10

// ---------- Jadwal baca ----------
// MV145 di lapangan dicatu BATERAI. Konsumsi baterai naik dengan jumlah koneksi Modbus (manual),
// dan nilai flow = rata-rata sejak pembacaan terakhir. 900 s = debit rata-rata 15 menit, sama
// dengan PLC rev14. Kalau MV145 sudah dicatu 24 V (versi LLV), boleh diturunkan, mis. 10 s.
#define READ_PERIOD_S      900
#define FIRST_READ_S       20          // pembacaan pertama +-20 s sesudah boot
#define RETRY_PERIOD_S     60          // sesudah gagal, coba lagi tiap 60 s (bukan tunggu 15 menit)
// COMM dianggap putus bila tidak ada pembacaan sukses selama ini (2 jadwal + cadangan).
#define STALE_AFTER_S      (2 * READ_PERIOD_S + 120)

// ---------- Modbus TCP server untuk FUXA ----------
#define MBTCP_PORT         502
#define MBTCP_UNIT_ID      1           // 0 = terima unit ID berapa pun; FUXA device memakai slave id 1
#define MBTCP_MAX_CLIENTS  4
#define MBTCP_IDLE_MS      120000UL    // putuskan klien yang diam 2 menit (FUXA polling tiap detik)
