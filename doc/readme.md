# 1) Cel

* Odczyt mikrofonu **INMP441** po **I²S** (ESP32/Arduino, PlatformIO).
* Detekcja tonu \~**3340 Hz** algorytmem **Goertzla**.
* Sterowanie LED na **GPIO2** przy detekcji.

# 2) Sprzęt

**Wemos D1 mini ESP32 ↔ INMP441**

| INMP441  | GPIO (Wemos D1 mini ESP32) | Pin na płytce |
| -------- | -------------------------: | ------------- |
| VDD      |                        3V3 | 3V3           |
| GND      |                        GND | G             |
| SCK/BCLK |                         26 | D0            |
| WS/LRCL  |                         25 | D1            |
| SD/DOUT  |                         33 | D8            |
| L/R      |       GND=lewy / 3V3=prawy | —             |
| LED      |                          2 | wbudowana     |

> Alternatywa (z pierwotnego szkicu): BCLK=14, WS=15, SD=32.

# 3) Oprogramowanie

**PlatformIO `platformio.ini`**

```ini
[env:esp32dev]
platform = espressif32
board = wemos_d1_mini32
framework = arduino
monitor_speed = 115200
build_flags = -DCORE_DEBUG_LEVEL=1
```

# 4) Konfiguracja w kodzie (kluczowe stałe)

| Nazwa            |                Domyślnie | Znaczenie                               |
| ---------------- | -----------------------: | --------------------------------------- |
| `SAMPLE_RATE`    |                    48000 | Fs mikrofonu (INMP441 stabilnie 48 kHz) |
| `BLOCK_N`        |                     1024 | rozmiar bloku (rozdz. \~Fs/N ≈ 46.9 Hz) |
| `CHANNEL_FMT`    | `ONLY_LEFT`/`ONLY_RIGHT` | dobierz do L/R (GND=LEFT, 3V3=RIGHT)    |
| `TARGET_F`       |                   3340.0 | docelowa częstotliwość                  |
| `K`              |            round(N·f/Fs) | indeks bina Goertzla                    |
| `F_BIN`          |                   K·Fs/N | faktyczna częstotliwość analizowana     |
| `COEFF`          |             2·cos(2πK/N) | współczynnik rekursji                   |
| `MIN_MAG_ABS`    |                      2e8 | próg absolutny „mocy” tonu              |
| `RELATIVE_RATIO` |                      8.0 | próg względny vs średnia moc w bloku    |

# 5) Architektura/flow

1. **`i2s_init()`** – inicjuje I²S RX: 48 kHz, 32 bity, format I²S, piny BCLK/WS/SD; czyści DMA.
2. **`read_block()`** – pobiera **N** próbek `int32`, zrzuca do 24 bit (>> 8), konwertuje do `float`.
3. **`goertzel_power_and_total(total_power)`**

   * Okno Hann: $w[n]=0{.}5(1-\cos(2\pi n/(N-1)))$
   * Rekursja: $s[n]=x[n]+a\,s[n-1]-s[n-2]$, gdzie $a=2\cos(2\pi K/N)$
   * Po pętli:
     $\Re = s_{N-1}-s_{N-2}\cos\omega$, $\Im = s_{N-2}\sin\omega$, $|X_K|^2=\Re^2+\Im^2$
   * Zwraca $|X_K|^2$ oraz $\sum x^2$ (do wyzn. mocy średniej).
4. **`loop()`** – dla każdego bloku liczy `mag2` i `avg_power = total/N`;
   detekcja: `mag2 > MIN_MAG_ABS` **i** `mag2 > RELATIVE_RATIO * avg_power` → LED=ON.
5. **Debug** – co 100 bloków: `mag2`, `avg` i bit `detected`.

# 6) Uruchomienie (kroki)

1. Zmontuj wg tabeli z pkt 2 (sprawdź L/R ↔ `CHANNEL_FMT`).
2. Wgraj projekt (PlatformIO → Upload).
3. Otwórz Serial Monitor @115200; sprawdź log startowy z **Fs, N, K, F\_BIN**.
4. Podaj ton \~3340 Hz (generator/telefon). Obserwuj LED i logi.

# 7) Strojenie

* **Czułość**:

  * za dużo fałszywych wzbudzeń: zwiększ `RELATIVE_RATIO` (np. 10–15) i/lub `MIN_MAG_ABS`.
  * zbyt nieczuły: zmniejsz powyższe progi.
* **Selektywność**: zwiększ `BLOCK_N` (np. 2048) — kosztem latencji.
* **Dopasowanie częstotliwości**: sprawdź `F_BIN` (może ≠ 3340). Jeśli odchyłka jest zbyt duża, zmień `Fs` lub `N`, by K trafiał bliżej 3340, albo licz dwa biny (K i K±1) i bierz max.
* **Kanał**: jeśli cisza – odwróć `CHANNEL_FMT` (LEWY/ PRAWY) lub przełącz L/R na module.
* **Przesunięcie DC / saturacja**: okno Hann + 24→float zwykle wystarcza; unikaj przesteru akustycznego.

# 8) Testy/akceptacja

* **Test tonu**: 3340 Hz @ \~70 dB SPL w odległości 10–30 cm → LED zapala się ciągle; `mag2/avg_power` wyraźnie > `RELATIVE_RATIO`.
* **Test sąsiednich**: 3200 Hz lub 3500 Hz → LED nie świeci lub migocze sporadycznie (zależnie od progów).
* **Szum tła**: LED nie świeci w normalnym pomieszczeniu (bez tonu).

# 9) Typowe problemy

| Objaw               | Przyczyna                            | Rozwiązanie                                |
| ------------------- | ------------------------------------ | ------------------------------------------ |
| Same zera / cisza   | zły kanał (L/R), złe piny I²S        | sprawdź `CHANNEL_FMT`, okablowanie         |
| „Śmieci” w próbkach | błędny WS/BCLK lub złe piny          | weryfikuj 26/25/33, długość przewodów      |
| LED stale ON        | progi zbyt niskie, hałas, sprzężenia | podnieś progi, zwiększ `N`, oddal mikrofon |
| Brak reakcji na ton | progi zbyt wysokie, niecelny `F_BIN` | obniż progi, dopasuj `Fs/N`, użyj K±1      |

# 10) Modyfikacje (opcjonalne)

* **Inny ton**: ustaw `TARGET_F` i przebuduj; skontroluj `F_BIN`.
* **Wielotonowo**: licz Goertzla dla listy K (np. {K−1,K,K+1}) i bierz maksimum.
* **Wygładzanie**: uśredniaj `mag2` (EMA) + histereza na LED, by ograniczyć migotanie.
* **Akcja zamiast LED**: podmień `digitalWrite` na wywołanie/komendę (MQTT, UART, przerwanie itp.).

# 11) Bezpieczeństwo/uwagi

* INMP441 i ESP32 pracują na **3.3 V** (nie podawaj 5 V na sygnały).
* Zasilanie z USB bywa „brudne” – w razie artefaktów testuj z zasilaczem 3.3 V o niskich szumach.
