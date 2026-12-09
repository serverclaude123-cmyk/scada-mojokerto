#pragma once
// ============================================================
//  KONFIGURASI board KhursLabs -> flow meter ISOIL MV145
//  Pin dan setelan W5500 sama persis dengan firmware/ (sudah terbukti di board ini, 1 Nov 2026).
// ============================================================

// ---------- Modbus RTU slave di port USB-C (untuk FUXA di PC yang mencolok board) ----------
// 1 = port USB (COM di Windows) menjadi Modbus RTU slave dengan peta register SAMA dengan Modbus TCP
//     (unit ID MBTCP_UNIT_ID, FC03/FC04). Log serial DIMATIKAN dari USB (pindah ke UART0 GPIO43/44)
//     supaya tidak mengacaukan frame. FUXA: device Modbus RTU, port COMx, 115200 8N1, slave 1.
//     Baud di USB CDC tidak berpengaruh, tetapi isi saja 115200.
// 0 = USB untuk log serial (normal).
#define USB_MODBUS_RTU     1
#define USB_RTU_GAP_MS     4           // hening sekian ms = akhir frame permintaan

// ---------- Pilih jaringan ----------
// 1 = WiFi STA (DHCP), W5500 tidak dinyalakan. Untuk tes di PC kantor (LAN kantor DHCP 192.168.18.x).
//     SSID/password di include/wifi_secrets.h (TIDAK di Git; salin dari wifi_secrets.example.h).
//     IP dari DHCP router -> lihat log serial "[WIFI] IP ...". FUXA memakai IP itu.
// 0 = Ethernet W5500 dengan IP di bawah (produksi, ruang pompa).
#define NET_USE_WIFI       1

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

// ---------- MODE TES: VSD ABB (ACS350/ACS310/ACS550) menggantikan MV145 ----------
// 1 = baca drive ABB dengan FC03 (drive ABB tidak punya input register FC04 seperti MV145):
//     par 0103..0111 (PDU 102, 9 reg) -> bank 40..48, Status Word (PDU 3) -> bank 49.
//     Bank 0..36 (data MV145) tetap 0, jadi angka flow di FUXA = 0, tetapi COMM_OK (100),
//     jumlah OK (108) dan umur data (106) membuktikan rantai Waveshare -> KhursLabs -> FUXA.
//     Drive: 9802 STD MODBUS, 5302 = MV145_ID (4), 5303 19,2 kb/s, 5304 8 NONE 1, 5305 ABB DRV LIM.
//     ACS350 butuh modul FMBA-01 untuk Modbus RTU.
// 0 = MV145 lapangan (normal). WAJIB dikembalikan ke 0 sebelum dipasang ke flow meter.
#define TEST_WITH_ABB_DRIVE 1

// ---------- Jadwal baca ----------
// MV145 di lapangan dicatu BATERAI. Konsumsi baterai naik dengan jumlah koneksi Modbus (manual),
// dan nilai flow = rata-rata sejak pembacaan terakhir. 900 s = debit rata-rata 15 menit, sama
// dengan PLC rev14. Kalau MV145 sudah dicatu 24 V (versi LLV), boleh diturunkan, mis. 10 s.
#if TEST_WITH_ABB_DRIVE
#define READ_PERIOD_S      10          // drive dicatu listrik, boleh sering
#else
#define READ_PERIOD_S      900
#endif
#define FIRST_READ_S       20          // pembacaan pertama +-20 s sesudah boot
#if TEST_WITH_ABB_DRIVE
#define RETRY_PERIOD_S     10
#else
#define RETRY_PERIOD_S     60          // sesudah gagal, coba lagi tiap 60 s (bukan tunggu 15 menit)
#endif
// COMM dianggap putus bila tidak ada pembacaan sukses selama ini (2 jadwal + cadangan).
#define STALE_AFTER_S      (2 * READ_PERIOD_S + 120)

// ---------- Modbus TCP server untuk FUXA ----------
#define MBTCP_PORT         502
#define MBTCP_UNIT_ID      1           // 0 = terima unit ID berapa pun; FUXA device memakai slave id 1
#define MBTCP_MAX_CLIENTS  4
#define MBTCP_IDLE_MS      120000UL    // putuskan klien yang diam 2 menit (FUXA polling tiap detik)
