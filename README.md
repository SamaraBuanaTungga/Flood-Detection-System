# FloodWatch — Sistem Monitoring dan Peringatan Dini Banjir Berbasis IoT

Dokumentasi ini menjelaskan arsitektur, diagram perkabelan (*wiring diagram*), daftar fitur, serta logika perhitungan untuk sistem **FloodWatch** yang terdiri dari dua komponen utama:
1. **Firmware IoT (ESP32)**: Berbasis C++ (Arduino Core) memanfaatkan multitasking **FreeRTOS** dan protokol secure **MQTT over TLS**.
2. **Web Dashboard**: Dashboard responsif berbasis HTML5, CSS vanilla (tema modern gelap/gelas), Bootstrap 5, dan MQTT over WebSockets untuk monitoring secara real-time.

---

## 🏗️ Arsitektur Sistem

Sistem ini bekerja secara real-time dengan skema *publish-subscribe* menggunakan MQTT broker **shiftr.io**.

```mermaid
graph TD
    subgraph IoT_Hardware [Perangkat IoT ESP32]
        DHT22[Sensor DHT22 - Suhu] -->|Data Suhu| ESP32[ESP32 MCU]
        HCSR04[Sensor HC-SR04 - Jarak] -->|Data Jarak| ESP32
        Button[Push Button - Mute] -->|Input Fisik| ESP32
        ESP32 -->|Output| LEDs[LED Hijau, Kuning, Merah]
        ESP32 -->|Output| Buzzer[Buzzer Alarm]
    end

    subgraph MQTT_Broker [MQTT Broker - shiftr.io TLS]
        T_Sensor[banjir/sensor]
        T_Status[banjir/status]
        T_ConfigSuhu[banjir/config_suhu]
        T_Command[banjir/command]
        T_ThresholdSuhu[banjir/threshold_suhu]
    end

    subgraph User_Interface [Web Dashboard]
        Dashboard[Web Browser Client]
    end

    %% Data Flow
    ESP32 -->|Publish Sensor Data| T_Sensor
    ESP32 -->|Publish Alarm Status| T_Status
    ESP32 -->|Publish Active Threshold| T_ConfigSuhu
    T_Sensor -->|Subscribe & Display| Dashboard
    T_Status -->|Subscribe & Status Display| Dashboard
    T_ConfigSuhu -->|Subscribe & Sync Config| Dashboard

    %% Control Flow
    Dashboard -->|Publish Mute/Unmute Commands| T_Command
    Dashboard -->|Publish New Temperature Threshold| T_ThresholdSuhu
    T_Command -->|Subscribe & Execute| ESP32
    T_ThresholdSuhu -->|Subscribe & Update Threshold| ESP32
```

---

## 🔌 Skema Wiring (Koneksi Pin)

Tabel berikut menjelaskan skema perkabelan dari sensor, tombol, LED, dan buzzer ke mikrokontroler **ESP32** (mengacu pada definisi pin di berkas 

| Nama Komponen | Pin Komponen | Pin ESP32 | Deskripsi / Catatan |
| :--- | :--- | :--- | :--- |
| **DHT22** (Sensor Suhu) | VCC<br>GND<br>DATA | 3.3V / 5V<br>GND<br>**GPIO 4** | Sensor pembaca suhu udara untuk menentukan mode sistem. |
| **HC-SR04** (Ultrasonik) | VCC<br>GND<br>TRIG<br>ECHO | 5V<br>GND<br>**GPIO 5**<br>**GPIO 18** | Sensor pembaca tinggi permukaan air (mengukur jarak pantul).<br>*Catatan: Direkomendasikan pembagi tegangan (voltage divider) pada pin ECHO agar output 5V turun ke ~3.3V sebelum masuk ESP32.* |
| **LED Hijau** | Anoda (+)<br>Katoda (-) | **GPIO 19**<br>GND | Indikator kondisi normal/aman. Pasang resistor $220\,\Omega$ secara seri pada anoda. |
| **LED Kuning** | Anoda (+)<br>Katoda (-) | **GPIO 21**<br>GND | Indikator kondisi waspada. Pasang resistor $220\,\Omega$ secara seri pada anoda. |
| **LED Merah** | Anoda (+)<br>Katoda (-) | **GPIO 22**<br>GND | Indikator kondisi bahaya. Pasang resistor $220\,\Omega$ secara seri pada anoda. |
| **Buzzer** | Positif (+)<br>Negatif (-) | **GPIO 23**<br>GND | Aktif ketika kondisi siaga/bahaya terdeteksi. |
| **Push Button** (Mute) | Kaki 1<br>Kaki 2 | **GPIO 27**<br>GND | Menggunakan konfigurasi `INPUT_PULLUP` internal ESP32 (aktif saat ditekan/LOW). Berfungsi mematikan buzzer secara fisik. |

---

## 🎬 Demo

[![FloodWatch Demo](assets/dashboard1.png)](https://youtu.be/ljGdHeELtWI)

> Klik gambar di atas atau [tonton langsung di YouTube](https://youtu.be/ljGdHeELtWI) untuk melihat alat dan dashboard bekerja secara real-time.

---

## 📸 Tampilan

### Web Dashboard

![Tampilan Web Dashboard](assets/dashboard1.png)
![Tampilan Web Dashboard](assets/dashboard2.png)
*Dashboard real-time menampilkan suhu, jarak sensor, level air, mode sistem, dan kontrol alarm.*

### Perangkat Fisik

![Foto Alat FloodWatch](assets/alat.jpeg)
*Rangkaian ESP32 dengan sensor DHT22, HC-SR04, LED indikator, buzzer, dan push button.*

---

## 🌟 Fitur Utama Sistem

1. **Multitasking FreeRTOS (ESP32)**:
   Firmware ESP32 dibagi menjadi tugas-tugas terpisah (*tasks*) yang berjalan secara paralel pada dua inti prosesor (*Dual-Core*), terlindungi oleh **Mutex Semaphore** untuk menjamin keamanan pertukaran data (*thread-safety*):
   - **Core 1**:
     - `TaskDHT`: Membaca suhu udara dari sensor DHT22 setiap 2 detik.
     - `TaskUltrasonik`: Membaca jarak permukaan air dari sensor HC-SR04 setiap 500 milidetik.
   - **Core 0**:
     - `TaskAlarm`: Mengendalikan logika peringatan (LED dan Buzzer) serta memproses input tombol mute secara non-blocking setiap 100 milidetik.
     - `TaskMQTT`: Mengelola koneksi MQTT, melakukan *reconnect* otomatis, mendengarkan perintah masuk (*callback*), dan mengirim data sensor ke broker setiap 2 detik.
     - `TaskSerial`: Menampilkan log sistem pada serial monitor baudrate 115200 setiap 2 detik.

2. **Dua Mode Operasi Dinamis (HUJAN vs NORMAL)**:
   Sistem secara otomatis menyesuaikan tingkat sensitivitas alarm berdasarkan suhu sekitar. Batas suhu pemisah mode (*Temperature Threshold*) dapat dikonfigurasi langsung dari web dashboard.

3. **Remote Control & Keamanan Lapisan Aplikasi**:
   - Kontrol suara alarm (Mute / Unmute) dari jarak jauh lewat Web Dashboard.
   - Sinkronisasi otomatis konfigurasi ambang batas suhu antara perangkat fisik dan antarmuka web.
   - **Keamanan Token**: Untuk mencegah akses liar karena sertifikat CA TLS diabaikan (`secureClient.setInsecure()`), setiap perintah ubah status alarm maupun ambang batas suhu wajib menyertakan token rahasia (`COMMAND_TOKEN` = `Bnjr2026!x9Qz`). Jika token tidak cocok, ESP32 akan menolak perintah tersebut.

4. **Web Dashboard Premium & Interaktif**:
   - Desain visual bertema gelap (*dark mode*) yang responsif dengan efek glassmorphism.
   - Widget indikator status LED yang tersinkronisasi langsung dengan kondisi LED di hardware.
   - Visualisasi grafik status level air interaktif (*bar level gauge*).
   - Log sistem aktivitas *event* langsung untuk memantau aktivitas sensor dan perintah pengguna.

---

## 📊 Logika Perhitungan & Algoritma

### 1. Pembacaan Jarak Sensor Ultrasonik (HC-SR04)
Sensor ultrasonik bekerja dengan memancarkan pulsa suara berfrekuensi tinggi, lalu mendengarkan pantulannya dari permukaan air. Waktu pantul diukur menggunakan fungsi `pulseIn()` (dalam mikrodetik, $\mu\text{s}$). Jarak dihitung dengan rumus:

$$\text{Jarak (cm)} = \left(\frac{\text{Durasi } (\mu\text{s}) \times 0.0343}{2}\right) + 0.3$$

*Keterangan:*
* Kecepatan rambat suara di udara adalah $343\,\text{m/s}$ atau $0.0343\,\text{cm/}\mu\text{s}$.
* Hasil dibagi 2 karena pulsa melakukan perjalanan pergi-pulang (Sensor $\rightarrow$ Air $\rightarrow$ Sensor).
* $+0.3$ adalah nilai kalibrasi offset untuk meningkatkan akurasi pembacaan pada prototipe fisik.
* Batas waktu tunggu (*timeout*) pulsa diatur sebesar $30.000\,\mu\text{s}$ (~$5\,\text{meter}$ jarak maksimum).

### 2. Klasifikasi Level Ketinggian Air
Sensor diletakkan di atas sungai/waduk menghadap ke bawah. Semakin tinggi air, jarak pantul yang terbaca oleh sensor akan **semakin kecil**. 
Berdasarkan pembacaan jarak tersebut, tingkat kerawanan banjir dibagi menjadi 4 level (Default di firmware):

* **Level 0 (Aman)**: $\text{Jarak} > 11.53\,\text{cm}$ (Kondisi waduk kering / air sangat jauh).
* **Level 1 (Waspada)**: $5.76\,\text{cm} < \text{Jarak} \le 11.53\,\text{cm}$ (Air mulai naik / rendah).
* **Level 2 (Siaga)**: $1.00\,\text{cm} < \text{Jarak} \le 5.76\,\text{cm}$ (Air cukup tinggi / sedang).
* **Level 3 (Bahaya)**: $\text{Jarak} \le 1.00\,\text{cm}$ (Air mendekati sensor / sangat tinggi).

> [!NOTE]
> Pada Web Dashboard, terdapat parameter konfigurasi threshold jarak (`TH1`, `TH2`, `TH3`). Namun, di dalam kode firmware ESP32, nilai-nilai batas level air tersebut saat ini dideklarasikan secara konstan/tetap (*hardcoded*) di dalam `TaskUltrasonik`.

---

### 3. Logika Output LED dan Alarm (Buzzer)
Logika penyalaan lampu indikator dan alarm suara dikendalikan secara dinamis di `TaskAlarm` dengan membandingkan suhu saat ini (`suhu`) terhadap nilai ambang batas suhu (`suhuThreshold`, default: $25.0^\circ\text{C}$):

#### A. Mode HUJAN ($\text{Suhu} < \text{suhuThreshold}$)
Kondisi dingin/hujan diasumsikan meningkatkan risiko banjir secara cepat, sehingga sistem bersikap sangat reaktif:
* **Level 1**: LED Hijau menyala.
* **Level 2**: LED Hijau + LED Kuning menyala.
* **Level 3**: Semua LED (Hijau + Kuning + Merah) menyala, dan alarm berbunyi (Buzzer = HIGH).

#### B. Mode NORMAL ($\text{Suhu} \ge \text{suhuThreshold}$)
Kondisi hangat/panas diasumsikan normal/kering, sensitivitas sistem disesuaikan ke standar:
* **Level 2**: LED Kuning menyala, dan alarm berbunyi (Buzzer = HIGH).
* **Level Lainnya (0, 1, 3)**: Semua output LED mati, alarm mati.

```mermaid
flowchart TD
    Start([Mulai TaskAlarm]) --> Read[Baca Data: Suhu, Level, Status Mute, Threshold Suhu]
    Read --> ModeCheck{Apakah Suhu < Threshold Suhu?}
    
    %% Cabang Mode Hujan
    ModeCheck -->|Ya: Mode HUJAN| RainLvl{Cek Level Air}
    RainLvl -->|Level 1| R1[LED Hijau = ON]
    RainLvl -->|Level 2| R2[LED Hijau + Kuning = ON]
    RainLvl -->|Level 3| R3[LED Hijau + Kuning + Merah = ON <br> Alarm Aktif]
    RainLvl -->|Level 0| R0[Semua Output = OFF]

    %% Cabang Mode Normal
    ModeCheck -->|Tidak: Mode NORMAL| NormLvl{Cek Level Air}
    NormLvl -->|Level 2| N2[LED Kuning = ON <br> Alarm Aktif]
    NormLvl -->|Lainnya: 0, 1, 3| N0[Semua Output = OFF]

    %% Pengecekan Buzzer
    R3 --> BuzzCheck{Apakah Muted?}
    N2 --> BuzzCheck
    
    BuzzCheck -->|Ya| MuteOn[Buzzer = OFF]
    BuzzCheck -->|Tidak| MuteOff[Buzzer = ON]
    
    %% Penutup Loop
    MuteOn --> End[Tunggu 100ms]
    MuteOff --> End
    R1 --> End
    R2 --> End
    R0 --> End
    N0 --> End
    End --> Start
```

---

### 4. Logika Fitur Mute & Auto-Reset Mute
* **Mute Fisik**: Tombol ditekan $\rightarrow$ pin GPIO 27 berlogika `LOW` $\rightarrow$ memicu status `alarmMuted = true` secara instan dengan proteksi penekanan berulang (*debounce*) non-blocking sebesar $250\,\text{ms}$.
* **Mute Remote (MQTT)**: Perintah mute dari dashboard diterima via topik `banjir/command`. Jika token valid, status `alarmMuted = true` diaktifkan.
* **Auto-Reset Mute**: Demi keselamatan, status bisu (mute) **hanya berlaku sementara**. Jika kondisi banjir mereda (alarm tidak aktif kembali, `alarmActive = false`), maka sistem otomatis mereset status mute menjadi tidak aktif (`alarmMuted = false`). Tujuannya adalah agar alarm tetap dapat berbunyi nyaring di kemudian hari jika banjir kembali datang.

---

## 📡 Protokol Komunikasi MQTT

Sistem bertukar data menggunakan format JSON melalui topik-topik MQTT berikut:

### 📤 Data Keluar (Dipublikasikan oleh ESP32)

1. **Topik**: `banjir/sensor`
   * **Deskripsi**: Mengirimkan data sensor dan hasil kalkulasi setiap 2 detik.
   * **Payload**:
     ```json
     {
       "suhu": 24.6,
       "jarak": 8.42,
       "level": 1,
       "mode": "HUJAN",
       "ts": 348210
     }
     ```

2. **Topik**: `banjir/status`
   * **Deskripsi**: Mengabarkan status buzzer dan sistem keamanan alarm.
   * **Payload**:
     ```json
     {
       "alarm": "AKTIF",
       "active": true,
       "muted": false
     }
     ```

3. **Topik**: `banjir/config_suhu`
   * **Deskripsi**: Menyebarkan konfigurasi ambang batas suhu yang aktif di perangkat.
   * **Payload**:
     ```json
     {
       "suhuTh": "25.00"
     }
     ```

### 📥 Data Masuk (Diterima oleh ESP32 dari Web Dashboard)

1. **Topik**: `banjir/command`
   * **Deskripsi**: Perintah mematikan (*mute*) atau menyalakan kembali (*unmute*) suara alarm.
   * **Payload**:
     ```json
     {
       "cmd": "mute",
       "token": "Bnjr2026!x9Qz"
     }
     ```

2. **Topik**: `banjir/threshold_suhu`
   * **Deskripsi**: Perintah mengubah ambang batas suhu dinamis untuk mode sistem (rentang aman $0 - 60^\circ\text{C}$).
   * **Payload**:
     ```json
     {
       "suhuTh": 26.5,
       "token": "Bnjr2026!x9Qz"
     }
     ```

---



