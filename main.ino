/*
 * ============================================================
 *  SISTEM PERINGATAN BANJIR DINI
 *  ESP32 + FreeRTOS + MQTT over TLS (shiftr.io)
 *  DHT22  |  HC-SR04  |  LED + Buzzer + Button
 *
 *  Update terakhir: nambahin kontrol threshold suhu & threshold
 *  jarak (TH1/TH2/TH3) langsung dari web, jadi ga perlu re-upload
 *  firmware tiap kali mau kalibrasi ulang. Logika inti (baca
 *  sensor, alarm, LED) masih sama persis kayak versi awal.
 *
 *  Ringkasan penambahan:
 *    - suhuThreshold: dulu hardcoded 25.0f, sekarang jadi variabel
 *      yang bisa diubah lewat topic banjir/threshold_suhu, dan
 *      device broadcast balik nilai aktifnya ke banjir/config_suhu
 *    - th1/th2/th3: sama ceritanya, dulu hardcoded 11.53/5.76/1.0
 *      di TaskUltrasonik, sekarang bisa diatur dari web lewat
 *      topic banjir/threshold, broadcast baliknya ke banjir/config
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
 *    APLIKASI: setiap perintah dari topic banjir/command, maupun
 *    banjir/threshold_suhu, maupun banjir/threshold wajib
 *    menyertakan COMMAND_TOKEN. Tanpa token yang cocok, perintah
 *    akan diabaikan.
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

/* Topic buat kontrol threshold suhu dari web */
const char* TOPIC_THRESHOLD_SUHU = "banjir/threshold_suhu"; // IN  : ubah threshold
const char* TOPIC_CONFIG_SUHU    = "banjir/config_suhu";    // OUT : broadcast nilai aktif

/* Topic buat kontrol threshold jarak (TH1/TH2/TH3) dari web */
const char* TOPIC_THRESHOLD = "banjir/threshold"; // IN  : ubah TH1/TH2/TH3
const char* TOPIC_CONFIG    = "banjir/config";     // OUT : broadcast nilai aktif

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

/* Threshold suhu, bisa diubah lewat MQTT. Default 25.0 disamakan
   sama nilai hardcoded lama biar perilaku alat ga berubah selama
   belum ada perintah baru dari web. */
volatile float suhuThreshold = 25.0f;

/* Flag buat kasih tau TaskMQTT kalau perlu publish ulang config
   suhu — dipicu pas threshold berubah, atau pas baru connect. */
volatile bool publishConfigSuhuFlag = true;

/* Threshold jarak (TH1/TH2/TH3), bisa diubah lewat MQTT. Default
   disamain sama literal lama di TaskUltrasonik biar perilaku alat
   ga berubah selama belum ada perintah baru dari web. */
volatile float th1 = 11.53f;
volatile float th2 = 5.76f;
volatile float th3 = 1.0f;

/* Sama kayak flag suhu di atas, tapi buat threshold jarak. */
volatile bool publishConfigJarakFlag = true;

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
   Payload: {"cmd":"mute","token":"..."}

   Topic  : banjir/threshold_suhu
   Payload: {"suhuTh":26.5,"token":"..."}

   Topic  : banjir/threshold
   Payload: {"th1":11.53,"th2":5.76,"th3":1.0,"token":"..."}
============================================================ */

void mqttCallback(char* topic, byte* payload, unsigned int length) {
  String topicStr = String(topic);

  /* Handler command mute/unmute */
  if (topicStr == TOPIC_COMMAND) {
    StaticJsonDocument<96> doc;
    DeserializationError err = deserializeJson(doc, payload, length);
    if (err) return;

    const char* cmd   = doc["cmd"];
    const char* token = doc["token"];
    if (!cmd || !token) return;

    if (strcmp(token, COMMAND_TOKEN) != 0) {
      Serial.println("[MQTT] Command ditolak: token salah!");
      return;
    }

    if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
      if (strcmp(cmd, "mute")   == 0) alarmMuted = true;
      if (strcmp(cmd, "unmute") == 0) alarmMuted = false;
      xSemaphoreGive(dataMutex);
    }
    return;
  }

  /* Handler ubah threshold suhu */
  if (topicStr == TOPIC_THRESHOLD_SUHU) {
    StaticJsonDocument<96> doc;
    DeserializationError err = deserializeJson(doc, payload, length);
    if (err) return;

    if (!doc.containsKey("suhuTh") || !doc.containsKey("token")) return;

    const char* token = doc["token"];
    if (strcmp(token, COMMAND_TOKEN) != 0) {
      Serial.println("[MQTT] Threshold suhu ditolak: token salah!");
      return;
    }

    float nilaiBaru = doc["suhuTh"];

    /* Validasi ringan: rentang wajar suhu ruangan/lapangan */
    if (nilaiBaru < 0.0f || nilaiBaru > 60.0f) {
      Serial.println("[MQTT] Threshold suhu ditolak: di luar rentang wajar.");
      return;
    }

    if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
      suhuThreshold        = nilaiBaru;
      publishConfigSuhuFlag = true; // minta TaskMQTT broadcast ulang
      xSemaphoreGive(dataMutex);
    }
    Serial.printf("[MQTT] Threshold suhu diperbarui: %.2f\n", nilaiBaru);
    return;
  }

  /* Handler ubah threshold jarak (TH1/TH2/TH3) */
  if (topicStr == TOPIC_THRESHOLD) {
    StaticJsonDocument<128> doc;
    DeserializationError err = deserializeJson(doc, payload, length);
    if (err) return;

    if (!doc.containsKey("th1") || !doc.containsKey("th2") ||
        !doc.containsKey("th3") || !doc.containsKey("token")) return;

    const char* token = doc["token"];
    if (strcmp(token, COMMAND_TOKEN) != 0) {
      Serial.println("[MQTT] Threshold jarak ditolak: token salah!");
      return;
    }

    float newTh1 = doc["th1"];
    float newTh2 = doc["th2"];
    float newTh3 = doc["th3"];

    /* Validasi: harus th1 > th2 > th3 > 0, dan th1 wajar (maks 400 cm) */
    if (!(newTh1 > newTh2 && newTh2 > newTh3 && newTh3 > 0.0f && newTh1 <= 400.0f)) {
      Serial.println("[MQTT] Threshold jarak ditolak: urutan/rentang tidak valid.");
      return;
    }

    if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
      th1 = newTh1;
      th2 = newTh2;
      th3 = newTh3;
      publishConfigJarakFlag = true; // minta TaskMQTT broadcast ulang
      xSemaphoreGive(dataMutex);
    }
    Serial.printf("[MQTT] Threshold jarak diperbarui: %.2f / %.2f / %.2f\n", newTh1, newTh2, newTh3);
    return;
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
      mqttClient.subscribe(TOPIC_THRESHOLD_SUHU);
      mqttClient.subscribe(TOPIC_THRESHOLD);

      if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
        publishConfigSuhuFlag  = true; // broadcast nilai saat ini setelah connect
        publishConfigJarakFlag = true; // sama, buat threshold jarak
        xSemaphoreGive(dataMutex);
      }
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
      /* Ambil salinan lokal th1/th2/th3 dari shared state */
      float ambang1, ambang2, ambang3;
      if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
        ambang1 = th1;
        ambang2 = th2;
        ambang3 = th3;
        xSemaphoreGive(dataMutex);
      }

      int level = 0;
      if      (baca > ambang1) level = 0;
      else if (baca > ambang2) level = 1;
      else if (baca > ambang3) level = 2;
      else                     level = 3;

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
    float ambangSuhu; // salinan lokal suhuThreshold

    if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
      temp       = suhu;
      level      = levelAir;
      muted      = alarmMuted;
      ambangSuhu = suhuThreshold;
      xSemaphoreGive(dataMutex);
    }

    /* Tombol mute/unmute fisik — toggle, non-blocking debounce */
    if (digitalRead(BUTTON) == LOW &&
        (millis() - lastButtonPress) > debounceDelay) {
      lastButtonPress = millis();
      if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
        alarmMuted = !alarmMuted;   
        muted = alarmMuted;         
        xSemaphoreGive(dataMutex);
      }
    }

    matikanSemua();
    bool active = false;

    /* Mode hujan kalau suhu di bawah threshold */
    if (temp < ambangSuhu) {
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
    /* Mode normal kalau suhu di atas/sama dengan threshold */
    else {
      if (level == 2) {
        digitalWrite(LED_KUNING, HIGH);
        active = true;
        if (!muted) digitalWrite(BUZZER, HIGH);
      }
      else if (level == 3) {
        digitalWrite(LED_MERAH, HIGH); 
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
    float ambangSuhu;
    bool  perluPublishCfg;
    float lokalTh1, lokalTh2, lokalTh3;
    bool  perluPublishJarak;

    if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
      temp            = suhu;
      dist            = jarak;
      level           = levelAir;
      active          = alarmActive;
      muted           = alarmMuted;
      ambangSuhu      = suhuThreshold;
      perluPublishCfg = publishConfigSuhuFlag;
      if (perluPublishCfg) publishConfigSuhuFlag = false;
      lokalTh1          = th1;
      lokalTh2          = th2;
      lokalTh3          = th3;
      perluPublishJarak = publishConfigJarakFlag;
      if (perluPublishJarak) publishConfigJarakFlag = false;
      xSemaphoreGive(dataMutex);
    }

    StaticJsonDocument<256> sensorDoc;
    sensorDoc["suhu"]   = serialized(String(temp, 1));
    sensorDoc["jarak"]  = serialized(String(dist, 2));
    sensorDoc["level"]  = level;
    sensorDoc["mode"]   = (temp < ambangSuhu) ? "HUJAN" : "NORMAL";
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

    /* Broadcast config suhu — pas baru connect atau abis diubah dari web */
    if (perluPublishCfg) {
      StaticJsonDocument<96> cfgDoc;
      cfgDoc["suhuTh"] = serialized(String(ambangSuhu, 2));
      char cfgBuf[96];
      serializeJson(cfgDoc, cfgBuf);
      mqttClient.publish(TOPIC_CONFIG_SUHU, cfgBuf, true);
    }

    /* Broadcast config jarak — sama ceritanya kayak config suhu di atas */
    if (perluPublishJarak) {
      StaticJsonDocument<128> cfgJarakDoc;
      cfgJarakDoc["th1"] = serialized(String(lokalTh1, 2));
      cfgJarakDoc["th2"] = serialized(String(lokalTh2, 2));
      cfgJarakDoc["th3"] = serialized(String(lokalTh3, 2));
      char cfgJarakBuf[128];
      serializeJson(cfgJarakDoc, cfgJarakBuf);
      mqttClient.publish(TOPIC_CONFIG, cfgJarakBuf, true);
    }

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
    float ambangSuhu;
    float lokalTh1, lokalTh2, lokalTh3;

    if (xSemaphoreTake(dataMutex, MUTEX_TIMEOUT) == pdTRUE) {
      temp       = suhu;
      dist       = jarak;
      level      = levelAir;
      active     = alarmActive;
      muted      = alarmMuted;
      ambangSuhu = suhuThreshold;
      lokalTh1   = th1;
      lokalTh2   = th2;
      lokalTh3   = th3;
      xSemaphoreGive(dataMutex);
    }

    Serial.println("--------------------------------");
    Serial.printf("Suhu        : %.1f °C\n",  temp);
    Serial.printf("Threshold T : %.2f °C\n",  ambangSuhu);
    Serial.printf("Jarak Air   : %.2f cm\n",  dist);
    Serial.printf("TH1/TH2/TH3 : %.2f / %.2f / %.2f\n", lokalTh1, lokalTh2, lokalTh3);
    Serial.printf("Level       : %d\n",        level);
    Serial.printf("Mode        : %s\n",        (temp < ambangSuhu) ? "HUJAN" : "NORMAL");
    Serial.printf("Alarm       : %s\n",        muted ? "MUTE" : (active ? "AKTIF" : "OFF"));
    Serial.printf("MQTT        : %s\n",        mqttClient.connected() ? "OK" : "DISCONNECT");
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
