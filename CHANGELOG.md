# Changelog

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
