#!/usr/bin/env node
/*
 * Bangun proyek FUXA untuk arsitektur BARU (23 Nov 2026): data VSD lewat PLC M221.
 * ESP32 + MQTT tidak dipakai lagi. PLC membaca 5 VSD lewat RS485 (IOScanner)
 * dan menyajikan semuanya di %MW / %M (Modbus TCP 192.168.1.113).
 * 7 Des 2026: flow meter MV145 TIDAK lagi lewat PLC. MV145 punya RS485 sendiri ke board KhursLabs
 * (firmware-flow/), dan FUXA membacanya langsung lewat Modbus TCP (device kedua, FLOW_ADDR).
 *
 * Jalankan (Node bawaan FUXA di PC#2):
 *   C:\Tools\node-v22.23.4-win-x64\node.exe fuxa\make_project_plc.js
 * Keluaran: fuxa/scada-mojokerto-plc.fuxap
 *
 * Peta alamat = docs/plc-program-m221.md §3 (dibuat oleh plc/build_mojokerto_rev1.ps1).
 * Aturan FUXA 1.3.5 yang sudah terbukti di make_project.py dipakai ulang di sini:
 *  - Tag Modbus: memaddress 6 digit ('000000' coil, '400000' holding), address 1-based (%M10 -> "11").
 *  - divisor: baca = raw / divisor, tulis = nilai * divisor (runtime/devices/modbus/index.js).
 *  - Tipe 32-bit: 'Float32'/'UInt32' = word tinggi dulu, '...MLE' = word rendah dulu
 *    (runtime/devices/modbus/datatypes.js). Urutan word M221 diuji saat commissioning -> WORD_ORDER.
 *  - Tombol: <foreignObject><BUTTON id="B-<id>">, event 'mousedown'/'mouseup' + 'onSetValue'.
 *  - Isian: <foreignObject><INPUT id="I-<id>">.
 *  - Lampu koneksi PLC dari tag sistem "Fuxa Server" (sysType 1: 0 OFF, 3 WARNING, 5 ON).
 */
'use strict';
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

// ---------------------------------------------------------------- parameter
const PLC_DEV = 'PLC M221';
const PLC_ID = 'plc-m221';           // sama dengan proyek lama -> riwayat DAQ device tetap nyambung
const PLC_ADDR = '192.168.1.113:502';
const PLC_SLAVE = '1';
// Board KhursLabs (ESP32-S3 + W5500) yang membaca flow meter MV145. Peta register = firmware-flow/src/main.cpp.
const FLOW_DEV = 'KhursLabs Flow';
const FLOW_ID = 'khurs-flow';
const FLOW_ADDR = '192.168.1.50:502';  // = STATIC_IP di firmware-flow/include/config.h
const FLOW_SLAVE = '1';                // = MBTCP_UNIT_ID
// Register 0..36 = salinan mentah MV145: word TINGGI dulu (big endian, sama seperti alat) -> tipe FUXA
// 'Float32'/'UInt32' tanpa akhiran MLE. (Dulu lewat PLC: %M99 = 0 menukar word, terbukti 4 Des 2026.)
const WORD_ORDER = '';
// Totalizer MV145 = bilangan bulat; jumlah desimal ada di LSB register 10 (flow_tp_info). Isi pembagi
// yang cocok (mis. 1000 untuk 3 desimal) setelah dibaca di lapangan.
const TOT_DIVISOR = 1;

// ---------------------------------------------------------------- tag
const COIL = '000000', HOLDING = '400000';
const plcTags = {}, flowTags = {};
let tagTarget = plcTags;
function daq(enabled = false) { return { enabled, changed: enabled, interval: 60, restored: false }; }
function tag(id, area, plcIndex, type, divisor = 1, fmt = 0, logged = false) {
  tagTarget[id] = {
    id, name: id, label: id, type, memaddress: area, address: String(plcIndex + 1),
    divisor, format: fmt, daq: daq(logged), init: '', options: {},
  };
}
const coil = (id, m, logged = false) => tag(id, COIL, m, 'Bool', 1, 0, logged);
const word = (id, mw, type = 'Int16', div = 1, fmt = 0, logged = false) => tag(id, HOLDING, mw, type, div, fmt, logged);

const VSD = [
  { n: 1, type: 'ACS550', id: 1 }, { n: 2, type: 'ACS550', id: 2 /* ternyata ACS550, 2 Des 2026 */ }, { n: 3, type: 'ACS580', id: 3, future: true },
  { n: 4, type: 'ACS550', id: 5 /* ternyata ACS550, 2 Des 2026 */ }, { n: 5, type: 'ACS580', id: 6 },
];
for (const v of VSD) {
  const n = v.n, b = 1000 + 20 * (n - 1), p = `vsd${n}_`;
  coil(p + 'start', 8 + 2 * n);  coil(p + 'stop', 9 + 2 * n);
  coil(p + 'run_cmd', 19 + n, true); coil(p + 'running', 24 + n, true);
  coil(p + 'fault', 39 + n, true); coil(p + 'warning', 44 + n); coil(p + 'remote', 49 + n, true);
  coil(p + 'comm_ok', 59 + n, true /* penyaring event log */); coil(p + 'comm_lost', 69 + n);
  word(p + 'status_word', b, 'UInt16');
  word(p + 'freq', b + 1, 'Int16', 10, 1, true);
  word(p + 'current', b + 2, 'Int16', 10, 1, true);
  word(p + 'dc_bus', b + 3, 'Int16', 1, 0);
  word(p + 'vout', b + 4, 'Int16', 1, 0);
  word(p + 'ref_rb', b + 5, 'Int16', 10, 1);
  word(p + 'setpoint', b + 6, 'Int16', 10, 1, true);   // ditulis FUXA (Hz), PLC menerima Hz x10
  word(p + 'ios_stat', 1600 + [0, 0, 1, 2, 4, 5][n], 'Int16');
}
coil('mode_remote', 30, true); coil('mode_estop_ok', 31, true);   // DAQ: sumber event log
coil('vsd3_installed', 90);
word('sp_min', 990, 'Int16', 10, 1); word('sp_max', 991, 'Int16', 10, 1);

// ---- flow meter: device KhursLabs (holding register, alamat = nomor register MV145 / status firmware)
tagTarget = flowTags;
word('flow', 4, 'Float32' + WORD_ORDER, 1, 2, true);          // reg 0004-0005 flow (unit alat)
word('flow_lps', 35, 'Float32' + WORD_ORDER, 1, 2, true);     // reg 0035-0036 flow l/s
word('flow_pct', 2, 'Float32' + WORD_ORDER, 1, 1);            // reg 0002-0003 flow %
word('flow_vel', 6, 'Float32' + WORD_ORDER, 1, 2);            // reg 0006-0007 m/s
word('flow_tot_pos', 8, 'UInt32' + WORD_ORDER, TOT_DIVISOR, 0, true);  // reg 0008-0009 T+
word('flow_tot_neg', 14, 'UInt32' + WORD_ORDER, TOT_DIVISOR, 0);       // reg 0014-0015 T-
word('flow_tp_info', 10, 'UInt16'); word('flow_flags12', 20, 'UInt16');
word('flow_alarms', 34, 'UInt16'); word('flow_batt', 27, 'UInt16');
// status dari firmware (0/1). Dibaca sebagai word, bukan coil: board tidak menyajikan coil.
word('flow_comm_ok', 100, 'UInt16'); word('flow_comm_lost', 101, 'UInt16');
word('flow_pipe_empty', 102, 'UInt16'); word('flow_coil_err', 103, 'UInt16');
word('flow_min', 104, 'UInt16'); word('flow_max', 105, 'UInt16');
word('flow_age_s', 106, 'UInt16'); word('flow_next_s', 107, 'UInt16');
word('flow_err_count', 109, 'UInt16'); word('flow_last_err', 110, 'UInt16');
tagTarget = plcTags;

const devices = {
  [PLC_DEV]: {
    id: PLC_ID, name: PLC_DEV, enabled: true, type: 'ModbusTCP', polling: 1000,
    property: { address: PLC_ADDR, slaveid: PLC_SLAVE, connectionOption: 'TcpPort', options: '', delay: 20 },
    tags: plcTags,
  },
  [FLOW_DEV]: {
    id: FLOW_ID, name: FLOW_DEV, enabled: true, type: 'ModbusTCP', polling: 2000,
    property: { address: FLOW_ADDR, slaveid: FLOW_SLAVE, connectionOption: 'TcpPort', options: '', delay: 20 },
    tags: flowTags,
  },
};

// ---------------------------------------------------------------- Fuxa Server (status koneksi)
const SERVER_ID = '0';
const connTag = (devId, devName) => ({
  id: 't_conn_' + devId, name: `${devName} Connection Status`, label: `${devName} Connection Status`, value: '',
  type: 'number', memaddress: devId, daq: { enabled: false, interval: 60, changed: false, restored: false },
  init: '', sysType: 1,
});
const connTagId = 't_conn_' + PLC_ID, flowConnTagId = 't_conn_' + FLOW_ID;
const serverDevice = {
  name: 'Fuxa Server', id: SERVER_ID, type: 'FuxaServer', property: {}, polling: 1000, enabled: true,
  tags: { [connTagId]: connTag(PLC_ID, PLC_DEV), [flowConnTagId]: connTag(FLOW_ID, FLOW_DEV) },
};

// ---------------------------------------------------------------- alarm
function alarm(name, variableId, text, level, lo, hi, group, bk) {
  const empty = { enabled: false, text: '', group: '', ackmode: 'alarm.ack-float', bkcolor: '', color: '', checkdelay: 0, min: 0, max: 0, timedelay: 0 };
  const a = { name, property: { variableId, permission: 0 }, highhigh: { ...empty }, high: { ...empty }, low: { ...empty }, info: { ...empty }, actions: { enabled: false, values: [] }, value: '' };
  a[level] = { enabled: true, text, group, ackmode: 'alarm.ack-active', bkcolor: bk, color: '#ffffff', checkdelay: 1, min: lo, max: hi, timedelay: 0 };
  return a;
}
const alarms = [];
for (const v of VSD) {
  alarms.push(alarm(`AL_VSD${v.n}_FAULT`, `vsd${v.n}_fault`, `VSD${v.n} TRIPPED (fault)`, 'highhigh', 1, 1, 'VSD', '#d32f2f'));
  alarms.push(alarm(`AL_VSD${v.n}_COMM`, `vsd${v.n}_comm_lost`, `VSD${v.n} komunikasi RS485 putus (drive Last speed)`, 'high', 1, 1, 'VSD', '#f57c00'));
}
alarms.push(alarm('AL_FLOW_COMM', 'flow_comm_lost', 'Flow meter: KhursLabs tidak dapat data MV145 (RS485)', 'high', 1, 1, 'FLOW', '#f57c00'));
// Board KhursLabs sendiri tidak terjangkau (LAN/daya). Status koneksi FUXA: 0 OFF, 3 WARNING, 5 ON.
// Alarm pada tag sistem "Fuxa Server" belum pernah diuji di FUXA 1.3.5; lampu GATEWAY di layar sudah cukup.
alarms.push(alarm('AL_FLOW_GW', flowConnTagId, 'Flow meter: board KhursLabs offline (LAN)', 'high', 0, 0, 'FLOW', '#f57c00'));
alarms.push(alarm('AL_FLOW_EMPTY', 'flow_pipe_empty', 'Flow meter: pipa kosong', 'high', 1, 1, 'FLOW', '#f57c00'));
alarms.push(alarm('AL_FLOW_COIL', 'flow_coil_err', 'Flow meter: coil excitation error', 'highhigh', 1, 1, 'FLOW', '#d32f2f'));
alarms.push(alarm('AL_ESTOP', 'mode_estop_ok', 'E-STOP panel aktif', 'highhigh', 0, 0, 'PANEL', '#d32f2f'));

// ---------------------------------------------------------------- view (desain terang, Des 2026)
const W = 1376, H = 832;
const items = {};
const svg = [`<svg width="${W}" height="${H}" xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink">`,
  `<rect x="0" y="0" width="${W}" height="${H}" fill="#dfe6ec" stroke-width="0" id="bg"/>`];
const prop = (variableId, src, extra = {}) => ({ events: [], variable: variableId, variableId, variableSrc: src, alarmId: '', alarmSrc: '', alarm: '', alarmColor: '', ...extra });
const C = { ink: '#16324a', txt: '#33475b', dim: '#6b7d8c', line: '#c6d1da', green: '#2e9a4c', red: '#d23b35', amber: '#e0a020', blue: '#1f86ad', off: '#d5dde4' };

function text(x, y, s, size = 16, color = C.txt, anchor = 'start', weight = 'normal') {
  svg.push(`<text x="${x}" y="${y}" font-family="Segoe UI, Arial, sans-serif" font-size="${size}" fill="${color}" text-anchor="${anchor}" font-weight="${weight}" stroke-width="0">${s}</text>`);
}
function value(id, x, y, variableId, unit, placeholder = '##.#', size = 22, anchor = 'end', src = PLC_ID) {
  items[id] = { id, type: 'svg-ext-value', name: variableId, label: 'Value',
    property: prop(variableId, src, { ranges: [] }) };
  // satuan sebagai teks statis (range 'unit' tidak tampil di FUXA 1.3.5)
  if (unit) text(anchor === 'end' ? x + 5 : x, anchor === 'end' ? y : y + size * 0.75, unit.trim(), Math.round(size * 0.62), C.txt, 'start');
  svg.push(`<g id="${id}" type="svg-ext-value" text-anchor="${anchor}" font-family="Segoe UI, Arial, sans-serif" font-size="${size}" fill="none" stroke-width="0">` +
    `<text id="${id}_t" x="${x}" y="${y}" text-anchor="${anchor}" font-family="Segoe UI, Arial, sans-serif" font-size="${size}" font-weight="bold" fill="${C.ink}" stroke-width="0" xml:space="preserve">${placeholder}</text></g>`);
}
// semaphore: satu ellipse yang warnanya diatur range nilai tag
function lamp(id, cx, cy, variableId, ranges, defColor, src = PLC_ID, r = 7, stroke = '#8a9aa8') {
  items[id] = { id, type: 'svg-ext-gauge_semaphore', name: variableId, label: 'HtmlSemaphore', property: prop(variableId, src, { ranges }) };
  svg.push(`<g id="${id}" type="svg-ext-gauge_semaphore" font-family="sans-serif" font-size="14">` +
    `<ellipse cx="${cx}" cy="${cy}" rx="${r}" ry="${r}" fill="${defColor}" stroke="${stroke}" stroke-width="${stroke === 'none' ? 0 : 1}" id="${id}_e"/></g>`);
}
const onOff = (on, off = C.off) => [{ type: 'range', min: '0', max: '0', color: off }, { type: 'range', min: '1', max: '1', color: on }];
// Teks statis yang tampil/sembunyi menurut nilai tag (svg-ext-value tanpa variabel utama,
// digerakkan action show/hide -- format FUXA 1.3.5). Awalnya display:none.
// show = [min,max] rentang tampil; hide = daftar rentang sembunyi.
function stateText(id, x, y, variableId, label, { color = '#c62828', size = 14, anchor = 'start', src = PLC_ID, show = [1, 1], hide = [[0, 0]] } = {}) {
  const act = (type, [min, max]) => ({ type, variableId, range: { min, max }, options: {} });
  items[id] = { id, type: 'svg-ext-value', name: label, label: 'Value',
    property: prop('', src, { ranges: [], actions: [...hide.map(h => act('hide', h)), act('show', show)] }) };
  items[id].property.variable = ''; items[id].property.variableId = '';
  svg.push(`<g id="${id}" type="svg-ext-value" text-anchor="${anchor}" font-family="Segoe UI, Arial, sans-serif" font-size="${size}" fill="none" stroke-width="0" style="display:none">` +
    `<text id="${id}_t" x="${x}" y="${y}" text-anchor="${anchor}" font-family="Segoe UI, Arial, sans-serif" font-size="${size}" font-weight="bold" fill="${color}" stroke-width="0" xml:space="preserve">${label}</text></g>`);
}
const alarmText = (id, x, y, variableId, label, color = '#c62828', size = 13, src = PLC_ID) => stateText(id, x, y, variableId, label, { color, size, src });
function input(id, x, y, w, h, variableId) {
  items[id] = { id, type: 'svg-ext-html_input', name: variableId, label: 'HtmlInput', property: prop(variableId, PLC_ID) };
  svg.push(`<g id="${id}" stroke="#000000" text-anchor="middle" font-family="sans-serif" font-size="18" fill="#f1f1f1ff" type="svg-ext-html_input">` +
    `<rect id="svg_${id}" stroke="#9aabb9" fill="#ffffff" height="${h}" width="${w}" y="${y}" x="${x}" stroke-width="1" rx="4"/>` +
    `<foreignObject id="H-${id}" width="${w}" height="${h}" y="${y}" x="${x}">` +
    `<INPUT id="I-${id}" style="width: calc(100% - 7px); height: calc(100% - 7px); text-align: center; font-size: 18px; border: unset; background-color: rgb(255, 255, 255); color: rgb(22, 50, 74); vector-effect: non-scaling-stroke;" type="text"/>` +
    `</foreignObject></g>`);
}
function button(id, x, y, w, h, variableId, label, fill) {
  const ev = (type, v) => ({ type, action: 'onSetValue', actparam: v, actoptions: { variablesMapping: [] } });
  items[id] = { id, type: 'svg-ext-html_button', name: label, label: 'HtmlButton',
    property: prop(variableId, PLC_ID, { events: [ev('mousedown', '1'), ev('mouseup', '0')], text: label }) };
  svg.push(`<g id="${id}" type="svg-ext-html_button" fill="#FFFFFF" font-size="17" font-family="sans-serif" text-anchor="middle" stroke="#000000">` +
    `<rect stroke-width="0" x="${x}" y="${y}" width="${w}" height="${h}" fill="${fill}" id="svg_${id}" stroke="#ffffff" rx="5"/>` +
    `<foreignObject x="${x}" y="${y}" height="${h}" width="${w}" id="H-${id}">` +
    `<BUTTON style="width: 100%; height: 100%; vector-effect: non-scaling-stroke; background-color: ${fill}; color: rgb(255, 255, 255); font-weight: bold; font-size: 17px; border-radius: 5px;" class="md-btn  md-btn-raised" id="B-${id}">${label}</BUTTON>` +
    `</foreignObject></g>`);
}
// panel dengan bar judul
let pnN = 0;
function panel(x, y, w, h, title, sub = '') {
  const n = pnN++;
  svg.push(`<rect x="${x}" y="${y}" width="${w}" height="${h}" rx="10" fill="#f4f7fa" stroke-width="0" id="pn${n}_bg"/>`,
    `<rect x="${x}" y="${y}" width="${w}" height="30" rx="10" fill="#dbe3eb" stroke-width="0" id="pn${n}_h1"/>`,
    `<rect x="${x}" y="${y + 20}" width="${w}" height="10" fill="#dbe3eb" stroke-width="0" id="pn${n}_h2"/>`,
    `<line x1="${x}" y1="${y + 30}" x2="${x + w}" y2="${y + 30}" stroke="#b9c7d3" stroke-width="1" id="pn${n}_hl"/>`,
    `<rect x="${x}" y="${y}" width="${w}" height="${h}" rx="10" fill="none" stroke="#b9c7d3" stroke-width="1" id="pn${n}_bd"/>`);
  svg.push(`<text x="${x + w / 2}" y="${y + 21}" font-family="Segoe UI, Arial, sans-serif" font-size="16" fill="${C.ink}" text-anchor="middle" stroke-width="0">` +
    `<tspan font-weight="bold">${title}</tspan>${sub ? ` <tspan font-weight="normal">${sub}</tspan>` : ''}</text>`);
}
// simbol pompa: bagian statis + 2 cincin semaphore (abu/hijau running, merah fault di atasnya)
function pump(idp, x, y, runTag, faultTag, dim) {
  const cx = x + 55, cy = y + 56;
  const D = '#1c3a55';
  svg.push(`<g id="${idp}_s1" opacity="${dim ? 0.3 : 1}">` +
    `<path d="M${x + 14} ${y + 46} C${x + 4} ${y + 46} ${x + 4} ${y + 30} ${x + 14} ${y + 22}" fill="none" stroke="${C.txt}" stroke-width="3"/>` +
    `<polygon points="${x + 10},${y + 20} ${x + 20},${y + 18} ${x + 14},${y + 27}" fill="${C.txt}"/>` +
    `<path d="M${x + 96} ${y + 22} C${x + 106} ${y + 30} ${x + 106} ${y + 46} ${x + 96} ${y + 52}" fill="none" stroke="${C.txt}" stroke-width="3"/>` +
    `<polygon points="${x + 92},${y + 52} ${x + 100},${y + 52} ${x + 96},${y + 60}" fill="${C.txt}"/>` +
    `<rect x="${x + 30}" y="${y + 2}" width="30" height="16" rx="2" fill="${D}"/><rect x="${x + 26}" y="${y}" width="38" height="5" fill="${D}"/>` +
    `<polygon points="${x + 28},${y + 90} ${x + 82},${y + 90} ${x + 92},${y + 114} ${x + 18},${y + 114}" fill="${D}"/>` +
    `<circle cx="${cx}" cy="${cy}" r="40" fill="${D}"/></g>`);
  if (dim) {
    svg.push(`<circle cx="${cx}" cy="${cy}" r="29" fill="#b9c7d3" opacity="0.3" id="${idp}_rd"/>`);
  } else {
    lamp(`GSE_${idp}_run`, cx, cy, runTag, onOff('#3ecf6e', '#9aabb9'), '#9aabb9', PLC_ID, 29, 'none');
    lamp(`GSE_${idp}_flt`, cx, cy, faultTag, onOff('#e24b4a', 'none'), 'none', PLC_ID, 29, 'none');
  }
  const blades = [0, 45, 90, 135, 180, 225, 270, 315].map(a =>
    `<path transform="rotate(${a} ${cx} ${cy})" d="M${cx} ${cy} C${cx + 3} ${cy - 12} ${cx + 11} ${cy - 18} ${cx + 17} ${cy - 20} C${cx + 11} ${cy - 12} ${cx + 7} ${cy - 6} ${cx + 3} ${cy + 2} Z"/>`).join('');
  svg.push(`<g id="${idp}_s2" opacity="${dim ? 0.3 : 1}"><circle cx="${cx}" cy="${cy}" r="24" fill="#e9eef3"/>` +
    `<g fill="${D}">${blades}</g><circle cx="${cx}" cy="${cy}" r="6" fill="${D}"/></g>`);
}

// ---- baris atas, kolom 1: logo + nama (atas) dan EVENT LOG (bawah)
// Logo (4 Des 2026): dipotong dari gambar desain user, disimpan di fuxa/widgets/logo-*.png
// dan ditanam sebagai data URI supaya tidak bergantung file di server.
// EVENT LOG = widget /_widgets/event-log.html dalam iframe; membaca historian FUXA (/api/daq):
// RUN/STOP, TRIP, REMOTE/LOCAL, E-STOP, setpoint.
// Alarm komunikasi sengaja tidak ditampilkan (keputusan user 4 Des 2026); alarm tetap ada di lonceng header.
// Format iframe FUXA 1.3.5: 'svg-ext-own_ctrl-iframe', div 'D-<id>', property.address (boleh relatif).
{
  const x0 = 14, y0 = 14, w = 440, h = 200;
  const png = f => 'data:image/png;base64,' + fs.readFileSync(path.join(__dirname, 'widgets', f)).toString('base64');
  svg.push(`<rect x="${x0}" y="${y0}" width="${w}" height="${h}" rx="10" fill="#f4f7fa" stroke="#b9c7d3" stroke-width="1" id="logo_bg"/>`);
  svg.push(`<image x="${x0 + 12}" y="${y0 + 6}" width="44" height="60" href="${png('logo-jatim.png')}" xlink:href="${png('logo-jatim.png')}" preserveAspectRatio="xMidYMid meet" id="logo_jatim"/>`);
  // logo PT Air Bersih Jatim: simbol dari foto layar SCADA SPAM Regional Mojolagres (latar dibuang)
  svg.push(`<image x="${x0 + 62}" y="${y0 + 12}" width="76" height="48" href="${png('logo-pabj.png')}" xlink:href="${png('logo-pabj.png')}" preserveAspectRatio="xMidYMid meet" id="logo_pabj"/>`);
  text(x0 + 148, y0 + 32, 'SPAM MOJOLAGRES', 22, C.ink, 'start', 'bold');
  text(x0 + 149, y0 + 54, 'PT AIR BERSIH JATIM', 14, C.txt, 'start', 'bold');
  svg.push(`<line x1="${x0}" y1="${y0 + 72}" x2="${x0 + w}" y2="${y0 + 72}" stroke="#b9c7d3" stroke-width="1" id="logo_hl"/>`);
  text(x0 + 12, y0 + 89, '<tspan font-weight="bold">EVENT LOG</tspan> (24 jam)', 13, C.ink);
  const id = 'OXC_eventlog', tx = x0 + 8, ty = y0 + 95, tw = w - 16, th = h - 101;
  items[id] = { id, type: 'svg-ext-own_ctrl-iframe', name: 'Event log', label: 'HtmlIframe',
    property: { address: '/_widgets/event-log.html', variableId: '', events: [] } };
  svg.push(`<g id="${id}" type="svg-ext-own_ctrl-iframe" style="pointer-events:none" fill="#ffffff" stroke="#000000" stroke-width="1" font-size="12" font-family="sans-serif" text-anchor="right" xml:space="preserve">` +
    `<rect x="${tx}" y="${ty}" width="${tw}" height="${th}" stroke-width="0" fill="#ffffff" id="svg_${id}"/>` +
    `<foreignObject x="${tx}" y="${ty}" height="${th}" width="${tw}" id="H-${id}"><div id="D-${id}" style="width:100%;height:100%;"></div></foreignObject></g>`);
}
// ---- baris atas, kolom 2: jam + tanggal (atas), status sistem (PLC, mode panel, E-STOP indikator)
// Jam = widget /_widgets/clock.html dalam iframe (jam komputer penampil, 4 Des 2026).
{
  const x0 = 14 + 452, y0 = 14, w = 440, h = 200;
  svg.push(`<rect x="${x0}" y="${y0}" width="${w}" height="${h}" rx="10" fill="#f4f7fa" stroke="#b9c7d3" stroke-width="1" id="st_bg"/>`);
  const cid = 'OXC_clock', cx = x0 + 8, cy = y0 + 5, cw = w - 16, ch = 52;
  items[cid] = { id: cid, type: 'svg-ext-own_ctrl-iframe', name: 'Jam', label: 'HtmlIframe',
    property: { address: '/_widgets/clock.html', variableId: '', events: [] } };
  svg.push(`<g id="${cid}" type="svg-ext-own_ctrl-iframe" style="pointer-events:none" fill="#ffffff" stroke="#000000" stroke-width="1" font-size="12" font-family="sans-serif" text-anchor="right" xml:space="preserve">` +
    `<rect x="${cx}" y="${cy}" width="${cw}" height="${ch}" stroke-width="0" fill="#f4f7fa" id="svg_${cid}"/>` +
    `<foreignObject x="${cx}" y="${cy}" height="${ch}" width="${cw}" id="H-${cid}"><div id="D-${cid}" style="width:100%;height:100%;"></div></foreignObject></g>`);
  const LX = x0 + 20, IX = x0 + 190, TX = x0 + 214;
  const rowY = [y0 + 84, y0 + 130, y0 + 176];
  [0, 1, 2].forEach(i => svg.push(`<line x1="${x0 + (i ? 12 : 0)}" y1="${y0 + 61 + 46 * i}" x2="${x0 + w - (i ? 12 : 0)}" y2="${y0 + 61 + 46 * i}" stroke="${i ? C.line : '#b9c7d3'}" stroke-width="1" id="st_div${i}"/>`));
  // PLC
  text(LX, rowY[0] + 6, 'PLC M221', 16, C.txt, 'start', 'bold');
  lamp('LMP_plc_conn', IX, rowY[0], connTagId, [
    { type: 'range', min: '0', max: '0', color: C.red }, { type: 'range', min: '3', max: '3', color: C.amber },
    { type: 'range', min: '5', max: '5', color: '#3ecf6e' }], C.red, SERVER_ID, 12);
  stateText('TXT_plc_on', TX, rowY[0] + 8, connTagId, 'ONLINE', { color: C.green, size: 22, src: SERVER_ID, show: [5, 5], hide: [[0, 4]] });
  stateText('TXT_plc_warn', TX, rowY[0] + 8, connTagId, 'GANGGUAN', { color: C.amber, size: 22, src: SERVER_ID, show: [1, 4], hide: [[0, 0], [5, 5]] });
  stateText('TXT_plc_off', TX, rowY[0] + 8, connTagId, 'OFFLINE', { color: C.red, size: 22, src: SERVER_ID, show: [0, 0], hide: [[1, 5]] });
  // MODE PANEL
  text(LX, rowY[1] + 1, 'MODE PANEL', 16, C.txt, 'start', 'bold');
  text(LX, rowY[1] + 17, 'LOCAL: START/STOP SCADA diabaikan', 10, C.dim);
  lamp('LMP_mode', IX, rowY[1], 'mode_remote', [{ type: 'range', min: '0', max: '0', color: C.amber }, { type: 'range', min: '1', max: '1', color: '#35b7e8' }], C.off, PLC_ID, 12);
  stateText('TXT_mode_rem', TX, rowY[1] + 8, 'mode_remote', 'REMOTE', { color: C.blue, size: 22 });
  stateText('TXT_mode_loc', TX, rowY[1] + 8, 'mode_remote', 'LOCAL', { color: '#b8811d', size: 22, show: [0, 0], hide: [[1, 1]] });
  // E-STOP (indikator saja, tidak bisa dioperasikan dari SCADA)
  text(LX, rowY[2] + 1, 'E-STOP', 16, C.red, 'start', 'bold');
  text(LX, rowY[2] + 17, 'indikator saja (reset di panel)', 10, C.dim);
  svg.push(`<circle cx="${IX}" cy="${rowY[2]}" r="18" fill="#e8c64a" stroke="#b8941d" stroke-width="1" id="estop_ring"/>`);
  lamp('LMP_estop', IX, rowY[2], 'mode_estop_ok', [{ type: 'range', min: '0', max: '0', color: '#e24b4a' }, { type: 'range', min: '1', max: '1', color: '#3ecf6e' }], C.off, PLC_ID, 12, '#7a8a96');
  stateText('TXT_estop_ok', TX, rowY[2] + 8, 'mode_estop_ok', 'AMAN', { color: C.green, size: 22 });
  stateText('TXT_estop_act', TX, rowY[2] + 8, 'mode_estop_ok', 'AKTIF', { color: C.red, size: 22, show: [0, 0], hide: [[1, 1]] });
}
// ---- baris atas, kolom 3: ringkasan flowmeter
{
  const x0 = 14 + 2 * 452, y0 = 14, w = 440, h = 200, cx = x0 + w / 2;
  panel(x0, y0, w, h, 'FLOWMETER', '(MV145 · rata-rata 15 menit)');
  lamp('LMP_flow_sum_comm', x0 + 22, y0 + 48, 'flow_comm_ok', onOff('#3ecf6e', C.red), C.red, FLOW_ID, 6);
  text(x0 + 34, y0 + 53, 'COMM', 11, C.dim);
  text(cx, y0 + 70, 'FLOW', 14, C.txt, 'middle');
  value('VAL_flow_sum_lps', cx + 30, y0 + 108, 'flow_lps', ' l/s', '##.##', 34, 'end', FLOW_ID);
  text(cx, y0 + 142, 'TOTALIZER T+', 14, C.txt, 'middle');
  value('VAL_flow_sum_tot', cx, y0 + 178, 'flow_tot_pos', '', '########', 28, 'middle', FLOW_ID);
}

// ---- kartu pompa 3 x 2 + detail flowmeter
const CW = 440, CH = 290, GX = 12 + CW, Y1 = 226, Y2 = Y1 + CH + 12;
const pos = [[14, Y1], [14 + GX, Y1], [14 + 2 * GX, Y1], [14, Y2], [14 + GX, Y2]];
const ROWS = [['freq', 'Frekuensi', ' Hz', '##.#'], ['ref_rb', 'Setpoint di drive', ' Hz', '##.#'], ['current', 'Arus', ' A', '##.#'],
  ['dc_bus', 'DC bus', ' V', '###'], ['vout', 'Tegangan output', ' V', '###']];
VSD.forEach((v, i) => {
  const [x0, y0] = pos[i], p = `vsd${v.n}_`;
  panel(x0, y0, CW, CH, `POMPA ${v.n}`, `(${v.type} · ID ${v.id})${v.future ? ' — BELUM TERPASANG' : ''}`);
  pump(`pump${v.n}`, x0 + 10, y0 + 40, p + 'running', p + 'fault', !!v.future);
  const L = [['running', 'RUN', '#3ecf6e'], ['fault', 'FAULT', '#e24b4a'], ['warning', 'WARN', '#f2b84b'], ['comm_ok', 'COMM', '#3ecf6e'], ['remote', 'REM', '#35b7e8'], ['run_cmd', 'PLC Q', '#3ecf6e']];
  L.forEach(([t, lbl, col], j) => {
    const cy = y0 + 50 + j * 20;
    const comm = t === 'comm_ok' && !v.future;
    lamp(`GSE_${p}${t}`, x0 + 136, cy, p + t, comm ? onOff(col, '#e24b4a') : onOff(col), comm ? '#e24b4a' : C.off);
    text(x0 + 149, cy + 4, lbl, 12, C.txt);
  });
  ROWS.forEach(([t, lbl, unit, ph], k) => {
    const y = y0 + 58 + k * 25;
    text(x0 + 205, y, lbl, 13, C.txt);
    value(`VAL_${p}${t}`, x0 + 398, y + 2, p + t, unit, ph, 20);
  });
  text(x0 + 14, y0 + 184, 'Set frekuensi (Hz)', 13, C.txt);
  input(`HXI_${p}sp`, x0 + 14, y0 + 192, 100, 32, p + 'setpoint');
  text(x0 + 122, y0 + 213, 'Enter = kirim', 11, C.dim);
  button(`HXB_${p}start`, x0 + 232, y0 + 190, 92, 36, p + 'start', 'START', '#2e8b3e');
  button(`HXB_${p}stop`, x0 + 334, y0 + 190, 92, 36, p + 'stop', 'STOP', '#c23a36');
  text(x0 + 278, y0 + 240, 'Hanya mode REMOTE', 10, C.dim, 'middle');
  svg.push(`<line x1="${x0 + 12}" y1="${y0 + 250}" x2="${x0 + CW - 12}" y2="${y0 + 250}" stroke="${C.line}" stroke-width="1" id="sep_vsd${v.n}"/>`);
  text(x0 + 14, y0 + 274, 'Alarm:', 12, C.dim);
  alarmText(`ALM_${p}fault`, x0 + 62, y0 + 274, p + 'fault', 'TRIP / FAULT');
  alarmText(`ALM_${p}comm`, x0 + 170, y0 + 274, p + 'comm_lost', 'KOMUNIKASI PUTUS', '#e65100');
  alarmText(`ALM_${p}warn`, x0 + 335, y0 + 274, p + 'warning', 'WARNING', '#b8811d');
});
{
  const x0 = 14 + 2 * GX, y0 = Y2;
  panel(x0, y0, CW, CH, 'FLOWMETER', '(MV145 via KhursLabs) — DETAIL');
  // GATEWAY = FUXA terhubung ke board KhursLabs (LAN). COMM = board berhasil membaca MV145 (RS485).
  lamp('GSE_flow_gw', x0 + 22, y0 + 52, flowConnTagId, [
    { type: 'range', min: '0', max: '0', color: '#e24b4a' }, { type: 'range', min: '3', max: '3', color: C.amber },
    { type: 'range', min: '5', max: '5', color: '#3ecf6e' }], '#e24b4a', SERVER_ID);
  text(x0 + 35, y0 + 56, 'GATEWAY', 12, C.txt);
  const L = [['flow_comm_ok', 'COMM', '#3ecf6e', true], ['flow_pipe_empty', 'PIPA KOSONG', '#f2b84b'], ['flow_coil_err', 'COIL ERR', '#e24b4a'], ['flow_min', 'MIN', '#f2b84b'], ['flow_max', 'MAX', '#f2b84b']];
  L.forEach(([t, lbl, col, red], j) => {
    const cy = y0 + 74 + j * 22;
    lamp(`GSE_${t}`, x0 + 22, cy, t, red ? onOff(col, '#e24b4a') : onOff(col), red ? '#e24b4a' : C.off, FLOW_ID);
    text(x0 + 35, cy + 4, lbl, 12, C.txt);
  });
  text(x0 + 14, y0 + 202, 'Data terakhir', 12, C.dim);
  value('VAL_flow_age', x0 + 70, y0 + 226, 'flow_age_s', ' s lalu', '#####', 16, 'end', FLOW_ID);
  const R = [['flow', 'Flow (unit alat)', '', '##.##'], ['flow_lps', 'Flow', ' l/s', '##.##'], ['flow_pct', 'Flow % skala', ' %', '##.#'],
    ['flow_vel', 'Kecepatan', ' m/s', '#.##'], ['flow_tot_pos', 'Totalizer T+', '', '########'], ['flow_tot_neg', 'Totalizer T−', '', '########'], ['flow_batt', 'Baterai', ' %', '###']];
  R.forEach(([t, lbl, unit, ph], k) => {
    const y = y0 + 56 + k * 26;
    text(x0 + 150, y, lbl, 13, C.txt);
    value(`VAL_${t}`, x0 + 392, y + 2, t, unit, ph, 18, 'end', FLOW_ID);
  });
  svg.push(`<line x1="${x0 + 12}" y1="${y0 + 250}" x2="${x0 + CW - 12}" y2="${y0 + 250}" stroke="${C.line}" stroke-width="1" id="sep_flow"/>`);
  text(x0 + 14, y0 + 274, 'Alarm:', 12, C.dim);
  alarmText('ALM_flow_comm', x0 + 62, y0 + 274, 'flow_comm_lost', 'KOMUNIKASI PUTUS', '#e65100', 13, FLOW_ID);
  alarmText('ALM_flow_empty', x0 + 222, y0 + 274, 'flow_pipe_empty', 'PIPA KOSONG', '#b8811d', 13, FLOW_ID);
  alarmText('ALM_flow_coil', x0 + 335, y0 + 274, 'flow_coil_err', 'COIL ERR', '#c62828', 13, FLOW_ID);
}


// stempel revisi (hash isi sebelum stempel ditambahkan; stabil antar-generate)
const revSrc = JSON.stringify({ items, svg: svg.join(''), tags: Object.keys(plcTags).sort(), flowTags: flowTags, alarms: alarms.map(a => a.name) });
const REV = crypto.createHash('sha1').update(revSrc, 'utf8').digest('hex').slice(0, 8);
text(W - 16, H - 3, `rev ${REV} (PLC)`, 10, '#8a9aa8', 'end');
svg.push('</svg>');

const view = { id: 'v_scada_mojokerto', name: 'Overview', type: 'svg', profile: { width: W, height: H, bkcolor: '#dfe6ecff' },
  items, variables: {}, svgcontent: svg.join(''), property: { events: [] } };
const project = {
  version: '1.01', name: 'SCADA Mojokerto (PLC)', server: serverDevice,
  hmi: { layout: { start: view.id, navigation: { mode: 'fix', type: 'inline', items: [{ icon: 'dashboard', view: view.id, link: '', text: 'Overview' }] },
    header: { title: 'SPAM Mojolagres — Intake Pumps Online Control', alarms: 'fix', infos: 'hide', bkcolor: '#16324a', fgcolor: '#ffffff', height: 46, fontSize: 16, dateTimeDisplay: 'dd/MM/yyyy HH:mm:ss' }, showdev: true, inputdialog: 'false', hidenavigation: false, theme: '' },
    views: [view] },
  devices, charts: [], graphs: [], alarms, recipes: [], notifications: [], scripts: [], reports: [], texts: [], mapsLocations: [],
};

const out = path.join(__dirname, 'scada-mojokerto-plc.fuxap');
fs.writeFileSync(out, JSON.stringify(project, null, 1), 'utf8');
console.log(out);
console.log(`  tags   : ${Object.keys(plcTags).length} (PLC M221), ${Object.keys(flowTags).length} (${FLOW_DEV} ${FLOW_ADDR}), 2 status koneksi`);
console.log(`  alarms : ${alarms.length}`);
console.log(`  gauges : ${Object.keys(items).length}`);
console.log(`  rev    : ${REV}   <- harus sama dengan pojok kanan atas FUXA`);
