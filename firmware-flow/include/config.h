#pragma once
// ============================================================
//  Gateway flow meter MV145 -> Modbus TCP (KhursLabs ESP32-S3 + W5500)
//  Latar belakang (4 Des 2026): MV145 (baterai saja) di bus RS485 PLC membuat semua VSD
//  timeout. Sekarang MV145 punya jalur RS485 sendiri ke ESP32 ini, dan FUXA membaca
//  ESP32 lewat LAN (Modbus TCP). PLC tidak lagi menyentuh flow meter (rev15: %M91 = 0).
// ============================================================

// ---------- Ethernet W5500 -- pin terbukti di board ini (firmware VSD, 1 Nov 2026) ----------
#define W5500_CS_PIN       5
#define W5500_MOSI_PIN     11
#define W5500_SCK_PIN      12
#define W5500_MISO_PIN     13
#define W5500_RST_PIN      21
#define W5500_INT_PIN      -1          // INT 47 di silkscreen SALAH -> mode polling (terbukti)
#define W5500_SPI_MHZ      8

// IP statis. 192.168.1.50 = alamat ESP32 lama (gateway VSD, sudah dipensiunkan).
#define STATIC_IP          192, 168, 1, 50
#define STATIC_GW          192, 168, 1, 1
#define STATIC_MASK        255, 255, 255, 0
#define STATIC_DNS         192, 168, 1, 1
#define HOSTNAME           "esp32-flow"

// ---------- RS485 ke MV145 (pin dari contoh resmi KhursLabs, terbukti dengan ACS310/ACS550) ----------
#define RS485_TX_PIN       15
#define RS485_RX_PIN       16
#define RS485_DE_PIN       -1          // transceiver auto-direction
// Setelan MV145 (dibaca dari software MCP 4 Des 2026): DVADD 4, MDBSP 19200, MDBPA NO,
// MDBDL 0 ms, MDBCT 2. Kalau setelan di alat diubah, ubah juga di sini.
#define MB_BAUD            19200
#define MB_FORMAT          SERIAL_8N1
#define MB_SLAVE_ID        4
#define MB_TIMEOUT_MS      1000        // longgar: MV145 baterai bisa lambat bangun
#define MB_FRAME_GAP_MS    10
#define MB_RETRIES         3           // percobaan per siklus baca sebelum dinyatakan gagal
#define MB_RETRY_GAP_MS    2000

// ---------- Jadwal baca ----------
// MV145 tanpa catu luar -> hemat baterai: dibaca sekali tiap 15 menit. Nilai flow MV145 =
// rata-rata sejak pembacaan Modbus terakhir, jadi hasilnya debit rata-rata 15 menit.
#define READ_PERIOD_S      900
#define FIRST_READ_S       10          // baca pertama 10 s sesudah boot
#define READ_PERIOD_MIN_S  60          // batas bawah kalau periode diubah lewat Modbus (reg 27)

// ---------- Modbus TCP server (dibaca FUXA) ----------
#define MBTCP_PORT         502
#define MBTCP_MAX_CLIENTS  3
#define MBTCP_IDLE_MS      60000       // klien diam > 60 s diputus

// Restart kalau Ethernet mati lama
#define ETH_DOWN_RESTART_MS (10UL * 60UL * 1000UL)

#define FW_VERSION         1
