/*
  Rehabko – simulace deště na LED pásku + webové ovládání
  Deska: Arduino Nano RP2040 Connect (LSM6DSOX, WiFiNINA), 64× NeoPixel na pinu 4

  Co to umí:
  - kapky padají po pásku (jasná hlavička + slábnoucí ocas)
  - na dně se tvoří kaluž, která se plní a pomalu vysychá, dopad kapky = malý "šplouch"
  - režim BOUŘKA: tmavší pozadí, víc kapek a náhodné blesky
  - směr pádu: k diodě 0 / k diodě 63 / podle NÁKLONU tyče (akcelerometr)
  - 3 barevná témata (modrá, zelená "matrix", fialová)
  - web na http://192.168.4.1 (Wi-Fi "RP2040", heslo "ArduinoWeb"):
    živý náhled pásku + posuvníky intenzity, rychlosti a jasu
*/

#include <NeoPixelConnect.h>
#include <Arduino_LSM6DSOX.h>
#include <WiFiNINA.h>
#include <SPI.h>

// ---------------- Nastavení ----------------
#define POCET_LED 64
#define LED_PIN 4

const int MAX_KAPEK = 24;          // kolik kapek může být naráz na pásku
const float MAX_LALOK = 6.0;       // max. výška kaluže [diody]
const float PRIRUSTEK_LALOK = 0.12;// o kolik kaluž naroste po dopadu kapky
const float VYSYCHANI = 0.25;      // kolik kaluže vyschne za sekundu [diody/s]
const float MAX_JAS = 0.5;         // strop jasu (ochrana USB napájení; 1.0 = plný výkon)
const float PRAH_NAKLONU = 0.25;   // [g] od kdy se změní směr deště při náklonu

char ssid[] = "RP2040";
char pass[] = "ArduinoWeb";

// Barevná témata: barva kapky (hlavička) + barva vody
struct Tema {
  uint8_t hr, hg, hb;   // kapka
  uint8_t wr, wg, wb;   // voda / pozadí
};
const Tema TEMATA[] = {
  { 140, 170, 255,   0,  60, 200 },   // 0 modrý déšť
  { 120, 255, 140,   0, 140,  40 },   // 1 zelený "matrix"
  { 230, 150, 255, 110,   0, 200 },   // 2 fialový
};
const float OCAS[4] = { 1.0, 0.45, 0.2, 0.08 };   // jas hlavičky a ocasu kapky

// ---------------- Stav ----------------
struct Kapka {
  bool aktivni;
  float pos;       // poloha (desetinná)
  int smer;        // +1 = k diodě 63, -1 = k diodě 0
  float faktor;    // náhodný násobek rychlosti
  float jas;       // náhodný jas 0.6–1.0
};
Kapka kapky[MAX_KAPEK];

// nastavení z webu
int intenzita = 50;      // 0–100
int rychlostNast = 50;   // 0–100
int jasNast = 70;        // 5–100
int tema = 0;            // 0–2
int rezimSmeru = 0;      // 0 = k diodě 0, 1 = k diodě 63, 2 = podle náklonu
int bourka = 0;          // 0/1

int smer = -1;           // aktuální směr pádu
float lalok[2] = { 0, 0 };            // kaluž u diody 0 a u diody 63
unsigned long splashCas[2] = { 0, 0 };

// blesk
unsigned long dalsiBlesk = 0;
unsigned long zacatekBlesku = 0;
bool bleskAkt = false;

uint8_t pix[POCET_LED][3];   // obraz pásku (před aplikací jasu) – posílá se i na web

float x = 0, y = 0, z = 0;
unsigned long posledniFyzika = 0;
unsigned long posledniLed = 0;

NeoPixelConnect np(LED_PIN, POCET_LED, pio0, 0);
WiFiServer server(80);

// ---------------- Pomocné ----------------
void pridej(int i, float r, float g, float b) {
  if (i < 0 || i >= POCET_LED) return;
  int v;
  v = pix[i][0] + (int)r; pix[i][0] = v > 255 ? 255 : v;
  v = pix[i][1] + (int)g; pix[i][1] = v > 255 ? 255 : v;
  v = pix[i][2] + (int)b; pix[i][2] = v > 255 ? 255 : v;
}

void novaKapka() {
  for (int i = 0; i < MAX_KAPEK; i++) {
    if (!kapky[i].aktivni) {
      kapky[i].aktivni = true;
      kapky[i].smer = smer;
      kapky[i].pos = (smer < 0) ? (POCET_LED - 1) : 0;
      kapky[i].faktor = random(75, 126) / 100.0;
      kapky[i].jas = random(60, 101) / 100.0;
      return;
    }
  }
}

void dopadKapky(int konec) {
  lalok[konec] += PRIRUSTEK_LALOK;
  if (lalok[konec] > MAX_LALOK) lalok[konec] = MAX_LALOK;
  splashCas[konec] = millis();
}

// ---------------- Simulace ----------------
void aktualizujDest() {
  unsigned long ted = millis();
  float dt = (ted - posledniFyzika) / 1000.0;
  posledniFyzika = ted;
  if (dt > 0.1) dt = 0.1;   // ochrana po zdržení (posílání webu)

  if (IMU.accelerationAvailable()) {
    IMU.readAcceleration(x, y, z);
  }

  // směr deště
  if (rezimSmeru == 0) smer = -1;
  else if (rezimSmeru == 1) smer = 1;
  else {
    if (x > PRAH_NAKLONU) smer = 1;
    else if (x < -PRAH_NAKLONU) smer = -1;
  }

  // blesky v bouřce
  if (bourka) {
    if (!bleskAkt && ted >= dalsiBlesk) {
      bleskAkt = true;
      zacatekBlesku = ted;
      dalsiBlesk = ted + random(3000, 9000);
    }
    if (bleskAkt) {
      unsigned long faze = (ted - zacatekBlesku) / 60;
      if (faze >= 5) bleskAkt = false;
    }
  } else {
    bleskAkt = false;
  }

  // vznik nových kapek
  float rate = intenzita * 0.15;      // kapek za sekundu (0–15)
  if (bourka) rate *= 1.5;
  float sance = rate * dt;
  while (sance > 0) {
    float p = sance > 1.0 ? 1.0 : sance;
    if (random(0, 1000) / 1000.0 < p) novaKapka();
    sance -= 1.0;
  }

  // pohyb kapek
  float zakladniRychlost = 8.0 + rychlostNast * 0.32;   // 8–40 diod/s
  for (int i = 0; i < MAX_KAPEK; i++) {
    if (!kapky[i].aktivni) continue;
    Kapka& k = kapky[i];
    k.pos += k.smer * zakladniRychlost * k.faktor * dt;

    if (k.smer < 0 && k.pos <= lalok[0]) {
      dopadKapky(0);
      k.aktivni = false;
    } else if (k.smer > 0 && k.pos >= (POCET_LED - 1) - lalok[1]) {
      dopadKapky(1);
      k.aktivni = false;
    }
  }

  // kaluže pomalu vysychají
  for (int k = 0; k < 2; k++) {
    lalok[k] -= VYSYCHANI * dt;
    if (lalok[k] < 0) lalok[k] = 0;
  }
}

// ---------------- LED pásek ----------------
void vykresliPasek() {
  unsigned long ted = millis();
  if (ted - posledniLed < 15) return;   // cca 60 snímků/s
  posledniLed = ted;

  const Tema& T = TEMATA[tema];

  // pozadí
  float bg = bourka ? 0.02 : 0.05;
  for (int i = 0; i < POCET_LED; i++) {
    pix[i][0] = (uint8_t)(T.wr * bg);
    pix[i][1] = (uint8_t)(T.wg * bg);
    pix[i][2] = (uint8_t)(T.wb * bg);
  }

  // kaluže (se třpytem)
  for (int k = 0; k < 2; k++) {
    int n = (int)lalok[k];
    for (int j = 0; j < n; j++) {
      int idx = (k == 0) ? j : (POCET_LED - 1 - j);
      float f = 0.35 + 0.15 * sin(ted / 300.0 + j * 1.3 + k * 2.0);
      if (j == n - 1) f *= 1.4;   // hladina je světlejší
      pridej(idx, T.wr * f, T.wg * f, T.wb * f);
    }
    // šplouch po dopadu
    unsigned long stari = ted - splashCas[k];
    if (splashCas[k] != 0 && stari < 150) {
      float f = 1.0 - stari / 150.0;
      int povrch = (k == 0) ? (int)lalok[0] : (POCET_LED - 1 - (int)lalok[1]);
      int nahoru = (k == 0) ? 1 : -1;
      pridej(povrch, T.hr * f * 0.8, T.hg * f * 0.8, T.hb * f * 0.8);
      pridej(povrch + nahoru, T.hr * f * 0.3, T.hg * f * 0.3, T.hb * f * 0.3);
    }
  }

  // kapky s ocasem
  for (int i = 0; i < MAX_KAPEK; i++) {
    if (!kapky[i].aktivni) continue;
    const Kapka& kp = kapky[i];
    int hlava = (int)(kp.pos + 0.5);
    for (int t = 0; t < 4; t++) {
      float f = OCAS[t] * kp.jas;
      pridej(hlava - kp.smer * t, T.hr * f, T.hg * f, T.hb * f);
    }
  }

  // blesk (celý pásek zabliká)
  if (bleskAkt) {
    unsigned long faze = (ted - zacatekBlesku) / 60;
    if (faze == 0 || faze == 2 || faze == 3) {
      for (int i = 0; i < POCET_LED; i++) pridej(i, 90, 90, 110);
    }
  }

  // výstup na pásek (s jasem a stropem)
  float s = (jasNast / 100.0) * MAX_JAS;
  for (int i = 0; i < POCET_LED; i++) {
    np.neoPixelSetValue(i, (uint8_t)(pix[i][0] * s), (uint8_t)(pix[i][1] * s), (uint8_t)(pix[i][2] * s), false);
  }
  np.neoPixelShow();
}

// ---------------- Webová stránka ----------------
const char STRANKA[] = R"rawliteral(<!DOCTYPE html>
<html lang="cs">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Rehabko Déšť</title>
<style>
  * { box-sizing: border-box; }
  body {
    margin: 0; padding: 20px 16px 40px;
    font-family: "Segoe UI", sans-serif;
    background: #0b0e14; color: #eee; text-align: center;
  }
  h1 { margin: 6px 0 2px; }
  .sub { color: #8b949e; margin: 0 0 18px; }
  .wrap { max-width: 820px; margin: 0 auto; }
  .panel {
    background: #161b22; border: 1px solid #30363d; border-radius: 12px;
    padding: 16px; margin: 14px 0;
  }
  #scena { display: flex; justify-content: center; }
  #pasek {
    display: flex; gap: 2px; padding: 8px; border-radius: 12px;
    background: #05070b; border: 2px solid #30363d;
    filter: brightness(1.7);
  }
  #pasek.svisle { flex-direction: column-reverse; width: 70px; height: min(68vh, 560px); }
  #pasek.vodorovne { flex-direction: row; width: 100%; height: 56px; }
  .led { flex: 1; border-radius: 3px; background: #000; }

  .ovladani { display: grid; grid-template-columns: 1fr; gap: 14px; text-align: left; }
  label { display: block; color: #8b949e; font-size: .9em; margin-bottom: 4px; }
  label b { color: #58a6ff; float: right; }
  input[type=range] { width: 100%; }
  select {
    font: inherit; padding: 8px 12px; border-radius: 8px; width: 100%;
    background: #0d1117; color: #eee; border: 1px solid #30363d;
  }
  .radek { display: flex; gap: 12px; flex-wrap: wrap; }
  .radek > div { flex: 1; min-width: 160px; }
  .prep { display: flex; align-items: center; gap: 8px; }
  .prep input { width: 20px; height: 20px; }
  button {
    font: inherit; font-weight: 600; padding: 8px 16px; border-radius: 8px;
    border: none; cursor: pointer; background: #30363d; color: #eee;
  }

  .stats { display: flex; flex-wrap: wrap; justify-content: center; gap: 12px; }
  .card {
    background: #161b22; border: 1px solid #30363d; border-radius: 10px;
    padding: 10px 20px; min-width: 130px;
  }
  .card p { margin: 0 0 4px; color: #8b949e; font-size: .85em; }
  .card b { font-size: 1.3em; color: #58a6ff; }
  #status { font-size: .85em; color: #8b949e; }
  #status.err { color: #f85149; }
</style>
</head>
<body>
<div class="wrap">
  <h1>🌧️ Simulace deště</h1>
  <p class="sub">Živý náhled LED pásku</p>
  <div id="status">Připojuji…</div>

  <div class="panel">
    <div id="scena"><div id="pasek" class="svisle"></div></div>
    <button id="btnOtoc" style="margin-top:12px">Otočit zobrazení</button>
  </div>

  <div class="stats">
    <div class="card"><p>Kapek na pásku</p><b id="sK">0</b></div>
    <div class="card"><p>Kaluž u diody 0</p><b id="sL0">0</b></div>
    <div class="card"><p>Kaluž u diody 63</p><b id="sL1">0</b></div>
    <div class="card"><p>Směr pádu</p><b id="sSmer">–</b></div>
  </div>

  <div class="panel">
    <div class="ovladani">
      <div>
        <label>Intenzita deště <b id="oI">50</b></label>
        <input type="range" id="i" min="0" max="100" value="50">
      </div>
      <div>
        <label>Rychlost kapek <b id="oV">50</b></label>
        <input type="range" id="v" min="0" max="100" value="50">
      </div>
      <div>
        <label>Jas pásku <b id="oJ">70</b></label>
        <input type="range" id="j" min="5" max="100" value="70">
      </div>
      <div class="radek">
        <div>
          <label>Barevné téma</label>
          <select id="t">
            <option value="0">Modrý déšť</option>
            <option value="1">Zelený "matrix"</option>
            <option value="2">Fialový</option>
          </select>
        </div>
        <div>
          <label>Směr pádu</label>
          <select id="d">
            <option value="0">K diodě 0</option>
            <option value="1">K diodě 63</option>
            <option value="2">Podle náklonu tyče</option>
          </select>
        </div>
      </div>
      <div class="prep">
        <input type="checkbox" id="b">
        <label for="b" style="margin:0">⚡ Bouřka (víc kapek + blesky)</label>
      </div>
    </div>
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

let inicializovano = false;

function vykresli(d) {
  for (let i = 0; i < N; i++) {
    const r = parseInt(d.p.substr(i * 6, 2), 16);
    const g = parseInt(d.p.substr(i * 6 + 2, 2), 16);
    const b = parseInt(d.p.substr(i * 6 + 4, 2), 16);
    ledky[i].style.background = 'rgb(' + r + ',' + g + ',' + b + ')';
  }
  $('sK').textContent = d.k;
  $('sL0').textContent = d.l0.toFixed(1);
  $('sL1').textContent = d.l1.toFixed(1);
  $('sSmer').textContent = d.sm < 0 ? '→ dioda 0' : '→ dioda 63';

  if (!inicializovano) {
    $('i').value = d.i; $('v').value = d.v; $('j').value = d.j;
    $('t').value = d.t; $('d').value = d.d; $('b').checked = d.b === 1;
    popisky();
    inicializovano = true;
  }
}

function popisky() {
  $('oI').textContent = $('i').value;
  $('oV').textContent = $('v').value;
  $('oJ').textContent = $('j').value;
}

function posli() {
  fetch('/set?i=' + $('i').value + '&v=' + $('v').value + '&j=' + $('j').value +
        '&t=' + $('t').value + '&d=' + $('d').value + '&b=' + ($('b').checked ? 1 : 0)).catch(() => {});
}

['i', 'v', 'j'].forEach(id => $(id).addEventListener('input', popisky));
['i', 'v', 'j', 't', 'd', 'b'].forEach(id => $(id).addEventListener('change', posli));

$('btnOtoc').onclick = () => {
  pasek.classList.toggle('svisle');
  pasek.classList.toggle('vodorovne');
};

function smycka() {
  fetch('/data')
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
    .finally(() => setTimeout(smycka, 80));
}
smycka();
</script>
</body>
</html>
)rawliteral";

// ---------------- Web server ----------------
void posliText(WiFiClient& c, const char* s) {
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

int param(const String& cesta, const char* klic, int vychozi) {
  String h1 = String("?") + klic + "=";
  String h2 = String("&") + klic + "=";
  int p = cesta.indexOf(h1);
  if (p < 0) p = cesta.indexOf(h2);
  if (p < 0) return vychozi;
  p += h1.length();
  int e = cesta.indexOf('&', p);
  String v = (e < 0) ? cesta.substring(p) : cesta.substring(p, e);
  return v.toInt();
}

void posliData(WiFiClient& c) {
  static const char HEX_ZNAKY[] = "0123456789ABCDEF";
  char hex[POCET_LED * 6 + 1];
  for (int i = 0; i < POCET_LED; i++) {
    for (int k = 0; k < 3; k++) {
      hex[i * 6 + k * 2]     = HEX_ZNAKY[pix[i][k] >> 4];
      hex[i * 6 + k * 2 + 1] = HEX_ZNAKY[pix[i][k] & 0x0F];
    }
  }
  hex[POCET_LED * 6] = 0;

  int aktivnich = 0;
  for (int i = 0; i < MAX_KAPEK; i++) if (kapky[i].aktivni) aktivnich++;

  char buf[200];
  snprintf(buf, sizeof(buf),
    "\",\"k\":%d,\"l0\":%.1f,\"l1\":%.1f,\"sm\":%d,\"i\":%d,\"v\":%d,\"j\":%d,\"t\":%d,\"d\":%d,\"b\":%d}",
    aktivnich, lalok[0], lalok[1], smer, intenzita, rychlostNast, jasNast, tema, rezimSmeru, bourka);

  hlavicka(c, "application/json; charset=UTF-8");
  c.print("{\"p\":\"");
  c.print(hex);
  c.print(buf);
}

void obsluzWeb() {
  WiFiClient client = server.available();
  if (!client) return;

  String radek = "", pozadavek = "";
  bool prvni = true;
  unsigned long t0 = millis();

  while (client.connected() && millis() - t0 < 1000) {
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

  int a = pozadavek.indexOf(' ');
  int b = pozadavek.indexOf(' ', a + 1);
  String cesta = (a >= 0 && b > a) ? pozadavek.substring(a + 1, b) : "/";

  if (cesta == "/data") {
    posliData(client);
  } else if (cesta.startsWith("/set")) {
    int v;
    v = param(cesta, "i", -1); if (v >= 0) intenzita   = constrain(v, 0, 100);
    v = param(cesta, "v", -1); if (v >= 0) rychlostNast = constrain(v, 0, 100);
    v = param(cesta, "j", -1); if (v >= 0) jasNast      = constrain(v, 5, 100);
    v = param(cesta, "t", -1); if (v >= 0) tema         = constrain(v, 0, 2);
    v = param(cesta, "d", -1); if (v >= 0) rezimSmeru   = constrain(v, 0, 2);
    v = param(cesta, "b", -1); if (v >= 0) bourka       = (v > 0) ? 1 : 0;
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
void setup() {
  Serial.begin(115200);
  delay(1500);

  if (!IMU.begin()) {
    Serial.println("Chyba IMU!");
    while (1);
  }

  Serial.print("Vytvarim AP: ");
  Serial.println(ssid);
  if (WiFi.beginAP(ssid, pass) != WL_AP_LISTENING) {
    Serial.println("Chyba AP!");
    while (1);
  }

  delay(2000);
  server.begin();
  Serial.print("Web server bezi na http://");
  Serial.println(WiFi.localIP());

  randomSeed(micros());
  for (int i = 0; i < MAX_KAPEK; i++) kapky[i].aktivni = false;
  dalsiBlesk = millis() + 4000;
  posledniFyzika = millis();
}

void loop() {
  aktualizujDest();
  vykresliPasek();
  obsluzWeb();
}