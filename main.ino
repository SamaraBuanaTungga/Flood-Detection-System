/*
 * ============================================================
 *  SISTEM PERINGATAN BANJIR DINI
 *  ESP32 + FreeRTOS + MQTT over TLS (shiftr.io)
 *  DHT22  |  HC-SR04  |  LED + Buzzer + Button
 * ============================================================
 *
 *  Library yang diperlukan (install via Arduino Library Manager):
 *    - DHT sensor library  (Adafruit)
 *    - Adafruit Unified Sensor
 *    - PubSubClient          (Nick O'Leary)
 *    - WiFiClientSecure      (built-in ESP32 core)
 *    - ArduinoJson           (Benoit Blanchon)
 *
 *  CATATAN KEAMANAN:
 *    Channel TLS ke shiftr.io tetap dipakai (port 8883), tapi
 *    verifikasi sertifikat di-skip (setInsecure()) — sama seperti
 *    kode asli. Karena itu, keamanan tambahan dipindah ke LAPISAN
 *    APLIKASI: setiap perintah dari topic banjir/command wajib
 *    menyertakan COMMAND_TOKEN. Tanpa token yang cocok, perintah
 *    mute/unmute akan diabaikan — ini mencegah orang lain yang
 *    kebetulan tahu broker/topic untuk mengirim command palsu.
 * ============================================================
 */

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <DHT.h>
#include <ArduinoJson.h>

/* ============================================================
   PIN DEFINITIONS
============================================================ */

#define DHTPIN      4
#define DHTTYPE     DHT22

#define TRIG_PIN    5
#define ECHO_PIN    18

#define LED_HIJAU   19
#define LED_KUNING  21
#define LED_MERAH   22

#define BUZZER      23
#define BUTTON      27

/* ============================================================
   WiFi CREDENTIALS
============================================================ */

const char* WIFI_SSID     = "vivo 1915";
const char* WIFI_PASSWORD = "28082004";

/* ============================================================
   MQTT — shiftr.io
============================================================ */

const char* MQTT_HOST     = "tugas-sam.cloud.shiftr.io";
const int   MQTT_PORT     = 8883;
const char* MQTT_USER     = "tugas-sam";
const char* MQTT_PASS     = "hAbkxRaWAGqvp4W4";
const char* MQTT_CLIENT   = "esp32-banjir-01";

const char* TOPIC_SENSOR  = "banjir/sensor";
const char* TOPIC_STATUS  = "banjir/status";
const char* TOPIC_COMMAND = "banjir/command";

/* ============================================================
   KEAMANAN LAPISAN APLIKASI (pengganti verifikasi sertifikat)
   Ganti token ini dengan string acak milikmu sendiri.
============================================================ */

#define COMMAND_TOKEN "Bnjr2026!x9Qz"

/* ============================================================
   OBJECTS
============================================================ */

DHT              dht(DHTPIN, DHTTYPE);
WiFiClientSecure secureClient;
PubSubClient     mqttClient(secureClient);

/* ============================================================
   SHARED STATE — dilindungi mutex
============================================================ */

volatile float suhu      = 0.0;
volatile float jarak     = 0.0;
volatile int   levelAir  = 0;

volatile bool alarmMuted  = false;
volatile bool alarmActive = false;

SemaphoreHandle_t dataMutex;

/* Timeout mutex: mencegah task freeze permanen jika terjadi deadlock */
#define MUTEX_TIMEOUT pdMS_TO_TICKS(200)

/* ============================================================
   HELPER: baca jarak HC-SR04
============================================================ */

float bacaJarak() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  long duration = pulseIn(ECHO_PIN, HIGH, 30000);
  if (duration == 0) return -1.0f;

  float hasil = (duration * 0.0343f / 2.0f) + 0.3f;
  return hasil;
}

/* ============================================================
   HELPER: matikan semua output
============================================================ */

void matikanSemua() {
  digitalWrite(LED_HIJAU,  LOW);
  digitalWrite(LED_KUNING, LOW);
  digitalWrite(LED_MERAH,  LOW);
  digitalWrite(BUZZER,     LOW);
}

/* ============================================================
   MQTT: callback pesan masuk dari web
   Topic  : banjir/command
   Payload: {"cmd":"mute","token":"ubah-token-rahasia-123"}
============================================================ */

void mqttCallback(char* topic, byte* payload, unsigned int length) {
  if (String(topic) != TOPIC_COMMAND) return;

  StaticJsonDocument<96> doc;
  DeserializationError err = deserializeJson(doc, payload, length);
  if (err) return;

  const char* cmd   = doc["cmd"];
  const char* token = doc["token"];
  if (!cmd || !token) return;

  /* Validasi token — pengganti cek sertifikat */
  if (strcmp(token, COMMAND_TOKEN) != 0) {
    Serial.println("[MQTT] Command ditolak: token salah!");
    return;
  }

  if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
    if (strcmp(cmd, "mute")   == 0) alarmMuted = true;
    if (strcmp(cmd, "unmute") == 0) alarmMuted = false;
    xSemaphoreGive(dataMutex);
  }
}

/* ============================================================
   MQTT: reconnect (dipanggil dari TaskMQTT)
============================================================ */

void mqttReconnect() {
  while (!mqttClient.connected()) {
    /* Pastikan WiFi hidup dulu sebelum coba MQTT */
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("[WiFi] Terputus, reconnect...");
      WiFi.reconnect();
      vTaskDelay(pdMS_TO_TICKS(2000));
      continue;
    }

    Serial.print("[MQTT] Connecting... ");
    if (mqttClient.connect(MQTT_CLIENT, MQTT_USER, MQTT_PASS)) {
      Serial.println("connected.");
      mqttClient.subscribe(TOPIC_COMMAND);
    } else {
      Serial.printf("failed, rc=%d. Retry in 5s\n", mqttClient.state());
      vTaskDelay(pdMS_TO_TICKS(5000));
    }
  }
}

/* ============================================================
   TASK: DHT22 — Core 1
============================================================ */

void TaskDHT(void* pvParameters) {
  while (1) {
    float baca = dht.readTemperature();
    if (!isnan(baca)) {
      baca -= 0.4f;
      if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
        suhu = baca;
        xSemaphoreGive(dataMutex);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(2000));
  }
}

/* ============================================================
   TASK: HC-SR04 — Core 1
============================================================ */

void TaskUltrasonik(void* pvParameters) {
  while (1) {
    float baca = bacaJarak();
    if (baca >= 0) {
      int level = 0;
      if      (baca > 11.53f) level = 0;
      else if (baca > 5.76f)  level = 1;
      else if (baca > 1.0f)   level = 2;
      else                    level = 3;

      if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
        jarak    = baca;
        levelAir = level;
        xSemaphoreGive(dataMutex);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

/* ============================================================
   TASK: Alarm + LED — Core 0
   Debounce tombol dibuat non-blocking (pakai millis)
   supaya task ini tidak "freeze" 250ms setiap tombol ditekan.
============================================================ */

void TaskAlarm(void* pvParameters) {
  unsigned long lastButtonPress = 0;
  const unsigned long debounceDelay = 250;

  while (1) {
    float temp;
    int   level;
    bool  muted;

    if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
      temp  = suhu;
      level = levelAir;
      muted = alarmMuted;
      xSemaphoreGive(dataMutex);
    }

    /* Tombol mute fisik — non-blocking debounce */
    if (digitalRead(BUTTON) == LOW &&
        (millis() - lastButtonPress) > debounceDelay) {
      lastButtonPress = millis();
      if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
        alarmMuted = true;
        xSemaphoreGive(dataMutex);
      }
      muted = true;
    }

    matikanSemua();
    bool active = false;

    /* ===== MODE HUJAN (suhu < 25°C) ===== */
    if (temp < 25.0f) {
      if (level == 1) {
        digitalWrite(LED_HIJAU, HIGH);
      }
      else if (level == 2) {
        digitalWrite(LED_HIJAU,  HIGH);
        digitalWrite(LED_KUNING, HIGH);
      }
      else if (level == 3) {
        digitalWrite(LED_HIJAU,  HIGH);
        digitalWrite(LED_KUNING, HIGH);
        digitalWrite(LED_MERAH,  HIGH);
        active = true;
        if (!muted) digitalWrite(BUZZER, HIGH);
      }
    }
    /* ===== MODE NORMAL (suhu >= 25°C) ===== */
    else {
      if (level == 2) {
        digitalWrite(LED_KUNING, HIGH);
        active = true;
        if (!muted) digitalWrite(BUZZER, HIGH);
      }
    }

    if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
      alarmActive = active;
      if (!active) alarmMuted = false;
      xSemaphoreGive(dataMutex);
    }

    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

/* ============================================================
   TASK: MQTT publish + loop — Core 0
============================================================ */

void TaskMQTT(void* pvParameters) {
  while (WiFi.status() != WL_CONNECTED) {
    vTaskDelay(pdMS_TO_TICKS(500));
  }

  WiFi.setSleep(false);          // koneksi lebih stabil & responsif untuk MQTT
  secureClient.setInsecure();    // TLS tanpa verifikasi CA (sesuai kode asli)
  mqttClient.setServer(MQTT_HOST, MQTT_PORT);
  mqttClient.setCallback(mqttCallback);
  mqttClient.setKeepAlive(30);
  mqttClient.setBufferSize(512);

  while (1) {
    if (!mqttClient.connected()) mqttReconnect();
    mqttClient.loop();

    float temp, dist;
    int   level;
    bool  active, muted;

    if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
      temp   = suhu;
      dist   = jarak;
      level  = levelAir;
      active = alarmActive;
      muted  = alarmMuted;
      xSemaphoreGive(dataMutex);
    }

    StaticJsonDocument<256> sensorDoc;
    sensorDoc["suhu"]   = serialized(String(temp, 1));
    sensorDoc["jarak"]  = serialized(String(dist, 2));
    sensorDoc["level"]  = level;
    sensorDoc["mode"]   = (temp < 25.0f) ? "HUJAN" : "NORMAL";
    sensorDoc["ts"]     = millis();

    char sensorBuf[256];
    serializeJson(sensorDoc, sensorBuf);
    mqttClient.publish(TOPIC_SENSOR, sensorBuf, true);

    StaticJsonDocument<128> statusDoc;
    const char* alarmStr = muted ? "MUTE" : (active ? "AKTIF" : "OFF");
    statusDoc["alarm"]  = alarmStr;
    statusDoc["active"] = active;
    statusDoc["muted"]  = muted;

    char statusBuf[128];
    serializeJson(statusDoc, statusBuf);
    mqttClient.publish(TOPIC_STATUS, statusBuf, true);

    vTaskDelay(pdMS_TO_TICKS(2000));
  }
}

/* ============================================================
   TASK: Serial monitor — Core 0
============================================================ */

void TaskSerial(void* pvParameters) {
  while (1) {
    float temp, dist;
    int   level;
    bool  active, muted;

    if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
      temp   = suhu;
      dist   = jarak;
      level  = levelAir;
      active = alarmActive;
      muted  = alarmMuted;
      xSemaphoreGive(dataMutex);
    }

    Serial.println("--------------------------------");
    Serial.printf("Suhu      : %.1f °C\n",  temp);
    Serial.printf("Jarak Air : %.2f cm\n",  dist);
    Serial.printf("Level     : %d\n",        level);
    Serial.printf("Mode      : %s\n",        (temp < 25.0f) ? "HUJAN" : "NORMAL");
    Serial.printf("Alarm     : %s\n",        muted ? "MUTE" : (active ? "AKTIF" : "OFF"));
    Serial.printf("MQTT      : %s\n",        mqttClient.connected() ? "OK" : "DISCONNECT");
    Serial.println("--------------------------------");

    vTaskDelay(pdMS_TO_TICKS(2000));
  }
}

/* ============================================================
   SETUP
============================================================ */

void setup() {
  Serial.begin(115200);

  dht.begin();
  pinMode(TRIG_PIN,    OUTPUT);
  pinMode(ECHO_PIN,    INPUT);
  pinMode(LED_HIJAU,   OUTPUT);
  pinMode(LED_KUNING,  OUTPUT);
  pinMode(LED_MERAH,   OUTPUT);
  pinMode(BUZZER,      OUTPUT);
  pinMode(BUTTON,      INPUT_PULLUP);
  matikanSemua();

  dataMutex = xSemaphoreCreateMutex();

  Serial.printf("\n[WiFi] Connecting to %s", WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.printf("\n[WiFi] Connected! IP: %s\n", WiFi.localIP().toString().c_str());

  Serial.println("====================================");
  Serial.println(" SISTEM PERINGATAN BANJIR DINI");
  Serial.println(" FreeRTOS + MQTT TLS");
  Serial.println("====================================");

  xTaskCreatePinnedToCore(TaskDHT,        "TaskDHT",        4096, NULL, 1, NULL, 1);
  xTaskCreatePinnedToCore(TaskUltrasonik, "TaskUltrasonik", 4096, NULL, 1, NULL, 1);

  xTaskCreatePinnedToCore(TaskAlarm,  "TaskAlarm",  4096, NULL, 2, NULL, 0);
  xTaskCreatePinnedToCore(TaskMQTT,   "TaskMQTT",   8192, NULL, 1, NULL, 0);
  xTaskCreatePinnedToCore(TaskSerial, "TaskSerial", 4096, NULL, 1, NULL, 0);
}

void loop() {
  /* Tidak digunakan — semua dihandle FreeRTOS */
}