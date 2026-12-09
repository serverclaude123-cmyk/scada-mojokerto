// Board KhursLabs ESP32-S3: flow meter ISOIL MV145 (Modbus RTU, RS485) -> Modbus TCP server untuk FUXA.
//
// Menggantikan pembacaan MV145 oleh PLC M221 (rev14/15): MV145 di bus PLC membuat 4 VSD timeout
// (lapangan 4 Des 2026), jadi MV145 sekarang punya bus RS485 sendiri ke board ini.
//
// Peta register Modbus TCP (unit ID MBTCP_UNIT_ID, FC03 dan FC04 membaca bank yang SAMA, alamat 0-based):
//   0 .. 36   salinan mentah input register MV145 dengan alamat yang sama (word tinggi dulu, seperti alat).
//             Yang diisi: 2..20 dan 27..36 (lihat config.h). Sisanya 0.
//               2-3 flow % (FLOAT)        4-5 flow unit alat (FLOAT)   6-7 kecepatan m/s (FLOAT)
//               8-9 T+ (UINT32)  10 T+ info (MSB overflow, LSB desimal)  14-15 T- (UINT32)  16 T- info
//               20 flag 1 (MSB) / flag 2 (LSB)   27 baterai %   34 jumlah alarm   35-36 flow l/s (FLOAT)
//   100 COMM_OK     1 = pembacaan terakhir sukses dan umurnya < STALE_AFTER_S
//   101 COMM_LOST   1 = sudah pernah dicoba tetapi COMM_OK = 0 (untuk alarm FUXA)
//   102 PIPE_EMPTY  flag 2 bit 0       103 COIL_ERR  flag 2 bit 1
//   104 FLOW_MIN    flag 1 bit 7       105 FLOW_MAX  flag 1 bit 6
//   106 AGE_S       detik sejak pembacaan sukses terakhir (65535 = belum pernah)
//   107 NEXT_S      detik menuju pembacaan berikutnya
//   108 OK_COUNT    109 ERR_COUNT (16 bit, berputar)
//   110 LAST_ERR    0 OK, 1 timeout/tidak ada balasan, 2 CRC/format salah, 100+n exception Modbus n
//   111 UPTIME_MIN  112 FW_REV
// Tulis (FC05/06/15/16) ditolak dengan exception 01: board ini hanya membaca.
#include <Arduino.h>
#include <ETH.h>
#include <WiFi.h>
#include "config.h"
#if NET_USE_WIFI
#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"
#else
#error "NET_USE_WIFI 1 butuh include/wifi_secrets.h (salin dari wifi_secrets.example.h)"
#endif
#endif

#if USB_MODBUS_RTU
#define LOG Serial0                    // UART0 (GPIO43/44); USB dipakai Modbus RTU
#else
#define LOG Serial
#endif

#define FW_REV 2   // rev2: MV145 lewat jembatan Waveshare di SERIAL1 GPIO17/18

// ---------------------------------------------------------------- register bank
static const uint16_t BANK_SIZE = 128;
static uint16_t bank[BANK_SIZE];
enum : uint16_t {
  R_COMM_OK = 100, R_COMM_LOST, R_PIPE_EMPTY, R_COIL_ERR, R_FLOW_MIN, R_FLOW_MAX,
  R_AGE_S, R_NEXT_S, R_OK_COUNT, R_ERR_COUNT, R_LAST_ERR, R_UPTIME_MIN, R_FW_REV
};

// ---------------------------------------------------------------- Modbus RTU master
static HardwareSerial& RS485 = Serial1;   // nama lama; sekarang UART TTL ke jembatan Waveshare

static uint16_t crc16(const uint8_t* d, size_t n) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

// Baca `count` register dengan FC03 (holding) atau FC04 (input). Return 0 sukses, atau kode LAST_ERR.
static uint16_t mbRead(uint8_t slave, uint8_t fc, uint16_t addr, uint8_t count, uint16_t* out) {
  uint8_t req[8] = {slave, fc, (uint8_t)(addr >> 8), (uint8_t)addr, 0, count, 0, 0};
  uint16_t c = crc16(req, 6);
  req[6] = c & 0xFF;
  req[7] = c >> 8;

  while (RS485.available()) RS485.read();
#if MB_DE_PIN >= 0
  digitalWrite(MB_DE_PIN, HIGH);
#endif
  RS485.write(req, sizeof(req));
  RS485.flush();
#if MB_DE_PIN >= 0
  digitalWrite(MB_DE_PIN, LOW);
#endif

  uint8_t buf[5 + 2 * 125];
  size_t need = 5 + 2 * (size_t)count, n = 0;
  uint32_t t0 = millis();
  while (millis() - t0 < MB_TIMEOUT_MS && n < need) {
    while (RS485.available() && n < sizeof(buf)) {
      buf[n++] = RS485.read();
      if (n == 2 && (buf[1] & 0x80)) need = 5;  // frame exception
    }
    delay(1);
  }
  delay(MB_FRAME_GAP_MS);

  if (n < 5) return 1;
  if (buf[1] & 0x80) {
    uint16_t rc = crc16(buf, 3);
    if (buf[0] == slave && buf[3] == (rc & 0xFF) && buf[4] == (rc >> 8)) return 100 + buf[2];
    return 2;
  }
  if (n < need) return 1;
  uint16_t rc = crc16(buf, need - 2);
  if (buf[need - 2] != (rc & 0xFF) || buf[need - 1] != (rc >> 8)) return 2;
  if (buf[0] != slave || buf[1] != fc || buf[2] != 2 * count) return 2;
  for (uint8_t i = 0; i < count; i++) out[i] = ((uint16_t)buf[3 + 2 * i] << 8) | buf[4 + 2 * i];
  return 0;
}

static uint16_t readBlock(uint8_t fc, uint16_t start, uint8_t count, uint16_t* out) {
  uint16_t err = 1;
  for (int a = 0; a <= MB_RETRIES; a++) {
    err = mbRead(MV145_ID, fc, start, count, out);
    if (err == 0 || err >= 100) break;  // exception: alat menjawab, percobaan ulang tidak berguna
    delay(200);
  }
  return err;
}

// ---------------------------------------------------------------- jadwal baca MV145
static bool everTried = false;
static bool everOk = false;
static uint32_t lastOkMs = 0;
static uint32_t nextReadMs = FIRST_READ_S * 1000UL;
static uint16_t okCount = 0, errCount = 0, lastErr = 0;
static uint16_t lastFlags = 0;

static float wordsToFloat(uint16_t hi, uint16_t lo) {
  uint32_t u = ((uint32_t)hi << 16) | lo;
  float f;
  memcpy(&f, &u, sizeof(f));
  return f;
}

static void readMv145() {
#if TEST_WITH_ABB_DRIVE
  uint16_t a[9], b[1];
  uint16_t err = readBlock(0x03, 102, 9, a);          // par 0103..0111
  if (err == 0) err = readBlock(0x03, 3, 1, b);        // Status Word 40004
#else
  uint16_t a[MV_BLK_A_COUNT], b[MV_BLK_B_COUNT];
  uint16_t err = readBlock(0x04, MV_BLK_A_START, MV_BLK_A_COUNT, a);
  if (err == 0) err = readBlock(0x04, MV_BLK_B_START, MV_BLK_B_COUNT, b);
#endif
  everTried = true;
  lastErr = err;

  if (err == 0) {
    // Hanya salin kalau KEDUA blok sukses -> FUXA tidak pernah melihat campuran data lama/baru.
#if TEST_WITH_ABB_DRIVE
    for (int i = 0; i < 9; i++) bank[40 + i] = a[i];
    bank[49] = b[0];
    lastFlags = 0;
#else
    for (int i = 0; i < MV_BLK_A_COUNT; i++) bank[MV_BLK_A_START + i] = a[i];
    for (int i = 0; i < MV_BLK_B_COUNT; i++) bank[MV_BLK_B_START + i] = b[i];
    lastFlags = bank[20];
#endif
    everOk = true;
    lastOkMs = millis();
    okCount++;
    nextReadMs = millis() + READ_PERIOD_S * 1000UL;
#if TEST_WITH_ABB_DRIVE
    LOG.printf("[TES-ABB] OK freq=%.1f Hz arus=%.1f A dcbus=%u V status=0x%04X (bank 40..49)\n",
                  bank[40] / 10.0f, bank[41] / 10.0f, bank[44], bank[49]);
#else
    LOG.printf("[MV145] OK flow=%.2f l/s (%.2f unit) T+=%lu batt=%u%% flags=0x%04X\n",
                  wordsToFloat(bank[35], bank[36]), wordsToFloat(bank[4], bank[5]),
                  (unsigned long)(((uint32_t)bank[8] << 16) | bank[9]), bank[27], bank[20]);
#endif
  } else {
    errCount++;
    nextReadMs = millis() + RETRY_PERIOD_S * 1000UL;
    LOG.printf("[MV145] GAGAL err=%u (1 timeout, 2 CRC/format, 1xx exception) -> coba lagi %u s\n",
                  err, (unsigned)RETRY_PERIOD_S);
  }
}

static void updateStatus() {
  uint32_t now = millis();
  uint32_t age = everOk ? (now - lastOkMs) / 1000UL : 65535UL;
  bool ok = everOk && lastErr == 0 && age < STALE_AFTER_S;
  bank[R_COMM_OK] = ok;
  bank[R_COMM_LOST] = everTried && !ok;
  // Flag alat hanya berarti bila data segar; saat comm putus jangan tampilkan alarm proses basi.
  bank[R_PIPE_EMPTY] = ok && (lastFlags & 0x0001);
  bank[R_COIL_ERR]   = ok && (lastFlags & 0x0002);
  bank[R_FLOW_MIN]   = ok && (lastFlags & 0x8000);
  bank[R_FLOW_MAX]   = ok && (lastFlags & 0x4000);
  bank[R_AGE_S] = age > 65535UL ? 65535 : age;
  int32_t nx = (int32_t)(nextReadMs - now) / 1000;
  bank[R_NEXT_S] = nx < 0 ? 0 : nx;
  bank[R_OK_COUNT] = okCount;
  bank[R_ERR_COUNT] = errCount;
  bank[R_LAST_ERR] = lastErr;
  bank[R_UPTIME_MIN] = (now / 60000UL) & 0xFFFF;
  bank[R_FW_REV] = FW_REV;
}

// ---------------------------------------------------------------- Ethernet
static volatile bool ethUp = false;

static void onNetEvent(arduino_event_id_t ev) {
  switch (ev) {
    case ARDUINO_EVENT_ETH_START:
      ETH.setHostname(HOSTNAME);
#if USE_STATIC_IP
      ETH.config(IPAddress(STATIC_IP), IPAddress(STATIC_GW), IPAddress(STATIC_MASK), IPAddress(STATIC_DNS));
#endif
      break;
    case ARDUINO_EVENT_ETH_GOT_IP:
      ethUp = true;
      LOG.printf("[ETH] IP %s\n", ETH.localIP().toString().c_str());
      break;
#if NET_USE_WIFI
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      ethUp = true;
      LOG.printf("[WIFI] IP %s  RSSI %d dBm\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
      break;
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      if (ethUp) LOG.println("[WIFI] terputus, menyambung ulang");
      ethUp = false;
      break;
#endif
    case ARDUINO_EVENT_ETH_DISCONNECTED:
    case ARDUINO_EVENT_ETH_STOP:
      ethUp = false;
      LOG.println("[ETH] link down");
      break;
    default: break;
  }
}

// ---------------------------------------------------------------- Modbus TCP server
static WiFiServer server(MBTCP_PORT);
static bool serverStarted = false;

struct Conn {
  WiFiClient c;
  uint8_t buf[260];
  size_t n = 0;
  uint32_t lastRx = 0;
};
static Conn conns[MBTCP_MAX_CLIENTS];
static uint32_t tcpRequests = 0;

static void sendException(Conn& k, const uint8_t* mbap, uint8_t fc, uint8_t code) {
  uint8_t r[9];
  memcpy(r, mbap, 4);           // transaction id + protocol id
  r[4] = 0; r[5] = 3;           // length = unit + fc + code
  r[6] = mbap[6];
  r[7] = fc | 0x80;
  r[8] = code;
  k.c.write(r, sizeof(r));
}

// Proses satu frame lengkap di awal k.buf. Return panjang frame yang dikonsumsi.
static size_t handleFrame(Conn& k) {
  const uint8_t* f = k.buf;
  uint16_t len = ((uint16_t)f[4] << 8) | f[5];          // unit + PDU
  size_t total = 6 + len;
  uint8_t unit = f[6], fc = f[7];
  tcpRequests++;

  if (MBTCP_UNIT_ID != 0 && unit != MBTCP_UNIT_ID && unit != 0 && unit != 255) {
    sendException(k, f, fc, 0x0B);                      // gateway target device failed to respond
    return total;
  }
  if (fc != 0x03 && fc != 0x04) {
    sendException(k, f, fc, 0x01);                      // illegal function (board hanya-baca)
    return total;
  }
  if (len < 6) { sendException(k, f, fc, 0x03); return total; }
  uint16_t addr = ((uint16_t)f[8] << 8) | f[9];
  uint16_t qty  = ((uint16_t)f[10] << 8) | f[11];
  if (qty < 1 || qty > 125) { sendException(k, f, fc, 0x03); return total; }
  if ((uint32_t)addr + qty > BANK_SIZE) { sendException(k, f, fc, 0x02); return total; }

  uint8_t r[9 + 250];
  memcpy(r, f, 4);
  uint16_t rl = 3 + 2 * qty;
  r[4] = rl >> 8; r[5] = rl & 0xFF;
  r[6] = unit; r[7] = fc; r[8] = 2 * qty;
  for (uint16_t i = 0; i < qty; i++) {
    r[9 + 2 * i] = bank[addr + i] >> 8;
    r[10 + 2 * i] = bank[addr + i] & 0xFF;
  }
  k.c.write(r, 9 + 2 * qty);
  return total;
}

static void tcpService() {
  if (!ethUp) return;
  if (!serverStarted) {
    server.begin();
    server.setNoDelay(true);
    serverStarted = true;
    LOG.printf("[TCP] Modbus TCP server di port %u\n", (unsigned)MBTCP_PORT);
  }

  WiFiClient nc = server.accept();
  if (nc) {
    int slot = -1;
    for (int i = 0; i < MBTCP_MAX_CLIENTS; i++) if (!conns[i].c.connected()) { slot = i; break; }
    if (slot < 0) {                                       // penuh: ganti klien paling lama diam
      slot = 0;
      for (int i = 1; i < MBTCP_MAX_CLIENTS; i++) if (conns[i].lastRx < conns[slot].lastRx) slot = i;
      conns[slot].c.stop();
    }
    conns[slot].c = nc;
    conns[slot].n = 0;
    conns[slot].lastRx = millis();
    LOG.printf("[TCP] klien %s di slot %d\n", nc.remoteIP().toString().c_str(), slot);
  }

  for (auto& k : conns) {
    if (!k.c.connected()) { k.n = 0; continue; }
    while (k.c.available() && k.n < sizeof(k.buf)) {
      k.buf[k.n++] = k.c.read();
      k.lastRx = millis();
    }
    while (k.n >= 8) {
      uint16_t proto = ((uint16_t)k.buf[2] << 8) | k.buf[3];
      uint16_t len = ((uint16_t)k.buf[4] << 8) | k.buf[5];
      if (proto != 0 || len < 2 || len > 254) { k.c.stop(); k.n = 0; break; }   // bukan Modbus TCP
      size_t total = 6 + len;
      if (k.n < total) break;                             // frame belum lengkap
      size_t used = handleFrame(k);
      memmove(k.buf, k.buf + used, k.n - used);
      k.n -= used;
    }
    if (k.n >= sizeof(k.buf)) { k.c.stop(); k.n = 0; }
    if (millis() - k.lastRx > MBTCP_IDLE_MS) { k.c.stop(); k.n = 0; }
  }
}

// ---------------------------------------------------------------- Modbus RTU slave di USB
#if USB_MODBUS_RTU
static uint8_t usbBuf[256];
static size_t usbN = 0;
static uint32_t usbLastRx = 0;
static uint32_t usbRequests = 0;

static void usbSend(uint8_t* r, size_t n) {
  uint16_t c = crc16(r, n);
  r[n] = c & 0xFF;
  r[n + 1] = c >> 8;
  Serial.write(r, n + 2);
}

static void usbHandle(const uint8_t* f, size_t n) {
  if (n < 8) return;
  uint16_t c = crc16(f, n - 2);
  if (f[n - 2] != (c & 0xFF) || f[n - 1] != (c >> 8)) return;      // CRC salah: diam (aturan RTU)
  uint8_t unit = f[0], fc = f[1];
  if (unit == 0) return;                                            // broadcast: tidak dijawab
  if (MBTCP_UNIT_ID != 0 && unit != MBTCP_UNIT_ID) return;          // bukan untuk kita
  usbRequests++;
  uint8_t r[5 + 250];
  r[0] = unit;
  if (fc != 0x03 && fc != 0x04) { r[1] = fc | 0x80; r[2] = 0x01; usbSend(r, 3); return; }
  uint16_t addr = ((uint16_t)f[2] << 8) | f[3];
  uint16_t qty  = ((uint16_t)f[4] << 8) | f[5];
  if (qty < 1 || qty > 125) { r[1] = fc | 0x80; r[2] = 0x03; usbSend(r, 3); return; }
  if ((uint32_t)addr + qty > BANK_SIZE) { r[1] = fc | 0x80; r[2] = 0x02; usbSend(r, 3); return; }
  r[1] = fc;
  r[2] = 2 * qty;
  for (uint16_t i = 0; i < qty; i++) {
    r[3 + 2 * i] = bank[addr + i] >> 8;
    r[4 + 2 * i] = bank[addr + i] & 0xFF;
  }
  usbSend(r, 3 + 2 * qty);
}

static void usbRtuService() {
  while (Serial.available()) {
    uint8_t b = Serial.read();
    if (usbN < sizeof(usbBuf)) usbBuf[usbN++] = b;
    usbLastRx = millis();
  }
  if (usbN && millis() - usbLastRx >= USB_RTU_GAP_MS) {
    usbHandle(usbBuf, usbN);
    usbN = 0;
  }
}
#endif

// ---------------------------------------------------------------- Arduino
void setup() {
  LOG.begin(115200);
#if USB_MODBUS_RTU
  Serial.begin(115200);                // USB CDC = Modbus RTU slave
  Serial.setTxTimeoutMs(0);            // jangan macet bila PC tidak membuka port
#endif
#if TEST_WITH_ABB_DRIVE
  LOG.println("!! MODE TES: membaca VSD ABB (FC03), BUKAN MV145. Set TEST_WITH_ABB_DRIVE 0 untuk lapangan !!");
#endif
  LOG.printf("\nKhursLabs flow gateway (MV145 -> Modbus TCP) rev %d, MV145 tx%d rx%d @%d\n", FW_REV, MB_TX_PIN, MB_RX_PIN, MB_BAUD);
#if MB_DE_PIN >= 0
  pinMode(MB_DE_PIN, OUTPUT);
  digitalWrite(MB_DE_PIN, LOW);
#endif
  RS485.begin(MB_BAUD, MB_FORMAT, MB_RX_PIN, MB_TX_PIN);

  WiFi.onEvent(onNetEvent);
#if NET_USE_WIFI
  LOG.printf("[WIFI] mode tes WiFi, SSID \"%s\" (DHCP). W5500 tidak dipakai.\n", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(HOSTNAME);
  WiFi.setSleep(false);              // server Modbus TCP harus cepat menjawab
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
#else
  ETH.begin(ETH_PHY_W5500, 1, W5500_CS_PIN, W5500_INT_PIN, W5500_RST_PIN,
            SPI3_HOST, W5500_SCK_PIN, W5500_MISO_PIN, W5500_MOSI_PIN, W5500_SPI_MHZ);
#endif
  updateStatus();
}

void loop() {
  if ((int32_t)(millis() - nextReadMs) >= 0) readMv145();   // blok RS485 maks +-6 s (2 blok x 3 coba x 1 s)
  updateStatus();
  tcpService();
#if USB_MODBUS_RTU
  usbRtuService();
#endif

  // Ethernet mati 10 menit -> restart (W5500 kadang perlu reset penuh)
  static uint32_t downSince = 0;
  if (ethUp) downSince = 0;
  else if (!downSince) downSince = millis();
#if !USB_MODBUS_RTU                    // jalur USB tidak butuh jaringan: jangan restart
  else if (millis() - downSince > 10UL * 60UL * 1000UL) ESP.restart();
#endif

  static uint32_t lastLog = 0;
  if (millis() - lastLog > 10000) {
    lastLog = millis();
    int nc = 0;
    for (auto& k : conns) nc += k.c.connected();
    LOG.printf("[NET] eth=%s link=%s ip=%s klien=%d req=%lu | [MV145] comm=%u umur=%us berikut=%us ok=%u err=%u last=%u\n",
#if NET_USE_WIFI
                  ethUp ? "UP(wifi)" : "DOWN(wifi)", WiFi.isConnected() ? "yes" : "no", WiFi.localIP().toString().c_str(),
#else
                  ethUp ? "UP" : "DOWN", ETH.linkUp() ? "yes" : "no", ETH.localIP().toString().c_str(),
#endif
                  nc, (unsigned long)tcpRequests, bank[R_COMM_OK], bank[R_AGE_S], bank[R_NEXT_S],
                  okCount, errCount, lastErr);
  }
  delay(2);
}
