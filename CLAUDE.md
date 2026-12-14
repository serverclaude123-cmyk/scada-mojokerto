# SCADA Mojokerto – 2 VSD ABB via ESP32, MQTT, FUXA

Bahasa kerja: Indonesia. Proyek dikerjakan bergantian di PC Windows (hari kerja) dan Mac mini (Sabtu–Minggu).
Percakapan Claude tidak ikut pindah komputer; file ini adalah catatan serah-terima. Perbarui bagian "Status" setiap selesai sesi.

## Arsitektur
- VSD ×2 (target ABB ACS550; untuk tes dipakai ACS310) –Modbus RTU RS485– ESP32. ESP32 MEMBACA freq/arus/status **dan MENULIS setpoint** (REFERENCE 1, 40002). ESP32 tidak pernah menulis Control Word, jadi tidak bisa start/stop motor.
- **Revisi 23 Nov 2026 — server pindah ke PC#2.** PC#2 = `DESKTOP-3HEVBT2` (user `Admin`) di ruang
  pompa menjalankan Mosquitto + FUXA dan mengambil alih IP 192.168.1.10. PC#1 = `desktop-3n6b83h`
  (user `AIOPC`, dulu server, Tailscale 100.93.24.7) sekarang HANYA browser lewat Tailscale ke
  `http://<ip-tailscale-pc2>:1881`. Panduan + skrip: `deploy/MIGRASI-PC2.md`,
  `deploy/backup-server-pc1.ps1`, `deploy/pc1-jadi-viewer.cmd`, `deploy/setup-server-pc2.ps1`.
  Path di PC#2: Node/FUXA `C:\Tools`, data FUXA `C:\ProgramData\fuxa`, Mosquitto
  `C:\Program Files\mosquitto` + data `C:\ProgramData\mosquitto`. Path `C:\Users\AIOPC\...` di
  bawah ini milik PC#1 (riwayat).
- **Broker MQTT ada di PC lokal** (PC server = PC#2, 192.168.1.10, plain 1883), BUKAN lagi cloud free tier. ESP32 publish ke situ; FUXA dan klien remote (PC lain / HP) subscribe ke broker yang sama.
- PLC M221 (LAN, Modbus TCP server) mengirim ON/OFF ke VSD lewat output hardwired. FUXA (PC lokal) subscribe MQTT untuk monitoring dan menulis coil ke PLC untuk perintah remote.
- Detail wiring, parameter drive, topik MQTT, program PLC, setup FUXA: lihat `README.md`. PDF seting drive: `docs/Setting_VSD_ACS550_Modbus.pdf`, `docs/Setting_VSD_ACS310_Modbus_TEST.pdf`.
- Gambar arsitektur + wiring RS485 + jalur perintah PLC: `docs/arsitektur-wiring.html` (buka di browser, bisa di-print A3).
- Proyek FUXA siap import: `fuxa/scada-mojokerto.fuxap`, dibuat oleh `fuxa/make_project.py`. Lihat `fuxa/README.md`.
  Sudah diuji import ke FUXA 1.3.5: kedua device dimuat tanpa error, view ter-render, alarm masuk.
  Empat jebakan yang sudah ketemu dan terpakai di generator: (1) driver Modbus tidak ikut paket npm,
  harus pasang plugin `modbus-serial`; (2) `memaddress` coil harus `'000000'`, bukan `'0'`;
  (3) tombol butuh `<foreignObject>` + `<BUTTON id="B-<gid>">`, `<rect>` saja tampil tanpa teks;
  (4) nama event memakai bentuk PENDEK (`mousedown`, `onSetValue`) — bentuk `shapes.event-*` di
  `hmi.ts` master belum dirilis dan membuat event mati diam-diam di 1.3.5.
  Cara memastikan format apa pun di FUXA: atur lewat editor, lalu baca `GET /api/project`.
- Tombol START/STOP = momentary: `mousedown` tulis 1, `mouseup` tulis 0. PLC tetap wajib
  `RESET %M0..%M3` sendiri; kalau browser mati di tengah tekanan, bit tertinggal 1 dan
  dengan pola SET/RESET itu bikin STOP tidak pernah bisa mematikan motor.

## Hardware ESP32
KhursLabs "ESP32-S3 IoT Acquisition RS485 Modbus-Ethernet" (ESP32-S3-WROOM-1 + modul W5500 Lite).
Pin dari silkscreen board (belum dikonfirmasi ke dokumentasi vendor, tidak ada dokumentasi online):
- W5500: CS 5, MOSI 11, SCK 12, MISO 13, RST 21 (SPI sama dengan slot TF card).
  **INT 47 dari silkscreen TERNYATA SALAH.** Dengan IRQ 47, link terdeteksi (`link=yes`)
  karena itu dibaca lewat register SPI, tapi paket masuk tidak pernah diproses:
  DHCP tidak dapat jawaban (`ip=0.0.0.0`), IP statis terpasang tapi ARP tidak dibalas,
  dan MQTT selalu `rc=-2`. Solusinya `W5500_INT_PIN -1` = mode polling, tidak bergantung
  pin IRQ sama sekali. Begitu diubah: DHCP langsung dapat IP dan MQTT connect.
- `W5500_SPI_MHZ 8` (default core 20). Diturunkan saat menelusuri masalah di atas;
  BUKAN itu penyebabnya dan belum diuji apakah 20 MHz juga jalan. Dibiarkan 8 karena aman.
- RS485 transceiver: **TX 15 / RX 16** di UART1, dari contoh resmi KhursLabs `Test_sht20_RS485.ino`
  (`rxPin = 16 // RX2`, `txPin = 15 // TX2`, `HardwareSerial modul(1)`, 9600 8N1).
  Terminal sekrup "SERIAL 1" (17/18) di casing adalah breakout UART TTL yang TERPISAH, bukan jalur RS485 —
  asumsi lama yang memakai 17/18 untuk RS485 itu keliru dan tidak akan pernah dapat balasan.
  Contoh vendor tidak menggerakkan DE/RE sama sekali -> transceiver auto-direction (`RS485_DE_PIN = -1`), terkonfirmasi.
  Hati-hati: komentar header di file contoh itu salah (menulis RX 18 / TX 19 / RTS 14); percayai kodenya, bukan komentarnya.
- Terminal lain: I2C SDA/SCL, ADC A0–A3, digital 14/38.

## Firmware (`firmware/`, PlatformIO, platform pioarduino = arduino-esp32 3.x)
- `include/config.h`: pin, IP statis (192.168.1.50), baud (`MB_BAUD`, harus sama dengan par 5303 drive), alamat register, topik MQTT.
- `include/secrets.h`: tidak ada di Git. Salin dari `secrets.example.h` dan isi data broker.
- Alamat register (PDU, 0-based = nomor 4xxxx − 40001), terverifikasi di manual ACS550/ACS310 dan sebagian dengan Modbus Poll di ACS310:
  Status Word 40004→3, par 0103 freq out→102, 0104 arus→103, 0107 DC bus→106, 0109 volt out→108, 0111 EXT REF1 (0,1 Hz)→110.
- Bit Status Word (profil ABB, 5305 = ABB DRV LIM): bit0 RDY_ON, bit1 RDY_RUN, bit2 RDY_REF (run), bit3 TRIPPED.
- Referensi frekuensi via Modbus: tulis register 40002 (alamat 1, FC06); 20000 = par 1105 REF1 MAX; butuh par 1103 = 8 (COMM) dan panel REM.
  **AKTIF** (`ALLOW_SETPOINT_WRITE 1`) karena memang bagian arsitektur. Perintah masuk lewat MQTT
  `scada/mojokerto/vsdN/cmd/freq_set` (publish tanpa retained), ditulis di `pollAll()` bukan di callback MQTT, dan di-clamp
  ke `REF_CLAMP_MIN_HZ`…`REF_CLAMP_MAX_HZ`. Ada `#error` kalau `REG_REF1` sampai 0 (itu Control Word 40001).
- Par 0103..0111 dibaca satu FC03 (`MB_BLOCK_READ 1`, alamat 102 × 9 register). Kalau drive menolak rentangnya,
  firmware otomatis balik ke pembacaan satu-satu dan mencetak `[MB] … ditolak` di serial monitor.
- Build: `cd firmware && pio run` (Mac: `brew install platformio`; Windows: Python + `pip install platformio`).
  Di Windows PC kantor unduhan lambat/DNS bermasalah; set `PLATFORMIO_DEFAULT_REQUESTS_TIMEOUT=300`.
- Toolchain di PC Windows ini (tanpa hak admin, MSI per-user diblokir 0x80070003):
  Git portable `C:\Users\AIOPC\PortableGit`, Python standalone `C:\Users\AIOPC\Tools\python` (python-build-standalone 3.12.16),
  PlatformIO 6.2.0 via `pip`. Ketiganya sudah masuk PATH user. Core yang terpasang: espressif32@55.3.312 / arduino-esp32 3.3.12.
  DNS `github.com` di jaringan ini memang putus-putus (unduhan core libs pernah mandek di 0 byte lalu
  gagal `getaddrinfo failed`). Kalau terulang: unduh file-nya manual dengan `curl -L -C - --retry 20`
  ke `<core>/.cache/downloads/<sha1(url)>` — PlatformIO menamai cache dengan `sha1(url + checksum)`
  dan langsung memakainya tanpa menyentuh GitHub lagi.
- **Core PlatformIO dipindah ke `C:\pio`** (`PLATFORMIO_CORE_DIR` di env user), BUKAN `~/.platformio`.
  Sebabnya batas 260 karakter path Windows: `esp32-arduino-libs/esp32c5/include/espressif__esp_matter/
  connectedhomeip/connectedhomeip/src/app/clusters/camera-av-settings-user-level-management-server/...`
  sudah pas 260 karakter dari `C:\Users\AIOPC\.platformio`, jadi unpack gagal dengan `FileNotFoundError`.
  Long path di registry butuh admin (tidak ada di PC ini), jadi jalan keluarnya memperpendek akar path.
  Jangan dikembalikan ke `~/.platformio` di Windows.
- FUXA untuk uji coba di PC ini: Node 22 portable `C:\Users\AIOPC\Tools\node-v22.23.4-win-x64`,
  FUXA via `npm i -g @frangoteam/fuxa` di `C:\Users\AIOPC\Tools\npm-global`, dijalankan lewat
  `C:\Users\AIOPC\Tools\start-fuxa.cmd` (skrip ini mengisi PATH supaya FUXA bisa memanggil `npm`
  saat memasang plugin). Buka http://localhost:1881.

## Temuan penting soal drive (dari sesi tes)
- ACS310: parameter group 53 baru terlihat bila `1611 PARAMETER VIEW = 3 (LONG VIEW)`.
- Setting minimum komunikasi: 9802 = STD MODBUS (set dulu), 5302 = ID, 5303 = baud, 5304 = 8 NONE 1, 5305 = ABB DRV LIM/FULL (5305 = 1 adalah DCU, bukan ABB), 3018 = NOT SEL.
- Default pabrik 5304 di ACS550 = 8N2 (bukan 8N1). Pilih berdasarkan nama di panel.
- Polaritas ACS310: terminal 24 = B(+), 25 = A(−), 26 = GND_A; jumper J701 = terminasi. ACS550: X1:29 = B(+), 30 = A(−), 31 = AGND, DIP J2 = terminasi.
- Pada ACS310 tes, parameter (5303, 1611) kembali ke default setelah daya dimatikan; penyebabnya belum ditemukan (1602/1607 tidak sempat dicek).
- 1104 REF1 MIN dan 1105 REF1 MAX ber-resolusi 0,1 Hz (500 = 50,0 Hz). Pernah 1105 tertulis 250 lewat Modbus (address 1104 = par 1105).
- Modbus Poll (Windows) alamat zero-based; jangan centang "PLC Addresses (Base 1)".

## Status (ubah tiap sesi)
- **14 Des 2026 — viewer PC#1 berputar / 'FUXA Loading...':** PC#1 di jaringan internet lain; jalur PC#2 -> PC#1
  membuang paket > ~1330 byte (Tailscale direct IPv6; `tailscale ping --size 1200` OK, `1300` timeout). Gejala: /api/version
  bisa, halaman besar macet, di PC#2 koneksi FinWait1. **Jangan** TS_DEBUG_MTU=1200 (Tailscale gagal start 'no backend';
  dibatalkan `deploy/pc2-tailscale-mtu-batal.cmd`). Solusi terpasang: `deploy/pc2-tailscale-mtu-ipv4.cmd` = MTU IPv4
  adapter Tailscale 1200 + tugas SYSTEM 'SCADA Tailscale MTU' (startup+2 mnt) & '... 30m'. Event log 30 hari pertama kali
  ~8 MB (lewat jalur rusak ~33 KB/s), sesudahnya cache localStorage.
- **14 Des 2026:** FUXA produksi sudah rev 64324b84 (Flow Waveshare .51). EVENT LOG jadi **30 hari**: `fuxa/widgets/event-log.html`
  (DAYS 30, MAX_ROWS 3000, buang event > 30 hari) SUDAH dipasang di `C:\ProgramData\fuxa\_widgets\` (backup lama
  `event-log-24jam-backup.html`). Uji: 335 event sejak 24/11, respons /api/daq 8,3 MB, muat ~3-12 s. Historian retensi
  'none' (arsip sejak 1 Nov, ~29 MB) -- jangan diubah. Viewer PC#1 lewat Tailscale (direct, ~106 ms) lambat karena 8 MB tiap buka ->
  widget menyimpan event di localStorage; buka ulang hanya ambil data sejak terakhir (uji: 2 KB, 335 baris langsung tampil). Label '(30 hari)' = rev **a398819f** (Desktop), belum dimuat.
- **12 Des 2026 sore — KhursLabs DILEPAS.** Flow: MV145 → Waveshare ESP32-S3-Relay-1CH → **WiFi** Modbus TCP
  **192.168.1.51:502** → FUXA. Firmware `firmware-flow-ws/` FW 3 (peta register sama dengan `firmware-flow/` + reg 31
  RSSI), baca 900 s, log TCP :23, OTA (password + WiFi di `include/secrets.h`, gitignored). TERBUKTI: 208,03 l/s,
  24,76 %, RSSI −35 dBm pintu panel tertutup. FUXA rev **64324b84** (device `Flow Waveshare` → .51, baris Sinyal WiFi)
  diuji di FUXA test dengan data live; copy di Desktop PC#2, **belum dimuat di produksi**. Daya Waveshare sementara
  dari USB PC#2 — ganti PSU 5 V DIN untuk permanen.
- **12 Des 2026 — PC#2 mati sendiri:** event log = sinyal tombol power/sleep palsu dari casing (shutdown 0x500ff,
  hibernate macet → Kernel-Power 41) + listrik putus (sekarang ada UPS). Skrip admin
  `deploy/pc2-abaikan-tombol-power.cmd` (tombol diabaikan, hibernate off) di Desktop PC#2, **belum dijalankan**.
  BIOS tidak punya "Restore on AC Power Loss". Waveshare **FW 4**: relay CH1 = tombol power PC#2 (COM/NO paralel
  PWR_SW) + watchdog ping (reg 32..37, `README` firmware-flow-ws). Terpasang via OTA, PC#2 terdeteksi hidup,
  watchdog **MATI** sampai kabel relay terpasang dan `press` diuji.
- **12 Des 2026 (PC#2 = hostname PCLOCALMOJOKERTO):** rantai flow baru: MV145 → Waveshare ESP32-S3-Relay-1CH
  (RS485 terisolasi+TVS, `firmware-flow-ws/` = jembatan transparan, RS485 GPIO17/18, link UART IO1/IO2) →
  KhursLabs SERIAL 1 17/18 (`firmware-flow/` FW 2, `LINK_VIA_WAVESHARE 1`, auto-swap TX/RX) → Modbus TCP
  192.168.1.50 → FUXA. PLC rev16 (flow dihapus dari IOScanner) siap compile. Python 3.12 `C:\Tools\python312`
  + PlatformIO 6.2.0 di PC#2, core `C:\pio`. FUXA produksi rev 998269b7 kehilangan tag status koneksi
  (lampu PLC merah) → muat b4d49a81. Viewer PC#1: `buka-scada.ps1` diperbaiki (Edge latar belakang).
- **6 Des 2026 (PC#2):** Gateway flow `firmware-flow/` (KhursLabs ESP32-S3, 192.168.1.50) DITULIS, **belum
  di-compile** (PC#2 belum punya PlatformIO; PC#1 punya di `C:\pio`). Baca MV145 tiap 15 menit, server
  Modbus TCP :502, peta register di `firmware-flow/README.md`. FUXA rev **b4d49a81**: tag flow pindah ke
  device `Flow ESP32` (nama tag sama), lampu ESP32/MV145 + umur data, alarm `AL_FLOW_GW`; uji muat di
  FUXA test OK, belum dipasang di produksi. Sisa: compile+flash, wiring (SPD RS485 tegangan rendah), PLC rev16
  (hapus device flow dari IOScanner).
- **4 Des 2026 (PC#2):** PLC rev13 terpasang & stabil (4 VSD OK). FUXA rev b06576f9: tampilan terang, nama
  **SPAM Mojolagres**, logo, jam/tanggal, EVENT LOG (`fuxa/widgets/event-log.html` dari historian, tanpa alarm
  COMM), viewer PC#1 pindah alamat LAN/Tailscale otomatis — file siap, pemuatan di FUXA produksi oleh user.
  Flow meter MV145 (baterai saja) **terbaca** 14:33 setelah SPD Helox di jalur RS485 dilepas, tapi saat satu bus
  dengan 4 VSD ia membuat semua VSD timeout -> MV145 DILEPAS dari bus. PLC rev14 (baca flow tiap 15 menit via
  trigger sisi naik `%M130`) compile OK & di-download; **rev15** = rev14 dengan `R %M91` (flow off) siap compile.
  Rencana: MV145 dibaca ESP32 Ethernet sendiri (MQTT), lalu device flow dihapus dari IOScanner.
  Git portable di PC#2: `C:\Tools\PortableGit\cmd\git.exe`, clone di `C:\Users\Admin\claude\repo-scada-mojokerto`.
- [x] **Migrasi server PC#1 → PC#2 SELESAI** (23 Nov 2026). PC#2 statis 192.168.1.10, Mosquitto 2.1.4
      service listen 0.0.0.0:1883, FUXA 1.3.5 (Node v22.23.4) task SYSTEM listen 0.0.0.0:1881.
      Terverifikasi: ESP32 192.168.1.50 connect ke broker, FUXA connect ke broker (localhost) dan
      ke PLC 192.168.1.113:502, layar FUXA menampilkan Gateway online + data live.
      PC#1: broker & FUXA dimatikan (pc1-jadi-viewer.cmd), data lama di PC#1 tetap untuk rollback.
      Catatan: non-admin tidak bisa melihat task FUXA (`Access is denied`) — itu wajar, task milik SYSTEM.
- [ ] Uji reboot PC#2 tanpa login; matikan Fast Startup + sleep di PC#2.
- **Arsitektur baru (23 Nov 2026, BELUM dipasang):** ESP32 dipensiunkan. PLC TM221CE24R = master
  Modbus RTU di SL1 (IOScanner) untuk 4× ACS580 + ISOIL MV145 flow meter + ACS550, 19200 8N1,
  start/stop hardwired, fault via status word, comm loss = Last speed.
  Rencana: `docs/rs485-bus-plc-master.md`. Program + commissioning: `docs/plc-program-m221.md`.
  Urutan slave mengikuti proyek user: ID1 VSD1 ACS550, ID2 VSD2 **ACS550** (dikoreksi 2 Des 2026, rev9), ID3 VSD3 (belum terpasang,
  `%M90`), ID4 flow MV145, ID5 VSD4 **ACS550** (dikoreksi 2 Des 2026, rev10), ID6 VSD5 ACS580. Proyek PLC `plc/mojokerto-rev12.smbp` dibuat oleh
  `plc/build_mojokerto_rev1.ps1` (di PC#2: `C:\Users\Admin\claude\`) — **compile tanpa error** (23 Nov 2026), belum
  di-download / diuji. Selector LOCAL/REMOTE + PB ON/OFF panel ada di `%I0.0`–`%I0.11`.
- [x] **PLC M221 membaca VSD1 ACS550 lewat RS485** (24 Nov 2026, rev6): status IOScanner 2, semua channel 0.
  Jebakan: Serial IOScanner M221 BERHENTI men-scan device setelah satu error ("If a communication
  interruption occurs, the IOScanner stops") -> rev5/6 reset `%S110` tiap 15 s. `LDR` pada bit sistem
  (`%S6`) ditolak compiler. Polarization SL1 bawaan tetap 4,7 kΩ (abu-abu, tidak bisa diubah).
- **FUXA untuk arsitektur PLC** (23 Nov 2026): `fuxa/scada-mojokerto-plc.fuxap` dari `fuxa/make_project_plc.js`
  (Node). **TERPASANG di FUXA produksi 24 Nov 2026** (rev `ff677152 (PLC)`), PLC menjalankan rev7 (rev8 siap: COMM_OK debounce 3 s). FUXA rev f9a03a0d: teks alarm per panel (TRIP/KOMUNIKASI PUTUS/WARNING), belum dipasang.
  Terbukti live: VSD1 COMM/REM, DC bus 266 V, setpoint dari FUXA ditulis ke drive (25 Hz -> par 0111 benar),
  VSD2/4/5 COMM merah (belum terpasang). Device MQTT dihapus dari FUXA; ESP32 dipensiunkan.
  Backup proyek lama: Desktop PC#2 `fuxa-produksi-backup-20261124-1055.fuxap` (berisi password broker, JANGAN di-commit).
  Lupa password admin FUXA: `deploy/reset-fuxa-login.ps1` -> admin / 123456. Menu Open Project = editor, ikon disket kiri atas.
- [ ] Belum diuji: START/STOP hardwired (selector LOCAL/REMOTE, PB panel), fault, comm lost, interlock e-stop,
      flow meter MV145 (word order `%M99`, pembagi totalizer), VSD2–VSD5.
      Tailscale PC#2 SUDAH terpasang: **100.122.186.109**, run unattended, key expiry dimatikan.
      PC#1 buka FUXA di `http://100.122.186.109:1881`; HP pakai host MQTT `100.122.186.109`.
- [x] Firmware ditulis untuk board KhursLabs, ditambah tegangan DC/output.
- [x] Komunikasi Modbus RTU ACS310 ↔ Modbus Poll terbukti jalan (Status Word terbaca).
- [x] **Firmware KOMPILASI BERSIH** (31 Okt 2026, PC Windows): espressif32@55.3.312 / arduino-esp32 3.3.12,
      RAM 9.7% (31908 B), Flash 56.7% (742970 B), tanpa warning. `ETH.begin(ETH_PHY_W5500, ..., SPI3_HOST, ...)`
      ternyata cocok dengan API 3.x — hanya terbukti meng-compile, belum pernah jalan di board.
- [x] Baca par 0103..0111 dalam satu FC03 + fallback otomatis; jalur tulis REFERENCE 1 ditulis (default MATI).
- [x] Proyek FUXA dibuat dan diuji import ke FUXA 1.3.5.
- [x] **TULIS SETPOINT TERBUKTI** (1 Nov 2026). Dari kotak isian di FUXA -> MQTT
      `vsd2/cmd/freq_set` -> ESP32 -> Modbus FC06 ke 40002 -> drive ACK.
      Buktinya `vsd2/cmd_ok` berubah 0 -> 1 tepat setelah perintah masuk.
      Diuji dengan 25 Hz (motor belum tersambung): `freq_set` membaca balik 25.0 -> skala benar.
      Setpoint dikembalikan ke 0 setelah tes.
- **Jebakan skala yang sudah ketemu dan sudah diperbaiki:** tes pertama 25 Hz diterima drive
  sebagai **12,5 Hz** -- tepat setengahnya. Sebabnya par **1105 REF1 MAX masih 25,0 Hz**,
  sisa percobaan lama (catatan: "pernah 1105 tertulis 250" = 25,0 Hz pada resolusi 0,1 Hz),
  sementara `REF1_MAX_HZ` di config memakai 50,0. Rumusnya `raw = Hz / REF1_MAX_HZ * 20000`,
  jadi ketidakcocokan ini menggeser kecepatan secara diam-diam: `cmd_ok` tetap 1 dan tidak ada
  error sama sekali, motor hanya berputar separuh permintaan. Diperbaiki dengan menyetel
  par 1105 = 50,0 Hz di panel drive; setelah itu 25 Hz terbaca balik 25,0.
  **Kalau par 1105 diubah lagi, `REF1_MAX_HZ` di `config.h` WAJIB ikut diubah.**
  Alternatif yang lebih aman kalau ini terulang: firmware membaca par 1105 saat boot
  (register 41105, PDU 1104) dan menghitung skalanya sendiri.
- [x] **TERBUKTI DI HARDWARE (1 Nov 2026, baca serial COM3):**
      W5500 jalan (`eth=UP ip=192.168.1.11`, DHCP — bukan statis .50);
      RS485 ke VSD2 jalan (`[vsd2] ON eta=0x1030 err=0`);
      par 0107 DC bus terbaca nyata **286 V** → alamat register 106 BENAR.
      Status Word 0x1030 = bit4 OFF_2_STA + bit5 OFF_3_STA + bit12 EXT_RUN_ENABLE,
      bit0 RDY_ON = 0 dan bit9 REMOTE = 0 → drive sedang di mode LOCAL, wajar karena belum di-REM.
- [x] **RANTAI DATA PENUH TERBUKTI** (1 Nov 2026): VSD -> ESP32 (Modbus RTU TX15/RX16 @ 19200)
      -> MQTT -> broker lokal. Topik yang terbit: `gw/status online`, `gw/ip 192.168.1.50`,
      `vsd2/comm_ok 1`, `vsd2/volt_dc 288`, `vsd2/status_word 4144` (0x1030).
      Blok baca 102..110 diterima drive (tidak ada pesan fallback).
- **VSD1 BELUM DIPASANG** — bukan kerusakan. `[vsd1] OFF` dengan err yang terus naik dan
  `vsd1/comm_ok 0` di MQTT adalah perilaku yang benar untuk slave yang memang tidak ada.
  Jangan dikejar sebagai bug. Kalau mau tampilan FUXA bersih dulu sampai VSD1 terpasang,
  set `VSD_COUNT 1` di `config.h`; kembalikan ke 2 saat drive-nya datang.
- [x] **Broker MQTT lokal JALAN** (1 Nov 2026): Mosquitto 2.1.2 sebagai Windows service,
      listener `0.0.0.0:1883` saja, firewall dibuka untuk profil privat. Terverifikasi:
      anonim dan password salah DITOLAK (`not authorised`), kredensial benar sukses baik
      lewat `localhost` maupun lewat `192.168.1.10` (jalur yang dipakai ESP32).
      User: `esp32` dan `fuxa`. Password ada di `broker/KREDENSIAL-LOKAL.txt` (tidak di Git)
      dan sudah terisi di `firmware/include/secrets.h`.
- [x] `rc=5` SELESAI: board sudah di-flash dengan build repo. Sekarang `mqtt=ok rc=0`
      ke broker lokal, dan ESP32 subscribe kedua topik perintah setpoint.
- [x] IP statis **192.168.1.50 terbukti jalan**: ETH naik di alamat itu, MQTT connect, dan dari
      PC board menjawab ping dengan ARP `92-a9-90-f3-36-f1`. Sebelum pin INT diperbaiki, statis
      terlihat terpasang tapi tidak terjangkau — itu gejala IRQ, bukan salah konfigurasi statis.
      DHCP juga sudah diuji dan jalan (dapat .3), jadi keduanya bisa dipakai.
- **Backup flash board SUDAH diambil** (1 Nov 2026) sebelum ditimpa:
  `backup-firmware/esp32s3-full-16MB-20261101.bin`, 16777216 byte,
  sha256 `c5d491f1f5eb6c67a79055d125c816c667fe47f5535f831a0c87bc8dbf805222`.
  Berisi firmware PC toko (ada string `[NET] eth=`) yang sumbernya tidak ada di mana pun.
  **Folder itu di-gitignore dan tidak boleh di-commit**: dump memuat `secrets.h` lama yang
  ter-compile, termasuk host/user/password broker HiveMQ, sebagai teks biasa. Repo ini public.
  Kembalikan dengan: `esptool --port COM3 --baud 921600 write_flash 0 <file.bin>`
  (set `PYTHONIOENCODING=utf-8` dulu, kalau tidak progress bar memicu UnicodeEncodeError).
- Chip sebenarnya: ESP32-S3 rev v0.2, PSRAM 8 MB, **flash 16 MB** — padahal `platformio.ini`
  menyetel `board_upload.flash_size = 4MB`. Perlu dirapikan supaya tidak menyia-nyiakan flash.
- **RISIKO saat flash:** firmware yang sekarang jalan BERHASIL bicara dengan VSD2 memakai
      pin yang dipilih di PC toko, sementara build repo memakai TX15/RX16 dari contoh vendor.
      Kalau ternyata beda, flash akan memutus komunikasi yang sudah jalan. Backup flash dulu
      (`esptool read_flash`) sebelum menimpa — sumbernya tidak ada di mana pun.
- [ ] Blok baca 102..110 BELUM terbukti: firmware yang terpasang di board kemungkinan versi
      sebelum perubahan itu (log `[vsd…]` formatnya sama di kedua versi, jadi tidak bisa dibedakan dari log).
- [ ] Firmware di board sudah MENYIMPANG dari repo: ada baris log `[NET] eth=... link=... mqtt=... state=...`
      yang tidak ada di `main.cpp` repo. Minta sumber yang terpasang supaya repo cocok dengan kenyataan.
- [ ] Program PLC M221 belum dibuat (ladder contoh SET/RESET ada di README.md).
- [ ] FUXA: tombol momentary baru terverifikasi sampai sisi server (`setValue` 1 lalu 0);
      frame di kabel belum dicek dengan alat yang bisa dipercaya.
- Manual vendor (tidak di Git): ACS550 `EN_ACS550_01_UM_H_A4.pdf`, ACS310 `EN_ACS310_UM_D_A4.pdf` (ada di D:\DOWNLOAD di PC kantor). Salin ke `docs/manual/` (di-ignore Git).
