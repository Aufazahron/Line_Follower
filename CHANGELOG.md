# Changelog

## [1.4.0] - 2026-12-12 - Versi lomba (paling aman saat ini)

Versi yang dipakai untuk lomba. Kalau ada perubahan yang membuat robot
bermasalah, kembali ke versi ini.

### Ditambahkan

- Dashboard: dukungan **stik fisik** (gamepad USB/Bluetooth) dengan tombol yang
  bisa di-assign, tersimpan di browser. Stik hanya dibaca saat tab aktif, dan
  harus kembali netral setelah STOP atau pindah tab.
- Dashboard: sakelar **Pemadam otomatis**. Posisinya mengikuti status dari robot,
  dan kembali ke semula kalau robot tidak menerapkan perintahnya dalam 2 detik.
- `mosquitto/docker-compose.yml` untuk menjalankan broker (Mosquitto 2.1).
- `DOKUMENTASI_TEKNIS.md`: pin, sambungan, dan komunikasi data.

### Diverifikasi

- Dashboard dan Mosquitto berjalan di Docker, WebSocket lewat nginx tersambung.
- Stik fisik terdeteksi, assign tombol dan analog bekerja, perintah gerak
  sampai ke broker.
- Sakelar pemadam diuji dengan robot tiruan di topik uji.

### Belum diverifikasi

- Sakelar pemadam belum dicoba pada robot asli.
- Kamera dan deteksi api di dashboard belum diuji dengan webcam asli.
- Program ESP32 (putar balik dan klakson telolet) belum dicompile ulang oleh
  Claude dalam sesi ini.

### Catatan untuk lomba

- Kode firmware ESP32 yang membaca perintah MQTT **tidak ada di repo ini**.
  Salinkan ke repo supaya ada cadangannya.
- Broker menerima koneksi tanpa password: pakai jaringan sendiri.
- Hanya satu perangkat yang boleh memakai stik pada satu waktu.
- Di lintasan zigzag robot kadang masih keluar jalur.

## [1.3.0] - 2026-12-09

### Ditambahkan

- Dashboard web MQTT (nginx, Docker): status robot, kontrol, parameter, log.
- Kamera dengan deteksi api HSV dan pemicu otomatis START saat lilin menyala.
- HTTPS self-signed (port 8443) agar kamera bisa dipakai dari perangkat lain.
- Konfigurasi Mosquitto dengan listener MQTT 1883 dan WebSocket 9001.

## [1.2.0] - 2026-12-07

### Diubah

- Suara klakson dua nada diganti rekaman telolet (`suara_klakson.h`,
  11025 Hz 8-bit, sekitar 21,9 detik). Diputar selama tombol ditahan, mulai dari
  awal setiap kali ditekan, dan diulang kalau ditahan sampai habis.
- Suara mesin dikecilkan lebih banyak saat klakson berbunyi.

### Catatan

- Ukuran program bertambah sekitar 241 KB.
- Belum diverifikasi dengan compile maupun diuji di robot.

## [1.1.0] - 2026-12-07

### Ditambahkan

- Putar balik otomatis di ujung jalur, dengan pesan "Ujung jalur, putar balik".
  Robot berhenti kalau garis tidak ketemu dalam 3 detik.
- Memori sensor terluar (300 ms) supaya sudut tajam tidak dianggap ujung jalur.
- Pengaturan baru: `GALAT_UJUNG`, `JEDA_UJUNG_MS`, `PWM_PUTAR_BALIK`,
  `MIN_PUTAR_BALIK_MS`, `BATAS_PUTAR_BALIK_MS`, `MEMORI_SIKU_MS`.

### Diubah

- Perlambatan zona api tidak diterapkan saat robot sedang putar balik.

### Masalah yang diketahui

- Di lintasan zigzag robot kadang masih keluar jalur.

## [1.0.0] - 2026-12-06

### Ditambahkan

- Line follower PID 200 Hz dengan 8 sensor dan kalibrasi.
- Remote joystick dan monitoring lewat web.
- Pemadam lilin otomatis dengan 3 sensor api dan fan.
- LCD ekspresi mata, suara mesin 4 silinder, dan klakson.
- Program Nano untuk 2 motor dan fan, dengan watchdog.
