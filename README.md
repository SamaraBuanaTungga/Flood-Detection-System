# README: Sistem Peringatan Banjir Dini (FloodWatch)
### Tugas Besar / Ujian Akhir Semester (UAS) - Mikrokontroler Semester 6

Sistem Peringatan Banjir Dini (**FloodWatch**) adalah solusi Internet of Things (IoT) berbasis **ESP32** dan **FreeRTOS** yang dirancang untuk memantau level ketinggian air dan kondisi lingkungan (suhu & kelembaban) secara *real-time*. Sistem ini mengintegrasikan sensor fisik, kendali aktuator lokal, dan antarmuka web interaktif melalui protokol komunikasi **MQTT over TLS/WebSockets**.

---

## 🔍 1. Arsitektur Sistem & Spesifikasi Perangkat

Sistem dirancang dengan arsitektur hibrida yang memisahkan beban komputasi lokal (*edge computing*) menggunakan fitur *multi-core* ESP32, dengan visualisasi dan kendali jarak jauh pada sisi klien (*web interface*).

### 🛠️ Komponen Perangkat Keras (Hardware)
* **Mikrokontroler:** ESP32 NodeMCU (Dual-Core Tensilica Xtensa 32-bit).
* **Sensor Jarak:** HC-SR04 (Ultrasonik) untuk mengukur tingkat ketinggian permukaan air.
* **Sensor Lingkungan:** DHT22 (AM2302) untuk mengukur suhu dan kelembaban udara.
* **Aktuator Output:**
    * LED Hijau (Indikator Waspada / Level 1).
    * LED Kuning (Indikator Siaga / Level 2).
    * LED Merah (Indikator Bahaya / Level 3).
    * Active Buzzer (Alarm Audio Kondisi Kritis/Bahaya).
* **Aktuator Input:** Push Button (Fisik) untuk fitur *Mute/Unmute* alarm lokal.

### 🌐 Protokol Komunikasi & Software
* **Firmware Engine:** Arduino IDE / VS Code PlatformIO dengan Framework FreeRTOS.
* **Protokol IoT:** MQTT (Message Queuing Telemetry Transport).
    * *Sisi Hardware:* MQTT over TLS (Port 8883) via broker `shiftr.io`.
    * *Sisi Web:* MQTT over WebSockets Secure (`wss://`) via broker `shiftr.io`.
* **Keamanan Aplikasi:** Mekanisme Token Kriptografi Sederhana (`COMMAND_TOKEN`) untuk memvalidasi perintah kendali dari luar jaringan.
* **Antarmuka Web:** HTML5, CSS3 (Bootstrap 5, Bootstrap Icons), dan JavaScript Native (MQTT.js).

---

## 🧩 2. Desain Multitasking (FreeRTOS Core Allocation)

Untuk menjamin tingkat respons yang tinggi (*high responsiveness*) dan mencegah pemblokiran fungsi (*blocking code*), firmware memanfaatkan penjadwalan **FreeRTOS** yang dibagi ke dalam dua core prosesor ESP32 dengan sinkronisasi data menggunakan **Mutex Semaphore** (`dataMutex`).

```
                              [ ESP32 DUAL-CORE ]
             Core 0 (Komunikasi & Kendali)   Core 1 (Manajemen Sensor)
             ┌───────────────────────────┐   ┌───────────────────────────┐
             │ 🔄 TaskMQTT (Prio 2)      │   │ 🔄 TaskUltrasonik (Prio 2)│
             │ 🔄 TaskAlarm (Prio 1)     │   │ 🔄 TaskDHT (Prio 1)       │
             │ 🔄 TaskSerial (Prio 1)    │   └───────────────────────────┘
             └─────────────┬─────────────┘                 │
                           │       🔒 Mutex Shared Data    │
                           └───────────────────────────────┘
```

### Alokasi Core & Prioritas Task:
1.  **Core 1 - Core Sensor (Fokus Sampling Data):**
    * **`TaskUltrasonik` (Priority 2, Periodik 500 ms):** Melakukan *triggering* dan pembacaan pulsa sensor HC-SR04. Mengonversi waktu pantul menjadi jarak dalam satuan centimeter.
    * **`TaskDHT` (Priority 1, Periodik 2000 ms):** Membaca data suhu ($^\circ	ext{C}$) dan kelembaban ($\%$) dari sensor DHT22.
2.  **Core 0 - Core Sistem (Fokus Protokol & Logika):**
    * **`TaskMQTT` (Priority 2, Periodik 2000 ms untuk Publish):** Menangani koneksi ulang broker MQTT, mempublikasikan (*publish*) data sensor secara JSON, dan mendengarkan (*subscribe*) perintah eksternal.
    * **`TaskAlarm` (Priority 1, Kerja Kontinu):** Memproses logika penentuan level banjir, mengatur status pin digital LED/Buzzer, serta membaca interupsi tombol fisik menggunakan algoritma *software debounce non-blocking*.
    * **`TaskSerial` (Priority 1, Periodik 2000 ms):** Mencetak metrik pemantauan internal ke Serial Monitor untuk kebutuhan debugging.

---

## 📊 3. Logika Tingkat Ketinggian Air & Mode Operasi

Sistem membagi status kebencanaan menjadi 4 tingkatan (Level 0 - Level 3) yang ditentukan berdasarkan jarak sensor ke permukaan air. Secara default, batas ambang ditentukan sebagai berikut:
* **Level 0 (Aman):** Jarak $> 11.53	ext{ cm}$
* **Level 1 (Waspada/Rendah):** $5.76	ext{ cm} < 	ext{Jarak} \le 11.53	ext{ cm}$
* **Level 2 (Siaga/Sedang):** $1.00	ext{ cm} < 	ext{Jarcak} \le 5.76	ext{ cm}$
* **Level 3 (Bahaya/Tinggi):** Jarak $\le 1.00	ext{ cm}$

### 🌦️ Pengaruh Dinamis Suhu (Mode Kerja Alat)
Perilaku aktuator dipengaruhi secara dinamis oleh nilai real-time suhu lingkungan terhadap variabel `suhuThreshold` (Default: $25.0^\circ	ext{C}$):

1.  **MODE HUJAN (Suhu < `suhuThreshold`):**
    Asumsi cuaca sedang mendung/hujan, respon diperketat:
    * Level 1: LED Hijau Aktif.
    * Level 2: LED Hijau + LED Kuning Aktif.
    * Level 3: Semua LED Aktif + Buzzer Berbunyi Terputus-putus (*Beeping*).
2.  **MODE NORMAL (Suhu $\ge$ `suhuThreshold`):**
    Asumsi kondisi cuaca cerah/panas, alarm diabaikan pada tingkat rendah:
    * Level 1: Semua Aktuator Mati (Aman).
    * Level 2: LED Kuning Aktif + Buzzer Berbunyi Terputus-putus (*Early warning*).
    * Level 3: Semua LED Aktif + Buzzer Berbunyi Kontinu tanpa jeda (Kondisi Kritis).

---

## 📡 4. Topologi Jaringan & Payload MQTT

Seluruh pertukaran data antar perangkat dilewatkan melalui MQTT Broker dengan struktur payload berbasis **JSON** demi kemudahan *parsing*.

### 📝 Dokumen Topic MQTT:
| No | Topic | Arah Data | Deskripsi | Format Payload |
|:--:|:---|:---:|:---|:---|
| 1 | `banjir/telemetri` | OUT (ESP32 $ightarrow$ Web) | Data sensor berkala | `{"jarak":8.5,"suhu":24.3,"kelembaban":85.2,"level":1,"mode":"HUJAN","mute":false}` |
| 2 | `banjir/threshold_status` | OUT (ESP32 $ightarrow$ Web) | Nilai ambang batas jarak aktif | `{"th1":11.53,"th2":5.76,"th3":1.0}` |
| 3 | `banjir/config_suhu` | OUT (ESP32 $ightarrow$ Web) | Nilai ambang batas suhu aktif | `{"suhu_threshold":25.0}` |
| 4 | `banjir/command` | IN (Web $ightarrow$ ESP32) | Perintah kendali buzzer | `{"cmd":"mute","token":"Bnjr2026!x9Qz"}` atau `{"cmd":"unmute",...}` |
| 5 | `banjir/set_threshold` | IN (Web $ightarrow$ ESP32) | Mengubah batas jarak air | `{"th1":12.0,"th2":6.0,"th3":2.0,"token":"Bnjr2026!x9Qz"}` |
| 6 | `banjir/threshold_suhu` | IN (Web $ightarrow$ ESP32) | Mengubah batas suhu | `{"suhu_threshold":26.5,"token":"Bnjr2026!x9Qz"}` |

---

## 💻 5. Fitur Antarmuka Dashboard Web

Aplikasi web dirancang menggunakan pendekatan modern *single-page dashboard* dengan fitur-fitur utama sebagai berikut:
1.  **Status Koneksi Real-time:** Ditandai dengan indikator visual dot berpendar (Hijau = Terhubung, Merah = Terputus).
2.  **Visual Telemetri Card:** Menampilkan metrik suhu, kelembaban, dan jarak air lengkap dengan visualisasi progress bar berwarna adaptif sesuai level bahaya.
3.  **Remote Configuration Manager:**
    * Form pengubah nilai `TH1`, `TH2`, dan `TH3` dengan validasi otomatis JavaScript untuk memastikan urutan logika batas jarak benar (`TH1 > TH2 > TH3`).
    * Slider interaktif (`range input`) untuk memodifikasi batas `suhuThreshold` secara instan tanpa perlu melakukan *re-flash* firmware.
4.  **Control Center:** Tombol cepat untuk mematikan suara (*Mute*) atau mengaktifkan kembali (*Unmute*) alarm buzzer dari jarak jauh.
5.  **Terminal Log System:** Kotak monitoring sistem bergulir (*scrollable activity terminal*) yang mencatat setiap pesan MQTT masuk, status perintah, serta galat (*error handling*).

---

## 🚀 6. Langkah Instalasai & Pengujian

### Persiapan Firmware (Hardware):
1.  Buka file `main.ino` menggunakan Arduino IDE atau VS Code (PlatformIO).
2.  Pastikan Anda telah memasang library berikut melalui *Library Manager*:
    * `DHT sensor library` by Adafruit
    * `PubSubClient` by Nick O'Leary
    * `ArduinoJson` by Benoit Blanchon
3.  Sesuaikan kredensial jaringan Wi-Fi Anda pada baris berikut di kode program:
    ```cpp
    #define WIFI_SSID     "NAMA_WIFI_ANDA"
    #define WIFI_PASSWORD "PASSWORD_WIFI_ANDA"
    ```
4.  Lakukan kompilasi (*Compile*) dan unggah (*Upload*) kode program ke papan pengembangan ESP32 Anda.

### Persiapan Antarmuka Web:
1.  Buka file `index.html` menggunakan peramban web modern apa pun (Chrome, Edge, Firefox, Safari).
2.  Pastikan komputer atau perangkat pintar Anda terhubung ke internet agar pustaka Bootstrap dan MQTT.js yang dimuat via CDN dapat berfungsi penuh.
3.  Aplikasi akan otomatis melakukan jabat tangan (*handshake*) ke MQTT broker `shiftr.io` dan siap menerima transmisi data dari perangkat ESP32.
