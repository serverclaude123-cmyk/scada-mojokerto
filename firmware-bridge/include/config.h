#pragma once
// ============================================================
//  KONFIGURASI Waveshare ESP32-S3-Relay-1CH -> jembatan RS485 <-> UART TTL
//  Board ini TIDAK paham Modbus: semua byte diteruskan apa adanya dua arah.
//  Modbus master tetap KhursLabs (firmware-flow/).
// ============================================================

// ---------- Sisi RS485 (port A+/B- terisolasi, SP3485 + isolator digital) ----------
// !! PIN BELUM TERVERIFIKASI DARI SKEMA !!  Sumber:
//   - Waveshare wiki ESP32-S3-Relay-6CH (keluarga yang sama): RS485 TXD GPIO17, RXD GPIO18.
//   - Artikel pihak ketiga (bisaioti.com) untuk 1CH: TX 17, RX 18, EN 21, relay 47.
//   - Wiki 1CH: arah RS485 "otomatis lewat hardware flow control" -> EN = pin RTS UART.
//   Skema resmi memang punya net RS485_TXD / RS485_RXD / RS485_EN (SP3485EN + isolator pi131M31),
//   tetapi pemetaan net -> GPIO hanya ada di gambar, belum dicek. CEK DI SKEMA SEBELUM FLASH:
//   https://files.waveshare.com/wiki/ESP32-S3-Relay-1CH/ESP32-S3-Relay-1CH-schematic.pdf
#define RS485_TX_PIN       17
#define RS485_RX_PIN       18
#define RS485_EN_PIN       21          // DE/RE SP3485 lewat RTS (mode RS485 half-duplex ESP-IDF).
                                       // -1 = transceiver arah-otomatis, UART biasa.
#define RS485_BAUD         19200       // = setelan MV145 (menu alat 4 Des 2026: 19200, parity NO)
#define RS485_FORMAT       SERIAL_8N1

// ---------- Sisi UART TTL ke KhursLabs (header IO1/IO2, 3,3 V) ----------
// Wiki 1CH: terminal "GPIO1" dan "GPIO2" = pin IO ESP32-S3 (tegangan 3,3 V).
// Silang: TX di sini -> RX KhursLabs (GPIO18), RX di sini <- TX KhursLabs (GPIO17).
#define LINK_TX_PIN        1           // IO1 -> KhursLabs GPIO18 (RX)
#define LINK_RX_PIN        2           // IO2 <- KhursLabs GPIO17 (TX)
#define LINK_BAUD          19200       // HARUS = MB_BAUD di firmware-flow/include/config.h
#define LINK_FORMAT        SERIAL_8N1

// Penerimaan UART "menyerahkan" byte ke loop setelah sekian karakter hening (RX timeout UART).
// 2 karakter < 3,5 karakter jeda antar-frame Modbus RTU -> satu frame diteruskan utuh dan rapat.
#define UART_RX_TIMEOUT_SYM 2

// ---------- Diagnosa ----------
// Lewat USB-C (115200): ketik 't' -> board ini sendiri mengirim FC04 ke MV145 dan mencetak hasilnya.
// Gunanya memisah masalah: kalau 't' OK tetapi KhursLabs GAGAL, masalahnya di kabel IO1/IO2/GND.
#define TEST_SLAVE_ID      4           // ID MV145
#define TEST_REG           2           // input register 0002 (flow %), 2 register
#define TEST_TIMEOUT_MS    1000
#define STAT_PERIOD_MS     10000       // cetak statistik tiap 10 s bila ada lalu lintas
