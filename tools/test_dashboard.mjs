/**
 * Run web/rtk-monitor.html's <script> in node against a DOM stub and check what
 * the dashboard actually renders for known receiver lines.
 *
 * The dashboard is one HTML file with no build step and no tests, so every
 * regression in it - a field parsed from the wrong column, a card filled only on
 * one code path, markup left visible - ships silently to the firmware image.
 * This harness feeds real sentences through the same line splitter the transport
 * uses and asserts on the resulting DOM text.
 *
 * Requires node (any modern version). Run from the project root:
 *
 *     node tools/test_dashboard.mjs
 *
 * Exits non-zero on the first failed expectation.
 */
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';

const ROOT = path.resolve(import.meta.dirname, '..');
const HTML = path.join(ROOT, 'web', 'rtk-monitor.html');

const html = fs.readFileSync(HTML, 'utf8');
const script = html.slice(html.lastIndexOf('<script>') + 8, html.lastIndexOf('</script>'));
if (!script) {
  console.error('no <script> block in', HTML);
  process.exit(1);
}

// ---------------------------------------------------------------------------
// Minimal DOM: the dashboard only touches these members.
// ---------------------------------------------------------------------------
const mkEl = () => ({
  textContent: '', innerHTML: '', className: '', href: '', hidden: false,
  disabled: false, scrollHeight: 0, scrollTop: 0, clientHeight: 0,
  tabIndex: 0, attrs: {},
  style: { setProperty() {} },
  addEventListener() {}, focus() {},
  setAttribute(k, v) { this.attrs[k] = String(v); },
  getAttribute(k) { return k in this.attrs ? this.attrs[k] : null; },
});

const els = new Map();
const el = id => {
  if (!els.has(id)) els.set(id, mkEl());
  return els.get(id);
};

const ctx = {
  console, performance,
  setInterval: () => 0, setTimeout: () => 0, clearTimeout: () => {},
  TextDecoder,
  location: { hostname: 'localhost' },   // not the rover AP: no WebSocket path
  navigator: {},
  document: { getElementById: el },
};
ctx.globalThis = ctx;
vm.createContext(ctx);
vm.runInContext(script, ctx);

const run = expr => vm.runInContext(expr, ctx);

// feedBytes() is the WebSocket transport's entry point and the BLE handler uses
// the same splitter, so a line that survives this call reaches the parser in
// both transports.
const feed = line => run(`feedBytes(${JSON.stringify(line + '\r\n')}, ${line.length + 2})`);

// ---------------------------------------------------------------------------
// Sample sentences
// ---------------------------------------------------------------------------
const nmea = body => {
  body = body.replace(/^\$/, '');
  let cs = 0;
  for (const ch of body) cs ^= ch.charCodeAt(0);
  return `$${body}*${cs.toString(16).toUpperCase().padStart(2, '0')}`;
};

// BESTPOSA example from the reference manual, V3.1 §3.2.5.1.
const BESTPOS_PPP = '#BESTPOSA,COM3,0,60.0,FINESTEERING,2329,443319.000,00000000,0000,1114'
  + ';SOL_COMPUTED,PPP_CONVERGING,31.35087016848,121.29169259959,31.9559,10.3015,WGS84,'
  + '0.0295,0.0295,0.1212,"0000",22.000,127.000,48,19,47,47,207,0,16,0*4a980949';

// A fixed solution, the shape the bench tool saw on FW 7.4.6.
const BESTPOS_INT = '#BESTPOSA,COM1,0,60.0,FINESTEERING,2442,403900.000,00000000,0000,1114'
  + ';SOL_COMPUTED,NARROW_INT,45.26160271333,38.13065058833,18.4591,13.7240,WGS84,'
  + '0.0081,0.0064,0.0152,"0004",1.000,120.000,32,24,30,30,0,0,0,0*55667788';

// What the board emits with no sky: no solution, every numeric field zero.
const BESTPOS_NONE = '#BESTPOSA,COM1,0,60.0,FINESTEERING,2442,403819.100,00000000,0000,1114'
  + ';COLD_START,NONE,0.00000000000,0.00000000000,0.0000,0.0000,WGS84,'
  + '0.0000,0.0000,0.0000,"0000",0.000,0.000,0,0,0,0,0,0,0,0*11223344';

const GGA_FIX = nmea('GPGGA,155506.00,4515.6961628,N,03807.8390353,E,4,24,0.8,4.7351,M,13.724,M,1.0,0004');
const GGA_SINGLE = nmea('GPGGA,155506.00,4515.6961628,N,03807.8390353,E,1,16,0.9,4.7351,M,13.724,M,,');
const GST = nmea('GPGST,155506.00,1.05,0.63,0.48,31.3403,1.1315,1.9790,4.2285');

// ---------------------------------------------------------------------------
// Assertions
// ---------------------------------------------------------------------------
let failures = 0;
let checks = 0;

const text = id => {
  const e = els.get(id);
  if (!e) return undefined;
  return (e.innerHTML || e.textContent || '').replace(/<u>/g, ' ').replace(/<\/u>/g, '').trim();
};

function check(what, got, want) {
  checks++;
  const ok = typeof want === 'function' ? want(got) : got === want;
  if (!ok) {
    failures++;
    console.log(`  FAIL  ${what}: got ${JSON.stringify(got)}`);
  } else {
    console.log(`  ok    ${what} = ${JSON.stringify(got)}`);
  }
}

const reset = () => run('S.bestpos = null; S.navpvt = null; S.navpvtMs = 0; S.ths = null; S.hpr = null; S.dirty = true; render()');

// --- 1. BESTPOSA reaches the parser at all --------------------------------
console.log('\n1. #BESTPOSA survives the transport filter');
reset();
feed(BESTPOS_PPP);
check('sentences', run('S.sentences'), 1);
check('pos type', run('S.bestpos && S.bestpos.soln'), 'PPP_CONVERGING');

// --- 2. heights: MSL, geoid separation and their sum ----------------------
console.log('\n2. heights from BESTPOSA');
run('render()');
check('altitude MSL', text('alt'), '31.9559 m');
check('geoid separation', text('geoid'), '10.3015 m');
check('ellipsoidal ht', text('hae'), '42.2574 m');
// set() writes textContent, so a unit marker written through it stays visible
// as the literal text "<u>m</u>". Every value with a unit must go through
// html(), which is what this checks.
check('unit rendered, not printed',
  els.get('bpHae').textContent, v => !v.includes('<u>'));
check('engine card ellipsoidal ht', text('bpHae'), '42.2574 m');

// --- 3. the fields the parser used to drop --------------------------------
// BESTPOSA carries diff_age; GGA carries the same number in its own field 13.
// With both present the engine's value wins, and the label says seconds.
console.log('\n3. correction age and satellites used in the solution');
feed(GGA_FIX);
run('render()');
check('corr age (BESTPOSA wins)', text('age'), '22.0 s');
check('corr age (banner)', text('fixAge'), '22.0 s');
check('sats used', text('sats'), '19');
check('sats in banner', text('fixSats'), '19');
// The same fields from GGA alone.
reset();
feed(GGA_SINGLE);
run('render()');
check('corr age (GGA only)', text('age'), '–');   // this GGA has no age field
check('sats used (GGA only)', text('sats'), '16');

// --- 4. no solution: zeros are not a position ----------------------------
console.log('\n4. BESTPOSA with Pos type NONE shows dashes, not zeros');
feed(BESTPOS_NONE);
run('render()');
check('pos type', text('fixQuality'), 'NONE');
check('altitude', text('alt'), '–');
check('geoid separation', text('geoid'), '–');
check('ellipsoidal ht', text('hae'), '–');
check('corr age', text('age'), '–');
check('sats', text('sats'), '0');

// --- 5. GGA alone still drives everything -------------------------------
console.log('\n5. GGA fallback when BESTPOSA is absent');
reset();
feed(GGA_SINGLE);
feed(GST);
run('render()');
check('fix quality', text('fixQuality'), 'SINGLE');
check('engine card', els.get('bestposCard').hidden, true);
check('altitude MSL', text('alt'), '4.7351 m');
check('geoid separation', text('geoid'), '13.724 m');
check('ellipsoidal ht', text('hae'), '18.4591 m');
check('sigma latitude', text('sdLat'), '1.131 m');

// --- 6. a stale engine verdict must not survive -------------------------
console.log('\n6. BESTPOSA ages out after 5 s');
feed(BESTPOS_INT);
run('render()');
check('before', text('fixQuality'), 'RTK FIXED');
run('S.bestposMs = performance.now() - 6000; render()');
check('after 6 s', text('fixQuality'), 'SINGLE');
check('engine card hidden', els.get('bestposCard').hidden, true);

// --- 7. malformed input is ignored, not rendered ------------------------
console.log('\n7. short BESTPOSA and a bad checksum');
check('parseBestpos(short)', run("parseBestpos('#BESTPOSA,COM1,0,60.0;SOL_COMPUTED,NONE,1,2,3')"), null);
run('S.bad = 0');
feed('$GPGGA,155506.00,4515.6961628,N,03807.8390353,E,1,16,0.8,4.7351,M,13.724,M,,*00');
check('bad checksum counter', run('S.bad'), 1);

// --- 8. dual-antenna attitude: THS and HPR -----------------------------
// Examples from the Unicore N4 manual, §7.2.10 and §7.4.9.
console.log('\n8. heading sentences from a dual-antenna receiver');
const THS = nmea('GNTHS,341.3344,A');
const HPR = nmea('GNHPR,074615.00,320.9610,-66.1712,000.0000,4,47,0.00,0999');

reset();
check('card hidden before any heading', els.get('attitudeCard').hidden, true);

feed(THS);
run('render()');
check('heading from THS', text('hdg'), '341.33 °');
check('mode from THS', text('hdgMode'), 'valid');
check('card visible', els.get('attitudeCard').hidden, false);
check('pitch without HPR', text('pitch'), '–');

feed(HPR);
run('render()');
check('heading from HPR', text('hdg'), '320.96 °');
check('pitch', text('pitch'), '-66.17 °');
check('roll', text('roll'), '0.00 °');
check('quality', text('hdgMode'), 'rtk fixed');

// The same rule as BESTPOSA: a heading that stopped arriving is not the
// rover's heading any more.
console.log('\n9. attitude ages out after 5 s');
run('S.thsMs = performance.now() - 6000; S.hprMs = performance.now() - 6000; render()');
check('card hidden', els.get('attitudeCard').hidden, true);

// --- 10. every element the render path writes to exists in the markup ---
console.log('\n10. no render() target is missing from the HTML');
const missing = [...els.keys()].filter(id => !html.includes(`id="${id}"`));
check('unknown element ids', missing.length ? missing.join(',') : 'none', 'none');

// --- 11. tilt compensation: pole base from GGA + HPR --------------------
// $GNHPR with heading 320.9610° and pitch -66.1712° (baseline pointing down
// and to the north-west). With a 2 m pole the ground point is ~0.808 m away
// horizontally (tilt ~23.8° from the vertical) and 2 m · sin(66.17°) ≈ 1.829 m
// lower, i.e. north-west of the antenna position.
console.log('\n11. tilt-compensated pole base');
reset();
feed(GGA_FIX);
feed(HPR);
run('render()');
check('pole card hidden without a pole length', els.get('poleCard').hidden, true);

run('S.poleLenCm = 200; S.dirty = true; render()');
check('pole card visible with a pole length', els.get('poleCard').hidden, false);
check('tilt ≈ 23.8°', parseFloat(text('poleTilt')), v => Math.abs(v - 23.83) < 0.1);
check('offset ≈ 0.808 m', parseFloat(text('poleOffset')), v => Math.abs(v - 0.808) < 0.01);
check('pole height ≈ 2.906 m', parseFloat(text('poleAlt')), v => Math.abs(v - 2.906) < 0.01);
// heading 320.96° = north-west: the ground point is north and west of the antenna.
check('pole lat north of antenna', parseFloat(els.get('poleLat').textContent), v => v > 45.26160271333);
check('pole lon west of antenna', parseFloat(els.get('poleLon').textContent), v => v < 38.13065058833);

// A vertical pole (pitch -90°) has no horizontal offset: the point is directly
// below the antenna, one pole length down.
const HPR_VERT = nmea('GNHPR,074615.00,000.0000,-90.0000,000.0000,4,47,0.00,0999');
reset();
run('S.poleLenCm = 200');
feed(GGA_FIX);
feed(HPR_VERT);
run('render()');
check('vertical pole: offset ≈ 0', parseFloat(text('poleOffset')), v => Math.abs(v) < 1e-6);
check('vertical pole: tilt ≈ 0', parseFloat(text('poleTilt')), v => Math.abs(v) < 1e-6);
check('vertical pole: height ≈ 2.7351 m', parseFloat(text('poleAlt')), v => Math.abs(v - (4.7351 - 2)) < 0.001);

// --- 12. tabs: exactly one panel is visible at a time -------------------
// The live cards, the receiver settings and the NTRIP client live in separate
// panels now; a hidden panel is hidden from the parser's point of view too, so
// a card that only exists on one tab must still be filled by render().
console.log('\n12. tab switching');
run("selectTab('receiver')");
check('live panel hidden', els.get('panel-live').hidden, true);
check('receiver panel visible', els.get('panel-receiver').hidden, false);
check('ntrip panel hidden', els.get('panel-ntrip').hidden, true);
check('receiver tab selected', els.get('tab-receiver').getAttribute('aria-selected'), 'true');
check('live tab not selected', els.get('tab-live').getAttribute('aria-selected'), 'false');

run("selectTab('nope')");
check('unknown tab falls back to live', els.get('panel-live').hidden, false);

// The engine verdict lives on the Receiver tab but is still rendered from the
// NMEA stream - a hidden panel must not stop the parser.
reset();
feed(BESTPOS_INT);
run('render()');
check('engine verdict rendered while its panel is hidden',
  els.get('bestposCard').hidden, false);
check('engine verdict text', text('bpSoln'), 'RTK FIXED');

// --- 13. the rate selector the receiver tab offers ----------------------
// The firmware accepts 1, 2, 5 and 10 Hz and snaps anything else, so the
// markup must not offer a value the boot sequence cannot honour.
console.log('\n13. receiver rate selector');
const rateSelect = html.match(/<select id="gnssRate">([\s\S]*?)<\/select>/);
check('gnssRate select exists', !!rateSelect, true);
const rateValues = rateSelect
  ? [...rateSelect[1].matchAll(/value="(\d+)"/g)].map(m => m[1]).join(',')
  : '';
check('offered rates', rateValues, '1,2,5,10');

// --- 14. GGA ages out after 5 s -----------------------------------------
// GGA is the stream's heartbeat: after a silence the last RTK FIXED must not
// stay on the banner, and the position, map link and derived values go with it.
console.log('\n14. GGA ages out after 5 s');
reset();
run('S.gga = null; S.ggaMs = 0; S.dirty = true; render()');
feed(GGA_FIX);
run('render()');
check('fix before', text('fixQuality'), 'RTK FIXED');
check('position before', text('lat'), '45.26160271');
check('map link before', els.get('mapLink').href,
  v => v.startsWith('https://www.google.com/maps?q=45.26160271,38.13065059'));
run('S.ggaMs = performance.now() - 6000; render()');
check('fix after 6 s', text('fixQuality'), 'NO DATA');
check('position cleared', text('lat'), '–');
check('dms cleared', text('latDms'), '');
check('map link cleared', els.get('mapLink').href, '#');
check('altitude cleared', text('alt'), '–');
check('sats cleared', text('sats'), '–');

// --- 15. NO FIX clears the old position and map link --------------------
// Even a GGA that still carries coordinates in its fields is not a solution
// when its quality is 0.
console.log('\n15. NO FIX clears the old position and map link');
reset();
feed(GGA_FIX);
run('render()');
check('before', text('fixQuality'), 'RTK FIXED');
feed(nmea('GPGGA,155507.00,4515.6961628,N,03807.8390353,E,0,00,99.9,4.7351,M,13.724,M,,'));
run('render()');
check('fix quality', text('fixQuality'), 'NO FIX');
check('position cleared', text('lat'), '–');
check('map link cleared', els.get('mapLink').href, '#');
check('altitude cleared', text('alt'), '–');
check('corr age cleared', text('age'), '–');
check('speed cleared', text('speed'), '–');

// --- 16. a dropped link clears the solution -----------------------------
console.log('\n16. a dropped link clears the solution');
reset();
run('S.gga = null; S.ggaMs = 0; S.dirty = true; render()');
feed(GGA_FIX);
run('render()');
check('before drop', text('fixQuality'), 'RTK FIXED');
run('onDisconnected()');
run('render()');
check('after drop', text('fixQuality'), 'NO DATA');
check('position cleared', text('lat'), '–');
check('map link cleared', els.get('mapLink').href, '#');
check('banner cleared', text('fixSats'), '–');

// --- 17. BESTPOSA NONE clears the position it had -----------------------
console.log('\n17. BESTPOSA NONE clears the position it had');
reset();
run('S.gga = null; S.ggaMs = 0; S.dirty = true; render()');
feed(BESTPOS_INT);
run('render()');
check('before', text('fixQuality'), 'RTK FIXED');
check('position before', text('lat'), '45.26160271');
feed(BESTPOS_NONE);
run('render()');
check('pos type', text('fixQuality'), 'NONE');
check('position cleared', text('lat'), '–');
check('map link cleared', els.get('mapLink').href, '#');

// --- 18. an invalid heading verdict does not produce a pole base --------
// $GNHPR qf is the heading engine's own verdict. qf 0 is "invalid" and an
// empty field means no verdict; a pole base built from either is a guess, not
// a measurement, so the card must stay hidden even with a valid position.
console.log('\n18. invalid HPR (qf 0 or empty) does not produce a pole base');
const HPR_INVALID = nmea('GNHPR,074615.00,320.9610,-66.1712,000.0000,0,47,0.00,0999');
const HPR_NO_QF  = nmea('GNHPR,074615.00,320.9610,-66.1712,000.0000,,47,0.00,0999');

const poleSetup = () => {
  reset();
  run('S.gga = null; S.ggaMs = 0; S.dirty = true; render()');
  run('S.poleLenCm = 200');
  feed(GGA_FIX);
};

poleSetup();
feed(HPR_INVALID);
run('render()');
check('pole card hidden with qf 0', els.get('poleCard').hidden, true);

poleSetup();
feed(HPR_NO_QF);
run('render()');
check('pole card hidden with empty qf', els.get('poleCard').hidden, true);

// A valid verdict (qf 4 = RTK fixed) does produce the ground point.
poleSetup();
feed(HPR);
run('render()');
check('pole card visible with qf 4', els.get('poleCard').hidden, false);

// --- 19. firmware update form is part of the receiver tab ----------------
// The OTA card is revealed only when the page is served by the rover itself
// (this harness runs with location.hostname = localhost, so it stays hidden),
// but the markup and the upload endpoint must be there.
console.log('\n19. firmware update form');
check('ota card in markup', html.includes('id="otaCard"'), true);
check('ota file input', html.includes('id="otaFile"'), true);
check('ota upload button', html.includes('id="btnOta"'), true);
check('ota status line', html.includes('id="otaStatus"'), true);
check('ota endpoint', html.includes("'/api/ota'"), true);

// --- 20. battery card is part of the live tab ---------------------------
// Hidden in markup: the script reveals it only after /api/battery answers, and
// that endpoint exists only on the rover's own HTTP server (this harness runs
// with location.hostname = localhost).
console.log('\n20. battery card and endpoint');
check('battery card hidden in markup', html.includes('id="batteryCard" hidden'), true);
check('battery voltage cell', html.includes('id="batV"'), true);
check('battery percent cell', html.includes('id="batPct"'), true);
check('battery endpoint', html.includes("'/api/battery'"), true);

// --- 21. UBX-NAV-PVT: the u-blox engine's own verdict -------------------
// Class 0x01, id 0x07, 92-byte little-endian payload (HPG interface
// description 3.14.11). The frame is built here byte by byte with the 8-bit
// Fletcher checksum the parser verifies.
function navPvtFrame(opts = {}) {
  const {
    fixType = 3, flags = 0x01, numSV = 24,
    lon = 38.13065059, lat = 45.26160271,
    height = 18.459, hMSL = 4.735,
    hAcc = 0.0081, vAcc = 0.0152,
    gSpeed = 0, headMot = 0, pDOP = 0.85,
  } = opts;
  const p = new Uint8Array(92);
  const dv = new DataView(p.buffer);
  p[20] = fixType;
  p[21] = flags;
  p[23] = numSV;
  dv.setInt32(24, Math.round(lon / 1e-7), true);
  dv.setInt32(28, Math.round(lat / 1e-7), true);
  dv.setInt32(32, Math.round(height * 1000), true);
  dv.setInt32(36, Math.round(hMSL * 1000), true);
  dv.setUint32(40, Math.round(hAcc * 1000), true);
  dv.setUint32(44, Math.round(vAcc * 1000), true);
  dv.setInt32(60, Math.round(gSpeed * 1000), true);
  dv.setInt32(64, Math.round(headMot * 1e5), true);
  dv.setUint16(76, Math.round(pDOP * 100), true);
  const head = [0x01, 0x07, 92, 0];
  let ckA = 0, ckB = 0;
  for (const b of [...head, ...p]) {
    ckA = (ckA + b) & 0xFF;
    ckB = (ckB + ckA) & 0xFF;
  }
  const bytes = [0xB5, 0x62, ...head, ...p, ckA, ckB];
  return { str: String.fromCharCode(...bytes), bytes };
}
const feedRaw = s => run(`feedBytes(${JSON.stringify(s)}, ${s.length})`);

console.log('\n21. UBX-NAV-PVT drives the banner and its own card');
reset();
// gnssFixOK (bit 0) + diffSoln (bit 1) + carrSoln fixed (2 << 6).
feedRaw(navPvtFrame({ flags: 0x01 | 0x02 | (2 << 6), gSpeed: 1.5, headMot: 45.25 }).str);
run('render()');
check('fix quality', text('fixQuality'), 'RTK FIXED');
check('lat', text('lat'), '45.26160270');
check('lon', text('lon'), '38.13065060');
check('altitude MSL', text('alt'), '4.7350 m');
check('geoid separation', text('geoid'), '13.7240 m');
check('ellipsoidal ht', text('hae'), '18.4590 m');
check('sats used', text('sats'), '24');
check('navpvt card visible', els.get('navpvtCard').hidden, false);
check('np fix', text('npFix'), 'RTK FIXED');
check('np ok', text('npOk'), 'yes');
check('np diff', text('npDiff'), 'yes');
check('np carr', text('npCarr'), 'fixed');
check('np sats', text('npSats'), '24');
check('np pdop', text('npPdop'), '0.85');
check('np hAcc', text('npHacc'), '0.008 m');
check('np vAcc', text('npVacc'), '0.015 m');
check('np hMSL', text('npHmsl'), '4.7350 m');
check('np HAE', text('npHae'), '18.4590 m');
check('np speed', text('npSpeed'), '5.40 km/h');
check('np heading', text('npHead'), '45.3 °');
check('BESTPOSA card stays hidden', els.get('bestposCard').hidden, true);

// carrSoln float (1) with diffSoln set -> RTK FLOAT.
reset();
feedRaw(navPvtFrame({ flags: 0x01 | 0x02 | (1 << 6) }).str);
run('render()');
check('float quality', text('fixQuality'), 'RTK FLOAT');
check('float carr', text('npCarr'), 'float');

// Single-point solution: gnssFixOK only.
reset();
feedRaw(navPvtFrame({ flags: 0x01 }).str);
run('render()');
check('single quality', text('fixQuality'), 'SINGLE');
check('single carr', text('npCarr'), 'none');

// gnssFixOK clear: the receiver says there is no usable fix, so the old
// position must not survive even though the coordinates are non-zero.
reset();
feed(GGA_FIX);
run('render()');
check('before no-fix', text('fixQuality'), 'RTK FIXED');
feedRaw(navPvtFrame({ flags: 0x00 }).str);
run('render()');
check('no fix quality', text('fixQuality'), 'NO FIX');
check('no fix position cleared', text('lat'), '–');
check('no fix map cleared', els.get('mapLink').href, '#');

// A bad Fletcher checksum is counted and the frame is ignored.
reset();
run('S.bad = 0');
const broken = navPvtFrame({ flags: 0x01 | (2 << 6) });
broken.bytes[broken.bytes.length - 1] ^= 0xFF;
feedRaw(String.fromCharCode(...broken.bytes));
check('bad checksum counted', run('S.bad'), 1);
check('bad frame not parsed', run('S.navpvt'), null);

// A stale NAV-PVT must not keep claiming RTK FIXED.
reset();
run('S.gga = null; S.ggaMs = 0; S.dirty = true; render()');
feedRaw(navPvtFrame({ flags: 0x01 | 0x02 | (2 << 6) }).str);
run('render()');
check('before stale', text('fixQuality'), 'RTK FIXED');
run('S.navpvtMs = performance.now() - 6000; render()');
check('after 6 s', text('fixQuality'), 'NO DATA');
check('card hidden after stale', els.get('navpvtCard').hidden, true);

// A native BESTPOSA still wins over NAV-PVT when both arrive.
reset();
feedRaw(navPvtFrame({ flags: 0x01 | 0x02 | (1 << 6) }).str);
feed(BESTPOS_INT);
run('render()');
check('BESTPOSA wins over NAV-PVT', text('fixQuality'), 'RTK FIXED');
check('navpvt card still filled', els.get('navpvtCard').hidden, false);

// --- 22. BESTNAVA: the Unicore ASCII log --------------------------------
// Example from the Unicore N4 manual §7.5.22: after ';' the fields are
// sol_stat, pos_type, lat, lon, height, undulation, datum, σlat, σlon, σhgt,
// station id, diff_age, sol_age, #SVs, #solnSVs, ...
const BESTNAVA_SINGLE = '#BESTNAVA,97,GPS,FINE,2294,472312000,0,0,18,16'
  + ';SOL_COMPUTED,SINGLE,40.07895888272,116.23651029820,65.8312,-8.4925,WGS84,'
  + '1.2221,1.1053,2.1970,"0",0.000,0.000,50,28,28,0,1,12,12,41,SOL_COMPUTED,'
  + 'DOPPLER_VELOCITY,0.000,0.000,0.0046,335.592288,0.0045,0.0194,0.0123*c1b4f7fe';
const BESTNAVA_INT = '#BESTNAVA,98,GPS,FINE,2294,472313000,0,0,18,17'
  + ';SOL_COMPUTED,NARROW_INT,45.26160271333,38.13065058833,18.4591,13.7240,WGS84,'
  + '0.0081,0.0064,0.0152,"0004",1.000,120.000,32,24,30,30,0,0,0,0*55667788';
const BESTNAVA_NONE = '#BESTNAVA,99,GPS,FINE,2294,472314000,0,0,18,18'
  + ';COLD_START,NONE,0.00000000000,0.00000000000,0.0000,0.0000,WGS84,'
  + '0.0000,0.0000,0.0000,"0000",0.000,0.000,0,0,0,0,0,0,0,0*11223344';
// What the receiver reports with an antenna attached but no fix yet: the long
// status word that used to overflow the Sol stat cell.
const BESTNAVA_NOOBS = '#BESTNAVA,100,GPS,FINE,2294,472315000,0,0,18,19'
  + ';INSUFFICIENT_OBS,NONE,0.00000000000,0.00000000000,0.0000,0.0000,WGS84,'
  + '0.0000,0.0000,0.0000,"0000",0.000,0.000,0,0,0,0,0,0,0,0*11223344';

console.log('\n22. #BESTNAVA is parsed as the Unicore engine verdict');
reset();
feed(BESTNAVA_SINGLE);
run('render()');
check('pos type', run('S.bestpos && S.bestpos.soln'), 'SINGLE');
check('fix quality', text('fixQuality'), 'SINGLE');
check('lat', text('lat'), '40.07895888');
check('lon', text('lon'), '116.23651030');
check('altitude MSL', text('alt'), '65.8312 m');
check('geoid separation', text('geoid'), '-8.4925 m');
check('ellipsoidal ht', text('hae'), '57.3387 m');
check('sats tracked', text('sats'), '28');
check('engine card visible', els.get('bestposCard').hidden, false);
check('card pos type', text('bpSoln'), 'SINGLE');
check('card σ lat', text('bpSdLat'), '1222.1 mm');
check('card station id', text('bpStn'), '0');
check('card sol stat', text('bpStat'), 'SOLVED');
check('navpvt card hidden', els.get('navpvtCard').hidden, true);

reset();
feed(BESTNAVA_INT);
run('render()');
check('RTK FIXED from NARROW_INT', text('fixQuality'), 'RTK FIXED');
check('sats in soln', text('sats'), '24');

reset();
feed(GGA_FIX);
run('render()');
check('before NONE', text('fixQuality'), 'RTK FIXED');
feed(BESTNAVA_NONE);
run('render()');
check('NONE clears', text('fixQuality'), 'NONE');
check('NONE position cleared', text('lat'), '–');

// --- 22b. the long Sol stat enum is shortened, not clipped ------------------
console.log('\n22b. long Sol stat is shortened to fit the cell');
reset();
feed(BESTNAVA_NOOBS);
run('render()');
check('sol stat label', text('bpStat'), 'NO OBS');
check('sol stat class', els.get('bpStat').className, 'v var(--warn)');

// --- 23. an ASCII line split across chunks and a UBX frame in one stream -
// The transport is byte-oriented: the split can land anywhere, and the same
// stream mixes ASCII lines with binary UBX frames.
console.log('\n23. split ASCII lines and binary frames in one byte stream');
reset();
const frame = navPvtFrame({ flags: 0x01 | 0x02 | (2 << 6) }).str;
const ggaLine = GGA_FIX + '\r\n';
const mixed = frame + ggaLine;
feedRaw(mixed.slice(0, 5));
feedRaw(mixed.slice(5, 40));
feedRaw(mixed.slice(40));
run('render()');
check('NAV-PVT after split', text('fixQuality'), 'RTK FIXED');
check('GGA after binary frame', text('fixTime'), '15:55:06.00 UTC');
check('sentences counted', run('S.sentences'), v => v >= 1);

// --- 24. GSV: the sky plot ----------------------------------------------
// NMEA 0183 §8.3.15: $GPGSV,total,msgNum,satsInView, then PRN,elevation,
// azimuth,C/N0 groups and, with NMEA 4.11, a signal id after the last group.
// A cycle spans several sentences and one constellation can run one cycle per
// signal. The dashboard accumulates them into a polar plot: north up, azimuth
// clockwise, zenith in the centre.
console.log('\n24. GSV drives the sky plot');
const GSV_GP1 = nmea('GPGSV,3,1,10,01,40,083,46,02,17,308,41,12,07,344,39,14,22,228,45,1');
const GSV_GP2 = nmea('GPGSV,3,2,10,15,55,123,44,17,60,210,42,19,30,045,38,20,10,100,30,1');
const GSV_GP3 = nmea('GPGSV,3,3,10,21,80,180,47,22,25,270,35,1');
const GSV_GL  = nmea('GLGSV,1,1,02,65,35,120,40,66,15,250,33,1');

const skyReset = () => {
  reset();
  run('S.gsv = {}; S.dirty = true; render()');
};

skyReset();
check('card hidden before any GSV', els.get('skyCard').hidden, true);

feed(GSV_GP1);
run('render()');
check('card visible after the first part', els.get('skyCard').hidden, false);
check('part 1 satellites', run("S.gsv['GP|1'].sats.length"), 4);

feed(GSV_GP2);
feed(GSV_GP3);
run('render()');
check('whole cycle accumulated', run("S.gsv['GP|1'].sats.length"), 10);
check('in view count', text('skyCount'), '10');
check('best C/N0', text('skyBest'), '47 dB-Hz');
// sorted C/N0: 30 35 38 39 41 42 44 45 46 47 -> median (41 + 42) / 2 = 41.5
check('median C/N0', text('skyMedian'), '42 dB-Hz');
const skySvg = els.get('skySvg').innerHTML;
check('polar svg rendered', skySvg.includes('<svg') && skySvg.includes('sky-ring'), true);
check('cardinal marks', ['>N<', '>E<', '>S<', '>W<'].every(c => skySvg.includes(c)), true);
check('satellite label', skySvg.includes('>1</text>'), true);
check('satellite tooltip', skySvg.includes('GPS 1 · el 40° · az 83° · C/N0 46 dB-Hz'), true);
check('legend GPS', els.get('skyLegend').innerHTML.includes('GPS 10'), true);

// A second constellation is a separate talker and joins the same plot.
feed(GSV_GL);
run('render()');
check('GLONASS satellites', run("S.gsv['GL|1'].sats.length"), 2);
check('in view after GLONASS', text('skyCount'), '12');
check('legend GLONASS', els.get('skyLegend').innerHTML.includes('GLONASS 2'), true);

// A new cycle (msgNum 1) replaces the previous satellites of that talker.
const GSV_GP_NEW = nmea('GPGSV,1,1,01,05,45,100,40,1');
feed(GSV_GP_NEW);
run('render()');
check('new cycle replaces old sats', run("S.gsv['GP|1'].sats.length"), 1);
check('in view after new cycle', text('skyCount'), '3');
check('old PRN gone from plot', els.get('skySvg').innerHTML.includes('GPS 1 ·'), false);

// NMEA 4.11: the same satellite on two signals is one point, highest C/N0.
const GSV_SIG7 = nmea('GPGSV,1,1,01,05,45,100,48,7');
feed(GSV_SIG7);
run('render()');
check('signals kept as separate cycles', run("Object.keys(S.gsv).length"), 3);
check('one point per satellite', run('collectSky(performance.now()).sats.length'), 3);
const sat5 = run('collectSky(performance.now()).sats.find(s => s.sys === "GPS" && s.prn === 5)');
check('highest C/N0 wins', sat5 && sat5.cno, 48);

// An empty sky is still a GSV cycle and is worth showing.
skyReset();
feed(nmea('GPGSV,1,1,00'));
run('render()');
check('empty sky card visible', els.get('skyCard').hidden, false);
check('empty sky count', text('skyCount'), '0');
check('empty sky message', els.get('skySvg').innerHTML.includes('no satellites'), true);

// GSV is a 0.2 Hz log: three missed cycles (15 s) age the plot out.
skyReset();
feed(GSV_GP1);
run('render()');
check('sky before timeout', els.get('skyCard').hidden, false);
run("for (const k in S.gsv) S.gsv[k].ms = performance.now() - 20000; render()");
check('sky hidden after 20 s', els.get('skyCard').hidden, true);

// A dropped link clears the sky with the rest of the live state.
skyReset();
feed(GSV_GP1);
run('render()');
run('onDisconnected(); render()');
check('sky hidden after drop', els.get('skyCard').hidden, true);
check('gsv state cleared', run('Object.keys(S.gsv).length'), 0);

// Polar mapping: zenith in the centre, north up, east right.
check('zenith at centre', run('skyXY(90, 0).map(v => Math.round(v)).join(",")'), '160,160');
check('north on the rim', run('skyXY(0, 0).map(v => Math.round(v)).join(",")'), '160,30');
check('east on the rim', run('skyXY(0, 90).map(v => Math.round(v)).join(",")'), '290,160');
check('south on the rim', run('skyXY(0, 180).map(v => Math.round(v)).join(",")'), '160,290');

// --- 22. USB NMEA output toggle -----------------------------------------
// The flag lives in NVS and is applied at boot, so the dashboard only has to
// read it into the checkbox and write it back on Save. The endpoint exists only
// on the rover's own HTTP server, like the receiver and NTRIP settings.
console.log('\n22. USB NMEA output toggle');
check('usb nmea checkbox', html.includes('id="usbNmea"'), true);
check('usb nmea label', html.includes('for="usbNmea"'), true);
check('usb nmea endpoint', html.includes("'/api/usb_nmea'"), true);
check('usb nmea loader defined', typeof run('loadUsbNmea') === 'function', true);
check('usb nmea loaded on rover wifi', html.includes('loadUsbNmea();'), true);

// --- 23. Receiver protocol and port fields --------------------------------
// The firmware accepts proto and port in POST /api/gnss, so the Receiver card
// must expose both and round-trip them through GET /api/gnss.
console.log('\n23. receiver protocol and port fields');
const protoSelect = html.match(/<select id="gnssProto">([\s\S]*?)<\/select>/);
check('gnssProto select exists', !!protoSelect, true);
const protoValues = protoSelect
  ? [...protoSelect[1].matchAll(/value="(\d+)"/g)].map(m => m[1]).join(',')
  : '';
check('offered protocols', protoValues, '0,1,2,3');
check('gnssPort input exists', /<input[^>]*id="gnssPort"/.test(html), true);
check('proto loaded from api', html.includes("$('gnssProto').value = String(s.proto)"), true);
check('port loaded from api', html.includes("$('gnssPort').value = s.port || ''"), true);
check('proto posted', html.includes("proto: $('gnssProto').value"), true);
check('port posted', html.includes("port: $('gnssPort').value"), true);

// --- 24. Aim tab: bearing and elevation to a saved target -----------------
// The target is entered as lat/lon/HAE; the bearing is computed against the
// rover's own position and, when the heading is valid, against the ANT1->ANT2
// baseline. Under 20 km the flat ENU plane is used, above it Vincenty.
console.log('\n24. Aim tab');
check('tab exists', html.includes('id="tab-aim"'), true);
check('panel exists', html.includes('id="panel-aim"'), true);
check('aim buttons', ['btnAimSave', 'btnAimUsePos', 'btnAimSavePos', 'btnAimClear']
  .every(id => html.includes(`id="${id}"`)), true);
check('aim api fields', html.includes('aimLat') && html.includes('aimClear'), true);

const aimSet = (lat, lon, hae) => {
  els.get('aimLat').value = String(lat);
  els.get('aimLon').value = String(lon);
  els.get('aimHae').value = String(hae);
};

reset();
feed(BESTPOS_INT);
run('render()');
check('aim tab hidden without heading', els.get('tab-aim').hidden, true);

const HPR300 = nmea('GNHPR,074615.00,300.0000,-66.1712,000.0000,4,47,0.00,0999');
feed(HPR300);
aimSet(45.27060271333, 38.13065058833, 132.1831);
run('S.dirty = true; render()');
check('aim tab visible with heading', els.get('tab-aim').hidden, false);
check('result card visible', els.get('aimResultCard').hidden, false);
check('azimuth north', text('aimAz'), '0.0 °');
check('elevation', text('aimEl'), '+5.7 °');
check('turn right 60', text('aimTurn'), 'right 60.0 °');
// pitch -66.17, target elevation +5.7 -> the nose (ANT2) must come up 71.9.
check('tilt up from pitch', text('aimTilt'), 'up 71.9 °');
check('pitch ray on the side view', els.get('aimElevSvg').innerHTML.includes('aim-nose'), true);
check('range flat ENU', text('aimRange'), '1.00 km flat ENU');
check('delta height', text('aimDh'), '+100.00 m');
check('flat note', text('aimNote'), v => v.includes('Flat ENU'));
const aimSvg = els.get('aimCompass').innerHTML;
check('compass svg', aimSvg.includes('<svg') && aimSvg.includes('aim-target'), true);
check('nose and arc', aimSvg.includes('aim-nose') && aimSvg.includes('aim-arc'), true);
check('elevation svg', els.get('aimElevSvg').innerHTML.includes('+5.7°'), true);

// East and south bearings, level height.
aimSet(45.26160271333, 38.14065058833, 32.1831);
run('S.dirty = true; render()');
check('azimuth east', text('aimAz'), '90.0 °');
aimSet(45.25260271333, 38.13065058833, 32.1831);
run('S.dirty = true; render()');
check('azimuth south', text('aimAz'), '180.0 °');
check('level elevation', text('aimEl'), '+0.0 °');

// Beyond 20 km the solver switches to the geodesic inverse.
aimSet(46.26160271333, 38.13065058833, 32.1831);
run('S.dirty = true; render()');
check('geodesic range', text('aimRange'), v => v.endsWith('geodesic') && v.includes('km'));
check('geodesic note', text('aimNote'), v => v.includes('Geodesic'));
check('north geodesic azimuth', text('aimAz'), '0.0 °');
check('vincenty north', run('vincentyInverse(0, 0, 1, 0).az'), v => Math.abs(v) < 1e-6);
check('vincenty east', run('vincentyInverse(0, 0, 0, 1).az'), v => Math.abs(v - 90) < 1e-3);
check('vincenty distance', run('vincentyInverse(0, 0, 1, 0).s'), v => Math.abs(v - 110574) < 500);

// No heading: the absolute bearing still works, the turn is blank.
reset();
feed(BESTPOS_INT);
aimSet(45.27060271333, 38.13065058833, 132.1831);
run('S.dirty = true; render()');
check('no heading -> no turn', text('aimTurn'), '–');
check('heading note', text('aimNote'), v => v.includes('Heading invalid'));
check('no heading -> no tilt', text('aimTilt'), '–');

// THS alone has heading but no pitch: the turn is shown, the tilt is not.
reset();
feed(BESTPOS_INT);
feed(nmea('GNTHS,300.0000,A'));
aimSet(45.27060271333, 38.13065058833, 132.1831);
run('S.dirty = true; render()');
check('THS turn', text('aimTurn'), 'right 60.0 °');
check('THS no tilt', text('aimTilt'), '–');
check('THS pitch note', text('aimNote'), v => v.includes('No pitch'));

// No target: the result card is hidden, not left showing stale numbers.
els.get('aimLat').value = '';
els.get('aimLon').value = '';
els.get('aimHae').value = '';
run('S.dirty = true; render()');
check('card hidden without target', els.get('aimResultCard').hidden, true);
check('comma decimal', run("parseAimNumber('45,5')"), 45.5);

console.log(`\n${checks - failures}/${checks} checks passed`);
process.exit(failures ? 1 : 0);
