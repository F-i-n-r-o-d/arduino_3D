#include <NeoPixelConnect.h> // knihovna pro led pásku
#include <Arduino_LSM6DSOX.h> // knihovna pro čtení náklonu
#include <SPI.h>

#define MAXIMUM_NUM_NEOPIXELS 64 // Nastavení délky pásku na 64 diod


NeoPixelConnect np(4, MAXIMUM_NUM_NEOPIXELS, pio0, 0); // Inicializace pásku na digitálním pinu D4
int i;
int randNumber;
int citac = 0; // Počítadlo času stráveného v cíli
int citacRoom = 0; // Počítadlo času stráveného ve dveřích
int skore = 0; // Počítadlo cílů
int room = 3;
int roomTarget = 3;
float x, y, z; // Proměnné pro ukládání hodnot zrychlení/náklonu
char ssid[] = "RP2040";        // your network SSID (name)
char pass[] = "ArduinoWeb";    // your network password (use for WPA, or use as key for WEP)
int keyIndex = 0;              // your network key index number (needed only for WEP)
int targetSuccessCheck = 0;


const int _playerClrs[] = {214, 36, 17};
const int _targetClrs[] = {16, 210, 117};
const int _portalClrs[] = {148, 33, 106};
const int _bgClrs[] = {104, 174, 212};

int playerClrs[] = {_playerClrs[0], _playerClrs[1], _playerClrs[2]};
int targetClrs[] = {_targetClrs[0], _targetClrs[1], _targetClrs[2]};
int portalClrs[] = {_portalClrs[0], _portalClrs[1], _portalClrs[2]};
int bgClrs[] = {_bgClrs[0], _bgClrs[1], _bgClrs[2]};

void setup(){

  Serial.begin(115200); // linka pro PC konzoli
  delay(2000);
  Serial.println("In setup");
  i = 0;
  if (!IMU.begin()) { // Inicializuje vestavěný akcelerometr LSM6DSOX. Pokud selže, program se zastaví v nekonečné smyčce
    Serial.println("Failed to initialize IMU!");
    while (1);
  }
 
  randNumber = random(0, 49); // Vygeneruje první náhodnou pozici cíle (od LED 0 do max 49, aby se zóna o šířce 10 LED vešla do rozsahu 64)

  // wait 10 seconds for connection:
  delay(1000);

}

void loop(){

  int hodnota = mapFloat(x, -0.5, 0.5, 0, 63); // převede náklon v ose X (rozsah -0.5 g až +0.5 g) na index diody (0 až 63) => vrátí index v rozsahu 0-63 pro daný náklon x, odpovídá - 30 stupňů až +30 stupňů náklonu

  if (IMU.accelerationAvailable()) {
    IMU.readAcceleration(x, y, z);
  }
   //np.neoPixelClear();
   
   // náklon mimo rozsah bude igorovat a setovat na maximální resp. minimální
  if(hodnota > 63) hodnota = 63;
  if(hodnota < 0) hodnota = 0;

//projde všechny diody v pásku
  for(int i=0;i<64;i++)
  {
    if (i==hodnota) {
      np.neoPixelSetValue((uint8_t)i, playerClrs[0], playerClrs[1], playerClrs[2], true); // když se daný index rovná indexu vypočítanému z náklonu, daná dioda se vykreslí červeně
    }
    else if (i>=randNumber && i< randNumber+10 && room == roomTarget) {
      np.neoPixelSetValue((uint8_t)i, targetClrs[0], targetClrs[1], targetClrs[2], true); // rozsah o velikosti 10 daný náhodným číslem  se vykreslí zeleně
    }
    else if ((i < 6 || i > 57) && skore > 5) {
      np.neoPixelSetValue((uint8_t)i, portalClrs[0], portalClrs[1], portalClrs[2], true); 
    }
    else {
      np.neoPixelSetValue((uint8_t)i, bgClrs[0], bgClrs[1], bgClrs[2], true); // zbytek modře
    }
  }
 
  if(hodnota>=randNumber && hodnota< randNumber+10 && room == roomTarget) {
    citac = citac + 10; // pokud je při tomto průchodu cyklem kulička v daném rozsahu, přičtě se hodnota čítače
    
    if (citac>250) { // splnění úkolu: 25 * delay 10ms => 2,5s
      targetSuccessCheck = 100;
      targetClrs[0] = 55;
      targetClrs[1] = 148;
      targetClrs[2] = 110;
    }
  } else {
    citac = 0;
  }

  if (targetSuccessCheck > 0) {
    targetSuccessCheck = targetSuccessCheck - 10;
    if (targetSuccessCheck == 0) {
      targetClrs[0] = _targetClrs[0];
      targetClrs[1] = _targetClrs[1];
      targetClrs[2] = _targetClrs[2];
      randNumber = random(10, 45); // vygenerování nového rozsahu
      citac = 0; // vynulování čítače
      skore++;
      Serial.println("Skóre: " + skore);
      /*
      if (skore > 5) {
        roomTarget = random(2, 4);
      } else if (skore > 10) {
        roomTarget = random(1, 5);
      } else {
        roomTarget = 3;
      }
      */
      roomTarget = 3;
    }

  }


  delay(1);
   
}


// převodník intervalu z in_min až in_max na out_min až out_max
int mapFloat(float x, float in_min, float in_max, int out_min, int out_max) { 
  return (x - in_min) * (out_max - out_min) / (in_max - in_min) + out_min;
}

