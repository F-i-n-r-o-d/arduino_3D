# Rehabilitační pomůcka – hra „Sledování cíle“

**Autor:** Dmytro Luhovenko
**Deska:** Arduino Nano RP2040 Connect + LED pásek 64 diod (pin D4)

## Jak hra funguje

Žlutý cíl se plynule pohybuje po LED pásku. Pacient naklání desku a snaží se
udržet červenou kuličku stále uvnitř cíle. Když je kulička v cíli, cíl zezelená.

- **Start:** podržet kuličku ve středu pásku 1,5 s (nebo tlačítko Start na webu)
- **Úrovně:** každých 15 s je cíl rychlejší a o 1 diodu užší
- **Skóre:** body za čas v cíli, za nepřerušenou sérii násobič až ×4
- **Konec:** počet zelených diod na pásku = procento času v cíli

## Co se měří (pro rehabilitaci)

- procento času v cíli
- průměrná odchylka od středu cíle (ve stupních)
- nejdelší nepřerušená série
- rozsah pohybu vlevo / vpravo (ve stupních)

Hra trénuje plynulý a kontrolovaný pohyb, ne jen rychlé trefení místa.

## Webové rozhraní

Deska vytvoří Wi-Fi síť **RP2040** (heslo **ArduinoWeb**).
Po připojení otevři v prohlížeči **http://192.168.4.1**.

- živý náhled LED pásku
- graf: pohyb cíle vs. náklon pacienta
- tlačítka Start, Stop, Kalibrovat střed
- nastavení: rozsah náklonu, rychlost, šířka cíle, délka cvičení
- historie posledních 10 cvičení

## Potřebné knihovny

- Balíček desky: **Arduino Mbed OS Nano Boards**
- **NeoPixelConnect**, **Arduino_LSM6DSOX**, **WiFiNINA**

Vychází z ukázkových programů `NeoRehbezWifiPasler` a `WebSocketVirtualLed`.
