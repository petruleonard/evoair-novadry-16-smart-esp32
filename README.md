# Evoair Novadry 16 Smart — Controller ESP32 Standalone

Controler local pentru dezumidificatorul **Evoair Novadry 16 Smart** bazat pe **ESP32** (fără server extern sau Home Assistant), cu interfață web 3D Glassmorphism servită direct de pe ESP32, comunicare **Tuya LAN (v3.3 / v3.4 / v3.5)**, suport opțional pentru senzor extern **DHT22** și **Mod Eco nativ** cu Auto Light-Sleep.

<p align="center">
  <img src="docs/images/phone_control.jpg" alt="Ecran Control Evoair pe telefon" width="46%" />
  &nbsp;&nbsp;
  <img src="docs/images/phone_schedule.jpg" alt="Ecran Programare si Automatizari pe telefon" width="46%" />
</p>

---

## Funcționalități principale

- **Control complet local prin Tuya LAN**: Pornire/Oprire, țintă umiditate (`30–80%`), moduri de lucru (**Auto / Dezumidificare**, **Uscare Rufe**, **Continuu / Clean**), viteză ventilator (**Treapta 1 Silențios** / **Treapta 2 Puternic**), **UVC / Anion**, **Blocare Copii**, **Timer 1–24h** și inspector live **Tuya Data Points (JSON)**.
- **Auto-detectare din Tuya Cloud (`iot.tuya.com`)**: Introduci doar `Client ID` și `Client Secret`, iar ESP32 își obține singur `Device ID`, `Local Key`, IP-ul din rețea și versiunea de protocol.
- **Senzor Intern sau Extern (DHT22)**: Comutare instantanee între senzorul intern al dezumidificatorului și un senzor extern **DHT22** conectat la ESP32 (cu histerezis configurabil și protecție compresor).
- **Automatizări locale editabile (NVS)**: 2 programe orare salvate în memoria permanentă a ESP32 (ex. viteză ventilator pe timpul nopții, țintă de umiditate pe timpul zilei), sincronizate automat prin SNTP.
- **Mod Eco ESP32**: Activează **Auto Light-Sleep**, scalare dinamică CPU (`40–80 MHz`), `Modem-Sleep` Wi-Fi și auto-calibrare a puterii de emisie Wi-Fi în funcție de semnalul routerului (`RSSI`).
- **Interfață mobilă fluidă**: Glisor circular pentru umiditate (activ doar din butonul glisor pentru a evita atingerile accidentale), navigare prin **swipe** stânga/dreapta între **Control ↔ Programare ↔ Tuya DP**, plus indicatori live în header (bare semnal Wi-Fi, CPU, RAM, Flash și temperatura cipului).
- **Zero parole hardcodate**: Configurarea Wi-Fi se face exclusiv din **Captive Portal** (`Evoair-Setup`). Ținerea butonului **`BOOT`** apăsat **3 secunde** resetează Wi-Fi-ul și readuce portalul.

---

## Hardware necesar

| Componentă | Rol | Obligatoriu |
|---|---|---|
| **ESP32 DevKit V1** (ESP-WROOM-32, 4 MB Flash) | Rulează serverul web și controller-ul Tuya LAN | **Da** |
| **Cablu USB de date** + alimentator 5V | Alimentare ESP32 și scriere firmware | **Da** |
| **Modul senzor DHT22 (AM2302)** cu 3 pini + 3 fire Dupont Mamă-Mamă | Măsurare externă temperatură & umiditate | Opțional |

### Conectare senzor DHT22 (opțional)

| Pin Modul DHT22 | Pin ESP32 DevKit V1 | Observații |
|---|---|---|
| **`+`** (`VCC`) | **`3V3`** | Alimentare 3.3V |
| **`-`** (`GND`) | **`GND`** | Masă comună |
| **`out`** (`DATA`) | **`D4` (`GPIO 4`)** | Configurabil din UI (ex. `4`, `18`, `19`, `27`) |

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

## Prima configurare (Wi-Fi + Tuya)

1. **Conectare la rețeaua Wi-Fi a casei**:
   - Caută pe telefon rețeaua Wi-Fi **`Evoair-Setup`** (fără parolă) și conectează-te.
   - Se va deschide automat portalul (sau deschide **`http://192.168.4.1/`** în browser).
   - Selectează rețeaua Wi-Fi a casei (2.4 GHz), introdu parola și apasă **Salvează și Conectează**.
   - *(Opțional: dacă schimbi routerul mai târziu, ține apăsat butonul **`BOOT`** de pe ESP32 timp de **3 secunde** pentru a redeschide portalul `Evoair-Setup`.)*
2. **Deschiderea aplicației**:
   - Conectează telefonul/PC-ul la Wi-Fi-ul casei și accesează **`http://evoair.local/`** (sau IP-ul primit de ESP32 în router).
3. **Conectare automată la dezumidificator**:
   - Intră în tab-ul **Tuya DP**, introdu **Tuya Client ID** și **Tuya Client Secret** din contul tău [iot.tuya.com](https://iot.tuya.com) și apasă **Detectează Automat din Tuya Cloud & LAN**.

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
