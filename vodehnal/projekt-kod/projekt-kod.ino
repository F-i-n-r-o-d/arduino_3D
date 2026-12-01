#include <NeoPixelConnect.h>
#include <Arduino_LSM6DSOX.h>
#include <WiFiNINA.h>
#include <SPI.h>
#include <math.h>

// Nastaveni LED
#define MAXIMUM_NUM_NEOPIXELS 64
#define PIN_LED 4

// Nastaveni hry
#define SMER_X 1
#define DOBA_ZAMKNUTI 1000
#define DOBA_CILE 2000
#define DOBA_VYSLEDEK 4000

// Vyhlazeni pohybu
#define VYHLAZENI_X 0.15f
#define VYHLAZENI_POL 0.25f

NeoPixelConnect np(PIN_LED, MAXIMUM_NUM_NEOPIXELS, pio0, 0);

// Wi-Fi
char ssid[] = "RP2040";
char pass[] = "ArduinoWeb";

WiFiServer server(80);

bool wifiOK = false;
unsigned long posledniPokus = 0;
unsigned long kolo = 0;

// Akcelerometr
float x = 0, y = 0, z = 0;
float xf = 0, yf = 0;
float bx = 0, by = 0;

// Pohyb kulicky
float poloha = 31.5f;
int kulicka = 32;

// Stav hry
int faze = 0;
int cil = 0;
int presnost = 0;

// --------------------------------------------------
// Spusteni Wi-Fi
// --------------------------------------------------

void spustWifi() {

  posledniPokus = millis();

  if (WiFi.status() == WL_NO_MODULE) {
    Serial.println("WiFi modul nenalezen!");
    return;
  }

  WiFi.config(IPAddress(192, 168, 4, 1));

  int stav = WiFi.beginAP(ssid, pass);

  Serial.print("WiFi stav: ");
  Serial.println(stav);

  if (stav == WL_AP_LISTENING || stav == WL_AP_CONNECTED) {

    server.begin();
    wifiOK = true;

    Serial.print("Web: http://");
    Serial.println(WiFi.localIP());
  }
}

// --------------------------------------------------
// Cteni akcelerometru a vyhlazeni hodnot
// --------------------------------------------------

void cti() {

  if (IMU.accelerationAvailable()) {

    IMU.readAcceleration(x, y, z);

    xf += VYHLAZENI_X * (x - xf);
    yf += VYHLAZENI_X * (y - yf);
  }
}

// --------------------------------------------------
// Prevod desetinne hodnoty
// --------------------------------------------------

float mapFloat(float v, float in_min, float in_max,
               float out_min, float out_max) {

  return (v - in_min) * (out_max - out_min) /
         (in_max - in_min) + out_min;
}

// --------------------------------------------------
// Vykresleni plynule kulicky
// --------------------------------------------------

void vykresliKulicku(float pozice, int r, int g, int b) {

  np.neoPixelClear(false);

  for (int i = 0; i < MAXIMUM_NUM_NEOPIXELS; i++) {

    float w = 1.0f - fabsf(i - pozice);

    if (w < 0) w = 0;

    uint8_t cervena = (uint8_t)(r * w);
    uint8_t zelena = (uint8_t)(g * w);
    uint8_t modra = (uint8_t)(b * w);

    np.neoPixelSetValue(i, cervena, zelena, modra, false);
  }

  np.neoPixelShow();
}

// --------------------------------------------------
// Rozsviceni jednoho LED
// --------------------------------------------------

void svit(int p, int r, int g, int b) {

  if (p < 0 || p >= MAXIMUM_NUM_NEOPIXELS) return;

  np.neoPixelClear(false);
  np.neoPixelSetValue(p, r, g, b, false);
  np.neoPixelShow();
}

// --------------------------------------------------
// HTML webova stranka
// --------------------------------------------------

void posliStranku(WiFiClient &client) {

  static const char html[] = R"HTML(
<!DOCTYPE html>
<html>
<head>

<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">

<title>Hra na paměť</title>

<style>

body {
  font-family: Arial, sans-serif;
  background: #181818;
  color: #eee;
  text-align: center;
  padding: 20px;
}

.pas {
  display: flex;
  gap: 4px;
  max-width: 900px;
  margin: 30px auto;
  background: #0d1117;
  padding: 14px;
  border-radius: 14px;
  border: 2px solid #30363d;
}

.d {
  flex: 1;
  aspect-ratio: 1;
  border-radius: 50%;
  background: #1f2430;
}

#st {
  font-size: 1.3em;
  font-weight: bold;
  min-height: 36px;
}

.card {
  background: #21262d;
  display: inline-block;
  padding: 12px 24px;
  border-radius: 10px;
  margin: 8px;
  border: 1px solid #30363d;
}

#his {
  line-height: 1.8;
  color: #9aa0b2;
}

</style>
</head>

<body>

<h1>Hra na paměť</h1>

<div class="pas" id="pas"></div>

<div id="st">Připojuji se...</div>

<div class="card">
  Přesnost
  <br>
  <b id="pr" style="font-size:1.6em">-</b>
</div>

<h3>Poslední výsledky</h3>

<div id="his"></div>

<script>

var N = 64;
var d = [];
var his = [];
var posledni = "";

var pas = document.getElementById("pas");

// Vytvoreni 64 LED na webu

for (var i = 0; i < N; i++) {

  var e = document.createElement("div");

  e.className = "d";

  pas.appendChild(e);

  d.push(e);
}

var txt = [
  "Zapamatuj si políčko a drž tyč rovně!",
  "Nakláněj kuličku na místo cíle",
  "Zamykám tip, drž tyč v poloze",
  "Výsledek"
];

// Aktualizace dat z Arduina

function smycka() {

  fetch("/data")

  .then(function(r) {

    if (!r.ok) throw Error();

    return r.text();
  })

  .then(function(t) {

    var a = t.trim().split(",");

    if (a.length < 4) return;

    var f = Number(a[0]);
    var k = Number(a[1]);
    var c = Number(a[2]);
    var p = Number(a[3]);

    if (f < 0 || f > 3 ||
        k < 0 || k >= N ||
        c < 0 || c >= N) return;

    // Zhasnuti vsech LED

    for (var i = 0; i < N; i++) {

      d[i].style.background = "#1f2430";
    }

    // Zobrazeni cile

    if (f === 0) {

      d[c].style.background = "#ff7800";
    }

    // Pohyb kulicky

    if (f === 1) {

      d[k].style.background = "#0014ff";
    }

    // Zamykani kulicky

    if (f === 2) {

      d[k].style.background = "#8b2cff";
    }

    var s = txt[f];

    // Zobrazeni vysledku

    if (f === 3) {

      d[c].style.background = "#00e060";

      if (k !== c) {

        d[k].style.background = "#ff1e1e";
      }

      s = k === c
        ? "Trefa!"
        : "Vedle o " + Math.abs(k-c) + " políček";

      document.getElementById("pr").innerText = p + " %";

      // Historie vysledku

      var vys = a[4] + "," + c + "," + k + "," + p;

      if (vys !== posledni) {

        his.unshift(
          "Cíl " + (c+1) +
          " · tip " + (k+1) +
          " · " + p + " %"
        );

        his = his.slice(0, 5);

        posledni = vys;

        document.getElementById("his").innerHTML =
          his.join("<br>");
      }

    } else if (f === 0) {

      document.getElementById("pr").innerText = "-";
    }

    document.getElementById("st").innerText = s;

  })

  .catch(function() {

    document.getElementById("st").innerText =
      "Čekám na zařízení...";

  })

  .finally(function() {

    setTimeout(smycka, 400);

  });
}

smycka();

</script>

</body>
</html>
)HTML";

  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html; charset=UTF-8");

  client.print("Content-Length: ");
  client.println(sizeof(html) - 1);

  client.println("Connection: close");
  client.println();

  client.print(html);
}

// --------------------------------------------------
// Webovy server
// --------------------------------------------------

void web() {

  // Opakovany pokus o spusteni Wi-Fi

  if (!wifiOK) {

    if (millis() - posledniPokus >= 15000) {

      spustWifi();
    }

    return;
  }

  WiFiClient client = server.available();

  if (!client) return;

  String radek = "";
  String prvni = "";

  unsigned long zacatek = millis();

  while (client.connected() && millis() - zacatek < 200) {

    if (!client.available()) {

      delay(1);
      continue;
    }

    char c = client.read();

    if (c == '\r') continue;

    if (c != '\n') {

      if (radek.length() < 250) {

        radek += c;
      }

      continue;
    }

    if (radek.length() == 0) {

      // Pozadavek na herni data

      if (prvni.startsWith("GET /data ")) {

        String data = String(faze) + "," +
                      String(kulicka) + "," +
                      String(cil) + "," +
                      String(presnost) + "," +
                      String(kolo);

        client.println("HTTP/1.1 200 OK");
        client.println("Content-Type: text/plain; charset=UTF-8");
        client.println("Cache-Control: no-store");

        client.print("Content-Length: ");
        client.println(data.length());

        client.println("Connection: close");
        client.println();

        client.print(data);

      // Pozadavek na hlavni stranku

      } else if (prvni.startsWith("GET / ") ||
                 prvni.startsWith("GET /?")) {

        posliStranku(client);

      } else {

        client.println("HTTP/1.1 404 Not Found");
        client.println("Content-Length: 0");
        client.println("Connection: close");
        client.println();
      }

      client.stop();

      return;
    }

    if (prvni.length() == 0) {

      prvni = radek;
    }

    radek = "";
  }

  client.stop();
}

// --------------------------------------------------
// Cekani pri zachovani weboveho serveru
// --------------------------------------------------

void cekej(unsigned long ms) {

  unsigned long zacatek = millis();

  while (millis() - zacatek < ms) {

    cti();
    web();

    delay(5);
  }
}

// --------------------------------------------------
// Inicializace
// --------------------------------------------------

void setup() {

  Serial.begin(115200);

  delay(1500);

  Serial.println("Spoustim hru...");

  // Inicializace akcelerometru

  if (!IMU.begin()) {

    Serial.println("CHYBA IMU!");

    while (1) {

      delay(100);
    }
  }

  Serial.println("IMU OK");

  Serial.print("Frekvence akcelerometru: ");
  Serial.println(IMU.accelerationSampleRate());

  // Inicializace Wi-Fi

  spustWifi();

  // Nahodny generator

  randomSeed(analogRead(A0));

  // Test LED

  for (int i = 0; i < MAXIMUM_NUM_NEOPIXELS; i++) {

    np.neoPixelSetValue(i, 0, 20, 0, false);
  }

  np.neoPixelShow();

  Serial.println("LED TEST OK");
}

// --------------------------------------------------
// Hlavni program
// --------------------------------------------------

void loop() {

  // 1. Nahodny cil

  kolo++;

  cil = random(0, MAXIMUM_NUM_NEOPIXELS);

  faze = 0;
  presnost = 0;

  kulicka = 32;
  poloha = 31.5f;

  svit(cil, 120, 60, 0);

  // Zapamatovani cile

  cekej(DOBA_CILE);

  // 2. Kalibrace akcelerometru

  bx = xf;
  by = yf;

  poloha = 31.5f;
  kulicka = 32;

  unsigned long drziOd = 0;
  unsigned long vypis = 0;

  bool predchoziZamknuti = false;

  faze = 1;

  // 3. Hledani polohy

  while (true) {

    cti();
    web();

    float dx = (xf - bx) * SMER_X;
    float dy = yf - by;

    bool zamyka = (dy > 0.35f || dy < -0.35f);

    if (!zamyka) {

      faze = 1;

      if (dx < -0.5f) dx = -0.5f;
      if (dx > 0.5f) dx = 0.5f;

      // Cilova poloha podle nakloneni

      float cilovaPoloha = mapFloat(
        dx,
        -0.5f,
        0.5f,
        0,
        MAXIMUM_NUM_NEOPIXELS - 1
      );

      // Plynule dojeti kulicky

      poloha += VYHLAZENI_POL * (cilovaPoloha - poloha);

      poloha = constrain(
        poloha,
        0.0f,
        (float)(MAXIMUM_NUM_NEOPIXELS - 1)
      );

      kulicka = (int)(poloha + 0.5f);

      kulicka = constrain(
        kulicka,
        0,
        MAXIMUM_NUM_NEOPIXELS - 1
      );

      drziOd = 0;
      predchoziZamknuti = false;

    } else {

      faze = 2;

      // Zahajeni zamknuti

      if (!predchoziZamknuti) {

        drziOd = millis();

        predchoziZamknuti = true;
      }

      // Zamknuti musi trvat 1 sekundu

      if (millis() - drziOd >= DOBA_ZAMKNUTI) {

        break;
      }
    }

    // Vykresleni kulicky

    if (zamyka) {

      vykresliKulicku(poloha, 80, 0, 120);

    } else {

      vykresliKulicku(poloha, 0, 20, 120);
    }

    // Vypis hodnot do serioveho monitoru

    if (millis() - vypis > 300) {

      vypis = millis();

      Serial.print("dx: ");
      Serial.print(dx, 2);

      Serial.print(" dy: ");
      Serial.print(dy, 2);

      Serial.print(" kulicka: ");
      Serial.println(kulicka + 1);
    }

    delay(10);
  }

  // 4. Vyhodnoceni vysledku

  int vzdalenost = abs(kulicka - cil);

  presnost = 100 -
      vzdalenost * 100 / (MAXIMUM_NUM_NEOPIXELS - 1);

  presnost = constrain(presnost, 0, 100);

  faze = 3;

  Serial.println("--------------------");

  Serial.print("Cil: ");
  Serial.println(cil + 1);

  Serial.print("Tip: ");
  Serial.println(kulicka + 1);

  Serial.print("Vzdalenost: ");
  Serial.println(vzdalenost);

  Serial.print("Presnost: ");
  Serial.print(presnost);
  Serial.println(" %");

  // 5. Zobrazeni vysledku na LED

  np.neoPixelClear(false);

  np.neoPixelSetValue(cil, 0, 120, 0, false);

  if (kulicka != cil) {

    np.neoPixelSetValue(kulicka, 120, 0, 0, false);
  }

  np.neoPixelShow();

  // Zobrazeni vysledku na webu

  cekej(DOBA_VYSLEDEK);

  Serial.println("Nove kolo");
}