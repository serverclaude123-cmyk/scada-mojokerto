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

// ---------- RS485 ke MV145 (Modbus RTU master) ----------
// UART1 TX 15 / RX 16, transceiver auto-direction (contoh resmi KhursLabs, terbukti 1 Nov 2026).
#define RS485_TX_PIN       15
#define RS485_RX_PIN       16
#define RS485_DE_PIN       -1
// Setelan MV145 yang terbaca di menu alat 4 Des 2026: ID 4, 19200, parity NO, reply delay 0, char timeout 2.
#define MB_BAUD            19200
#define MB_FORMAT          SERIAL_8N1
#define MV145_ID           4
#define MB_TIMEOUT_MS      1000        // PLC rev14 memakai 1 s untuk MV145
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
