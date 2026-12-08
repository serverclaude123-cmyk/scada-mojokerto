// Waveshare ESP32-S3-Relay-1CH: jembatan transparan RS485 (MV145) <-> UART TTL 3,3 V (KhursLabs SERIAL1).
//
//   MV145 --RS485 10 m, SPD Helox--> [A+/B- Waveshare, terisolasi] --Serial1-- ESP32-S3 --Serial2--
//   [IO1/IO2] --kabel pendek < 30 cm--> KhursLabs GPIO17/18 (Modbus RTU master, firmware-flow/)
//
// Board ini tidak mengurai Modbus. Byte yang masuk di satu sisi langsung ditulis ke sisi lain.
// Arah RS485 (DE/RE) diatur hardware UART lewat pin RTS (UART_MODE_RS485_HALF_DUPLEX), bukan
// lewat digitalWrite, jadi DE turun tepat setelah bit stop terakhir.
#include <Arduino.h>
#include "config.h"

#define FW_REV 1

static HardwareSerial& BUS  = Serial1;   // RS485 ke MV145
static HardwareSerial& LINK = Serial2;   // UART TTL ke KhursLabs

static uint32_t bytesToBus = 0, bytesToLink = 0, framesToBus = 0, framesToLink = 0;
static bool testing = false;

static uint16_t crc16(const uint8_t* d, size_t n) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

// Salin semua byte yang tersedia dari src ke dst. Return jumlah byte.
static size_t pump(HardwareSerial& src, HardwareSerial& dst) {
  uint8_t buf[256];
  size_t total = 0;
  int n;
  while ((n = src.available()) > 0) {
    if (n > (int)sizeof(buf)) n = sizeof(buf);
    n = src.readBytes(buf, n);
    if (n <= 0) break;
    dst.write(buf, n);
    total += n;
  }
  return total;
}

// Uji langsung dari board ini ke MV145 (tanpa KhursLabs). Bridge berhenti selama uji.
static void selfTest() {
  testing = true;
  uint8_t req[8] = {TEST_SLAVE_ID, 0x04, 0, TEST_REG, 0, 2, 0, 0};
  uint16_t c = crc16(req, 6);
  req[6] = c & 0xFF;
  req[7] = c >> 8;
  while (BUS.available()) BUS.read();
  BUS.write(req, sizeof(req));
  BUS.flush();

  uint8_t buf[16];
  size_t n = 0;
  uint32_t t0 = millis();
  while (millis() - t0 < TEST_TIMEOUT_MS && n < 9) {
    while (BUS.available() && n < sizeof(buf)) buf[n++] = BUS.read();
    delay(1);
  }
  Serial.printf("[TEST] kirim FC04 ID %u reg %u -> terima %u byte:", TEST_SLAVE_ID, TEST_REG, (unsigned)n);
  for (size_t i = 0; i < n; i++) Serial.printf(" %02X", buf[i]);
  Serial.println();
  if (n == 0) {
    Serial.println("[TEST] GAGAL: tidak ada balasan (A/B tertukar? ID/baud MV145? SPD? pin RS485 di config.h?)");
  } else if (n >= 5 && (buf[1] & 0x80)) {
    Serial.printf("[TEST] MV145 menjawab EXCEPTION %u -> kabel & baud BENAR\n", buf[2]);
  } else if (n >= 9 && crc16(buf, 7) == (uint16_t)(buf[7] | (buf[8] << 8))) {
    uint32_t u = ((uint32_t)buf[3] << 24) | ((uint32_t)buf[4] << 16) | ((uint32_t)buf[5] << 8) | buf[6];
    float f;
    memcpy(&f, &u, sizeof(f));
    Serial.printf("[TEST] OK, CRC benar. flow %% = %.2f -> sisi RS485 SEHAT\n", f);
  } else {
    Serial.println("[TEST] balasan rusak/CRC salah (baud/format beda, atau gangguan di jalur/SPD)");
  }
  while (LINK.available()) LINK.read();   // buang permintaan KhursLabs yang datang selama uji
  testing = false;
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.printf("\nWaveshare RS485 bridge rev %d  BUS tx%d rx%d en%d @%d  LINK tx%d rx%d @%d\n", FW_REV,
                RS485_TX_PIN, RS485_RX_PIN, RS485_EN_PIN, RS485_BAUD, LINK_TX_PIN, LINK_RX_PIN, LINK_BAUD);

  // Di <= 57600 baud arduino-esp32 default membaca byte-per-byte (RX FIFO full = 1). Itu membuat
  // frame diteruskan per byte dengan jeda ~1 ms dari loop -> di 19200 bisa melewati t1,5/t3,5
  // Modbus dan MV145 memotong frame. Dengan 120 byte, data diserahkan saat RX timeout
  // (UART_RX_TIMEOUT_SYM karakter hening) -> satu frame utuh ditulis rapat ke sisi lain.
  // Frame MV145 terbesar di sini 43 byte (< 120). Dipanggil sebelum DAN sesudah begin().
  BUS.setRxFIFOFull(120);
  BUS.setRxBufferSize(1024);
  BUS.begin(RS485_BAUD, RS485_FORMAT, RS485_RX_PIN, RS485_TX_PIN);
#if RS485_EN_PIN >= 0
  // Pola contoh resmi arduino-esp32 (RS485_Echo_Demo): RTS = DE/RE, mode RS485 half-duplex.
  if (!BUS.setPins(-1, -1, -1, RS485_EN_PIN)) Serial.println("[BUS] setPins RTS GAGAL");
  if (!BUS.setHwFlowCtrlMode(UART_HW_FLOWCTRL_DISABLE)) Serial.println("[BUS] flow ctrl GAGAL");
  if (!BUS.setMode(UART_MODE_RS485_HALF_DUPLEX)) Serial.println("[BUS] mode RS485 GAGAL");
#endif
  BUS.setRxFIFOFull(120);              // ulangi sesudah begin(): tidak bergantung versi core
  BUS.setRxTimeout(UART_RX_TIMEOUT_SYM);

  LINK.setRxFIFOFull(120);
  LINK.setRxBufferSize(1024);
  LINK.begin(LINK_BAUD, LINK_FORMAT, LINK_RX_PIN, LINK_TX_PIN);
  LINK.setRxFIFOFull(120);
  LINK.setRxTimeout(UART_RX_TIMEOUT_SYM);

  Serial.println("Siap. Ketik 't' di monitor serial untuk uji langsung ke MV145.");
}

void loop() {
  if (!testing) {
    size_t a = pump(LINK, BUS);   // permintaan KhursLabs -> MV145
    size_t b = pump(BUS, LINK);   // balasan MV145 -> KhursLabs
    if (a) { bytesToBus += a; framesToBus++; }
    if (b) { bytesToLink += b; framesToLink++; }
  }

  if (Serial.available()) {
    int ch = Serial.read();
    if (ch == 't' || ch == 'T') selfTest();
  }

  static uint32_t lastStat = 0, lastBytes = 0;
  if (millis() - lastStat > STAT_PERIOD_MS) {
    lastStat = millis();
    uint32_t tot = bytesToBus + bytesToLink;
    if (tot != lastBytes) {
      lastBytes = tot;
      // "frame" di sini = potongan yang terbaca sekali jalan; kira-kira = frame Modbus.
      Serial.printf("[BRIDGE] KhursLabs->MV145 %lu byte/%lu frame | MV145->KhursLabs %lu byte/%lu frame\n",
                    (unsigned long)bytesToBus, (unsigned long)framesToBus,
                    (unsigned long)bytesToLink, (unsigned long)framesToLink);
    }
  }
  delay(1);
}
