# Evoair Novadry 16 Smart — Controller ESP32 Standalone

Controler local pentru dezumidificatorul **Evoair Novadry 16 Smart** bazat pe **ESP32** (fără server extern sau Home Assistant), cu interfață web 3D Glassmorphism servită direct de pe ESP32, **aplicație nativă Android (APK)**, comunicare **Tuya LAN (v3.3 / v3.4 / v3.5)**, suport nativ pentru senzor extern **AHT21 (I2C Qwiic/STEMMA)** cu fallback pe **DHT22** și **Mod Eco nativ** cu Auto Light-Sleep.

<p align="center">
  <img src="docs/images/phone_control.jpg" alt="Ecran Control Evoair pe telefon" width="46%" />
  &nbsp;&nbsp;
  <img src="docs/images/phone_schedule.jpg" alt="Ecran Programare si Automatizari pe telefon" width="46%" />
</p>

---

## Funcționalități principale

- **Control complet local prin Tuya LAN**: Pornire/Oprire, țintă umiditate (`30–80%`), moduri de lucru (**Auto / Dezumidificare**, **Uscare Rufe**, **Continuu / Clean**), viteză ventilator (**Treapta 1 Silențios** / **Treapta 2 Puternic**), **UVC / Anion**, **Blocare Copii**, **Timer 1–24h** și inspector live **Tuya Data Points (JSON)**.
- **Auto-detectare din Tuya Cloud (`iot.tuya.com`)**: Introduci doar `Client ID` și `Client Secret`, iar ESP32 își obține singur `Device ID`, `Local Key`, IP-ul din rețea și versiunea de protocol.
- **Senzor Intern sau Extern (AHT21 / DHT22)**: Comutare instantanee între senzorul intern al dezumidificatorului și senzorul extern de precizie **GroundStudio AHT21** (conectat prin cablu Qwiic/STEMMA pe I2C `0x38`, cu detectare automată la pornire și fallback pe **DHT22**).
- **Standby nativ + Protecție Compresor (minim 3 minute)**:
  - În modul **Extern (AHT21)**, când umiditatea scade la `țintă - histerezis`, ESP32 trece aparatul în **Standby nativ** (comută pe `dehumidify` cu ținta internă `80%`), oprind **imediat** compresorul, lăsând ventilația să ruleze ~30 secunde pentru uscarea vaporizatorului și intrând în repaus fără shutdown complet.
  - Când umiditatea urcă la `țintă + histerezis`, repornirea compresorului (`cleaning` / `drying` cu ținta internă `30%`) este protejată de o **întârziere minimă de 3 minute (`180s`) de la ultima oprire**, afișată live în interfață (`STANDBY · Pornire în Xs`), pentru egalizarea presiunii agentului frigorific.
- **Automatizări locale editabile (NVS)**: 2 programe orare salvate în memoria permanentă a ESP32 (ex. viteză ventilator pe timpul nopții, țintă de umiditate pe timpul zilei), sincronizate automat prin SNTP.
- **Mod Eco ESP32**: Activează **Auto Light-Sleep**, scalare dinamică CPU (`40–80 MHz`), `Modem-Sleep` Wi-Fi și auto-calibrare a puterii de emisie Wi-Fi în funcție de semnalul routerului (`RSSI`).
- **Interfață mobilă fluidă**: Glisor circular pentru umiditate (activ doar din butonul glisor pentru a evita atingerile accidentale), navigare prin **swipe** stânga/dreapta între **Control ↔ Programare ↔ Tuya DP**, plus indicatori live în header (bare semnal Wi-Fi, CPU, RAM, Flash și temperatura cipului).
- **Zero parole hardcodate**: Configurarea Wi-Fi se face exclusiv din **Captive Portal** (`Evoair-Setup`). Ținerea butonului **`BOOT`** apăsat **3 secunde** resetează Wi-Fi-ul și readuce portalul.

---

## Hardware necesar

| Componentă | Rol | Obligatoriu |
|---|---|---|
| **GroundStudio Carbon V3** (`ESP32-PICO-V3-02`, USB-C, 4 MB Flash) sau **ESP32 DevKit V1** | Rulează serverul web și controller-ul Tuya LAN | **Da** |
| **Cablu USB-C de date** + alimentator 5V | Alimentare ESP32 și scriere firmware | **Da** |
| **Modul senzor umiditate și temperatură AHT21 GroundStudio** + **Cablu SH-4P I2C 3V3 Qwiic/STEMMA** | Măsurare externă de precizie temperatură & umiditate (recomandat) | Opțional |
| *Alternativ (legacy):* **Modul senzor DHT22 (AM2302)** cu 3 fire Dupont | Fallback automat dacă nu este conectat AHT21 | Opțional |

### Conectare senzor AHT21 (recomandat — Qwiic / STEMMA)

Conectarea pe **GroundStudio Carbon V3** se face plug-and-play cu cablul **SH-4P I2C 3V3 Qwiic/STEMMA** (fără lipituri):

| Semnal I2C | Pin GroundStudio Carbon V3 / ESP32 | Observații |
|---|---|---|
| **VCC** | `3V3` (prin conector SH-4P) | Alimentare 3.3V |
| **GND** | `GND` (prin conector SH-4P) | Masă comună |
| **SDA** | **`GPIO 21`** | Detectat automat la adresa `0x38` |
| **SCL** | **`GPIO 22`** | Bus I2C 100 kHz |

### Conectare senzor DHT22 (fallback opțional)

Dacă nu este detectat niciun senzor AHT21 pe I2C, firmware-ul folosește automat senzorul DHT22:

| Pin Modul DHT22 | Pin ESP32 | Observații |
|---|---|---|
| **`+`** (`VCC`) | **`3V3`** | Alimentare 3.3V |
| **`-`** (`GND`) | **`GND`** | Masă comună |
| **`out`** (`DATA`) | **`GPIO 4`** | Configurabil din UI (`GPIO Fallback (DHT22)`) |

---

## Instalare rapidă pentru oricine (fără cunoștințe avansate de IT)

Nu ai nevoie de ESP-IDF sau medii de programare — firmware-ul este deja compilat în folderul `firmware/bin/`.

### Ce trebuie instalat pe Windows:
1. **Python 3** (de pe [python.org](https://www.python.org/downloads/) — bifează **"Add Python to PATH"** la instalare).
2. **Driver USB pentru ESP32** (dacă placa nu apare în *Device Manager → Ports (COM & LPT)*):
   - Pentru plăci cu cip **CP2102**: [Silicon Labs CP210x Universal Windows Driver](https://www.silabs.com/developers/usb-to-uart-bridge-vcp-drivers).
   - Pentru plăci cu cip **CH340**: driver CH340G.

### Pașii de scriere cu `flash_firmware.bat`:
1. Descarcă acest repository (**Code → Download ZIP**) și dezarhivează-l.
2. Conectează placa **ESP32** la PC prin cablul USB și verifică numărul portului COM în **Device Manager → Ports** (ex. `COM10`).
3. Intră în folderul `firmware/` și dă **dublu-click** pe **`flash_firmware.bat`**.
   *(Scriptul instalează automat `esptool` dacă lipsește și folosește fișierele precompilate din `firmware/bin/`.)*
4. Introdu portul COM (ex. `COM10`) și viteza baud (recomandat **`921600`** sau **`1500000`**; dacă dă eroare de cablu, folosește **`115200`**).
5. Când apare **`[OK] Scriere finalizata cu succes`**, ESP32-ul este gata!

---

## Înregistrare în rețea și prima configurare (Wi-Fi + Tuya)

1. **Conectarea plăcuței ESP32 la rețeaua Wi-Fi a casei**:
   - La prima pornire (sau după un reset de rețea), ESP32 creează hotspot-ul deschis **`Evoair-Setup`** (fără parolă).
   - Conectează telefonul la **`Evoair-Setup`**. Se va deschide automat **Captive Portal** (dacă nu se deschide singur, intră în browser la **`http://192.168.4.1/`**).
   - Selectează rețeaua Wi-Fi a casei (**2.4 GHz**), introdu parola și apasă **Salvează și Conectează**.
   - Plăcuța va reporni și se va conecta la router. *(Notă: dacă schimbi routerul sau parola Wi-Fi mai târziu, ține apăsat butonul **`BOOT`** de pe ESP32 timp de **3 secunde** pentru a redeschide portalul `Evoair-Setup`.)*
2. **Deschiderea interfeței web**:
   - Reconectează telefonul/PC-ul la Wi-Fi-ul casei și accesează **`http://evoair.local/`** (sau IP-ul alocat de router).
3. **Conectarea automată la dezumidificator (Tuya LAN)**:
   - Mergi în al treilea tab (**Tuya / Setări**), introdu **Tuya Client ID** și **Tuya Client Secret** din contul tău [iot.tuya.com](https://iot.tuya.com) și apasă **Detectează & Conectează Automat Evoair**.
   - Apoi apasă **Salvează Setările AHT21 / Tuya**.

---

## Instalare și utilizare aplicație Android (APK)

Proiectul include aplicația nativă Android (`EvoairSmartAndroid/`) cu descoperire automată în rețeaua locală:

1. **Descarcă APK-ul**:
   - Intră în secțiunea **[Releases](https://github.com/petruleonard/evoair-novadry-16-smart-esp32/releases)** a acestui repository și descarcă fișierul **`app-debug.apk`** (sau compilează local cu `gradle assembleDebug`).
2. **Instalare pe telefon**:
   - Deschide fișierul `.apk` descărcat pe telefonul Android și permite instalarea din surse necunoscute (*Install unknown apps*) pentru browser/managerul de fișiere.
3. **Conectare automată la ESP32**:
   - Asigură-te că telefonul este conectat la aceeași rețea Wi-Fi ca plăcuța ESP32.
   - La pornire, aplicația rezolvă automat **`evoair.local`** (mDNS/NSD); dacă IP-ul salvat anterior nu mai răspunde (ex. după schimbarea plăcuței sau a IP-ului din router), aplicația caută și actualizează automat noul IP în fundal.
   - Pentru configurare manuală sau rescanare rapidă, intră în tab-ul **Setări / Tuya** și apasă butonul **„Schimbă / Scanează IP ESP32”** din cardul *Conexiune Modul ESP32 (LAN)*.

---

## Cum obții `Tuya Client ID` și `Tuya Client Secret` (pas cu pas)

Nu trebuie să cauți manual `Device ID` sau `Local Key` — aplicația le extrage singură dacă îi dai cele două chei din contul gratuit **Tuya Developer**:

1. **Creează un cont pe Tuya IoT Platform**:
   - Intră pe [iot.tuya.com](https://iot.tuya.com/) și creează un cont gratuit (sau autentifică-te).
2. **Creează un proiect Cloud**:
   - În meniul din stânga, intră la **Cloud → Development → Create Cloud Project**.
   - Completează un nume (ex. `Evoair Local`), la **Industry** alege `Smart Home`, la **Development Method** alege `Smart Home`, iar la **Data Center** alege **`Central Europe Data Center`** (pentru România/Europa).
3. **Activează API-urile necesare**:
   - În pasul următor (*Authorize API Services*), asigură-te că sunt selectate **IoT Core** și **Authorization Token Management** (sunt gratuite).
4. **Copiază cheile**:
   - Deschide proiectul creat, mergi în tab-ul **Overview** și copiază:
     - **Access ID / Client ID** → îl treci în aplicație la **Tuya Client ID**.
     - **Access Secret / Client Secret** → îl treci în aplicație la **Tuya Client Secret**.
5. **Leagă aplicația Tuya Smart / Smart Life de pe telefon**:
   - În proiectul tău de pe `iot.tuya.com`, intră la **Devices → Link App Account → Add App Account**.
   - Pe telefon, deschide aplicația **Tuya Smart** (sau **Smart Life**) unde ai deja adăugat dezumidificatorul, mergi la **Eu (Me) → iconița de scanare QR** (colțul dreapta sus) și scanează codul QR de pe ecran.
   - Acum dezumidificatorul va apărea în lista de dispozitive din proiect, iar ESP32 îl va detecta automat cu **Detectează Automat din Tuya Cloud & LAN**.

---

## Compilare din codul sursă (pentru dezvoltatori)

Necesită **ESP-IDF v6.1** (sau v5.x):

```powershell
cd firmware
idf.py set-target esp32
idf.py build
idf.py -p COM10 -b 921600 flash monitor
```
