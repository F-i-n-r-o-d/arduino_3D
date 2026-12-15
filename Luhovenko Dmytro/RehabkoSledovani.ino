/*
  Rehabilitační pomůcka – hra "Sledování cíle" (Arduino Nano RP2040 Connect)
  -------------------------------------------------------------------------
  Žlutý cíl se plynule pohybuje po LED pásku (64 diod). Pacient naklání desku
  a snaží se držet červenou kuličku stále uvnitř cíle. Když je uvnitř,
  cíl zezelená.

  Proč je to dobré pro rehabilitaci:
   - trénuje plynulý a kontrolovaný pohyb, ne jen rychlé "trefení" místa
   - měří se, kolik % času byl pacient v cíli, průměrná odchylka (ve stupních),
     nejdelší nepřerušená série a rozsah pohybu vlevo/vpravo

  Pravidla:
   - ČEKÁNÍ: podrž kuličku ve středu pásku 1,5 s (nebo klikni Start na webu)
   - HRA: cíl se pohybuje, každých 15 s je rychlejší a o 1 diodu užší
   - za každou chvíli v cíli body, za dlouhou sérii násobič až x4
   - KONEC: počet zelených diod = procento času v cíli
*/

#include <NeoPixelConnect.h>
#include <Arduino_LSM6DSOX.h>
#include <WiFiNINA.h>

#define NUM_LED 64
NeoPixelConnect np(4, NUM_LED, pio0, 0);   // pásek na pinu D4

char ssid[] = "RP2040";
char pass[] = "ArduinoWeb";
WiFiServer server(80);
bool wifiOK = false;

// ---------------- Nastavení (lze měnit z webu) ----------------
int rozsahStupne = 30;              // náklon ±30° = celý pásek
int rychlost = 2;                   // 1 = pomalá, 2 = střední, 3 = rychlá
int sirkaNastaveni = 10;            // počáteční šířka cíle (diody)
unsigned long delkaHryMs = 60000;   // délka cvičení
const unsigned long START_DRZET_MS = 1500;

// ---------------- Senzor ----------------
float x, y, z;
float naklon = 0;      // filtrovaný náklon ve stupních
float offset = 0;      // kalibrace středu
float uhelAkt = 0;     // náklon po kalibraci
float poziceF = 31.5;  // přesná poloha kuličky (v diodách)
int pozice = 32;

// ---------------- Pohyb cíle ----------------
float cilStred = 31.5;              // střed cíle (v diodách)
float cilOd = 31.5, cilKam = 31.5;  // úsek, po kterém se cíl právě pohybuje
unsigned long usekStart = 0, usekDelka = 1;
int cilSirka = 10;

// ---------------- Hra ----------------
enum Stav { CEKANI = 0, HRA = 1, KONEC = 2 };
Stav stav = CEKANI;

bool vZone = false;
unsigned long vZoneOd = 0;          // pro start v režimu čekání
unsigned long startHry = 0, konecOd = 0, posledni = 0;
unsigned long casCelkem = 0, casVZone = 0;
unsigned long serie = 0, nejSerie = 0;
float skoreF = 0;
int uroven = 1;
float soucetOdchylek = 0;
unsigned long pocetVzorku = 0;
float maxVlevo = 0, maxVpravo = 0;

struct Vysledek {
  int procent, skore;
  unsigned long nejSerie;
  float odchylka, vlevo, vpravo;
};
#define MAX_HISTORIE 10
Vysledek historie[MAX_HISTORIE];
int pocetHistorie = 0;

// ================================================================
//                       SENZOR
// ================================================================
float stupnuNaDiodu() { return 2.0 * rozsahStupne / (NUM_LED - 1); }

void ctiSenzor() {
  if (IMU.accelerationAvailable()) {
    IMU.readAcceleration(x, y, z);
    float v = constrain(x, -1.0f, 1.0f);
    float uhel = -asin(v) * 180.0 / PI;         // zrychlení (g) -> stupně; minus = obrácený směr, aby kulička jela na stranu náklonu
    naklon = naklon * 0.75 + uhel * 0.25;       // dolní propust = méně cukání
  }
  uhelAkt = naklon - offset;
  poziceF = (uhelAkt + rozsahStupne) / (2.0 * rozsahStupne) * (NUM_LED - 1);
  if (poziceF < 0) poziceF = 0;
  if (poziceF > NUM_LED - 1) poziceF = NUM_LED - 1;
  pozice = (int)round(poziceF);
}

// ================================================================
//                       POHYB CÍLE
// ================================================================
int cilZacatek() { return (int)round(cilStred - cilSirka / 2.0); }

bool kulickaVCili() {
  int a = cilZacatek();
  return pozice >= a && pozice < a + cilSirka;
}

// rychlost cíle v diodách za sekundu: podle nastavení a úrovně
float rychlostCile() {
  float zaklad = (rychlost == 1) ? 4.0 : (rychlost == 2) ? 7.0 : 10.0;
  return zaklad * (1.0 + 0.15 * (uroven - 1));
}

void novyUsek(unsigned long ted) {
  float lo = cilSirka / 2.0, hi = NUM_LED - 1 - cilSirka / 2.0;
  float kam = cilStred;
  for (int pokus = 0; pokus < 20; pokus++) {         // nový bod aspoň 10 diod daleko
    kam = random((long)(lo * 10), (long)(hi * 10) + 1) / 10.0;
    if (fabs(kam - cilStred) >= 10) break;
  }
  cilOd = cilStred;
  cilKam = kam;
  usekStart = ted;
  usekDelka = (unsigned long)(fabs(cilKam - cilOd) / rychlostCile() * 1000.0) + 1;
}

void pohniCilem(unsigned long ted) {
  float t = (float)(ted - usekStart) / usekDelka;
  if (t >= 1) { cilStred = cilKam; novyUsek(ted); return; }
  float e = (1 - cos(t * PI)) / 2;                   // plynulý rozjezd i dojezd
  cilStred = cilOd + (cilKam - cilOd) * e;
}

// ================================================================
//                       HERNÍ LOGIKA
// ================================================================
void zacniHru(unsigned long ted) {
  stav = HRA;
  casCelkem = casVZone = 0;
  serie = nejSerie = 0;
  skoreF = 0; uroven = 1;
  soucetOdchylek = 0; pocetVzorku = 0;
  maxVlevo = maxVpravo = 0;
  cilSirka = sirkaNastaveni;
  cilStred = poziceF;                                // cíl začíná u kuličky
  startHry = posledni = ted;
  novyUsek(ted);
  Serial.println("Start hry");
}

int procentVZone() { return casCelkem ? (int)(100UL * casVZone / casCelkem) : 0; }
float prumOdchylka() { return pocetVzorku ? soucetOdchylek / pocetVzorku : 0; }

void ukonciHru() {
  Vysledek v;
  v.procent = procentVZone(); v.skore = (int)skoreF; v.nejSerie = nejSerie;
  v.odchylka = prumOdchylka(); v.vlevo = maxVlevo; v.vpravo = maxVpravo;
  if (pocetHistorie == MAX_HISTORIE) {
    for (int i = 1; i < MAX_HISTORIE; i++) historie[i - 1] = historie[i];
    pocetHistorie--;
  }
  historie[pocetHistorie++] = v;
  stav = KONEC;
  konecOd = millis();
  vZone = false;
  Serial.print("Konec hry, v cili: "); Serial.print(v.procent); Serial.println(" %");
}

void aktualizujHru(unsigned long ted) {
  if (stav == CEKANI) {
    cilSirka = 8;
    cilStred = (NUM_LED - 1) / 2.0;
    if (kulickaVCili()) {
      if (!vZone) { vZone = true; vZoneOd = ted; }
      if (ted - vZoneOd >= START_DRZET_MS) zacniHru(ted);
    } else vZone = false;
    return;
  }

  if (stav == KONEC) {
    if (ted - konecOd > 8000) { stav = CEKANI; vZone = false; }
    return;
  }

  // ---- HRA ----
  unsigned long dt = ted - posledni;
  posledni = ted;
  unsigned long ubehlo = ted - startHry;
  if (ubehlo >= delkaHryMs) { ukonciHru(); return; }

  // úroveň: každých 15 s rychleji a užší cíl
  int novaUroven = 1 + ubehlo / 15000;
  if (novaUroven != uroven) {
    uroven = novaUroven;
    cilSirka = max(4, sirkaNastaveni - (uroven - 1));
  }

  pohniCilem(ted);

  vZone = kulickaVCili();
  casCelkem += dt;
  if (vZone) {
    casVZone += dt;
    serie += dt;
    if (serie > nejSerie) nejSerie = serie;
    float nasobic = 1.0 + min(3.0f, serie / 2000.0f);   // každé 2 s série +1, max x4
    skoreF += dt / 100.0 * nasobic * uroven;
  } else {
    serie = 0;
  }

  // odchylka kuličky od středu cíle ve stupních
  soucetOdchylek += fabs(poziceF - cilStred) * stupnuNaDiodu();
  pocetVzorku++;

  if (-uhelAkt > maxVlevo) maxVlevo = -uhelAkt;
  if (uhelAkt > maxVpravo) maxVpravo = uhelAkt;
}

// ================================================================
//                       LED PÁSEK
// ================================================================
void vykresli(unsigned long ted) {
  if (stav == KONEC) {
    // výsledek: tolik zelených diod, kolik % času byl v cíli
    int zelenych = (procentVZone() * NUM_LED + 50) / 100;
    for (int i = 0; i < NUM_LED; i++) {
      if (i < zelenych) np.neoPixelSetValue(i, 0, 40, 0, false);
      else              np.neoPixelSetValue(i, 15, 0, 0, false);
    }
    np.neoPixelShow();
    return;
  }

  int a = cilZacatek();
  // při dlouhé sérii cíl jemně pulzuje = odměna
  uint8_t jas = 40;
  if (stav == HRA && vZone && serie > 4000) jas = 30 + (uint8_t)(20 * (1 + sin(ted / 120.0)) / 2);

  for (int i = 0; i < NUM_LED; i++) {
    uint8_t r, g, b;
    if (stav == CEKANI) { r = 8; g = 0; b = 8; }      // fialové pozadí = čekání
    else                { r = 0; g = 0; b = 10; }     // modré pozadí = hra

    if (i >= a && i < a + cilSirka) {
      if (vZone) { r = 0; g = jas; b = 0; }           // kulička v cíli -> zelený
      else       { r = 20; g = 20; b = 0; }           // jinak žlutý
    }
    if (i == pozice) { r = 120; g = 0; b = 0; }       // červená kulička
    np.neoPixelSetValue(i, r, g, b, false);
  }
  np.neoPixelShow();
}

// ================================================================
//                       WEB
// ================================================================
const char STRANKA[] PROGMEM = R"HTML(<!DOCTYPE html><html lang="cs"><head><meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Rehabko – Sledování</title>
<style>
*{box-sizing:border-box}body{margin:0;font-family:Segoe UI,Arial,sans-serif;background:#0d1117;color:#e6edf3}
.wrap{max-width:900px;margin:0 auto;padding:20px}h1{margin:0 0 4px;font-size:1.6em}
.sub{color:#8b949e;margin:0 0 16px}
.pill{display:inline-block;padding:3px 12px;border-radius:20px;font-weight:600;font-size:.85em;color:#fff}
.s0{background:#6e40c9}.s1{background:#1f6feb}.s2{background:#238636}
.panel{background:#161b22;border:1px solid #30363d;border-radius:12px;padding:16px;margin-bottom:14px}
#track{display:grid;grid-template-columns:repeat(64,1fr);gap:2px;height:34px}
.led{border-radius:3px;background:#0b1f4a;transition:background .06s}
#bar{height:6px;background:#30363d;border-radius:3px;margin-top:10px;overflow:hidden}
#barIn{height:100%;width:0;background:#1f6feb;transition:width .1s}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(130px,1fr));gap:10px}
.card{background:#0d1117;border:1px solid #30363d;border-radius:10px;padding:10px}
.card span{display:block;color:#8b949e;font-size:.8em}.card b{font-size:1.4em;color:#58a6ff}
#serieBox b{color:#3fb950}
button{background:#238636;color:#fff;border:0;border-radius:8px;padding:9px 16px;font-size:1em;cursor:pointer;margin:4px 4px 4px 0}
button.sec{background:#30363d}button.red{background:#da3633}
select{background:#0d1117;color:#e6edf3;border:1px solid #30363d;border-radius:6px;padding:5px}
label{margin-right:14px;color:#8b949e;white-space:nowrap}
canvas{width:100%;height:180px;display:block}
.leg{color:#8b949e;font-size:.85em;margin-top:6px}.leg i{display:inline-block;width:12px;height:12px;border-radius:2px;margin:0 4px 0 12px;vertical-align:-1px}
table{width:100%;border-collapse:collapse;font-size:.9em}
td,th{padding:6px;border-bottom:1px solid #30363d;text-align:center}th{color:#8b949e;font-weight:500}
</style></head><body><div class="wrap">
<h1>Rehabilitační pomůcka – Sledování cíle</h1>
<p class="sub">Cíl se pohybuje. Nakláněj desku a drž červenou kuličku stále v něm. <span id="stav" class="pill s0">Čekání</span></p>
<div class="panel"><div id="track"></div><div id="bar"><div id="barIn"></div></div>
<p id="hint" class="sub" style="margin:8px 0 0"></p></div>
<div class="panel grid">
<div class="card"><span>Skóre</span><b id="skore">0</b></div>
<div class="card"><span>Čas v cíli</span><b id="pct">0 %</b></div>
<div class="card" id="serieBox"><span>Série / nejlepší</span><b id="serie">0 / 0 s</b></div>
<div class="card"><span>Prům. odchylka</span><b id="odch">–</b></div>
<div class="card"><span>Úroveň</span><b id="lvl">1</b></div>
<div class="card"><span>Zbývá</span><b id="zbyva">–</b></div>
<div class="card"><span>Rozsah L / P</span><b id="rom">0° / 0°</b></div>
</div>
<div class="panel"><canvas id="graf" width="860" height="180"></canvas>
<div class="leg"><i style="background:rgba(227,179,65,.35)"></i>cíl<i style="background:#58a6ff"></i>náklon pacienta</div></div>
<div class="panel">
<button onclick="cmd('/start')">▶ Start</button><button class="red" onclick="cmd('/stop')">■ Stop</button>
<button class="sec" onclick="cmd('/kalibrace')">⟳ Kalibrovat střed</button>
<div style="margin-top:10px">
<label>Rozsah <select id="rozsah"><option>15</option><option>20</option><option>30</option><option>45</option></select> °</label>
<label>Rychlost <select id="rychlost"><option value="1">pomalá</option><option value="2">střední</option><option value="3">rychlá</option></select></label>
<label>Šířka cíle <select id="sirka"><option>6</option><option>8</option><option>10</option><option>14</option></select></label>
<label>Délka <select id="delka"><option value="30">30 s</option><option value="60">60 s</option><option value="90">90 s</option><option value="120">120 s</option></select></label>
<button class="sec" onclick="uloz()">Uložit</button></div></div>
<div class="panel"><h3 style="margin-top:0">Historie cvičení</h3><table><thead><tr><th>#</th><th>V cíli</th><th>Skóre</th><th>Nejdelší série</th><th>Odchylka</th><th>Vlevo</th><th>Vpravo</th></tr></thead><tbody id="hist"></tbody></table></div>
</div>
<script>
const N=64,$=id=>document.getElementById(id),leds=[];
for(let i=0;i<N;i++){const d=document.createElement('div');d.className='led';$('track').appendChild(d);leds.push(d);}
const STAV=['Čekání','Hra běží','Konec'];let hu=[],hc=[],nast=false;
function cmd(p){fetch(p);}
function uloz(){fetch('/nastaveni?rozsah='+$('rozsah').value+'&rychlost='+$('rychlost').value+'&sirka='+$('sirka').value+'&delka='+$('delka').value);}
const s1=v=>(v/1000).toFixed(1);
function barvy(d){const zel=Math.round(d.pct*N/100);
 for(let i=0;i<N;i++){let c=d.stav==0?'#2a1640':'#0b1f4a';
  if(d.stav==2)c=i<zel?'#3fb950':'#3a1010';
  else{if(i>=d.cs&&i<d.cs+d.cw)c=d.vz?'#3fb950':'#e3b341';if(i==d.poz)c='#f85149';}
  leds[i].style.background=c;leds[i].style.boxShadow=c=='#f85149'?'0 0 10px #f85149':'none';}}
function graf(d){
 if(d.stav==1){hu.push(d.uhel);hc.push(d.cil);if(hu.length>150){hu.shift();hc.shift();}}
 const g=$('graf'),c=g.getContext('2d'),W=g.width,H=g.height,R=d.rozsah,y=v=>H/2-Math.max(-R,Math.min(R,v))/R*(H/2-12);
 const pol=d.cw/2*(2*R/63),n=hu.length,px=i=>i*W/149;
 c.clearRect(0,0,W,H);c.strokeStyle='#30363d';c.lineWidth=1;c.setLineDash([4,4]);
 [-R,0,R].forEach(v=>{c.beginPath();c.moveTo(0,y(v));c.lineTo(W,y(v));c.stroke();});
 c.setLineDash([]);c.fillStyle='#8b949e';c.font='12px sans-serif';
 c.fillText('+'+R+'° vpravo',4,y(R)-3);c.fillText('-'+R+'° vlevo',4,y(-R)+13);
 if(n>1){c.fillStyle='rgba(227,179,65,.35)';c.beginPath();
  for(let i=0;i<n;i++)i?c.lineTo(px(i),y(hc[i]+pol)):c.moveTo(px(i),y(hc[i]+pol));
  for(let i=n-1;i>=0;i--)c.lineTo(px(i),y(hc[i]-pol));c.closePath();c.fill();
  c.strokeStyle='#58a6ff';c.lineWidth=2;c.beginPath();
  for(let i=0;i<n;i++)i?c.lineTo(px(i),y(hu[i])):c.moveTo(px(i),y(hu[i]));c.stroke();}}
function render(d){
 if(d.stav==1&&$('stav').textContent!=STAV[1]){hu=[];hc=[];}
 $('stav').textContent=STAV[d.stav];$('stav').className='pill s'+d.stav;
 $('skore').textContent=d.skore;$('pct').textContent=d.pct+' %';
 $('serie').textContent=s1(d.serie)+' / '+s1(d.best)+' s';
 $('odch').textContent=d.stav==0?'–':d.odch.toFixed(1)+'°';
 $('lvl').textContent=d.lvl;$('zbyva').textContent=d.stav==1?d.zbyva+' s':'–';
 $('rom').textContent=d.vlevo.toFixed(0)+'° / '+d.vpravo.toFixed(0)+'°';
 $('barIn').style.width=(d.stav==1?d.zbyva/d.delka*100:0)+'%';
 $('hint').textContent=d.stav==0?'Pro start podrž kuličku ve středu pásku, nebo klikni na Start.':d.stav==2?'Konec! Zelené diody = % času v cíli.':'Čím déle bez přerušení, tím vyšší násobič bodů (až ×4).';
 barvy(d);graf(d);
 if(!nast){$('rozsah').value=d.rozsah;$('rychlost').value=d.rychlost;$('sirka').value=d.sirka;$('delka').value=d.delka;nast=true;}
 $('hist').innerHTML=d.hist.map((h,i)=>'<tr><td>'+(i+1)+'</td><td>'+h.p+' %</td><td>'+h.s+'</td><td>'+s1(h.b)+' s</td><td>'+h.o.toFixed(1)+'°</td><td>'+h.vl.toFixed(0)+'°</td><td>'+h.vp.toFixed(0)+'°</td></tr>').join('');}
async function tick(){try{const r=await fetch('/data');render(await r.json());}catch(e){}setTimeout(tick,100);}
tick();
</script></body></html>)HTML";

void hlavicka(WiFiClient &c, const char* typ) {
  c.print("HTTP/1.1 200 OK\r\nContent-Type: ");
  c.print(typ);
  c.print("\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n");
}

// velký text posíláme po kouscích, Wi-Fi modul nemá rád dlouhé bloky
void posliPoKouscich(WiFiClient &c, const char* s) {
  size_t n = strlen(s);
  for (size_t i = 0; i < n; i += 512) {
    size_t k = (n - i < 512) ? (n - i) : 512;
    c.write((const uint8_t*)(s + i), k);
  }
}

void pridej(String &s, const char* klic, const String &hodnota) {
  if (s.length() > 1) s += ',';
  s += '"'; s += klic; s += "\":"; s += hodnota;
}

String dataJSON() {
  unsigned long ted = millis();
  String s = "{";
  pridej(s, "stav", String((int)stav));
  pridej(s, "uhel", String(uhelAkt, 1));
  pridej(s, "cil", String((cilStred - (NUM_LED - 1) / 2.0) * stupnuNaDiodu(), 1));
  pridej(s, "poz", String(pozice));
  pridej(s, "cs", String(cilZacatek()));
  pridej(s, "cw", String(cilSirka));
  pridej(s, "vz", String(vZone ? 1 : 0));
  pridej(s, "pct", String(procentVZone()));
  pridej(s, "skore", String((int)skoreF));
  pridej(s, "serie", String(serie));
  pridej(s, "best", String(nejSerie));
  pridej(s, "odch", String(prumOdchylka(), 1));
  pridej(s, "lvl", String(uroven));
  long zbyva = (stav == HRA) ? ((long)delkaHryMs - (long)(ted - startHry)) / 1000 : 0;
  pridej(s, "zbyva", String(zbyva < 0 ? 0 : zbyva));
  pridej(s, "vlevo", String(maxVlevo, 1));
  pridej(s, "vpravo", String(maxVpravo, 1));
  pridej(s, "rozsah", String(rozsahStupne));
  pridej(s, "rychlost", String(rychlost));
  pridej(s, "sirka", String(sirkaNastaveni));
  pridej(s, "delka", String(delkaHryMs / 1000));

  String h = "[";
  for (int i = pocetHistorie - 1; i >= 0; i--) {     // nejnovější první
    Vysledek &v = historie[i];
    if (h.length() > 1) h += ',';
    h += "{\"p\":" + String(v.procent) + ",\"s\":" + String(v.skore) +
         ",\"b\":" + String(v.nejSerie) + ",\"o\":" + String(v.odchylka, 1) +
         ",\"vl\":" + String(v.vlevo, 1) + ",\"vp\":" + String(v.vpravo, 1) + "}";
  }
  h += "]";
  pridej(s, "hist", h);
  s += "}";
  return s;
}

long parametr(const String &cesta, const char* jmeno, long vychozi) {
  String klic = String(jmeno) + "=";
  int a = cesta.indexOf(klic);
  if (a < 0) return vychozi;
  a += klic.length();
  int b = cesta.indexOf('&', a);
  if (b < 0) b = cesta.length();
  return cesta.substring(a, b).toInt();
}

void obsluzWeb() {
  if (!wifiOK) return;
  WiFiClient client = server.available();
  if (!client) return;

  // přečteme jen první řádek požadavku, zbytek hlavičky zahodíme;
  // timeout 300 ms, aby se hra nikdy nezasekla
  String radek = "", pozadavek = "";
  bool prvni = true;
  unsigned long t0 = millis();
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

  int a = pozadavek.indexOf(' ');
  int b = pozadavek.indexOf(' ', a + 1);
  String cesta = (a >= 0 && b > a) ? pozadavek.substring(a + 1, b) : "/";

  if (cesta.startsWith("/data")) {
    hlavicka(client, "application/json");
    client.print(dataJSON());
  } else if (cesta.startsWith("/start")) {
    zacniHru(millis());
    hlavicka(client, "text/plain"); client.print("ok");
  } else if (cesta.startsWith("/stop")) {
    if (stav == HRA) ukonciHru(); else { stav = CEKANI; vZone = false; }
    hlavicka(client, "text/plain"); client.print("ok");
  } else if (cesta.startsWith("/kalibrace")) {
    offset = naklon;                                  // aktuální poloha = střed
    hlavicka(client, "text/plain"); client.print("ok");
  } else if (cesta.startsWith("/nastaveni")) {
    rozsahStupne   = constrain(parametr(cesta, "rozsah", rozsahStupne), 10L, 60L);
    rychlost       = constrain(parametr(cesta, "rychlost", rychlost), 1L, 3L);
    sirkaNastaveni = constrain(parametr(cesta, "sirka", sirkaNastaveni), 4L, 20L);
    delkaHryMs     = constrain(parametr(cesta, "delka", delkaHryMs / 1000), 15L, 300L) * 1000UL;
    hlavicka(client, "text/plain"); client.print("ok");
  } else {
    hlavicka(client, "text/html; charset=UTF-8");
    posliPoKouscich(client, STRANKA);
  }
  delay(1);
  client.stop();
}

// ================================================================
//                       SETUP / LOOP
// ================================================================
void setup() {
  Serial.begin(115200);
  delay(1500);

  if (!IMU.begin()) {
    Serial.println("Chyba IMU!");
    while (1);
  }
  randomSeed(analogRead(A0));                         // jiný pohyb cíle po každém zapnutí

  if (WiFi.status() == WL_NO_MODULE) {
    Serial.println("Wi-Fi modul nenalezen, hra pobezi bez webu.");
  } else if (WiFi.beginAP(ssid, pass) != WL_AP_LISTENING) {
    Serial.println("Chyba AP, hra pobezi bez webu.");
  } else {
    delay(2000);
    server.begin();
    wifiOK = true;
    Serial.print("Pripoj se k Wi-Fi \""); Serial.print(ssid);
    Serial.print("\" a otevri http://"); Serial.println(WiFi.localIP());
  }
}

void loop() {
  unsigned long ted = millis();
  ctiSenzor();
  aktualizujHru(ted);
  vykresli(ted);
  obsluzWeb();
  delay(5);
}
