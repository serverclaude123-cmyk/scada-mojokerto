// Gateway flow meter ISOIL MV145 (Modbus RTU master) -> Modbus TCP server (FUXA)
// Board KhursLabs ESP32-S3 + W5500. Peta register: lihat README.md di folder ini.
#include <Arduino.h>
#include <ETH.h>
#include <WiFi.h>
#include "config.h"

// ================================================================ Modbus RTU (master ke MV145)
static HardwareSerial& RS485 = Serial1;
static bool linkSwapped = false;   // true = pin RX/TX ditukar oleh LINK_AUTO_SWAP

static uint16_t crc16(const uint8_t* d, size_t n) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

enum { ERR_OK = 0, ERR_TIMEOUT = 1, ERR_CRC = 2, ERR_FRAME = 3, ERR_EXC = 100 };

// FC04 read input registers. Return ERR_OK atau kode error (ERR_EXC + kode exception).
static int mbReadInput(uint8_t slave, uint16_t addr, uint8_t count, uint16_t* out) {
  uint8_t req[8] = {slave, 0x04, (uint8_t)(addr >> 8), (uint8_t)addr, 0, count, 0, 0};
  uint16_t c = crc16(req, 6);
  req[6] = c & 0xFF; req[7] = c >> 8;
  while (RS485.available()) RS485.read();
#if RS485_DE_PIN >= 0
  digitalWrite(RS485_DE_PIN, HIGH);
#endif
  RS485.write(req, sizeof(req));
  RS485.flush();
#if RS485_DE_PIN >= 0
  digitalWrite(RS485_DE_PIN, LOW);
#endif

  uint8_t buf[5 + 2 * 32];
  size_t need = 5 + 2 * (size_t)count, n = 0;
  if (need > sizeof(buf)) return ERR_FRAME;
  uint32_t t0 = millis();
  while (millis() - t0 < MB_TIMEOUT_MS && n < need) {
    while (RS485.available() && n < sizeof(buf)) {
      buf[n++] = RS485.read();
      if (n == 2 && (buf[1] & 0x80)) need = 5;   // frame exception
    }
    delay(1);
  }
  delay(MB_FRAME_GAP_MS);
  if (n < need) return ERR_TIMEOUT;
  uint16_t rc = crc16(buf, need - 2);
  if (buf[need - 2] != (rc & 0xFF) || buf[need - 1] != (rc >> 8)) return ERR_CRC;
  if (buf[0] != slave) return ERR_FRAME;
  if (buf[1] & 0x80) return ERR_EXC + buf[2];
  if (buf[1] != 0x04 || buf[2] != 2 * count) return ERR_FRAME;
  for (uint8_t i = 0; i < count; i++) out[i] = ((uint16_t)buf[3 + 2 * i] << 8) | buf[4 + 2 * i];
  return ERR_OK;
}

// ================================================================ Tabel register Modbus TCP
// Nilai 32-bit: word RENDAH di alamat lebih kecil (sama dengan %MF M221 -> tipe FUXA '...MLE').
enum {
  R_FLOW_LPS = 0,    // float l/s (MV145 reg 35-36)
  R_FLOW_PCT = 2,    // float % skala (reg 2-3)
  R_FLOW_VEL = 4,    // float m/s (reg 6-7)
  R_FLOW_UNIT = 6,   // float unit di alat (reg 4-5)
  R_TOT_POS = 8,     // uint32 totalizer T+ (reg 8-9)
  R_TOT_POS_INFO = 10,
  R_TOT_NEG = 11,    // uint32 totalizer T- (reg 14-15)
  R_TOT_NEG_INFO = 13,
  R_FLAGS12 = 14,    // reg 20: flag 1 (MSB) / flag 2 (LSB)
  R_BATT = 15,       // reg 27: baterai %
  R_ALARMS = 16,     // reg 34: jumlah alarm aktif
  R_COMM_OK = 17,    // 1 = siklus baca terakhir sukses
  R_COMM_LOST = 18,  // kebalikan R_COMM_OK (untuk alarm FUXA)
  R_PIPE_EMPTY = 19, // flag 2 bit 0
  R_COIL_ERR = 20,   // flag 2 bit 1
  R_FLOW_MIN = 21,   // flag 1 bit 7 (bit 15 word)
  R_FLOW_MAX = 22,   // flag 1 bit 6 (bit 14 word)
  R_AGE_S = 23,      // detik sejak baca sukses terakhir (65535 = belum pernah)
  R_OK_COUNT = 24,
  R_ERR_COUNT = 25,
  R_LAST_ERR = 26,   // 0 ok, 1 timeout, 2 CRC, 3 frame, 100+n exception n
  R_PERIOD_S = 27,   // periode baca (detik), boleh ditulis (>= READ_PERIOD_MIN_S)
  R_UPTIME_MIN = 28,
  R_FW_VER = 29,
  R_READ_NOW = 30,   // tulis 1 = baca sekarang (commissioning)
  R_COUNT = 31
};
static uint16_t R[R_COUNT];

static void put32(int idx, uint16_t hi, uint16_t lo) { R[idx] = lo; R[idx + 1] = hi; }

// ================================================================ Siklus baca MV145
static uint32_t lastGoodMs = 0, nextReadMs = 0, okCount = 0, errCount = 0;
static bool everGood = false;

static int readFlowOnce() {
  uint16_t a[19], b[10];
  int e = mbReadInput(MB_SLAVE_ID, 2, 19, a);     // reg 0002..0020
  if (e) return e;
  e = mbReadInput(MB_SLAVE_ID, 27, 10, b);        // reg 0027..0036
  if (e) return e;
  // MV145 big endian: word tinggi di alamat lebih kecil
  put32(R_FLOW_LPS, b[8], b[9]);
  put32(R_FLOW_PCT, a[0], a[1]);
  put32(R_FLOW_UNIT, a[2], a[3]);
  put32(R_FLOW_VEL, a[4], a[5]);
  put32(R_TOT_POS, a[6], a[7]);
  R[R_TOT_POS_INFO] = a[8];
  put32(R_TOT_NEG, a[12], a[13]);
  R[R_TOT_NEG_INFO] = a[14];
  R[R_FLAGS12] = a[18];
  R[R_BATT] = b[0];
  R[R_ALARMS] = b[7];
  R[R_PIPE_EMPTY] = (a[18] >> 0) & 1;
  R[R_COIL_ERR] = (a[18] >> 1) & 1;
  R[R_FLOW_MIN] = (a[18] >> 15) & 1;
  R[R_FLOW_MAX] = (a[18] >> 14) & 1;
  return ERR_OK;
}

static float regFloat(int idx) {
  uint32_t u = ((uint32_t)R[idx + 1] << 16) | R[idx];
  float f; memcpy(&f, &u, 4); return f;
}

static void readCycle() {
  int e = ERR_TIMEOUT;
  for (int i = 0; i < MB_RETRIES; i++) {
    e = readFlowOnce();
    if (!e) break;
    Serial.printf("[MV145] percobaan %d gagal, kode %d\n", i + 1, e);
    delay(MB_RETRY_GAP_MS);
  }
#if LINK_AUTO_SWAP
  // Kabel UART ke Waveshare mungkin tertukar (17/18 tidak berlabel TX/RX). Timeout terus -> coba
  // sekali dengan pin ditukar; kalau berhasil, posisi tukar dipakai seterusnya (sampai reboot).
  if (e == ERR_TIMEOUT) {
    linkSwapped = !linkSwapped;
    RS485.setPins(linkSwapped ? RS485_TX_PIN : RS485_RX_PIN, linkSwapped ? RS485_RX_PIN : RS485_TX_PIN);
    Serial.printf("[LINK] timeout -> coba TX/RX ditukar (swap=%d)\n", linkSwapped);
    delay(100);
    e = readFlowOnce();
    if (e) {
      linkSwapped = !linkSwapped;
      RS485.setPins(linkSwapped ? RS485_TX_PIN : RS485_RX_PIN, linkSwapped ? RS485_RX_PIN : RS485_TX_PIN);
    }
  }
#endif
  R[R_LAST_ERR] = e;
  if (!e) {
    okCount++; lastGoodMs = millis(); everGood = true;
    R[R_COMM_OK] = 1; R[R_COMM_LOST] = 0;
    Serial.printf("[MV145] OK flow=%.2f l/s (%.1f %%) vel=%.3f T+=%lu batt=%u%% flags=0x%04X\n",
                  regFloat(R_FLOW_LPS), regFloat(R_FLOW_PCT), regFloat(R_FLOW_VEL),
                  (unsigned long)(((uint32_t)R[R_TOT_POS + 1] << 16) | R[R_TOT_POS]), R[R_BATT], R[R_FLAGS12]);
  } else {
    errCount++;
    R[R_COMM_OK] = 0; R[R_COMM_LOST] = 1;     // nilai terakhir dibiarkan; usia data di R_AGE_S
    Serial.printf("[MV145] GAGAL kode %d\n", e);
  }
  R[R_OK_COUNT] = (uint16_t)okCount;
  R[R_ERR_COUNT] = (uint16_t)errCount;
}

static void scheduler() {
  if (R[R_READ_NOW]) { R[R_READ_NOW] = 0; nextReadMs = millis(); }
  if ((int32_t)(millis() - nextReadMs) >= 0) {
    uint32_t period = R[R_PERIOD_S] < READ_PERIOD_MIN_S ? READ_PERIOD_MIN_S : R[R_PERIOD_S];
    nextReadMs = millis() + period * 1000UL;
    readCycle();
  }
  uint32_t age = everGood ? (millis() - lastGoodMs) / 1000UL : 65535UL;
  R[R_AGE_S] = age > 65535UL ? 65535 : (uint16_t)age;
  R[R_UPTIME_MIN] = (uint16_t)(millis() / 60000UL);
}

// ================================================================ Modbus TCP server
static WiFiServer server(MBTCP_PORT);
struct Cli { WiFiClient c; uint32_t lastMs = 0; };
static Cli cli[MBTCP_MAX_CLIENTS];

static size_t buildException(uint8_t* out, uint8_t fc, uint8_t code) { out[0] = fc | 0x80; out[1] = code; return 2; }

// Proses satu PDU, tulis balasan ke `out`, return panjang PDU balasan.
static size_t handlePdu(const uint8_t* pdu, size_t len, uint8_t* out) {
  if (len < 1) return 0;
  uint8_t fc = pdu[0];
  if ((fc == 3 || fc == 4) && len >= 5) {
    uint16_t addr = (pdu[1] << 8) | pdu[2], qty = (pdu[3] << 8) | pdu[4];
    if (qty < 1 || qty > 125) return buildException(out, fc, 3);
    if (addr + qty > R_COUNT) return buildException(out, fc, 2);
    out[0] = fc; out[1] = qty * 2;
    for (uint16_t i = 0; i < qty; i++) { out[2 + 2 * i] = R[addr + i] >> 8; out[3 + 2 * i] = R[addr + i] & 0xFF; }
    return 2 + qty * 2;
  }
  if (fc == 6 && len >= 5) {
    uint16_t addr = (pdu[1] << 8) | pdu[2], val = (pdu[3] << 8) | pdu[4];
    if (addr == R_PERIOD_S) R[R_PERIOD_S] = val < READ_PERIOD_MIN_S ? READ_PERIOD_MIN_S : val;
    else if (addr == R_READ_NOW) R[R_READ_NOW] = val ? 1 : 0;
    else return buildException(out, fc, 2);   // register lain hanya-baca
    memcpy(out, pdu, 5);
    return 5;
  }
  if (fc == 16 && len >= 6) {
    uint16_t addr = (pdu[1] << 8) | pdu[2], qty = (pdu[3] << 8) | pdu[4];
    if (qty != 1 || len < 8) return buildException(out, fc, 3);
    uint16_t val = (pdu[6] << 8) | pdu[7];
    if (addr == R_PERIOD_S) R[R_PERIOD_S] = val < READ_PERIOD_MIN_S ? READ_PERIOD_MIN_S : val;
    else if (addr == R_READ_NOW) R[R_READ_NOW] = val ? 1 : 0;
    else return buildException(out, fc, 2);
    memcpy(out, pdu, 5);
    return 5;
  }
  return buildException(out, fc, 1);
}

static void serviceClient(Cli& k) {
  if (!k.c || !k.c.connected()) return;
  if (millis() - k.lastMs > MBTCP_IDLE_MS) { k.c.stop(); return; }
  while (k.c.available() >= 7) {
    uint8_t h[7];
    k.c.read(h, 7);
    uint16_t len = (h[4] << 8) | h[5];             // panjang unit id + PDU
    if (len < 2 || len > 254) { k.c.stop(); return; }
    uint8_t pdu[254];
    size_t got = 0; uint32_t t0 = millis();
    while (got < (size_t)(len - 1) && millis() - t0 < 1000) {
      int r = k.c.read(pdu + got, len - 1 - got);
      if (r > 0) got += r; else delay(1);
    }
    if (got < (size_t)(len - 1)) { k.c.stop(); return; }
    uint8_t resp[7 + 2 + 250];
    size_t pl = handlePdu(pdu, len - 1, resp + 7);
    if (!pl) continue;
    memcpy(resp, h, 4);                             // transaction id + protocol id
    resp[4] = (pl + 1) >> 8; resp[5] = (pl + 1) & 0xFF; resp[6] = h[6];
    k.c.write(resp, 7 + pl);
    k.lastMs = millis();
  }
}

static void tcpService() {
  WiFiClient nc = server.accept();
  if (nc) {
    int slot = -1;
    for (int i = 0; i < MBTCP_MAX_CLIENTS; i++) if (!cli[i].c || !cli[i].c.connected()) { slot = i; break; }
    if (slot < 0) {   // penuh: buang klien paling lama diam
      slot = 0;
      for (int i = 1; i < MBTCP_MAX_CLIENTS; i++) if (cli[i].lastMs < cli[slot].lastMs) slot = i;
      cli[slot].c.stop();
    }
    cli[slot].c = nc; cli[slot].lastMs = millis();
    cli[slot].c.setNoDelay(true);
  }
  for (int i = 0; i < MBTCP_MAX_CLIENTS; i++) serviceClient(cli[i]);
}

// ================================================================ Ethernet
static bool ethUp = false;
static uint32_t ethDownSince = 0;

static void onNetEvent(arduino_event_id_t ev) {
  switch (ev) {
    case ARDUINO_EVENT_ETH_START:
      ETH.setHostname(HOSTNAME);
      ETH.config(IPAddress(STATIC_IP), IPAddress(STATIC_GW), IPAddress(STATIC_MASK), IPAddress(STATIC_DNS));
      break;
    case ARDUINO_EVENT_ETH_GOT_IP:
      ethUp = true;
      Serial.printf("[ETH] IP %s\n", ETH.localIP().toString().c_str());
      break;
    case ARDUINO_EVENT_ETH_DISCONNECTED:
    case ARDUINO_EVENT_ETH_STOP:
      ethUp = false;
      Serial.println("[ETH] link down");
      break;
    default: break;
  }
}

// ================================================================ Arduino
void setup() {
  Serial.begin(115200);
  Serial.printf("\nESP32 gateway flow MV145 -> Modbus TCP, fw %d\n", FW_VERSION);
  memset(R, 0, sizeof(R));
  R[R_COMM_LOST] = 1;
  R[R_AGE_S] = 65535;
  R[R_PERIOD_S] = READ_PERIOD_S;
  R[R_FW_VER] = FW_VERSION;
  nextReadMs = millis() + FIRST_READ_S * 1000UL;

#if RS485_DE_PIN >= 0
  pinMode(RS485_DE_PIN, OUTPUT);
  digitalWrite(RS485_DE_PIN, LOW);
#endif
  RS485.begin(MB_BAUD, MB_FORMAT, RS485_RX_PIN, RS485_TX_PIN);

  WiFi.onEvent(onNetEvent);
  ETH.begin(ETH_PHY_W5500, 1, W5500_CS_PIN, W5500_INT_PIN, W5500_RST_PIN,
            SPI3_HOST, W5500_SCK_PIN, W5500_MISO_PIN, W5500_MOSI_PIN, W5500_SPI_MHZ);
  server.begin();
}

void loop() {
  scheduler();
  tcpService();

  if (ethUp) ethDownSince = 0;
  else if (!ethDownSince) ethDownSince = millis();
  else if (millis() - ethDownSince > ETH_DOWN_RESTART_MS) ESP.restart();

  static uint32_t lastLog = 0;
  if (millis() - lastLog > 10000) {
    lastLog = millis();
    Serial.printf("[NET] eth=%s link=%s ip=%s | MV145 ok=%lu err=%lu last=%u age=%us next=%lds\n",
                  ethUp ? "UP" : "DOWN", ETH.linkUp() ? "yes" : "no", ETH.localIP().toString().c_str(),
                  (unsigned long)okCount, (unsigned long)errCount, R[R_LAST_ERR], R[R_AGE_S],
                  (long)((int32_t)(nextReadMs - millis()) / 1000));
  }
  delay(2);
}
