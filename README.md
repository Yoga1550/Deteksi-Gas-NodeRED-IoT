# Deteksi Gas Berbasis IoT

Repository ini berisi simulasi sistem pemantauan gas menggunakan ESP32 di Wokwi. Sensor gas MQ-2 membaca kadar gas, kemudian data dikirim melalui MQTT ke dashboard Node-RED. Jika kadar gas melewati batas aman, sistem menyalakan alarm dan menutup katup secara otomatis menggunakan servo.

Sistem ini dibuat untuk simulasi pembelajaran, sehingga nilai ppm yang ditampilkan merupakan hasil pemetaan pembacaan sensor di Wokwi dan bukan hasil kalibrasi alat ukur gas profesional.

## Alur kerja sistem

```text
Sensor MQ-2
    │
    ▼
ESP32 membaca dan menyaring data
    │
    ├── LED hijau / merah
    ├── Buzzer peringatan
    ├── Servo katup gas
    │
    ▼
MQTT HiveMQ
    │
    ▼
Dashboard Node-RED
```

ESP32 mengambil beberapa sampel pembacaan analog lalu menghitung rata-ratanya agar nilai yang tampil tidak berubah terlalu kasar. Dashboard menerima data kadar gas, status keamanan, posisi katup, dan kejadian terakhir.

## Arti status gas

| Status | Kondisi | Respons sistem |
|---|---|---|
| **AMAN** | Kadar gas di bawah 70% threshold | LED hijau menyala, buzzer mati |
| **WASPADA** | Kadar gas mencapai 70% threshold | LED merah berkedip perlahan dan buzzer berbunyi berkala |
| **BAHAYA** | Kadar gas mencapai atau melewati threshold | Alarm terkunci, LED merah berkedip cepat, buzzer sirene, katup ditutup otomatis |

Threshold awal adalah **400 ppm**. Nilainya dapat diubah dari slider dashboard dalam rentang 100–950 ppm. Setelah status bahaya terjadi, alarm tidak langsung hilang ketika gas turun; operator harus menekan tombol reset setelah kondisi benar-benar aman.

Katup juga tidak dapat dibuka dari dashboard apabila kadar gas masih berada pada level bahaya.

## Perangkat yang disimulasikan

- ESP32 DevKit V4
- Sensor gas MQ-2
- Servo sebagai katup gas
- Buzzer
- LED merah dan LED hijau beserta resistor

Pin yang digunakan:

- Output analog MQ-2: GPIO 34
- Output digital MQ-2: GPIO 35
- Servo katup: GPIO 18
- Buzzer: GPIO 23
- LED merah: GPIO 26
- LED hijau: GPIO 27

## Menjalankan project

Pertama, buat simulasi ESP32 di Wokwi. Masukkan kode dari `sketch.ino`, rangkaian dari `diagram.json`, dan library dari `libraries.txt`. Setelah simulasi berjalan, ESP32 akan terhubung ke jaringan `Wokwi-GUEST` dan broker publik `broker.hivemq.com` port `1883`.

Selanjutnya import `node-red-flow.json` ke Node-RED. Dashboard membutuhkan package `node-red-dashboard`. Setelah flow di-deploy, halaman dashboard akan menampilkan gauge, grafik kadar gas, status terakhir, slider threshold, kontrol katup, dan tombol reset alarm.

## Komunikasi MQTT

Data utama dikirim ke topik:

```text
deteksigas/yoga1550/gas/telemetry
```

Contoh isinya:

```json
{
  "ppm": 286,
  "raw": 731,
  "threshold": 400,
  "status": "WASPADA",
  "valve": "OPEN",
  "alarm": false,
  "event": "WASPADA: Kadar gas meningkat (286 ppm)"
}
```

Perintah dari dashboard dikirim melalui:

- `deteksigas/yoga1550/gas/cmd/threshold` — mengubah batas bahaya
- `deteksigas/yoga1550/gas/cmd/valve` — membuka atau menutup katup
- `deteksigas/yoga1550/gas/cmd/reset` — mereset alarm

Selain telemetri, ESP32 juga menerbitkan status sederhana dan log kejadian pada topik `status` dan `log`.

## Pengujian yang disarankan

1. Naikkan nilai sensor gas secara bertahap sampai status berubah menjadi **WASPADA**.
2. Lanjutkan sampai melewati threshold dan pastikan katup menutup sendiri.
3. Turunkan kembali kadar gas, lalu periksa bahwa alarm masih terkunci.
4. Tekan **Reset Alarm** dari dashboard.
5. Coba buka katup ketika gas masih tinggi untuk memastikan perintah ditolak.
6. Ubah threshold dari slider dan amati perubahan batas statusnya.

## File dalam repository

- `sketch.ino` — program ESP32
- `diagram.json` — rangkaian Wokwi
- `libraries.txt` — daftar library Wokwi
- `node-red-flow.json` — flow dan dashboard Node-RED
