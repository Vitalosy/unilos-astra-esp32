/*
 * Юнилос Астра-Дабл (ESP32) — Калибровочный и диагностический скетч
 *
 * БЕЗОПАСНЫЙ РЕЖИМ:
 *   Реле принудительно выключены (CALIBRATION_ONLY = true).
 *   Скетч раз в секунду выводит в Serial (115200):
 *     - напряжение на пине GPIO 34 (после делителя 10k/20k), мВ
 *     - восстановленное напряжение датчика MPX5050GP (Vout), В
 *     - расчётное давление в мбар и кПа
 *     - состояние тумблеров S2 (Ручн.) и S3 (Фаза)
 *
 * Подключение датчика MPX5050GP:
 *   Pin 1 = Vout -> делитель 10 кОм (сверху) / 20 кОм (на GND) + 100 нФ -> GPIO 34
 *   Pin 2 = GND  -> GND ESP32
 *   Pin 3 = Vs   -> +5 В
 */

#include <Arduino.h>

// --- ПИНЫ ESP32 ---
const uint8_t PIN_SENSOR    = 34; // ADC1 (совместим с Wi-Fi)
const uint8_t PIN_R_DIRECT  = 25; // Реле 1
const uint8_t PIN_R_REVERSE = 26; // Реле 2
const uint8_t PIN_SW_MANUAL = 18; // Тумблер "РУЧН." (INPUT_PULLUP)
const uint8_t PIN_SW_PHASE  = 19; // Тумблер "ФАЗА"  (INPUT_PULLUP)

const bool RELAY_ACTIVE_LOW = true;
const bool CALIBRATION_ONLY = true; // true = реле всегда выключены

// --- ПАРАМЕТРЫ ДАТЧИКА И ДЕЛИТЕЛЯ ---
const float VS        = 5.0f;  // Реальное питание датчика MPX5050GP, В (замерить мультиметром!)
const float DIV_RATIO = 1.5f;  // (10 кОм + 20 кОм) / 20 кОм = 1.5

void setRelay(uint8_t pin, bool on) {
  digitalWrite(pin, (on ^ RELAY_ACTIVE_LOW) ? HIGH : LOW);
}

void readSensor(float &vAdcMv, float &vSensorV, float &pMbar) {
  long sumMv = 0;
  const int SAMPLES = 32;
  for (int i = 0; i < SAMPLES; i++) {
    sumMv += analogReadMilliVolts(PIN_SENSOR);
    delay(2);
  }
  vAdcMv = sumMv / (float)SAMPLES;
  vSensorV = (vAdcMv / 1000.0f) * DIV_RATIO;
  // MPX5050GP: Vout = Vs * (0.018 * P_kPa + 0.04)  =>  P_kPa = (Vout/Vs - 0.04) / 0.018
  float pKPa = (vSensorV / VS - 0.04f) / 0.018f;
  pMbar = pKPa * 10.0f;
}

void setup() {
  Serial.begin(115200);
  delay(300);

  pinMode(PIN_R_DIRECT, OUTPUT);
  pinMode(PIN_R_REVERSE, OUTPUT);
  setRelay(PIN_R_DIRECT, false);
  setRelay(PIN_R_REVERSE, false);

  pinMode(PIN_SW_MANUAL, INPUT_PULLUP);
  pinMode(PIN_SW_PHASE, INPUT_PULLUP);

  analogSetPinAttenuation(PIN_SENSOR, ADC_11db);

  Serial.println();
  Serial.println("=== Unilos Astra-Double ESP32 Calibration ===");
  Serial.println("Relays locked OFF (CALIBRATION_ONLY = true).");
  Serial.println("Format: V_adc(mV) | V_sensor(V) | P(mbar) | P(kPa) | SW_MAN | SW_PHASE");
}

void loop() {
  static unsigned long lastLog = 0;
  if (millis() - lastLog >= 1000) {
    lastLog = millis();

    float vAdcMv = 0, vSensorV = 0, pMbar = 0;
    readSensor(vAdcMv, vSensorV, pMbar);

    bool manual = (digitalRead(PIN_SW_MANUAL) == LOW);
    bool phase2 = (digitalRead(PIN_SW_PHASE) == LOW);

    Serial.printf("V_adc=%6.1f mV | V_sens=%5.3f V | P=%6.1f mbar (%5.2f kPa) | MAN=%d | PHASE=%d\n",
                  vAdcMv, vSensorV, pMbar, pMbar / 10.0f, manual ? 1 : 0, phase2 ? 2 : 1);
  }
}
