#include <Arduino.h>
#include "driver/i2s.h"

// ---- Parametry I2S / audio ----
static const i2s_port_t I2S_PORT = I2S_NUM_0;
static const int SAMPLE_RATE = 48000;        // INMP441 daje radę 48 kHz
static const int BLOCK_N     = 1024;         // rozdzielczość ~46.875 Hz
// Ustaw zgodnie z podłączeniem L/R. Jeśli L/R = GND -> LEFT, jeśli VDD -> RIGHT
static const i2s_channel_fmt_t CHANNEL_FMT = I2S_CHANNEL_FMT_ONLY_RIGHT;

// ---- Piny ----
// static const int PIN_I2S_BCLK = 14;   // BCLK
// static const int PIN_I2S_WS   = 15;   // LRCL/WS
// static const int PIN_I2S_SD   = 32;   // DOUT z INMP441
// static const int LED_PIN      = 2;    // wbudowana LED (GPIO2)

static const int PIN_I2S_BCLK = 26;  // BCLK
static const int PIN_I2S_WS   = 25;  // LRCL
static const int PIN_I2S_SD   = 33;  // DOUT
static const int LED_PIN      = 2;   // LED


// ---- Goertzel (3340 Hz) ----
static const float TARGET_F   = 820.0f;
// K klasycznego Goertzla (zaokrąglany do najbliższego „bina”)
static const int   K          = lroundf((BLOCK_N * TARGET_F) / SAMPLE_RATE);
// Rzeczywista częstotliwość analizowanego bina:
static const float F_BIN      = (float)K * SAMPLE_RATE / BLOCK_N;   // ~3328.125 Hz
static const float OMEGA      = 2.0f * (float)M_PI * (float)K / (float)BLOCK_N;
static const float COEFF      = 2.0f * cosf(OMEGA);

// Progi detekcji (do dostrojenia pod warunki akustyczne)
static const float MIN_MAG_ABS   = 2e8f;  // minimalna bezwzględna „moc” Goertzla
static const float RELATIVE_RATIO = 5000.0f; // wymagana przewaga nad mocą całkowitą/N

// Bufory
static int32_t i2s_buffer[BLOCK_N];   // surowe próbki (32-bit, mic ma 24-bit znaczących)
static float   work[BLOCK_N];         // bufor „float” do przetwarzania

void i2s_init()
{
  i2s_config_t i2s_config = {
    .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
    .sample_rate = SAMPLE_RATE,
    .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT, // ESP32 najstabilniej czyta 32 bity
    .channel_format = CHANNEL_FMT,
    .communication_format = I2S_COMM_FORMAT_STAND_I2S,
    .intr_alloc_flags = 0,
    .dma_buf_count = 4,
    .dma_buf_len = BLOCK_N, // liczba „ramek” w buforze DMA
    .use_apll = false,
    .tx_desc_auto_clear = false,
    .fixed_mclk = 0
  };


  i2s_pin_config_t pin_config = {
    .bck_io_num = PIN_I2S_BCLK,
    .ws_io_num = PIN_I2S_WS,
    .data_out_num = I2S_PIN_NO_CHANGE,
    .data_in_num = PIN_I2S_SD
  };

  esp_err_t err;
  err = i2s_driver_install(I2S_PORT, &i2s_config, 0, nullptr);
  if (err != ESP_OK) {
    Serial.printf("i2s_driver_install error: %d\n", err);
    while (1) delay(1000);
  }
  err = i2s_set_pin(I2S_PORT, &pin_config);
  if (err != ESP_OK) {
    Serial.printf("i2s_set_pin error: %d\n", err);
    while (1) delay(1000);
  }
  // INMP441: standard I2S, faza LRCK = left on WS low.
  i2s_zero_dma_buffer(I2S_PORT);
}

inline bool read_block()
{
  size_t bytes_read = 0;
  const size_t want_bytes = BLOCK_N * sizeof(int32_t);
  esp_err_t err = i2s_read(I2S_PORT, (void*)i2s_buffer, want_bytes, &bytes_read, portMAX_DELAY);
  if (err != ESP_OK || bytes_read != want_bytes) return false;

  // Konwersja: dane 24-bit są w 32-bit słowie (zwykle w starszych bitach). Przesuń do 24b -> 16..24b skali.
  for (int i = 0; i < BLOCK_N; ++i) {
    // wiele płytek: wartości zapisane jako signed 24-bit w starszych bitach słowa
    int32_t s = i2s_buffer[i] >> 8;  // zrzuć 8 najmłodszych bitów (przeniesienie 24b na 16..39)
    work[i] = (float)s;              // dalej pracujemy na float
  }
  return true;
}

inline float goertzel_power_and_total(float &total_power)
{
  // (opcjonalne) lekka „okienna” preemfaza – tu Hanning dla redukcji wycieków
  // Koszt minimalny przy 1024 próbkach.
  float s_prev = 0.0f, s_prev2 = 0.0f;
  total_power = 0.0f;

  for (int n = 0; n < BLOCK_N; ++n) {
    float w = 0.5f * (1.0f - cosf(2.0f * (float)M_PI * n / (BLOCK_N - 1))); // Hann
    float x = work[n] * w;
    total_power += x * x;

    float s = x + COEFF * s_prev - s_prev2;
    s_prev2 = s_prev;
    s_prev  = s;
  }
  float real_part = s_prev - s_prev2 * cosf(OMEGA);
  float imag_part = s_prev2 * sinf(OMEGA);
  float mag2 = real_part * real_part + imag_part * imag_part; // „moc” w binie K
  return mag2;
}

void setup()
{
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);
  Serial.begin(115200);
  delay(500);
  Serial.println("INMP441 + Goertzel 3340 Hz");

  i2s_init();
  Serial.printf("Fs=%d Hz, N=%d, K=%d, F_BIN=%.3f Hz\n", SAMPLE_RATE, BLOCK_N, K, F_BIN);
}

void loop()
{
  if (!read_block()) return;

  float total_power = 0.0f;
  float mag2 = goertzel_power_and_total(total_power);
  static int avg_det=0;

  // Kryterium: moc absolutna oraz przewaga nad mocą średnią („gęstością”) w bloku.
  float avg_power = total_power / BLOCK_N;
  bool detected = (mag2 > MIN_MAG_ABS) && (mag2 > RELATIVE_RATIO * avg_power);
  if(detected) ++avg_det; else --avg_det;
 
  if(avg_det>50) avg_det = 50;
  if(avg_det<0) avg_det = 0;


  digitalWrite(LED_PIN, avg_det>30 ? HIGH : LOW);

  // (debug) co 100 bloków wypisz wartości do strojenia progów
  static uint32_t c = 0;
  if ((c++ % 100) == 0) {
    Serial.printf("mag2=%.3e  avg=%.3e  detected=%d\n", mag2, avg_power, detected ? 1 : 0);
  }
}


