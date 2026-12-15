/*
  Rehabko – náklonová hra s kuličkou na LED pásku + webový žebříček
  Deska: Arduino Nano RP2040 Connect (LSM6DSOX, WiFiNINA), 64× NeoPixel na pinu 4

  Princip:
  - Každý level má barvu pozadí (modrá = klid → červená = finále)
    a vyšší "náchylnost" kuličky k náklonu (zrychlení + max. rychlost).
  - S každým levelem roste i jas pozadí, aby byly levely na pásku dobře rozlišitelné.
  - Na začátku hry a při každém novém levelu proběhne přechodová animace
    (pásek se rozsvítí novou barvou), aby bylo jasně vidět, že level skončil.
  - V levelu jsou 3 cíle. Kulička musí v cíli vydržet DOBA_V_CILI ms,
    pak se cíl přesune. Po 3 cílech se jde do dalšího levelu.
  - Po zvládnutí červeného levelu celý pásek bliká zeleně = konec.
  - Na webu (Wi-Fi "RP2040", http://192.168.4.1) se zadá jméno a spustí hra.
    Web ukazuje živý pásek, škálu levelů, náklon ve stupních, mezičasy levelů
    a žebříček (v RAM – po resetu desky se smaže).
*/

#include <NeoPixelConnect.h>
#include <Arduino_LSM6DSOX.h>
#include <WiFiNINA.h>
#include <SPI.h>

// ---------------- Nastavení ----------------
#define POCET_LED 64
#define LED_PIN 4

const int SIRKA_CILE = 8;                 // počet diod cíle
const unsigned long DOBA_V_CILI = 5000;   // jak dlouho musí kulička vydržet v cíli [ms]
const int CILU_NA_LEVEL = 3;              // kolik přesunů cíle na jeden level
const float MRTVA_ZONA = 0.03;            // malý náklon [g] se ignoruje (kulička nedrifuje)
const float TRENI = 1.8;                  // tlumení rychlosti (větší = kulička víc brzdí)
const unsigned long PRECHOD_MS = 1500;    // délka přechodové animace mezi levely [ms]

char ssid[] = "RP2040";
char pass[] = "ArduinoWeb";

// Levely: barva pozadí (plný jas) + jas pozadí na pásku (0–1)
//         + citlivost [diod/s² na 1 g] + max. rychlost [diod/s]
// Barvy jsou vybrané tak, aby se navzájem nepletly a nesplývaly se zeleným cílem.
struct Level {
  uint8_t r, g, b;
  float jas;
  float citlivost;
  float maxRychlost;
};

const Level LEVELY[] = {
  {   0,   0, 255, 0.10,  25, 12 },   // 1 tmavě modrá – klid
  {   0, 110, 255, 0.13,  45, 20 },   // 2 azurová
  {  90, 190, 255, 0.16,  65, 28 },   // 3 ledově modrá (nejsvětlejší modrá)
  { 150,   0, 255, 0.19,  85, 36 },   // 4 fialová
  { 255,   0, 150, 0.22, 105, 45 },   // 5 purpurová
  { 255,  60,   0, 0.26, 125, 54 },   // 6 oranžová
  { 255,   0,   0, 0.30, 150, 65 },   // 7 červená – finále
};
const int POCET_LEVELU = sizeof(LEVELY) / sizeof(LEVELY[0]);

// ---------------- Stav hry ----------------
enum Stav { CEKANI = 0, HRA = 1, KONEC = 2 };
Stav stav = CEKANI;

NeoPixelConnect np(LED_PIN, POCET_LED, pio0, 0);
WiFiServer server(80);

float x = 0, y = 0, z = 0;
float pozice = POCET_LED / 2;   // poloha kuličky (desetinná kvůli plynulému pohybu)
float rychlost = 0;
int kulickaLed = POCET_LED / 2;

int level = 0;                  // 0 .. POCET_LEVELU-1
int cilHotovo = 0;              // kolik cílů v levelu je hotových
int cilStart = 0;               // první dioda cíle
unsigned long vCiliMs = 0;      // jak dlouho už je kulička v cíli
unsigned long prechodDo = 0;    // do kdy běží přechodová animace (millis)

String jmenoHrace = "";
unsigned long startHry = 0;
unsigned long konecnyCas = 0;

unsigned long casLevelu[POCET_LEVELU];  // kumulativní čas dokončení každého levelu [ms]
int pocetHotovychLevelu = 0;
float maxNaklon = 0;                    // největší náklon během hry [°]

unsigned long posledniFyzika = 0;
unsigned long posledniLed = 0;

// ---------------- Žebříček ----------------
const int MAX_ZEBRICEK = 10;
struct Zaznam { String jmeno; unsigned long cas; int naklon; };
Zaznam zebricek[MAX_ZEBRICEK];
int pocetZaznamu = 0;

void pridejDoZebricku(const String& jmeno, unsigned long cas, int naklon) {
  // najdi místo (seřazeno od nejrychlejšího)
  int i = pocetZaznamu;
  if (i == MAX_ZEBRICEK) {
    if (cas >= zebricek[MAX_ZEBRICEK - 1].cas) return;  // nevešel se
    i = MAX_ZEBRICEK - 1;
  } else {
    pocetZaznamu++;
  }
  while (i > 0 && zebricek[i - 1].cas > cas) {
    zebricek[i] = zebricek[i - 1];
    i--;
  }
  zebricek[i].jmeno = jmeno;
  zebricek[i].cas = cas;
  zebricek[i].naklon = naklon;
}

// ---------------- Herní logika ----------------
void novyCil() {
  // nový cíl dostatečně daleko od kuličky
  int novy = 0;
  for (int pokus = 0; pokus < 30; pokus++) {
    novy = random(0, POCET_LED - SIRKA_CILE + 1);
    int stredCile = novy + SIRKA_CILE / 2;
    if (abs(stredCile - kulickaLed) >= 16) break;
  }
  cilStart = novy;
  vCiliMs = 0;
}

void spustHru(const String& jmeno) {
  jmenoHrace = jmeno;
  randomSeed(micros());
  level = 0;
  cilHotovo = 0;
  pozice = POCET_LED / 2;
  rychlost = 0;
  kulickaLed = (int)pozice;
  konecnyCas = 0;
  pocetHotovychLevelu = 0;
  maxNaklon = 0;
  novyCil();
  startHry = millis();
  posledniFyzika = millis();
  prechodDo = millis() + PRECHOD_MS;   // úvodní animace prvního levelu
  stav = HRA;
}

void aktualizujHru() {
  unsigned long ted = millis();
  unsigned long dtMs = ted - posledniFyzika;   // celé milisekundy – bez zaokrouhlovacích chyb
  posledniFyzika = ted;
  if (dtMs > 100) dtMs = 100;   // ochrana po pauze (např. při posílání webu)
  float dt = dtMs / 1000.0;

  if (IMU.accelerationAvailable()) {
    IMU.readAcceleration(x, y, z);
  }

  if (stav != HRA) return;

  // během přechodové animace kulička stojí
  if (ted < prechodDo) {
    rychlost = 0;
    vCiliMs = 0;
    return;
  }

  // největší náklon ve stupních (pro web a žebříček)
  float ax = fabs(x);
  if (ax > 1) ax = 1;
  float stupne = asin(ax) * 180.0 / PI;
  if (stupne > maxNaklon) maxNaklon = stupne;

  const Level& L = LEVELY[level];

  // fyzika: náklon → zrychlení, tření, omezení rychlosti
  float naklon = x;
  if (fabs(naklon) < MRTVA_ZONA) naklon = 0;
  rychlost += naklon * L.citlivost * dt;
  rychlost -= rychlost * TRENI * dt;
  if (rychlost >  L.maxRychlost) rychlost =  L.maxRychlost;
  if (rychlost < -L.maxRychlost) rychlost = -L.maxRychlost;

  pozice += rychlost * dt;
  if (pozice < 0)              { pozice = 0;              rychlost = 0; }
  if (pozice > POCET_LED - 1)  { pozice = POCET_LED - 1;  rychlost = 0; }
  kulickaLed = (int)(pozice + 0.5);

  // je kulička v cíli?
  bool vCili = (kulickaLed >= cilStart && kulickaLed < cilStart + SIRKA_CILE);
  if (vCili) {
    vCiliMs += dtMs;
  } else {
    vCiliMs = 0;   // musí tam vydržet bez přerušení
  }

  if (vCiliMs >= DOBA_V_CILI) {
    cilHotovo++;
    if (cilHotovo >= CILU_NA_LEVEL) {
      cilHotovo = 0;
      casLevelu[level] = ted - startHry;   // mezičas dokončeného levelu
      pocetHotovychLevelu = level + 1;
      level++;
      if (level >= POCET_LEVELU) {
        level = POCET_LEVELU - 1;
        konecnyCas = ted - startHry;
        pridejDoZebricku(jmenoHrace, konecnyCas, (int)(maxNaklon + 0.5));
        stav = KONEC;
        return;
      }
      rychlost = 0;                        // nový level začíná z klidu
      prechodDo = ted + PRECHOD_MS;        // animace nového levelu
    }
    novyCil();
  }
}

// ---------------- LED pásek ----------------
void nastavLed(int i, const Level& L, float k) {
  np.neoPixelSetValue(i, L.r * k, L.g * k, L.b * k, false);
}

void vykresliPasek() {
  unsigned long ted = millis();
  if (ted - posledniLed < 15) return;   // cca 60 snímků/s stačí
  posledniLed = ted;

  if (stav == KONEC) {
    bool sviti = (ted / 400) % 2 == 0;
    for (int i = 0; i < POCET_LED; i++) {
      np.neoPixelSetValue(i, 0, sviti ? 120 : 0, 0, false);
    }
    np.neoPixelShow();
    return;
  }

  const Level& L = LEVELY[stav == HRA ? level : 0];

  // přechodová animace: barva nového levelu se rozlije od středu a pak ztlumí na pozadí
  if (stav == HRA && ted < prechodDo) {
    float p = 1.0 - (float)(prechodDo - ted) / PRECHOD_MS;   // 0 → 1
    const float PLNY = 0.8;
    if (p < 0.4) {
      float polomer = (p / 0.4) * (POCET_LED / 2.0);
      for (int i = 0; i < POCET_LED; i++) {
        float vzdalenost = fabs(i - (POCET_LED - 1) / 2.0);
        if (vzdalenost <= polomer) nastavLed(i, L, PLNY);
        else                       np.neoPixelSetValue(i, 0, 0, 0, false);
      }
    } else {
      float k = PLNY + (L.jas - PLNY) * ((p - 0.4) / 0.6);
      for (int i = 0; i < POCET_LED; i++) nastavLed(i, L, k);
    }
    np.neoPixelShow();
    return;
  }

  // kolik diod cíle už "nabito" (ukazatel 5 s)
  int nabito = (int)((float)vCiliMs / DOBA_V_CILI * SIRKA_CILE);

  for (int i = 0; i < POCET_LED; i++) {
    if (stav == HRA && i == kulickaLed) {
      np.neoPixelSetValue(i, 255, 255, 255, false);         // bílá kulička
    } else if (stav == HRA && i >= cilStart && i < cilStart + SIRKA_CILE) {
      if (i - cilStart < nabito) np.neoPixelSetValue(i, 0, 200, 0, false);  // nabitá část cíle
      else                       np.neoPixelSetValue(i, 0, 40, 0, false);   // zelený cíl
    } else {
      nastavLed(i, L, L.jas);                                // pozadí levelu
    }
  }
  np.neoPixelShow();
}

// ---------------- Webová stránka ----------------
const char STRANKA[] = R"rawliteral(<!DOCTYPE html>
<html lang="cs">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Rehabko Hra</title>
<style>
  :root { --lvl: #0000ff; }
  * { box-sizing: border-box; }
  body {
    margin: 0; padding: 20px 16px 40px;
    font-family: "Segoe UI", sans-serif;
    background: #161618; color: #eee; text-align: center;
  }
  h1 { margin: 6px 0 2px; }
  h2 { margin: 0 0 12px; font-size: 1.2em; }
  .sub { color: #8b949e; margin: 0 0 18px; }
  .wrap { max-width: 900px; margin: 0 auto; }
  .panel {
    background: #21262d; border: 1px solid #30363d; border-radius: 12px;
    padding: 16px; margin: 14px 0;
  }
  #start input {
    font: inherit; padding: 10px 14px; border-radius: 8px; width: 220px; max-width: 100%;
    border: 1px solid #30363d; background: #0d1117; color: #eee;
  }
  button {
    font: inherit; font-weight: 600; padding: 10px 20px; border-radius: 8px;
    border: none; cursor: pointer; margin: 4px;
  }
  #btnStart { background: #238636; color: #fff; }
  #btnStop { background: #30363d; color: #eee; display: none; }
  button:disabled { opacity: .4; cursor: default; }

  /* škála levelů */
  #skala { display: flex; gap: 6px; justify-content: center; flex-wrap: wrap; margin: 4px 0 14px; }
  .lv {
    width: 46px; height: 30px; border-radius: 6px; opacity: .3;
    display: flex; align-items: center; justify-content: center;
    font-weight: 800; color: #fff; text-shadow: 0 1px 2px #000;
    transition: opacity .3s, transform .3s, box-shadow .3s;
  }
  .lv.hotovo { opacity: .75; }
  .lv.hotovo::after { content: " ✓"; font-size: .8em; }
  .lv.ted { opacity: 1; transform: scale(1.2); outline: 2px solid #fff; }

  #pasek {
    display: flex; gap: 2px; padding: 8px; border-radius: 12px;
    background: #0d1117; border: 2px solid var(--lvl);
    box-shadow: 0 0 18px var(--lvl); transition: border-color .4s, box-shadow .4s;
  }
  .led { flex: 1; height: 34px; border-radius: 3px; transition: background .08s; }
  .led.kulicka { background: #fff !important; box-shadow: 0 0 10px #fff; }
  .blik .led { animation: blik .8s steps(1) infinite; }
  @keyframes blik { 0% { background: #2ea043; } 50% { background: #0d1117; } }

  .stats { display: flex; flex-wrap: wrap; justify-content: center; gap: 12px; margin-top: 14px; }
  .card {
    background: #21262d; border: 1px solid #30363d; border-top: 4px solid #30363d;
    border-radius: 10px; padding: 12px 22px; min-width: 140px;
  }
  .card.siroka { min-width: 280px; }
  .card p { margin: 0 0 4px; color: #8b949e; font-size: .9em; }
  .card b { font-size: 1.5em; color: #58a6ff; }
  .card small { display: block; color: #8b949e; margin-top: 4px; }
  #cas { font-variant-numeric: tabular-nums; }
  .bar { height: 8px; background: #0d1117; border-radius: 4px; overflow: hidden; margin-top: 8px; }
  #barIn { height: 100%; width: 0; background: #2ea043; }

  /* ukazatel náklonu */
  .naklon {
    position: relative; height: 14px; border-radius: 7px; margin-top: 10px;
    background: linear-gradient(90deg, #f85149, #30363d 35%, #30363d 65%, #f85149);
  }
  .naklon::before {
    content: ""; position: absolute; left: 50%; top: -3px; width: 2px; height: 20px;
    background: #8b949e; transform: translateX(-50%);
  }
  #jehla {
    position: absolute; top: -5px; left: 50%; width: 6px; height: 24px;
    background: #fff; border-radius: 3px; transform: translateX(-50%);
    box-shadow: 0 0 8px #fff; transition: left .08s;
  }

  /* mezičasy */
  #mezicasy { display: flex; flex-wrap: wrap; gap: 8px; justify-content: center; }
  .mc {
    padding: 6px 12px; border-radius: 8px; background: #0d1117;
    border-left: 6px solid #30363d; font-variant-numeric: tabular-nums;
  }
  .prazdne { color: #8b949e; }

  /* oznámení nového levelu */
  #banner {
    position: fixed; inset: 0; display: flex; align-items: center; justify-content: center;
    pointer-events: none; font-size: clamp(2.5em, 12vw, 6em); font-weight: 800;
    letter-spacing: .05em; opacity: 0; transition: opacity .3s;
    text-shadow: 0 0 30px currentColor, 0 2px 6px #000;
  }
  #banner.show { opacity: 1; }

  #zprava { font-size: 1.2em; min-height: 1.5em; margin: 10px 0; }
  #status { font-size: .85em; color: #8b949e; }
  #status.err { color: #f85149; }

  table { width: 100%; border-collapse: collapse; }
  th, td { padding: 8px; border-bottom: 1px solid #30363d; }
  th { color: #8b949e; font-weight: 600; }
  td:nth-child(3), td:nth-child(4) { font-variant-numeric: tabular-nums; }
  tr.prvni td { color: #e3b341; font-weight: 700; }
</style>
</head>
<body>
<div id="banner"></div>
<div class="wrap">
  <h1>Rehabilitační pomůcka</h1>
  <p class="sub">Náklonová hra – od klidné modré po ohnivou červenou</p>

  <div class="panel" id="start">
    <input id="jmeno" maxlength="16" placeholder="Zadej své jméno">
    <button id="btnStart">Start</button>
    <button id="btnStop">Ukončit hru</button>
    <div id="status">Připojuji…</div>
  </div>

  <div id="skala"></div>
  <div id="zprava"></div>
  <div id="pasek"></div>

  <div class="stats">
    <div class="card"><p>Hráč</p><b id="hrac">–</b></div>
    <div class="card" id="lvlCard"><p>Level</p><b id="lvl">–</b>
      <small id="nachylnost">náchylnost –</small></div>
    <div class="card"><p>Cíl</p><b id="cil">–</b>
      <div class="bar"><div id="barIn"></div></div></div>
    <div class="card"><p>Čas</p><b id="cas">0:00.0</b></div>
    <div class="card siroka"><p>Náklon</p><b id="uhel">0°</b>
      <div class="naklon"><div id="jehla"></div></div>
      <small id="maxUhel">největší náklon ve hře: –</small></div>
  </div>

  <div class="panel">
    <h2>Mezičasy levelů</h2>
    <div id="mezicasy"><span class="prazdne">Zatím žádný dokončený level</span></div>
  </div>

  <div class="panel">
    <h2>Žebříček</h2>
    <table>
      <thead><tr><th>#</th><th>Jméno</th><th>Čas</th><th>Max. náklon</th></tr></thead>
      <tbody id="zebricek"><tr><td colspan="4">Zatím nikdo nedohrál</td></tr></tbody>
    </table>
  </div>
</div>

<script>
const $ = id => document.getElementById(id);
const N = 64;
const pasek = $('pasek');
const ledky = [];
for (let i = 0; i < N; i++) {
  const d = document.createElement('div');
  d.className = 'led';
  pasek.appendChild(d);
  ledky.push(d);
}

let levely = [];          // [{c: "#RRGGBB", n: citlivost}]
const chipy = [];

function formatCas(ms) {
  const s = ms / 1000;
  const m = Math.floor(s / 60);
  const zb = (s % 60).toFixed(1).padStart(4, '0');
  return m + ':' + zb;
}

function hexNaRgba(hex, a) {
  const r = parseInt(hex.substr(1, 2), 16), g = parseInt(hex.substr(3, 2), 16), b = parseInt(hex.substr(5, 2), 16);
  return `rgba(${r},${g},${b},${a})`;
}

function nactiLevely() {
  fetchT('/levely').then(r => r.json()).then(l => {
    levely = l;
    pocetMezicasu = -1;   // překreslit mezičasy už se správnými barvami
    const sk = $('skala');
    sk.innerHTML = '';
    chipy.length = 0;
    l.forEach((lv, i) => {
      const el = document.createElement('div');
      el.className = 'lv';
      el.style.background = lv.c;
      el.textContent = i + 1;
      sk.appendChild(el);
      chipy.push(el);
    });
  }).catch(() => setTimeout(nactiLevely, 1000));
}

function ukazBanner(text, barva) {
  const b = $('banner');
  b.textContent = text;
  b.style.color = barva;
  b.classList.add('show');
  clearTimeout(ukazBanner.t);
  ukazBanner.t = setTimeout(() => b.classList.remove('show'), 1400);
}

let predchoziStav = -1;
let predchoziLevel = 0;
let pocetMezicasu = -1;

function vykresliMezicasy(lc) {
  if (lc.length === pocetMezicasu) return;
  pocetMezicasu = lc.length;
  const box = $('mezicasy');
  box.innerHTML = '';
  if (lc.length === 0) {
    box.innerHTML = '<span class="prazdne">Zatím žádný dokončený level</span>';
    return;
  }
  lc.forEach((t, i) => {
    const el = document.createElement('div');
    el.className = 'mc';
    el.style.borderLeftColor = levely[i] ? levely[i].c : '#30363d';
    el.textContent = 'Level ' + (i + 1) + ': ' + formatCas(t - (i ? lc[i - 1] : 0));
    box.appendChild(el);
  });
}

function vykresli(d) {
  document.documentElement.style.setProperty('--lvl', d.s === 2 ? '#2ea043' : d.bg);
  pasek.classList.toggle('blik', d.s === 2);

  // živý pásek
  const pozadi = hexNaRgba(d.bg, 0.45);
  const nabito = Math.floor(d.h / 1000 * d.w);
  for (let i = 0; i < N; i++) {
    const el = ledky[i];
    el.classList.toggle('kulicka', d.s === 1 && !d.p && i === d.b);
    if (d.s === 2) { el.style.background = ''; continue; }
    if (d.s === 1 && d.p) { el.style.background = d.bg; continue; }   // přechod levelu
    if (d.s === 1 && i >= d.c && i < d.c + d.w) {
      el.style.background = (i - d.c < nabito) ? '#2ea043' : 'rgba(46,160,67,0.3)';
    } else {
      el.style.background = pozadi;
    }
  }

  // škála levelů
  chipy.forEach((el, i) => {
    const idx = i + 1;
    el.classList.toggle('ted', d.s === 1 && idx === d.l);
    el.classList.toggle('hotovo', (d.s === 1 && idx < d.l) || d.s === 2);
  });

  // oznámení nového levelu
  if (d.s === 1 && d.l !== predchoziLevel) {
    ukazBanner(d.l === d.ln ? 'FINÁLE' : 'LEVEL ' + d.l, d.bg);
  }
  if (d.s === 2 && predchoziStav === 1) ukazBanner('HOTOVO!', '#2ea043');
  predchoziLevel = d.s === 1 ? d.l : 0;

  // karty
  $('hrac').textContent = d.j || '–';
  $('lvl').textContent = d.s === 0 ? '–' : d.l + ' / ' + d.ln;
  $('lvlCard').style.borderTopColor = d.s === 0 ? '#30363d' : d.bg;
  const n0 = levely.length ? levely[0].n : d.n;
  $('nachylnost').textContent = d.s === 0 ? 'náchylnost –' : 'náchylnost ' + (d.n / n0).toFixed(1) + '× oproti 1. levelu';
  $('cil').textContent = d.s === 1 ? d.k + ' / ' + d.kn : '–';
  $('barIn').style.width = (d.s === 1 ? d.h / 10 : 0) + '%';
  $('cas').textContent = formatCas(d.cas);

  // náklon ve stupních
  const uhel = Math.asin(Math.max(-1, Math.min(1, d.x))) * 180 / Math.PI;
  $('uhel').textContent = Math.round(Math.abs(uhel)) + '°' + (Math.abs(uhel) < 2 ? '' : (uhel < 0 ? ' ←' : ' →'));
  $('jehla').style.left = (50 + uhel / 90 * 50) + '%';
  $('maxUhel').textContent = 'největší náklon ve hře: ' + (d.s === 0 ? '–' : d.mx + '°');

  vykresliMezicasy(d.s === 0 ? [] : d.lc);

  const hraje = d.s === 1;
  $('btnStart').disabled = hraje;
  $('jmeno').disabled = hraje;
  $('btnStop').style.display = hraje ? 'inline-block' : 'none';

  if (d.s === 0) $('zprava').textContent = 'Zadej jméno a stiskni Start';
  else if (d.s === 1) $('zprava').textContent = d.p ? 'Připrav se…' : (d.l === d.ln ? 'Finální level!' : 'Dojeď kuličkou do zeleného cíle a vydrž 5 s');
  else $('zprava').textContent = '🎉 Hotovo! ' + d.j + ' to zvládl/a za ' + formatCas(d.cas);

  if (d.s === 2 && predchoziStav !== 2) nactiZebricek();
  predchoziStav = d.s;
}

// fetch s časovým limitem – bez něj by se při zaseknutém požadavku
// smyčka zastavila navždy (čekala by na odpověď, která nepřijde)
function fetchT(url, ms = 2000) {
  const ac = new AbortController();
  const t = setTimeout(() => ac.abort(), ms);
  return fetch(url, { signal: ac.signal }).finally(() => clearTimeout(t));
}

function smycka() {
  fetchT('/data')
    .then(r => r.json())
    .then(d => {
      vykresli(d);
      $('status').textContent = 'Připojeno';
      $('status').className = '';
    })
    .catch(() => {
      $('status').textContent = 'Bez spojení s Arduinem';
      $('status').className = 'err';
    })
    .finally(() => setTimeout(smycka, 60));
}

function nactiZebricek() {
  fetchT('/zebricek').then(r => r.json()).then(z => {
    const tb = $('zebricek');
    tb.innerHTML = '';
    if (z.length === 0) {
      tb.innerHTML = '<tr><td colspan="4">Zatím nikdo nedohrál</td></tr>';
      return;
    }
    z.forEach((r, i) => {
      const tr = document.createElement('tr');
      if (i === 0) tr.className = 'prvni';
      [String(i + 1) + '.', r.j, formatCas(r.t), r.m + '°'].forEach(t => {
        const td = document.createElement('td');
        td.textContent = t;
        tr.appendChild(td);
      });
      tb.appendChild(tr);
    });
  }).catch(() => {});
}

$('btnStart').onclick = () => {
  const j = $('jmeno').value.trim();
  if (!j) { $('jmeno').focus(); $('zprava').textContent = 'Nejdřív napiš jméno'; return; }
  pocetMezicasu = -1;
  fetch('/start?jmeno=' + encodeURIComponent(j));
};
$('jmeno').addEventListener('keydown', e => { if (e.key === 'Enter') $('btnStart').click(); });
$('btnStop').onclick = () => fetch('/stop');

nactiLevely();
smycka();
nactiZebricek();
setInterval(nactiZebricek, 5000);
</script>
</body>
</html>
)rawliteral";

// ---------------- Web server ----------------
void posliText(WiFiClient& c, const char* s) {
  // velké texty po kouscích, ať je WiFi modul zvládne
  size_t n = strlen(s), i = 0;
  while (i < n) {
    size_t k = n - i;
    if (k > 1000) k = 1000;
    c.write((const uint8_t*)s + i, k);
    i += k;
  }
}

void hlavicka(WiFiClient& c, const char* typ, const char* kod = "200 OK") {
  c.print("HTTP/1.1 "); c.print(kod);
  c.print("\r\nContent-Type: "); c.print(typ);
  c.print("\r\nAccess-Control-Allow-Origin: *\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n");
}

String urlDecode(const String& s) {
  String out = "";
  for (unsigned int i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '+') out += ' ';
    else if (c == '%' && i + 2 < s.length()) {
      char hex[3] = { s[i + 1], s[i + 2], 0 };
      out += (char)strtol(hex, NULL, 16);
      i += 2;
    } else out += c;
  }
  return out;
}

String vycistiJmeno(const String& s) {
  // pryč se znaky, které by rozbily JSON/HTML; diakritika (UTF-8) zůstává
  String out = "";
  for (unsigned int i = 0; i < s.length(); i++) {
    unsigned char c = s[i];
    if (c < 32 || c == '"' || c == '\\' || c == '<' || c == '>' || c == '&') continue;
    out += (char)c;
  }
  out.trim();
  if (out.length() > 48) out = out.substring(0, 48);
  if (out.length() == 0) out = "Hráč";
  return out;
}

void posliData(WiFiClient& c) {
  const Level& L = LEVELY[stav == CEKANI ? 0 : level];
  unsigned long ted = millis();
  unsigned long cas = 0;
  if (stav == HRA) cas = ted - startHry;
  else if (stav == KONEC) cas = konecnyCas;

  int h = (stav == HRA) ? (int)(vCiliMs * 1000UL / DOBA_V_CILI) : 0;
  if (h > 1000) h = 1000;
  int prechod = (stav == HRA && ted < prechodDo) ? 1 : 0;

  char buf[320];
  snprintf(buf, sizeof(buf),
    "{\"s\":%d,\"x\":%.2f,\"b\":%d,\"c\":%d,\"w\":%d,\"l\":%d,\"ln\":%d,"
    "\"k\":%d,\"kn\":%d,\"h\":%d,\"cas\":%lu,\"bg\":\"#%02X%02X%02X\","
    "\"p\":%d,\"n\":%d,\"mx\":%d,\"lc\":[",
    (int)stav, x, kulickaLed, cilStart, SIRKA_CILE, level + 1, POCET_LEVELU,
    cilHotovo + 1, CILU_NA_LEVEL, h, cas, L.r, L.g, L.b,
    prechod, (int)L.citlivost, (int)(maxNaklon + 0.5));

  // celou odpověď poskládat a poslat najednou (rychlejší než hodně malých print)
  String out = buf;
  for (int i = 0; i < pocetHotovychLevelu; i++) {
    if (i) out += ",";
    out += String(casLevelu[i]);
  }
  out += "],\"j\":\"";
  out += jmenoHrace;
  out += "\"}";

  hlavicka(c, "application/json; charset=UTF-8");
  c.print(out);
}

void posliLevely(WiFiClient& c) {
  String out = "[";
  for (int i = 0; i < POCET_LEVELU; i++) {
    char b[48];
    snprintf(b, sizeof(b), "%s{\"c\":\"#%02X%02X%02X\",\"n\":%d}",
             i ? "," : "", LEVELY[i].r, LEVELY[i].g, LEVELY[i].b, (int)LEVELY[i].citlivost);
    out += b;
  }
  out += "]";
  hlavicka(c, "application/json; charset=UTF-8");
  c.print(out);
}

void posliZebricek(WiFiClient& c) {
  String out = "[";
  for (int i = 0; i < pocetZaznamu; i++) {
    if (i) out += ",";
    out += "{\"j\":\""; out += zebricek[i].jmeno;
    out += "\",\"t\":"; out += String(zebricek[i].cas);
    out += ",\"m\":";   out += String(zebricek[i].naklon);
    out += "}";
  }
  out += "]";
  hlavicka(c, "application/json; charset=UTF-8");
  c.print(out);
}

void obsluzWeb() {
  WiFiClient client = server.available();
  if (!client) return;

  String radek = "", pozadavek = "";
  bool prvni = true;
  unsigned long t0 = millis();

  // přečti hlavičky až po prázdný řádek, zapamatuj si první řádek
  // (max. 300 ms – prohlížeč někdy otevře spojení „do zásoby“ a nic nepošle,
  //  hra by mezitím stála)
  while (client.connected() && millis() - t0 < 300) {
    if (!client.available()) continue;
    char c = client.read();
    if (c == '\n') {
      if (radek.length() == 0) break;
      if (prvni) { pozadavek = radek; prvni = false; }
      radek = "";
    } else if (c != '\r') {
      radek += c;
    }
  }

  // prázdné spojení (nic nepřišlo) → zavřít, neposílat celou stránku zbytečně
  if (pozadavek.length() == 0) {
    client.stop();
    return;
  }

  // "GET /cesta HTTP/1.1" → "/cesta"
  int a = pozadavek.indexOf(' ');
  int b = pozadavek.indexOf(' ', a + 1);
  String cesta = (a >= 0 && b > a) ? pozadavek.substring(a + 1, b) : "/";

  if (cesta == "/data") {
    posliData(client);
  } else if (cesta == "/zebricek") {
    posliZebricek(client);
  } else if (cesta == "/levely") {
    posliLevely(client);
  } else if (cesta.startsWith("/start")) {
    String jmeno = "";
    int p = cesta.indexOf("jmeno=");
    if (p >= 0) jmeno = cesta.substring(p + 6);
    int amp = jmeno.indexOf('&');
    if (amp >= 0) jmeno = jmeno.substring(0, amp);
    spustHru(vycistiJmeno(urlDecode(jmeno)));
    hlavicka(client, "text/plain");
    client.print("OK");
  } else if (cesta == "/stop") {
    stav = CEKANI;
    prechodDo = 0;
    hlavicka(client, "text/plain");
    client.print("OK");
  } else if (cesta == "/" || cesta.startsWith("/?")) {
    hlavicka(client, "text/html; charset=UTF-8");
    posliText(client, STRANKA);
  } else {
    hlavicka(client, "text/plain", "404 Not Found");
    client.print("Nenalezeno");
  }

  delay(1);
  client.stop();
}

// ---------------- Setup / loop ----------------
// Fatální chyba: program dál nemůže běžet, takže zůstane tady.
// Na rozdíl od prázdného while(1) ale bliká, aby bylo vidět, co se stalo:
//   1. dioda červeně = chyba akcelerometru, 1. dioda oranžově = chyba Wi-Fi.
void chyba(const char* text, uint8_t r, uint8_t g, uint8_t b) {
  while (true) {
    Serial.println(text);
    np.neoPixelSetValue(0, r, g, b, true);
    delay(300);
    np.neoPixelSetValue(0, 0, 0, 0, true);
    delay(300);
  }
}

void setup() {
  Serial.begin(115200);
  delay(1500);

  for (int i = 0; i < POCET_LED; i++) np.neoPixelSetValue(i, 0, 0, 0, false);
  np.neoPixelShow();

  if (!IMU.begin()) {
    chyba("Chyba IMU!", 255, 0, 0);
  }

  Serial.print("Vytvarim AP: ");
  Serial.println(ssid);
  if (WiFi.beginAP(ssid, pass) != WL_AP_LISTENING) {
    chyba("Chyba AP!", 255, 80, 0);
  }

  delay(2000);
  server.begin();
  Serial.print("Web server bezi na http://");
  Serial.println(WiFi.localIP());

  posledniFyzika = millis();
}

void loop() {
  aktualizujHru();
  vykresliPasek();
  obsluzWeb();
}