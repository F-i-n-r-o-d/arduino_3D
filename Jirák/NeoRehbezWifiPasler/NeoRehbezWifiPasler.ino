 #include <NeoPixelConnect.h>
#include <Arduino_LSM6DSOX.h>

#define MAXIMUM_NUM_NEOPIXELS 64

NeoPixelConnect np(4, MAXIMUM_NUM_NEOPIXELS, pio0, 0);

int randNumber;
float x, y, z;
float xf = 0;                 // vyhlazená hodnota z akcelerometru
int vyhry = 0;

// doba, po kterou je potřeba setrvat v cílové zóně (v ms)
unsigned long drzeniMs = 500;
unsigned long vZoneOd = 0;    // 0 = právě nejsme v zóně

int zoneSize = 10;

// barva cílové zóny (RGB)
int cilR = 0;
int cilG = 60;
int cilB = 0;

// pamatování předchozí zóny (pro odstup 5 LED)
int prevRand = -100;          // -100 = "žádná předchozí"
int prevZoneSize = 0;

// blikací animace
bool blikani = false;
int blikPocet = 1;
unsigned long blikStart = 0;
const int BLIK_CYKLUS_MS = 400;


// =========================================================
// GENEROVÁNÍ NOVÉ POZICE S ODSTUPEM 5 LED OD PŘEDCHOZÍ ZÓNY
// =========================================================
int generujPozici() {
  int maxRand = MAXIMUM_NUM_NEOPIXELS - zoneSize;

  // První generování - bez omezení
  if (prevRand < 0) {
    return random(0, maxRand + 1);
  }

  // Pozice před starou zónou (nová zóna končí aspoň 5 LED před starou)
  int pocetPred = prevRand - zoneSize - 4;
  if (pocetPred < 0) pocetPred = 0;

  // Pozice za starou zónou (nová zóna začíná aspoň 5 LED za starou)
  int pocetZa = maxRand - (prevRand + prevZoneSize + 5) + 1;
  if (pocetZa < 0) pocetZa = 0;

  int celkem = pocetPred + pocetZa;

  if (celkem <= 0) {
    Serial.println("Varovani: nelze najit pozici s mezerou 5, generuji nahodne");
    return random(0, maxRand + 1);
  }

  int volba = random(0, celkem);
  if (volba < pocetPred) {
    return volba;
  } else {
    return prevRand + prevZoneSize + 5 + (volba - pocetPred);
  }
}


int mapFloat(float v, float in_min, float in_max, int out_min, int out_max) {
  return (v - in_min) * (out_max - out_min) / (in_max - in_min) + out_min;
}


void setup() {
  Serial.begin(115200);
  delay(2000);
  Serial.println("In setup");

  if (!IMU.begin()) {
    Serial.println("Failed to initialize IMU!");
    while (1);
  }

  Serial.print("Accelerometer sample rate = ");
  Serial.print(IMU.accelerationSampleRate());
  Serial.println("Hz");
  Serial.println();
  randomSeed(analogRead(A0) ^ micros());
  randNumber = generujPozici();
  delay(1000);
}


void loop() {

  // ==================================================
  // BLIKACI ANIMACE
  // ==================================================
  if (blikani) {
    unsigned long elapsed = millis() - blikStart;
    unsigned long totalTime = (unsigned long)blikPocet * BLIK_CYKLUS_MS;

    if (elapsed < totalTime) {
      bool sviti = ((elapsed % BLIK_CYKLUS_MS) < (BLIK_CYKLUS_MS / 2));
      if (sviti) np.neoPixelFill(120, 120, 120, true);
      else       np.neoPixelClear(true);
      delay(50);
      return;
    }

    blikani = false;
    np.neoPixelClear(true);

    if (vyhry >= 5 && zoneSize > 5) {
      zoneSize = 5;
      drzeniMs = 1000;
      cilR = 120; cilG = 120; cilB = 0;
      Serial.println("Ztizeno! Uroven 2: zona 5 LED, cas 1 s, barva ZLUTA");
    }
    if (vyhry >= 10 && zoneSize > 2) {
      zoneSize = 2;
      drzeniMs = 1500;
      cilR = 120; cilG = 120; cilB = 120;
      Serial.println("Ztizeno! Uroven 3: zona 2 LED, cas 1,5 s, barva BILA");
    }

    randNumber = generujPozici();
    vZoneOd = 0;
    return;
  }

  // ==================================================
  // HERNI LOGIKA
  // ==================================================
  if (IMU.accelerationAvailable()) {
    IMU.readAcceleration(x, y, z);
  }

  // vyhlazení pohybu
  xf = 0.85 * xf + 0.15 * x;

  int hodnota = mapFloat(xf, -0.5, 0.5, 0, MAXIMUM_NUM_NEOPIXELS-1);
  if (hodnota > MAXIMUM_NUM_NEOPIXELS-1) hodnota = MAXIMUM_NUM_NEOPIXELS-1;
  if (hodnota < 0)  hodnota = 0;

  // vykreslení bez překreslování při každé LED, jedno zobrazení na konci
  for (int i = 0; i < MAXIMUM_NUM_NEOPIXELS; i++) {
    if (i == hodnota)
      np.neoPixelSetValue((uint8_t)i, 120, 0, 0, false);
    else if (i >= randNumber && i < randNumber + zoneSize)
      np.neoPixelSetValue((uint8_t)i, cilR, cilG, cilB, false);
    else
      np.neoPixelSetValue((uint8_t)i, 0, 0, 20, false);
  }
  np.neoPixelShow();

  // měření času v zóně přes millis()
  bool vZone = (hodnota >= randNumber && hodnota < randNumber + zoneSize);
  if (vZone) {
    if (vZoneOd == 0) vZoneOd = millis();
  } else {
    vZoneOd = 0;
  }

  if (vZone && (millis() - vZoneOd) > drzeniMs) {
    vyhry++;
    Serial.print("Vyhra! Celkem: ");
    Serial.println(vyhry);

    // uložit starou pozici a velikost PŘED změnou obtížnosti
    prevRand = randNumber;
    prevZoneSize = zoneSize;

    if (vyhry == 5)       blikPocet = 3;
    else if (vyhry == 10) blikPocet = 4;
    else                  blikPocet = 1;

    blikani = true;
    blikStart = millis();
  }

  delay(10);
}