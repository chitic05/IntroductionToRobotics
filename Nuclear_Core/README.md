# Reactor Core — Nuclear Control Game

## Descrierea Proiectului

Acest proiect implementează un sistem interactiv de control și supraviețuire pentru un **reactor nuclear** (**Reactor Core**) folosind microcontrolerul ESP32 și framework-ul nativ ESP-IDF (C++). Jucătorul trebuie să mențină temperatura miezului în limitele de siguranță și să remedieze în timp real avariile apărute aleatoriu (fisuri în circuitul de răcire și ventilatoare blocate), primind feedback vizual (afișaj LCD 16x2 cu iconițe custom 8x5) și auditiv (buzzer pasiv controlat prin PWM).

Arhitectura este bazată pe task-uri FreeRTOS independente pentru fiecare stare a jocului (`START`, `PLAYING`, `GAME_OVER`), sincronizate prin notificări (`xTaskNotifyGive` / `ulTaskNotifyTake`), drivere orientate pe obiecte (header-only) protejate prin mutex-uri și variabile atomice, precum și stocarea persistentă a recordului (`best_sec`) în memoria flash prin **NVS**.

---

## Componente Hardware și Conexiuni

Circuitul este realizat pe un montaj fizic, respectând nivelul logic de 3.3V al ESP32:

| Componentă | Rol în Sistem | Pin ESP32 | Mod / Configurare |
| :--- | :--- | :--- | :--- |
| **LCD 16x2 (RS)** | Selectare registru comenzi / date | `GPIO 33` | Digital Output (mod 4-bit) |
| **LCD 16x2 (E)** | Semnal Enable pentru scriere | `GPIO 25` | Digital Output (mod 4-bit) |
| **LCD 16x2 (D4)** | Linie de date D4 | `GPIO 26` | Digital Output (mod 4-bit) |
| **LCD 16x2 (D5)** | Linie de date D5 | `GPIO 27` | Digital Output (mod 4-bit) |
| **LCD 16x2 (D6)** | Linie de date D6 | `GPIO 14` | Digital Output (mod 4-bit) |
| **LCD 16x2 (D7)** | Linie de date D7 | `GPIO 13` | Digital Output (mod 4-bit) |
| **Fotorezistor (LDR)** | Detecție acoperire cu degetul (reparare fisură) | `GPIO 36 (ADC1_CH0)` | Analog Input (`ADC_CHANNEL_0`) |
| **Senzor Ultrasonic HC-SR04 (TRIG)** | Declanșare impuls ultrasonic | `GPIO 19` | Digital Output |
| **Senzor Ultrasonic HC-SR04 (ECHO)** | Măsurare distanță mână (control temperatură) | `GPIO 18` | Digital Input cu întrerupere ISR (`ANYEDGE`) |
| **Accelerometru MPU6050** | Detecție scuturare placă (start, restart & deblocare vent) | Pini I2C impliciți (`SDA` / `SCL`) | I2C Master (`400 kHz`) + Mutex FreeRTOS |
| **Buzzer Pasiv** | Efecte sonore la pornirea jocului și la Game Over | `GPIO 5` | LEDC PWM (`LEDC_TIMER_0`, `CHANNEL_0`) |

*Notă hardware: Fotorezistorul este conectat într-un divizor rezistiv la `GPIO 36` (`ADC1_CHANNEL_0`), iar pragul de detecție a acoperirii cu degetul este calibrat la `PR_COVERED_THRESHOLD = 1200`. Afișajul LCD HD44780 este operat în modul paralel pe 4 biți pentru a economisi pini GPIO.*

---

## Cerințe și Mecanici Implementate

### 1. Stare Inițială și Meniu de Start (`start_task`)
La alimentarea plăcii, sistemul încarcă cel mai bun timp supraviețuit din memoria nevolatilă (**NVS**) și afișează ecranul principal (`REACTOR CORE` + `Best: XXs SHAKE!`), animând două turbine custom în colțurile ecranului. După o stabilizare inițială de `600 ms` la pornire (pentru a ignora mișcarea conectării cablului USB), jocul începe la scuturarea plăcii (`is_shaken(1.2f)`).

### 2. Controlul Temperaturii Miezului prin Senzor Ultrasonic
Măsurarea distanței rulează continuu într-un task FreeRTOS dedicat (`Ultrasonic.hpp`) asistat de o rutină de întrerupere hardware (`GPIO_INTR_ANYEDGE`):
- Temperatura pornește de la **`50%`**.
- **Mâna aproape (`< 10 cm`):** temperatura crește (`+14% / sec`).
- **Mâna departe (`> 20 cm` sau în afara razei):** temperatura scade (`-10% / sec`).
- Atingerea pragurilor **`0%`** (înghețarea reactorului) sau **`100%`** (topirea miezului) declanșează imediat starea `GAME_OVER`.

### 3. Evenimente Aleatorii și Rezolvarea Lor
Pe parcursul jocului, generatorul hardware de numere aleatorii (`esp_random()`) declanșează două tipuri de avarii cu timere individuale afișate pe rândul al doilea al LCD-ului:
- **Fisură în circuitul de apă (`WATER_DROP`):** Jucătorul trebuie să acopere fotorezistorul cu degetul (`ADC < 1200`) înainte ca timer-ul să ajungă la `0.0s`.
- **Ventilator blocat (`VENT_FRAME_1` / `VENT_FRAME_2`):** Jucătorul trebuie să scuture placa (`is_shaken(1.2f)`) pentru a debloca turbina înainte de expirarea timpului.

### 4. Progresia Dificultății pe 3 Stage-uri
Scorul este reprezentat de timpul total supraviețuit (în secunde), calculat cu precizie prin `esp_timer_get_time()` și integrare bazată pe `delta time` (`dt`):
- **Stage 1 (`0 – 19s`):** Durată evenimente `7.0s – 9.0s`, interval apariție `3.5s – 7.0s` (un singur eveniment activ la un moment dat).
- **Stage 2 (`20 – 44s`):** Durată evenimente `5.0s – 6.5s`, interval apariție `2.2s – 4.8s` (evenimentele se pot suprapune).
- **Stage 3 (`45s+`):** Durată evenimente `3.2s – 4.5s`, interval apariție `1.2s – 3.2s` (ritm alert, avarii simultane frecvente).

### 5. Notificări Audio prin LEDC PWM
Buzzer-ul pasiv conectat pe `GPIO 5` este pilotat hardware prin perifericul LEDC (rezoluție pe 10 biți, duty cycle 50%) pentru a genera două secvențe sonore distincte:
- **Pornire joc (`play_start_sound`):** Secvență ascendentă de pornire a reactorului (`523 Hz` $\rightarrow$ `659 Hz` $\rightarrow$ `1047 Hz`).
- **Game Over (`play_gameover_sound`):** Secvență descendentă de alarmă (`440 Hz` $\rightarrow$ `311 Hz` $\rightarrow$ `165 Hz`).

### 6. Persistența Recordului în NVS (`nvs_flash`)
La finalul fiecărei runde (`gameover_task`), timpul supraviețuit este comparat cu recordul salvat în namespace-ul `"reactor"` sub cheia `"best_sec"`. Dacă recordul este depășit, noua valoare este scrisă în flash (`nvs_commit`) și pe LCD apare mesajul `NEW BEST!`. Revinerea în meniul principal se face tot prin scuturarea plăcii (`is_shaken(1.2f)`).

---

## Funcționalități Bonus Implementate

- **Caractere Custom 8x5 pe LCD (CGRAM):** Supraîncărcare în clasa `LCD` care convertește direct matrice binare `8x5` (`0` și `1`) în caractere custom pentru animația turbinei și picătura de apă.
- **Arhitectură Multi-Task FreeRTOS:** Separarea completă a stărilor jocului (`start_task`, `playing_task`, `gameover_task`) și a achiziției de la senzori (`Ultrasonic`, `Accelerometer`) cu sincronizare thread-safe (mutex-uri, variabile atomice și task notifications).
- **Salvare Persistentă NVS:** Păstrarea scorului maxim între repornirile și deconectările plăcii ESP32.

---

## Materiale Suplimentare

### Schemă Circuit și Montaj
![Schema circuit](./img/schema.jpeg)
*Notă schemă: Componenta reprezentată printr-un simbol de LED în schema electrică corespunde, în montajul fizic, **fotorezistorului (LDR)** conectat la `GPIO 36` (`ADC1_CH0`).*
![Montaj asamblat](./img/montaj.jpeg)

### Demonstrație Video
În videoclipul de mai jos este prezentat circuitul asamblat și funcționarea completă a jocului **Reactor Core** (pornirea din meniu prin shake, controlul temperaturii cu senzorul ultrasonic, remedierea fisurii și a ventilatorului blocat, precum și salvarea scorului):

[**Urmăriți Demonstrația Video pe YouTube**](https://youtu.be/LINK_VIDEO_AICI)
