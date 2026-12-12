// ============================================================
//  Waveshare ESP32-S3-Relay-1CH: jembatan transparan RS485 <-> UART TTL
//
//  MV145 --RS485 (terisolasi, TVS)--> [Waveshare] --UART 3,3 V (header GND/3V3/IO2/IO1)--> KhursLabs SERIAL 1
//
//  Semua logika Modbus ada di KhursLabs (firmware-flow/). Board ini hanya meneruskan byte dua arah,
//  jadi tidak perlu tahu alamat/register MV145 dan tidak perlu diubah kalau peta register berubah.
//
//  Pin dari skematik resmi (ESP32-S3-Relay-1CH-schematic.pdf, tabel GPIO):
//    RS485 TXD1 = GPIO17, RXD1 = GPIO18, lewat isolator pi131M31 ke SP3485EN.
//    Arah RS485: GPIO21 = RS485_EN lewat isolator ke DE/RE. Wiki: "automatic control through main control
//    hardware flow" = UART ESP32 mode RS485 half-duplex dengan RTS = GPIO21 (dikendalikan hardware UART).
//    Relay CH1 = GPIO47 (dibiarkan mati). RTC PCF85063 di GPIO38/39/40 (tidak dipakai).
//    Header: IO1, IO2 = GPIO1, GPIO2 (3,3 V).
// ============================================================
#include <Arduino.h>
#include "driver/uart.h"

#define BAUD            19200          // HARUS sama dengan MDBSP MV145 dan MB_BAUD di firmware-flow
#define FORMAT          SERIAL_8N1     // MDBPA = NO
#define RS485_TX_PIN    17
#define RS485_RX_PIN    18
#define RS485_EN_PIN    21             // RTS UART -> DE/RE (half-duplex)
#define LINK_TX_PIN     1              // IO1 -> ke KhursLabs RX (sama dengan firmware bawaan "bridge rev 1")
#define LINK_RX_PIN     2              // IO2 <- dari KhursLabs TX
#define RELAY_PIN       47

static HardwareSerial& BUS = Serial1;   // ke MV145
static HardwareSerial& LINK = Serial2;  // ke KhursLabs
static uint32_t toBus = 0, toLink = 0, lastLog = 0;

void setup() {
  pinMode(RELAY_PIN, OUTPUT);
  digitalWrite(RELAY_PIN, LOW);
  Serial.begin(115200);
  BUS.setRxBufferSize(1024);
  LINK.setRxBufferSize(1024);
  BUS.begin(BAUD, FORMAT, RS485_RX_PIN, RS485_TX_PIN);
  BUS.setPins(RS485_RX_PIN, RS485_TX_PIN, -1, RS485_EN_PIN);   // RTS = DE
  if (!BUS.setMode(UART_MODE_RS485_HALF_DUPLEX)) Serial.println("[WS] setMode RS485 GAGAL");
  LINK.begin(BAUD, FORMAT, LINK_RX_PIN, LINK_TX_PIN);
  delay(500);
  Serial.printf("[WS] jembatan RS485(TX%d/RX%d/EN21) <-> UART(TX%d/RX%d) %d 8N1\n",
                RS485_TX_PIN, RS485_RX_PIN, LINK_TX_PIN, LINK_RX_PIN, BAUD);
}

static uint16_t crc16(const uint8_t* p, int n) {
  uint16_t c = 0xFFFF;
  while (n--) { c ^= *p++; for (int i = 0; i < 8; i++) c = (c & 1) ? (c >> 1) ^ 0xA001 : c >> 1; }
  return c;
}

// Ketik 't' di monitor USB: FC04 ID 4 reg 2 x2 langsung ke MV145 (tanpa KhursLabs)
static void selfTest() {
  uint8_t q[8] = {4, 0x04, 0x00, 0x02, 0x00, 0x02, 0, 0};
  uint16_t c = crc16(q, 6); q[6] = c & 0xFF; q[7] = c >> 8;
  while (BUS.available()) BUS.read();
  BUS.write(q, 8); BUS.flush();
  uint8_t r[64]; int n = 0; uint32_t t0 = millis();
  while (millis() - t0 < 1500 && n < (int)sizeof(r)) { if (BUS.available()) r[n++] = BUS.read(); }
  Serial.printf("[TEST] FC04 ID4 reg2 -> %d byte:", n);
  for (int i = 0; i < n; i++) Serial.printf(" %02X", r[i]);
  Serial.println(n >= 5 && crc16(r, n - 2) == (r[n - 2] | (r[n - 1] << 8)) ? "  CRC OK -> MV145 menjawab"
                 : n ? "  (CRC salah / tidak lengkap)" : "  GAGAL: tidak ada balasan (A/B, baud/ID MV145, baterai)");
}

// 's' = scan diagnosa: polaritas RTS (DE) normal/terbalik x baud x ID 1..10. Selesai -> kembali ke setelan normal.
static bool probe(uint8_t id) {
  uint8_t q[8] = {id, 0x04, 0x00, 0x02, 0x00, 0x02, 0, 0};
  uint16_t c = crc16(q, 6); q[6] = c & 0xFF; q[7] = c >> 8;
  while (BUS.available()) BUS.read();
  BUS.write(q, 8); BUS.flush();
  uint8_t r[32]; int n = 0; uint32_t t0 = millis();
  while (millis() - t0 < 400 && n < (int)sizeof(r)) { if (BUS.available()) r[n++] = BUS.read(); }
  if (n) { Serial.printf("    ID %u -> %d byte:", id, n); for (int i = 0; i < n; i++) Serial.printf(" %02X", r[i]); Serial.println(); }
  return n > 0;
}
static void scan() {
  const uint32_t bauds[] = {19200, 9600, 38400, 4800, 57600, 115200};
  for (int inv = 0; inv < 2; inv++) {
    uart_set_line_inverse(UART_NUM_1, inv ? UART_SIGNAL_RTS_INV : UART_SIGNAL_INV_DISABLE);
    for (uint32_t b : bauds) {
      BUS.updateBaudRate(b); delay(20);
      Serial.printf("[SCAN] RTS %s, %lu baud\n", inv ? "TERBALIK" : "normal", (unsigned long)b);
      for (uint8_t id = 1; id <= 10; id++) probe(id);
      probe(4); probe(4);   // MV145 baterai mungkin perlu dibangunkan
    }
  }
  uart_set_line_inverse(UART_NUM_1, UART_SIGNAL_INV_DISABLE);
  BUS.updateBaudRate(BAUD);
  Serial.println("[SCAN] selesai");
}

void loop() {
  if (Serial.available()) { int ch = Serial.read(); if (ch == 't') selfTest(); else if (ch == 's') scan(); }
  uint8_t buf[256];
  int n = LINK.available();
  if (n > 0) {
    n = LINK.read(buf, n > (int)sizeof(buf) ? sizeof(buf) : n);
    BUS.write(buf, n); toBus += n;
  }
  n = BUS.available();
  if (n > 0) {
    n = BUS.read(buf, n > (int)sizeof(buf) ? sizeof(buf) : n);
    LINK.write(buf, n); toLink += n;
  }
  if (millis() - lastLog > 10000) {
    lastLog = millis();
    // toBus naik tapi toLink tetap 0 -> MV145 tidak menjawab (A/B tertukar, baud/ID salah, kabel)
    // toBus tetap 0 -> tidak ada data dari KhursLabs (kabel UART / TX-RX tertukar)
    Serial.printf("[WS] ke MV145 %lu byte, dari MV145 %lu byte\n", (unsigned long)toBus, (unsigned long)toLink);
  }
}
