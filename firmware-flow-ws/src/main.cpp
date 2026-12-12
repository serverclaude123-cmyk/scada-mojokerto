// ============================================================
//  Gateway flow meter MV145 -> Modbus TCP lewat WiFi, di Waveshare ESP32-S3-Relay-1CH
//
//  MV145 --RS485 (terisolasi + TVS di Waveshare)--> [Waveshare] --WiFi Modbus TCP :502--> FUXA
//
//  12 Des 2026: keputusan user -- KhursLabs TIDAK dipakai. Waveshare membaca MV145 sendiri
//  (tiap 15 menit, hemat baterai MV145) dan menyajikan peta register yang SAMA dengan
//  firmware-flow/ (KhursLabs), jadi tag FUXA tidak berubah, hanya alamat device.
//  Tes lapangan: WiFi -34..-37 dBm dengan pintu panel tertutup, MV145 15/15 terbaca.
//
//  Pin dari skematik resmi (ESP32-S3-Relay-1CH-schematic.pdf):
//    RS485 TXD1 = GPIO17, RXD1 = GPIO18, RS485_EN = GPIO21 (RTS UART, mode half-duplex) -- terbukti.
//    Relay CH1 = GPIO47 (dibiarkan mati).
//  Diagnosa: log TCP port 23 (perintah baris: t, r, status, press, hold, wd on, wd off), OTA WiFi.
//
//  FW 4 (12 Des 2026): relay CH1 = "jari" tombol power PC#2 (COM/NO paralel ke header PWR_SW).
//  Sebab: PC#2 sering mati/hang tanpa ada orang di lokasi, BIOS tidak punya "Restore on AC Power Loss".
//  Watchdog (DEFAULT MATI, aktifkan setelah kabel terpasang: reg 34 = 1 atau "wd on"):
//    PC#2 hidup = ICMP ping ATAU TCP 1881 (FUXA) ATAU TCP 1883 (Mosquitto) menjawab.
//    Mati >= 10 menit DAN jaringan sehat (PLC 192.168.1.113:502 atau router menjawab) ->
//      1) tekan 0,5 s (menyalakan PC yang mati normal), tunggu 3 menit;
//      2) masih mati -> tahan 6 s (matikan paksa PC hang), jeda 10 s, tekan 0,5 s, beri 10 menit boot;
//      langkah 2 maks 3x berturut-turut, lalu menyerah sampai PC hidup lagi.
//    Tidak bertindak 5 menit pertama setelah Waveshare boot, dan tidak saat WiFi/LAN bermasalah.
// ============================================================
#include <Arduino.h>
#include <WiFi.h>
#include <ArduinoOTA.h>
#include "driver/uart.h"
#include <Preferences.h>
#include "ping/ping_sock.h"
#include "secrets.h"   // WIFI_SSID, WIFI_PASS, OTA_PASS -- tidak di-commit

#define FW_VERSION         4           // 3 = gateway WiFi, 4 = + relay tombol power PC#2 + watchdog
#define HOSTNAME           "waveshare-flow"
#define STATIC_IP          192, 168, 1, 51
#define STATIC_GW          192, 168, 1, 1
#define STATIC_MASK        255, 255, 255, 0
#define STATIC_DNS         192, 168, 1, 1

#define RS485_TX_PIN       17
#define RS485_RX_PIN       18
#define RS485_EN_PIN       21
#define RELAY_PIN          47

// MV145: DVADD 4, MDBSP 19200, MDBPA NO. Baterai: permintaan pertama sering tidak dijawab
// (alat baru bangun), permintaan kedua dijawab -> retry wajib.
#define MB_BAUD            19200
#define MB_FORMAT          SERIAL_8N1
#define MB_SLAVE_ID        4
#define MB_TIMEOUT_MS      1000
#define MB_FRAME_GAP_MS    10
#define MB_RETRIES         4
#define MB_RETRY_GAP_MS    1500

#define READ_PERIOD_S      900         // 15 menit
#define FIRST_READ_S       10
#define READ_PERIOD_MIN_S  60

#define MBTCP_PORT         502
#define MBTCP_MAX_CLIENTS  3
#define MBTCP_IDLE_MS      60000
#define WIFI_DOWN_RESTART_MS (10UL * 60UL * 1000UL)

// ---- watchdog PC#2
#define PC_IP              192, 168, 1, 10
#define PLC_IP             192, 168, 1, 113     // acuan "LAN sehat"
#define WD_CHECK_S         30
#define WD_DOWN_S          600                  // PC tidak menjawab selama ini -> bertindak
#define WD_AFTER_PRESS_S   180
#define WD_BOOT_GRACE_S    600
#define WD_MAX_CYCLES      3
#define WD_STARTUP_HOLD_S  300
#define PRESS_MS           500
#define HOLD_MS            6000
#define HOLD_GAP_MS        10000

// ================================================================ log (USB + TCP 23)
static WiFiServer logServer(23);
static WiFiClient logClient;
class DualLog : public Print {
 public:
  size_t write(uint8_t c) override { Serial.write(c); if (logClient && logClient.connected()) logClient.write(c); return 1; }
  size_t write(const uint8_t* b, size_t n) override { Serial.write(b, n); if (logClient && logClient.connected()) logClient.write(b, n); return n; }
};
static DualLog LOG;

// ================================================================ Modbus RTU (master ke MV145)
static HardwareSerial& BUS = Serial1;

static uint16_t crc16(const uint8_t* d, size_t n) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < n; i++) { crc ^= d[i]; for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1; }
  return crc;
}

enum { ERR_OK = 0, ERR_TIMEOUT = 1, ERR_CRC = 2, ERR_FRAME = 3, ERR_EXC = 100 };

static int mbReadInput(uint8_t slave, uint16_t addr, uint8_t count, uint16_t* out) {
  uint8_t req[8] = {slave, 0x04, (uint8_t)(addr >> 8), (uint8_t)addr, 0, count, 0, 0};
  uint16_t c = crc16(req, 6); req[6] = c & 0xFF; req[7] = c >> 8;
  while (BUS.available()) BUS.read();
  BUS.write(req, sizeof(req));
  BUS.flush();
  uint8_t buf[5 + 2 * 32];
  size_t need = 5 + 2 * (size_t)count, n = 0;
  if (need > sizeof(buf)) return ERR_FRAME;
  uint32_t t0 = millis();
  while (millis() - t0 < MB_TIMEOUT_MS && n < need) {
    while (BUS.available() && n < sizeof(buf)) { buf[n++] = BUS.read(); if (n == 2 && (buf[1] & 0x80)) need = 5; }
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

// ================================================================ Tabel register (SAMA dengan firmware-flow/)
// 32-bit: word RENDAH di alamat lebih kecil -> tipe FUXA '...MLE'.
enum {
  R_FLOW_LPS = 0, R_FLOW_PCT = 2, R_FLOW_VEL = 4, R_FLOW_UNIT = 6, R_TOT_POS = 8, R_TOT_POS_INFO = 10,
  R_TOT_NEG = 11, R_TOT_NEG_INFO = 13, R_FLAGS12 = 14, R_BATT = 15, R_ALARMS = 16, R_COMM_OK = 17,
  R_COMM_LOST = 18, R_PIPE_EMPTY = 19, R_COIL_ERR = 20, R_FLOW_MIN = 21, R_FLOW_MAX = 22, R_AGE_S = 23,
  R_OK_COUNT = 24, R_ERR_COUNT = 25, R_LAST_ERR = 26, R_PERIOD_S = 27, R_UPTIME_MIN = 28, R_FW_VER = 29,
  R_READ_NOW = 30, R_RSSI = 31,   // 31 = RSSI WiFi (dBm, int16) -- tambahan Waveshare
  R_PC_ALIVE = 32,   // 1 hidup, 0 tidak menjawab, 2 belum dicek
  R_PC_DOWN_S = 33,  // detik PC#2 tidak menjawab (65535 maks)
  R_WD_ENABLE = 34,  // rw, disimpan di flash. 0 = watchdog mati (default), 1 = aktif
  R_RELAY_CMD = 35,  // tulis 1 = tekan 0,5 s, 2 = tahan 6 s, 3 = tahan 6 s + tekan (manual, selalu boleh)
  R_WD_ACTIONS = 36, // jumlah aksi relay sejak boot (manual + watchdog)
  R_WD_STATE = 37,   // 0 mati, 1 memantau, 2 tunggu setelah tekan, 3 tunggu boot, 4 menyerah, 5 LAN bermasalah, 6 relay sibuk
  R_COUNT = 38
};
static uint16_t R[R_COUNT];
static void put32(int idx, uint16_t hi, uint16_t lo) { R[idx] = lo; R[idx + 1] = hi; }

static uint32_t lastGoodMs = 0, nextReadMs = 0, okCount = 0, errCount = 0;
static bool everGood = false;

static int readFlowOnce() {
  uint16_t a[19], b[10];
  int e = mbReadInput(MB_SLAVE_ID, 2, 19, a);  if (e) return e;    // reg 0002..0020
  e = mbReadInput(MB_SLAVE_ID, 27, 10, b);     if (e) return e;    // reg 0027..0036
  put32(R_FLOW_LPS, b[8], b[9]);  put32(R_FLOW_PCT, a[0], a[1]);
  put32(R_FLOW_UNIT, a[2], a[3]); put32(R_FLOW_VEL, a[4], a[5]);
  put32(R_TOT_POS, a[6], a[7]);   R[R_TOT_POS_INFO] = a[8];
  put32(R_TOT_NEG, a[12], a[13]); R[R_TOT_NEG_INFO] = a[14];
  R[R_FLAGS12] = a[18]; R[R_BATT] = b[0]; R[R_ALARMS] = b[7];
  R[R_PIPE_EMPTY] = a[18] & 1; R[R_COIL_ERR] = (a[18] >> 1) & 1;
  R[R_FLOW_MIN] = (a[18] >> 15) & 1; R[R_FLOW_MAX] = (a[18] >> 14) & 1;
  return ERR_OK;
}

static float regFloat(int idx) { uint32_t u = ((uint32_t)R[idx + 1] << 16) | R[idx]; float f; memcpy(&f, &u, 4); return f; }

static void readCycle() {
  int e = ERR_TIMEOUT;
  for (int i = 0; i < MB_RETRIES; i++) {
    e = readFlowOnce();
    if (!e) break;
    LOG.printf("[MV145] percobaan %d gagal, kode %d\n", i + 1, e);
    delay(MB_RETRY_GAP_MS);
  }
  R[R_LAST_ERR] = e;
  if (!e) {
    okCount++; lastGoodMs = millis(); everGood = true;
    R[R_COMM_OK] = 1; R[R_COMM_LOST] = 0;
    LOG.printf("[MV145] OK flow=%.2f l/s (%.1f %%) vel=%.3f T+=%lu batt=%u%% flags=0x%04X\n",
               regFloat(R_FLOW_LPS), regFloat(R_FLOW_PCT), regFloat(R_FLOW_VEL),
               (unsigned long)(((uint32_t)R[R_TOT_POS + 1] << 16) | R[R_TOT_POS]), R[R_BATT], R[R_FLAGS12]);
  } else {
    errCount++;
    R[R_COMM_OK] = 0; R[R_COMM_LOST] = 1;    // nilai terakhir dibiarkan; usia di R_AGE_S
    LOG.printf("[MV145] GAGAL kode %d\n", e);
  }
  R[R_OK_COUNT] = (uint16_t)okCount; R[R_ERR_COUNT] = (uint16_t)errCount;
}

static void setPeriod(uint16_t v) {
  R[R_PERIOD_S] = v < READ_PERIOD_MIN_S ? READ_PERIOD_MIN_S : v;
  uint32_t cand = millis() + (uint32_t)R[R_PERIOD_S] * 1000UL;   // periode lebih pendek langsung berlaku
  if ((int32_t)(nextReadMs - cand) > 0) nextReadMs = cand;
}

static void scheduler() {
  if (R[R_READ_NOW]) { R[R_READ_NOW] = 0; nextReadMs = millis(); }
  if ((int32_t)(millis() - nextReadMs) >= 0) {
    nextReadMs = millis() + (uint32_t)R[R_PERIOD_S] * 1000UL;
    readCycle();
  }
  uint32_t age = everGood ? (millis() - lastGoodMs) / 1000UL : 65535UL;
  R[R_AGE_S] = age > 65535UL ? 65535 : (uint16_t)age;
  R[R_UPTIME_MIN] = (uint16_t)(millis() / 60000UL);
  R[R_RSSI] = (uint16_t)(int16_t)(WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0);
}

// ================================================================ relay tombol power PC#2 (non-blocking)
struct RelayStep { bool on; uint32_t ms; };
static RelayStep relaySeq[4]; static int relayN = 0, relayIdx = 0; static uint32_t relayStepAt = 0;
static bool relayBusy() { return relayIdx < relayN; }
static void relayStart(int kind) {   // 1 tekan, 2 tahan, 3 tahan + tekan
  if (relayBusy()) return;
  relayN = 0;
  if (kind == 2 || kind == 3) { relaySeq[relayN++] = {true, HOLD_MS}; relaySeq[relayN++] = {false, HOLD_GAP_MS}; }
  if (kind == 1 || kind == 3) { relaySeq[relayN++] = {true, PRESS_MS}; relaySeq[relayN++] = {false, 200}; }
  relayIdx = 0; relayStepAt = millis();
  digitalWrite(RELAY_PIN, relaySeq[0].on ? HIGH : LOW);
  R[R_WD_ACTIONS]++;
  LOG.printf("[RELAY] %s\n", kind == 1 ? "tekan 0,5 s" : kind == 2 ? "tahan 6 s" : "tahan 6 s + tekan 0,5 s");
}
static void relayService() {
  if (!relayBusy()) return;
  if (millis() - relayStepAt < relaySeq[relayIdx].ms) return;
  relayIdx++; relayStepAt = millis();
  digitalWrite(RELAY_PIN, (relayBusy() && relaySeq[relayIdx].on) ? HIGH : LOW);
}

// ---- cek hidup
static volatile int pingOk = 0; static volatile bool pingDone = false;
static void onPingOk(esp_ping_handle_t, void*) { pingOk = 1; }
static void onPingEnd(esp_ping_handle_t, void*) { pingDone = true; }
static bool icmpPing(IPAddress ip) {
  esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
  IP_ADDR4(&cfg.target_addr, ip[0], ip[1], ip[2], ip[3]);
  cfg.count = 1; cfg.timeout_ms = 1000; cfg.interval_ms = 100;
  esp_ping_callbacks_t cb = {}; cb.on_ping_success = onPingOk; cb.on_ping_end = onPingEnd;
  esp_ping_handle_t h;
  pingOk = 0; pingDone = false;
  if (esp_ping_new_session(&cfg, &cb, &h) != ESP_OK) return false;
  esp_ping_start(h);
  uint32_t t0 = millis(); while (!pingDone && millis() - t0 < 2000) delay(10);
  esp_ping_stop(h); esp_ping_delete_session(h);
  return pingOk;
}
static bool tcpOpen(IPAddress ip, uint16_t port) { WiFiClient c; bool ok = c.connect(ip, port, 1500); c.stop(); return ok; }
static bool pcAlive() { IPAddress pc(PC_IP); return icmpPing(pc) || tcpOpen(pc, 1881) || tcpOpen(pc, 1883); }
static bool lanHealthy() { return WiFi.status() == WL_CONNECTED && (tcpOpen(IPAddress(PLC_IP), 502) || icmpPing(IPAddress(STATIC_GW))); }

// ---- watchdog
static Preferences prefs;
static uint32_t wdLastCheck = 0, pcDownSince = 0, wdWaitUntil = 0;
static int wdStage = 0, wdCycles = 0;   // stage: 0 normal, 1 sudah tekan, 2 sudah tahan+tekan
static void wdSetEnable(bool en) {
  R[R_WD_ENABLE] = en; prefs.putUChar("wd", en ? 1 : 0);
  wdStage = 0; wdCycles = 0; pcDownSince = 0;
  LOG.printf("[WD] watchdog PC#2 %s\n", en ? "AKTIF" : "MATI");
}
static void watchdogService() {
  if (relayBusy()) { R[R_WD_STATE] = 6; return; }
  if (millis() - wdLastCheck < WD_CHECK_S * 1000UL) return;
  wdLastCheck = millis();
  bool alive = pcAlive();
  R[R_PC_ALIVE] = alive;
  if (alive) {
    if (pcDownSince) LOG.printf("[WD] PC#2 hidup lagi setelah %lu s\n", (millis() - pcDownSince) / 1000UL);
    pcDownSince = 0; wdStage = 0; wdCycles = 0; R[R_PC_DOWN_S] = 0;
    R[R_WD_STATE] = R[R_WD_ENABLE] ? 1 : 0;
    return;
  }
  if (!pcDownSince) { pcDownSince = millis(); LOG.println("[WD] PC#2 tidak menjawab"); }
  uint32_t down = (millis() - pcDownSince) / 1000UL;
  R[R_PC_DOWN_S] = down > 65535 ? 65535 : down;
  if (!R[R_WD_ENABLE]) { R[R_WD_STATE] = 0; return; }
  if (millis() < WD_STARTUP_HOLD_S * 1000UL || down < WD_DOWN_S) { R[R_WD_STATE] = 1; return; }
  if (wdStage && (int32_t)(millis() - wdWaitUntil) < 0) { R[R_WD_STATE] = wdStage == 1 ? 2 : 3; return; }
  if (wdCycles >= WD_MAX_CYCLES) { R[R_WD_STATE] = 4; return; }
  if (!lanHealthy()) { R[R_WD_STATE] = 5; LOG.println("[WD] LAN/WiFi bermasalah -> tidak bertindak"); return; }
  if (wdStage == 0) {
    LOG.printf("[WD] PC#2 mati %lu s -> tekan tombol power\n", down);
    relayStart(1); wdStage = 1; wdWaitUntil = millis() + WD_AFTER_PRESS_S * 1000UL; R[R_WD_STATE] = 2;
  } else {
    wdCycles++;
    LOG.printf("[WD] PC#2 masih mati -> matikan paksa + nyalakan (ke-%d dari %d)\n", wdCycles, WD_MAX_CYCLES);
    relayStart(3); wdStage = 2; wdWaitUntil = millis() + (HOLD_MS + HOLD_GAP_MS) + WD_BOOT_GRACE_S * 1000UL; R[R_WD_STATE] = 3;
  }
}

// ================================================================ Modbus TCP server
static WiFiServer server(MBTCP_PORT);
struct Cli { WiFiClient c; uint32_t lastMs = 0; };
static Cli cli[MBTCP_MAX_CLIENTS];

static size_t buildException(uint8_t* out, uint8_t fc, uint8_t code) { out[0] = fc | 0x80; out[1] = code; return 2; }

static bool writeReg(uint16_t addr, uint16_t val) {
  if (addr == R_PERIOD_S) { setPeriod(val); return true; }
  if (addr == R_READ_NOW) { R[R_READ_NOW] = val ? 1 : 0; return true; }
  if (addr == R_WD_ENABLE) { wdSetEnable(val != 0); return true; }
  if (addr == R_RELAY_CMD) { if (val >= 1 && val <= 3) { relayStart(val); return true; } return false; }
  return false;   // register lain hanya-baca
}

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
    if (!writeReg((pdu[1] << 8) | pdu[2], (pdu[3] << 8) | pdu[4])) return buildException(out, fc, 2);
    memcpy(out, pdu, 5); return 5;
  }
  if (fc == 16 && len >= 8) {
    uint16_t qty = (pdu[3] << 8) | pdu[4];
    if (qty != 1) return buildException(out, fc, 3);
    if (!writeReg((pdu[1] << 8) | pdu[2], (pdu[6] << 8) | pdu[7])) return buildException(out, fc, 2);
    memcpy(out, pdu, 5); return 5;
  }
  return buildException(out, fc, 1);
}

static void serviceClient(Cli& k) {
  if (!k.c || !k.c.connected()) return;
  if (millis() - k.lastMs > MBTCP_IDLE_MS) { k.c.stop(); return; }
  while (k.c.available() >= 7) {
    uint8_t h[7]; k.c.read(h, 7);
    uint16_t len = (h[4] << 8) | h[5];
    if (len < 2 || len > 254) { k.c.stop(); return; }
    uint8_t pdu[254]; size_t got = 0; uint32_t t0 = millis();
    while (got < (size_t)(len - 1) && millis() - t0 < 1000) { int r = k.c.read(pdu + got, len - 1 - got); if (r > 0) got += r; else delay(1); }
    if (got < (size_t)(len - 1)) { k.c.stop(); return; }
    uint8_t resp[7 + 2 + 250];
    size_t pl = handlePdu(pdu, len - 1, resp + 7);
    if (!pl) continue;
    memcpy(resp, h, 4); resp[4] = (pl + 1) >> 8; resp[5] = (pl + 1) & 0xFF; resp[6] = h[6];
    k.c.write(resp, 7 + pl);
    k.lastMs = millis();
  }
}

static void tcpService() {
  WiFiClient nc = server.accept();
  if (nc) {
    int slot = -1;
    for (int i = 0; i < MBTCP_MAX_CLIENTS; i++) if (!cli[i].c || !cli[i].c.connected()) { slot = i; break; }
    if (slot < 0) { slot = 0; for (int i = 1; i < MBTCP_MAX_CLIENTS; i++) if (cli[i].lastMs < cli[slot].lastMs) slot = i; cli[slot].c.stop(); }
    cli[slot].c = nc; cli[slot].lastMs = millis(); cli[slot].c.setNoDelay(true);
  }
  for (int i = 0; i < MBTCP_MAX_CLIENTS; i++) serviceClient(cli[i]);
}

// ================================================================ uji manual ('t')
static void selfTest() {
  uint16_t a[2];
  for (int i = 0; i < 2; i++) {
    int e = mbReadInput(MB_SLAVE_ID, 2, 2, a);
    if (!e) { uint32_t u = ((uint32_t)a[0] << 16) | a[1]; float f; memcpy(&f, &u, 4); LOG.printf("[TEST] MV145 menjawab: flow %.2f %% skala\n", f); return; }
    LOG.printf("[TEST] percobaan %d gagal kode %d\n", i + 1, e);
    delay(300);
  }
}

// ================================================================ Arduino
void setup() {
  pinMode(RELAY_PIN, OUTPUT); digitalWrite(RELAY_PIN, LOW);
  Serial.begin(115200);
  memset(R, 0, sizeof(R));
  R[R_COMM_LOST] = 1; R[R_AGE_S] = 65535; R[R_PERIOD_S] = READ_PERIOD_S; R[R_FW_VER] = FW_VERSION;
  R[R_PC_ALIVE] = 2;
  prefs.begin("ws-flow", false);
  R[R_WD_ENABLE] = prefs.getUChar("wd", 0);
  nextReadMs = millis() + FIRST_READ_S * 1000UL;

  BUS.setRxBufferSize(512);
  BUS.begin(MB_BAUD, MB_FORMAT, RS485_RX_PIN, RS485_TX_PIN);
  BUS.setPins(RS485_RX_PIN, RS485_TX_PIN, -1, RS485_EN_PIN);   // RTS = DE (half-duplex)
  if (!BUS.setMode(UART_MODE_RS485_HALF_DUPLEX)) Serial.println("[WS] setMode RS485 GAGAL");

  WiFi.setHostname(HOSTNAME);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);                 // server harus selalu menjawab
  WiFi.setAutoReconnect(true);
  WiFi.config(IPAddress(STATIC_IP), IPAddress(STATIC_GW), IPAddress(STATIC_MASK), IPAddress(STATIC_DNS));
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  server.begin();
  logServer.begin();
  ArduinoOTA.setHostname(HOSTNAME);
  ArduinoOTA.setPassword(OTA_PASS);
  ArduinoOTA.begin();
  delay(300);
  LOG.printf("\nWaveshare gateway flow MV145 -> Modbus TCP (WiFi), fw %d\n", FW_VERSION);
}

void loop() {
  ArduinoOTA.handle();
  scheduler();
  tcpService();
  relayService();
  watchdogService();

  if (logServer.hasClient()) { if (logClient) logClient.stop(); logClient = logServer.accept(); LOG.println("[WS] klien log tersambung"); }
  // perintah baris (USB / TCP 23): t, r, status, press, hold, cycle, wd on, wd off
  static String line;
  int ch = -1;
  if (Serial.available()) ch = Serial.read();
  else if (logClient && logClient.connected() && logClient.available()) ch = logClient.read();
  if (ch == '\n' || ch == '\r') {
    line.trim();
    if (line == "t") selfTest();
    else if (line == "r") R[R_READ_NOW] = 1;
    else if (line == "press") relayStart(1);
    else if (line == "hold") relayStart(2);
    else if (line == "cycle") relayStart(3);
    else if (line == "wd on") wdSetEnable(true);
    else if (line == "wd off") wdSetEnable(false);
    else if (line == "status")
      LOG.printf("[WD] pc_alive=%u down=%us wd=%u state=%u aksi=%u siklus=%d\n", R[R_PC_ALIVE], R[R_PC_DOWN_S],
                 R[R_WD_ENABLE], R[R_WD_STATE], R[R_WD_ACTIONS], wdCycles);
    else if (line.length()) LOG.println("perintah: t r status press hold cycle 'wd on' 'wd off'");
    line = "";
  } else if (ch >= 32 && line.length() < 32) line += (char)ch;

  static uint32_t wifiDownSince = 0;
  if (WiFi.status() == WL_CONNECTED) wifiDownSince = 0;
  else if (!wifiDownSince) wifiDownSince = millis();
  else if (millis() - wifiDownSince > WIFI_DOWN_RESTART_MS) ESP.restart();

  static uint32_t lastLog = 0;
  if (millis() - lastLog > 10000) {
    lastLog = millis();
    LOG.printf("[NET] wifi=%s ip=%s rssi=%d | MV145 ok=%lu err=%lu last=%u age=%us next=%lds | PC2 alive=%u wd=%u st=%u\n",
               WiFi.status() == WL_CONNECTED ? "ok" : "putus", WiFi.localIP().toString().c_str(), WiFi.RSSI(),
               (unsigned long)okCount, (unsigned long)errCount, R[R_LAST_ERR], R[R_AGE_S],
               (long)((int32_t)(nextReadMs - millis()) / 1000), R[R_PC_ALIVE], R[R_WD_ENABLE], R[R_WD_STATE]);
  }
  delay(2);
}
