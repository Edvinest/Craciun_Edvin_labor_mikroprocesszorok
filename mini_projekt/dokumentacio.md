# Tetris játékkonzol STM32F446ZE mikrokontrolleren

## 1. Bevezetés és a projekt célja
A projekt célja egy klasszikus, játszható Tetris játék megvalósítása **STM32F446ZE (Nucleo-144)** fejlesztőkártyán, C nyelven, a STM32 HAL könyvtár segítségével. A játék minden alapvető funkciót tud: a 7 féle klasszikus elem (tetrominó) véletlenszerű generálását, mozgatását, forgatását, gyors leejtését (hard drop), a megtelt sorok törlését, a pontszámítást és a szintekkel együtt gyorsuló esési sebességet. Emellett a játékélményt a klasszikus Tetris dallam (*Korobeiniki*) és különböző hangeffektek dobják fel.

A tervezésnél fontos szempont volt, hogy a program **nem-blokkoló (non-blocking)** módon működjön: a kijelző frissítése, a zene lejátszása, a gombok kezelése és az elemek esése párhuzamosan, egymás megakasztása nélkül fusson.

---

## 2. Felhasznált hardverek és bekötés

A rendszer az alábbi komponensekből épül fel:

* **Mikrokontroller:** STM32F446ZET6 (NUCLEO-F446ZE fejlesztőpanel)
* **Kijelző:** 0.96"-os, 128×64 pixeles SSD1306 OLED kijelző (I2C kommunikációval)
* **Irányítás (balra/jobbra):** 2 tengelyes analóg joystick modul
* **Akciógombok:** 3 darab nyomógomb (forgatás, leejtés, szünet)
* **Hangjelző:** Passzív piezo buzzer

### Lábkiosztás (Pinout) táblázat

| Periféria / Funkció | STM32 Láb | Nucleo csatlakozó | Működési mód / Megjegyzés |
| :--- | :--- | :--- | :--- |
| **OLED SCL** | `PB8` | Zio (D15) | `I2C1_SCL` (400 kHz Fast Mode) |
| **OLED SDA** | `PB9` | Zio (D14) | `I2C1_SDA` |
| **Joystick X-tengely** | `PA3` | Zio (A0) | `ADC1_IN3` (12 bites analóg bemenet) |
| **Forgatás gomb** | `PE2` | CN9 / CN11 | Bemenet belső felhúzó ellenállással (`Pull-up`) |
| **Leejtés (Hard Drop) gomb** | `PE4` | CN9 / CN11 | Bemenet belső felhúzó ellenállással (`Pull-up`) |
| **Szünet (Pause) gomb** | `PE5` | CN9 / CN11 | Bemenet belső felhúzó ellenállással (`Pull-up`) |
| **Buzzer (hangszóró)** | `PA6` | Zio (D12) | `TIM3_CH1` PWM kimenet |
| **Visszajelző LED** | `PB14` | Alaplapi LD3 | Gombnyomás visszajelzése |

*Megjegyzés a tápellátáshoz és a földeléshez:* A joystick és az OLED kijelző `3.3V`-ról működik, és minden periféria közös `GND`-re van kötve a fejlesztőpanellel, hogy a jelszintek stabilak maradjanak.

---

## 3. A perifériák és az időzítők konfigurálása (CubeMX)

A rendszer órajele **180 MHz**-re van beállítva a külső órajelforrásról (HSE Bypass + PLL). Ebből az APB1 busz időzítői **90 MHz**-es órajelet kapnak, ami alapján az alábbi hardveres perifériákat állítottuk be:

1. **I2C1 (`PB8`, `PB9`):**
   A kijelző gyors frissítéséhez **400 kHz**-es (Fast Mode) sebességet használunk. Így a teljes 1024 bájtos képernyőpuffer átküldése mindössze néhány milliszekundumot vesz igénybe, és nem szaggat a játék.
2. **TIM2 (Gravitációs időzítő):**
   Ez a timer felel azért, hogy az elemek automatikusan essenek lefelé.
   * Prescaler: `8999` (így a számláló $90\text{ MHz} / 9000 = 10\text{ kHz}$-en, azaz $0.1\text{ ms}$-onként lép egyet).
   * Period (ARR): induláskor `4999`, ami pontosan **500 ms**-os (fél másodperces) esési ütemet ad. Szintlépéskor ezt az értéket csökkentjük, így egyre gyorsabban esnek az elemek.
3. **TIM3 (PWM hanggenerátor a buzzerhez):**
   * Prescaler: `89` (így a timer pontosan **1 MHz**-en jár).
   * A hangmagasság (frekvencia) beállításához dinamikusan változtatjuk az `ARR` (Auto-Reload) regisztert a $\text{ARR} = \frac{1\,000\,000}{f} - 1$ képlet alapján, a kitöltési tényezőt (Pulse) pedig mindig az `ARR` felére (50%-os négyszögjelre) állítjuk.
4. **ADC1 (`PA3`):**
   12 bites felbontásban olvassa a joystick feszültségét ($0 \dots 4095$ közötti érték). Középállásban az érték $\approx 2048$ körül van; $1100$ alatt balra, $3000$ felett jobbra mozdul az elem.

---

## 4. A szoftver felépítése

A kódot átlátható, moduláris szerkezetbe szerveztük, hogy a CubeMX által generált fájlok ne keveredjenek a játéklogikával:

* **`main.c`:** Inicializálja a hardvert, elindítja a játékot a `Tetris_Init()` hívással, majd a végtelen ciklusban folyamatosan futtatja a `Tetris_Loop()` függvényt. Itt található a `TIM2` megszakításkezelő callbackje is (`HAL_TIM_PeriodElapsedCallback`).
* **`tetris.h` és `tetris.c`:** Tartalmazza a teljes játéklogikát, a pályát (`20` sor $\times$ `10` oszlop), az ütközésvizsgálatot, a kijelzőre rajzolást és a zenelejátszót.
* **`OLED.h`, `OLED.c`, `OLED_fonts.c`:** Az SSD1306 kijelző meghajtója, amely a memóriában tartja a képernyő tartalmát (`OLED_Buffer`), és az `OLED_UpdateScreen()` hívásakor küldi ki I2C-n.

### Főbb megoldások a kódban

#### Álló (Portrait) képernyő-leképezés
Az SSD1306 kijelző alapból fekvő (`128 × 64` pixeles), viszont a Tetris sokkal jobban játszható álló nézetben (`64 × 128` pixel). Ezt szoftveresen oldottuk meg a `Draw_PortraitRect()` segédfüggvénnyel, amely 90 fokkal elforgatja a koordinátákat:
* A `10` oszlopos és `20` soros játéktér minden egyes kockája `5 × 5` pixeles (1 pixeles térközzel, tehát `6 × 6`-os rácsban), így pontosan kitölti a `60 × 120` pixeles keretet.
* A képernyő tetején egy vékony csík jelzi az aktuális pontszám előrehaladását, *Game Over* és *Paused* állapotban pedig szöveges kijelzés jelenik meg.

#### Tetrominók tárolása és ütközésvizsgálat
Mind a 7 elem és azok 4 elforgatott állapota egyetlen `4 × 4`-es bitmaszkban (`uint16_t`) van eltárolva a `SHAPES[7][4]` tömbben. Mielőtt bármilyen mozgás vagy forgatás megtörténne, a `Check_Collision()` függvény ellenőrzi, hogy az elem új pozíciója kilógna-e a pályáról, vagy ütközne-e már lerakott kockákkal.

#### Pergésmentesített (debounce) gombkezelés
A nyomógombok belső felhúzó ellenállással (`GPIO_PULLUP`) működnek, lenyomáskor pedig a földre (`GND`) húzzák a lábat. A `Tetris_Loop()` 30 ms-onként mintavételezi a gombok állapotát, és élérzékeléssel (csak a `HIGH -> LOW` átmenetre) reagál, így egy gombnyomás pontosan egy forgatást vagy leejtést vált ki.

#### Nem-blokkoló Tetris zene és hangeffektek
A `Buzzer_Update()` függvény `HAL_GetTick()` időbélyegek alapján lépteti a *Korobeiniki* dallam hangjegyeit a háttérben anélkül, hogy `HAL_Delay()`-jel megállítaná a játékot. Hangjegyek között egy rövid, 25 ms-os szünetet hagy, hogy az egymás utáni azonos hangok is szépen elkülönüljenek. Gombnyomáskor vagy sortörléskor a hangeffekt (`Buzzer_PlaySFX`) ideiglenesen átveszi a hangszórót, majd utána folytatódik a dallam.

---

## 5. Irányítás és játékmenet

* **Balra / Jobbra mozgatás:** A joystick balra vagy jobbra döntésével (110 ms-os ismétlési ütemmel, hogy könnyen lehessen pontosan pozicionálni).
* **Forgatás (`PE2` gomb):** Az aktuális elem 90 fokos elforgatása az óramutató járásával megegyező irányba.
* **Azonnali leejtés (`PE4` gomb):** Az elem azonnal a pálya aljára esik és rögzül, amiért bónuszpont jár.
* **Szünet (`PE5` gomb):** Megállítja az esést és elnémítja a zenét.
* **Újrakezdés:** *Game Over* képernyőn bármelyik gomb megnyomásával új játék indul.

### Pontozás
* **1 sor törlése:** $100 \times \text{szint}$ pont
* **2 sor törlése:** $300 \times \text{szint}$ pont
* **3 sor törlése:** $500 \times \text{szint}$ pont
* **4 sor (Tetris) törlése:** $800 \times \text{szint}$ pont
* Minden 5 törölt sor után a játék szintet lép, és gyorsul az elemek esése.

---

## 6. Fejlesztés közbeni tapasztalatok és hibakeresés
A projekt összerakása során több gyakorlati hardveres-szoftveres buktatót is meg kellett oldani:
* **ADC egyszeri konverzió:** Mivel a CubeMX alapból kikapcsolva hagyta a folyamatos konverziót (`ContinuousConvMode = DISABLE`), a joystick csak induláskor olvasódott be. Ezt a főciklusban történő kézi indítással (`HAL_ADC_Start` + `HAL_ADC_PollForConversion`) oldottuk meg.
* **Buzzer lábkiosztás és timer számláló:** A PWM kimenetet a `PA6` lábra igazítottuk, és frekvenciaváltáskor nulláztuk a `TIM3` számlálóját (`__HAL_TIM_SET_COUNTER`), hogy a számláló ne fusson túl az új `ARR` értéken.
* **Nyomógombok közös földelése:** A külső nyomógombok megbízható működéséhez elengedhetetlen volt a közös `GND` bekötése és a belső felhúzó ellenállások (`GPIO_PULLUP`) engedélyezése, hogy elkerüljük a lebegő lábak miatti téves jelzéseket.