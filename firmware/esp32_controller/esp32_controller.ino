/*
 * Юнилос Астра-Дабл 5–10 (самотёк) — Контроллер ESP32 v3 (датчик XGZP6847D I2C)
 *
 * Что нового в v3:
 *   - Цифровой датчик давления XGZP6847D (I2C 0x6D, 0–40 кПа, K=128, 3,3 В) — делитель не нужен!
 *     Пин 1=SCL (GPIO22), Пин 3=GND, Пин 4=VDD (3V3), Пин 5=SDA (GPIO21), подтяжки 4.7 кОм.
 *   - 2 реле (как в оригинале): R2 SPDT (OFF/NC=Прямая К1 fail-safe, ON/NO=Обратная К2), R1 (Авария).
 *   - Правильные фазы: >= 102 мбар -> Прямая (К1), <= 79 мбар -> Обратная (К2).
 *   - Таймер залипания фазы (тревога в Telegram, если Прямая > 4 ч или Обратная > 2 ч).
 *   - Опциональный аварийный поплавок на GPIO 32 (INPUT_PULLUP -> GND).
 *   - ArduinoOTA (обновление прошивки по Wi-Fi без вскрытия септика!).
 *   - Telegram в отдельной задаче FreeRTOS (Core 0) + Watchdog 10 с + автореконнект Wi-Fi.
 *
 * По умолчанию CALIBRATION_ONLY = true (реле всегда выключены до проверки на столе).
 */

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <ArduinoOTA.h>
#include <ESPAsyncWebServer.h>
#include <UniversalTelegramBot.h>
#include <ArduinoJson.h>
#include <esp_task_wdt.h>

#if __has_include("secrets.h")
  #include "secrets.h"
#else
  #include "secrets.example.h"
#endif

// --- БЕЗОПАСНОСТЬ ---
const bool CALIBRATION_ONLY = true; // true = реле OFF (тест и калибровка)

// --- ПИНЫ ---
const uint8_t PIN_I2C_SDA        = 21; // XGZP6847D Pin 5 (+ 4.7k -> 3V3)
const uint8_t PIN_I2C_SCL        = 22; // XGZP6847D Pin 1 (+ 4.7k -> 3V3)
const uint8_t PIN_RELAY_ALARM_R1 = 25; // Реле R1 (NO): Авария (кл. 24 + L3)
const uint8_t PIN_RELAY_PHASE_R2 = 26; // Реле R2 (SPDT): OFF(NC)=Прямая К1, ON(NO)=Обратная К2
const uint8_t PIN_FLOAT_BACKUP   = 32; // Опция: аварийный поплавок (замкнут на GND = авария)

const bool RELAY_ACTIVE_LOW      = true;
const bool ENABLE_FLOAT_BACKUP   = false; // true если подключён дублирующий поплавок

// --- ДАТЧИК XGZP6847D (0–40 кПа или 0–50 кПа -> K = 128) ---
uint8_t xgzpAddr = 0x6D; // автопроверка 0x6D и 0x58 в setup()
const float XGZP_K = 128.0f;

// --- ПОРОГИ ДАВЛЕНИЯ (мбар) ---
const float P_DIRECT_ON_MBAR      = 102.0f; // Рост -> Прямая (R2 OFF / NC)
const float P_REVERSE_ON_MBAR     =  79.0f; // Спад -> Обратная (R2 ON / NO)
const float P_ALARM_HIGH_ON_MBAR  = 148.0f; // Рост -> Авария переполнения
const float P_ALARM_HIGH_OFF_MBAR = 102.0f; // Спад -> Сброс аварии
const float P_ALARM_LOW_ON_MBAR   =  23.0f; // Нет давления / обрыв трубки
const float P_ALARM_LOW_OFF_MBAR  =  28.0f;
const bool  ENABLE_LOW_P_ALARM    = true;

// --- ТАЙМЕРЫ ---
const unsigned long PHASE_DEBOUNCE_MS = 5000;
const unsigned long ALARM_DEBOUNCE_MS = 5000;
const unsigned long LOWP_DEBOUNCE_MS  = 15000;
const unsigned long MAX_DIRECT_MS     = 4UL * 3600UL * 1000UL; // 4 часа -> тревога залипания
const unsigned long MAX_REVERSE_MS    = 2UL * 3600UL * 1000UL; // 2 часа -> тревога залипания
const unsigned long TG_REPEAT_MS      = 900000;                // 15 мин
const unsigned long WIFI_RETRY_MS     = 30000;

// --- СОСТОЯНИЕ ---
bool  isReverse = false;
bool  alarmHigh = false, alarmLow = false, alarmFloat = false, alarmStuck = false;
bool  sensorOk  = false;
float pressureMbar = 0.0f, sensorTempC = 0.0f;

unsigned long phaseStartedMs = 0, lastReadMs = 0, lastWifiMs = 0, lastTgMs = 0;
unsigned long phaseCondMs = 0, highCondMs = 0, lowCondMs = 0;

AsyncWebServer server(80);
WiFiClientSecure tlsClient;
UniversalTelegramBot bot(BOT_TOKEN, tlsClient);
QueueHandle_t tgQueue = nullptr;
struct TgMsg { char text[256]; };

void sendTg(const String &s) {
  if (!tgQueue) return;
  TgMsg m; strncpy(m.text, s.c_str(), sizeof(m.text) - 1); m.text[sizeof(m.text) - 1] = 0;
  xQueueSend(tgQueue, &m, 0);
}

void tgTask(void *) {
  TgMsg m;
  for (;;) {
    if (xQueueReceive(tgQueue, &m, pdMS_TO_TICKS(500)) == pdTRUE && WiFi.status() == WL_CONNECTED)
      bot.sendMessage(CHAT_ID, String(m.text), "");
  }
}

void setRelay(uint8_t pin, bool on) {
  if (CALIBRATION_ONLY) on = false;
  digitalWrite(pin, (on ^ RELAY_ACTIVE_LOW) ? HIGH : LOW);
}

bool readXGZP(float &pMbar, float &tempC) {
  Wire.beginTransmission(xgzpAddr);
  Wire.write(0x30);
  Wire.write(0x0A); // старт комбинированного замера (давление + температура)
  if (Wire.endTransmission() != 0) return false;

  for (int i = 0; i < 20; i++) {
    delay(5);
    Wire.beginTransmission(xgzpAddr);
    Wire.write(0x30);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(xgzpAddr, (uint8_t)1) == 1 && (Wire.read() & 0x08) == 0) break;
  }

  Wire.beginTransmission(xgzpAddr);
  Wire.write(0x06);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(xgzpAddr, (uint8_t)5) != 5) return false;

  uint32_t rawP = ((uint32_t)Wire.read() << 16) | ((uint32_t)Wire.read() << 8) | Wire.read();
  int16_t  rawT = ((int16_t)Wire.read() << 8) | Wire.read();

  int32_t signedP = (rawP & 0x800000) ? (int32_t)(rawP - 16777216UL) : (int32_t)rawP;
  pMbar = (signedP / XGZP_K) / 100.0f; // Па -> мбар
  if (pMbar < 0.0f) pMbar = 0.0f;
  tempC = rawT / 256.0f;
  return true;
}

const char INDEX_HTML[] PROGMEM = R"raw(
<!doctype html><html><head><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1">
<title>Астра-Дабл ESP32</title><style>
body{font-family:system-ui;background:#0f172a;color:#f8fafc;text-align:center;padding:20px}
.c{background:#1e293b;border-radius:12px;padding:20px;max-width:420px;margin:auto}
.v{font-size:32px;font-weight:700;margin:12px 0}.b{display:inline-block;padding:6px 14px;border-radius:16px;font-weight:700}
.d{background:#0284c7}.r{background:#0d9488}.a{background:#dc2626}.i{color:#94a3b8;font-size:14px;line-height:1.7}
</style><script>
setInterval(()=>fetch('/status').then(r=>r.json()).then(x=>{
  p.innerText=x.p+' мбар'; t.innerText=x.t+' °C'; ph.innerText=x.ph;
  pm.innerText=x.min+' мин'; cal.innerText=x.cal?'КАЛИБРОВКА (реле OFF)':'РАБОЧИЙ';
  st.className='b '+x.cls; st.innerText=x.st;
}).catch(()=>{}),2000);
</script></head><body><div class=c><h2>Юнилос Астра-Дабл v3</h2>
<div id=st class="b d">Старт...</div><div id=p class=v>--</div><div class=i>
Фаза: <b id=ph>--</b> (<span id=pm>0 мин</span>)<br>
Темп. датчика: <b id=t>--</b><br>Режим: <b id=cal>--</b>
</div></div></body></html>)raw";

void setup() {
  Serial.begin(115200);
  pinMode(PIN_RELAY_ALARM_R1, OUTPUT);
  pinMode(PIN_RELAY_PHASE_R2, OUTPUT);
  setRelay(PIN_RELAY_ALARM_R1, false);
  setRelay(PIN_RELAY_PHASE_R2, false);
  if (ENABLE_FLOAT_BACKUP) pinMode(PIN_FLOAT_BACKUP, INPUT_PULLUP);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.beginTransmission(0x6D);
  if (Wire.endTransmission() != 0) {
    Wire.beginTransmission(0x58);
    if (Wire.endTransmission() == 0) xgzpAddr = 0x58;
  }

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  ArduinoOTA.setHostname("astra-double-esp32");
  ArduinoOTA.begin();

  tlsClient.setInsecure();
  tgQueue = xQueueCreate(8, sizeof(TgMsg));
  xTaskCreatePinnedToCore(tgTask, "tg", 8192, nullptr, 1, nullptr, 0);

  server.on("/", HTTP_GET, [](AsyncWebServerRequest *req){ req->send_P(200, "text/html", INDEX_HTML); });
  server.on("/status", HTTP_GET, [](AsyncWebServerRequest *req){
    JsonDocument doc;
    doc["p"] = sensorOk ? String(pressureMbar, 1) : "ERR";
    doc["t"] = String(sensorTempC, 1);
    doc["ph"] = isReverse ? "Обратная (К2)" : "Прямая (К1)";
    doc["min"] = (millis() - phaseStartedMs) / 60000UL;
    doc["cal"] = CALIBRATION_ONLY;
    if (!sensorOk)       { doc["cls"]="a"; doc["st"]="ОШИБКА ДАТЧИКА I2C!"; }
    else if (alarmFloat) { doc["cls"]="a"; doc["st"]="АВАРИЯ: ПОПЛАВОК!"; }
    else if (alarmHigh)  { doc["cls"]="a"; doc["st"]="АВАРИЯ: ПЕРЕЛИВ!"; }
    else if (alarmLow)   { doc["cls"]="a"; doc["st"]="АВАРИЯ: НЕТ ДАВЛЕНИЯ!"; }
    else if (alarmStuck) { doc["cls"]="a"; doc["st"]="ЗАЛИПАНИЕ ФАЗЫ!"; }
    else                 { doc["cls"]=isReverse?"r":"d"; doc["st"]="НОРМА"; }
    String out; serializeJson(doc, out); req->send(200, "application/json", out);
  });
  server.begin();

  phaseStartedMs = millis();
  esp_task_wdt_config_t cfg = { .timeout_ms = 10000, .idle_core_mask = 0, .trigger_panic = true };
  esp_task_wdt_reconfigure(&cfg);
  esp_task_wdt_add(NULL);
  sendTg("Астра-Дабл ESP32 v3 запущен (I2C 0x" + String(xgzpAddr, HEX) + ")");
}

void loop() {
  esp_task_wdt_reset();
  ArduinoOTA.handle();
  unsigned long now = millis();

  if (now - lastWifiMs >= WIFI_RETRY_MS) {
    lastWifiMs = now;
    if (WiFi.status() != WL_CONNECTED) WiFi.reconnect();
  }

  if (now - lastReadMs >= 500) {
    lastReadMs = now;
    float p = 0, t = 0;
    if (readXGZP(p, t)) {
      pressureMbar = sensorOk ? (pressureMbar * 0.8f + p * 0.2f) : p;
      sensorTempC = t;
      sensorOk = true;
    } else {
      sensorOk = false;
      isReverse = false; // fail-safe: Прямая фаза при отказе датчика
    }
  }

  if (ENABLE_FLOAT_BACKUP) {
    bool f = (digitalRead(PIN_FLOAT_BACKUP) == LOW);
    if (f && !alarmFloat) { alarmFloat = true; lastTgMs = now; sendTg("АВАРИЯ! Сработал дублирующий поплавок!"); }
    else if (!f && alarmFloat) { alarmFloat = false; sendTg("Дублирующий поплавок в норме."); }
  }

  if (sensorOk) {
    bool wantSw = (!isReverse && pressureMbar <= P_REVERSE_ON_MBAR) || (isReverse && pressureMbar >= P_DIRECT_ON_MBAR);
    if (wantSw) {
      if (!phaseCondMs) phaseCondMs = now;
      if (now - phaseCondMs >= PHASE_DEBOUNCE_MS) {
        isReverse = !isReverse; phaseCondMs = 0; phaseStartedMs = now; alarmStuck = false;
      }
    } else phaseCondMs = 0;

    bool hiTr = (!alarmHigh && pressureMbar >= P_ALARM_HIGH_ON_MBAR) || (alarmHigh && pressureMbar <= P_ALARM_HIGH_OFF_MBAR);
    if (hiTr) {
      if (!highCondMs) highCondMs = now;
      if (now - highCondMs >= ALARM_DEBOUNCE_MS) {
        alarmHigh = !alarmHigh; highCondMs = 0;
        if (alarmHigh) { lastTgMs = now; sendTg("АВАРИЯ! Перелив: " + String(pressureMbar, 1) + " мбар"); }
        else sendTg("Перелив устранён: " + String(pressureMbar, 1) + " мбар");
      }
    } else highCondMs = 0;

    if (ENABLE_LOW_P_ALARM) {
      bool loTr = (!alarmLow && pressureMbar < P_ALARM_LOW_ON_MBAR) || (alarmLow && pressureMbar >= P_ALARM_LOW_OFF_MBAR);
      if (loTr) {
        if (!lowCondMs) lowCondMs = now;
        if (now - lowCondMs >= LOWP_DEBOUNCE_MS) {
          alarmLow = !alarmLow; lowCondMs = 0;
          if (alarmLow) { lastTgMs = now; sendTg("АВАРИЯ! Нет давления (<23 мбар): " + String(pressureMbar, 1)); }
          else sendTg("Давление восстановлено: " + String(pressureMbar, 1) + " мбар");
        }
      } else lowCondMs = 0;
    }

    unsigned long limit = isReverse ? MAX_REVERSE_MS : MAX_DIRECT_MS;
    if (!alarmStuck && (now - phaseStartedMs >= limit)) {
      alarmStuck = true; lastTgMs = now;
      sendTg(String("ВНИМАНИЕ! Залипла ") + (isReverse ? "Обратная (>2ч)" : "Прямая (>4ч)") + " фаза!");
    }
  }

  bool anyAlarm = !sensorOk || alarmFloat || alarmHigh || alarmLow;
  if ((anyAlarm || alarmStuck) && (now - lastTgMs >= TG_REPEAT_MS)) {
    lastTgMs = now;
    sendTg("НАПОМИНАНИЕ: авария активна! P=" + String(pressureMbar, 1) + " мбар");
  }

  setRelay(PIN_RELAY_PHASE_R2, isReverse);
  setRelay(PIN_RELAY_ALARM_R1, anyAlarm);
}
