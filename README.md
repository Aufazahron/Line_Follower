# Line Follower ESP32 + Arduino Nano

Robot line follower dengan kontrol PID, remote lewat web, pemadam lilin otomatis,
LCD ekspresi mata, suara mesin, dan klakson telolet.

## Susunan

| Folder | Board | Tugas |
|---|---|---|
| `src/master_esp32` | ESP32 | Sensor, PID, web, LCD, suara, pemadam api |
| `src/node_nano` | Arduino Nano | Menggerakkan motor dan fan sesuai perintah ESP32 |

ESP32 mengirim perintah `M<kiri>,<kanan>,<fan>` ke Nano lewat serial 38400 baud
(satu arah). Kalau 300 ms tidak ada perintah, Nano mematikan motor dan fan.

## Perangkat keras

- ESP32 dan Arduino Nano (ATmega328P)
- Modul 8 sensor garis ZRF (multiplexer 74HC4052)
- 2 driver BTS7960 dan 2 motor DC
- 3 modul sensor api, 1 fan, 1 modul MOSFET
- LCD 2.4" ILI9341 SPI
- Amplifier I2S MAX98357A dan speaker 4 ohm 3 W

## Sambungan

### ESP32

| Komponen | Pin modul -> GPIO |
|---|---|
| Sensor garis | out1 -> 34, out2 -> 35, in1 -> 25, in2 -> 26, VCC -> 3V3 |
| Sensor api | kiri -> 36, tengah -> 39, kanan -> 33, VCC -> 3V3 |
| LCD | CS -> 5, RESET -> 22, DC -> 4, MOSI -> 23, SCK -> 18 |
| Speaker (MAX98357A) | BCLK -> 32, LRC -> 21, DIN -> 27, VIN -> 5V |
| Ke Nano | TX2 (17) -> D2 Nano, GND -> GND |

Sensor garis dan sensor api harus memakai **3V3, bukan 5V**.

### Arduino Nano

| Fungsi | Pin |
|---|---|
| Motor kiri (BTS7960) | D9, D10 |
| Motor kanan (BTS7960) | D5, D6 |
| Fan (modul MOSFET) | D11 |
| Terima data dari ESP32 | D2 |

## Upload

1. Pasang board **esp32** di Arduino IDE (Boards Manager).
2. Pasang library **Adafruit ILI9341** (Adafruit GFX ikut terpasang).
3. Upload `src/node_nano/node_nano.ino` ke Nano.
4. Upload `src/master_esp32/master_esp32.ino` ke ESP32. File `suara_klakson.h`
   harus berada di folder yang sama.
5. Kalau muncul pesan sketch terlalu besar, pilih
   **Tools > Partition Scheme > Huge APP**.

## Cara pakai

1. Sambungkan HP ke WiFi `ESP32-RC` (sandi `12345678`).
2. Buka `http://192.168.4.1`.
3. Jalankan kalibrasi, lalu geser sensor melewati garis selama 5 detik.
4. Atur PID, lalu mulai mode AUTO.

| Mode | Perilaku |
|---|---|
| MANUAL | Dikendalikan joystick web |
| AUTO | Mengikuti garis dan memadamkan lilin |
| KALIBRASI | Mencatat nilai min/max sensor |

Klakson: tahan tombol **KLAKSON** di web atau tombol **H** di keyboard.

## Logika line follower

1. 8 sensor dibaca dan dinormalisasi ke 0..1000.
2. Posisi garis dihitung dengan rata-rata berbobot (0..7000, tengah 3500).
3. `error = (posisi - 3500) / 35`, rentang -100..+100.
4. PID menghasilkan koreksi: kiri = dasar + koreksi, kanan = dasar - koreksi.
5. Kalau garis hilang:
   - posisi terakhir di tengah: dianggap ujung jalur, robot putar balik;
   - posisi terakhir di pinggir atau sensor terluar baru saja kena garis:
     dianggap tikungan tajam, robot belok ke arah itu.

## Setelan PID

Nilai diubah dari web dan tersimpan di flash.

| Parameter | Bawaan di kode | Hasil uji di lintasan zigzag |
|---|---|---|
| Kp | 1.5 | 4 |
| Ki | 0 | 0 |
| Kd | 8 | 12 |
| Kecepatan dasar | 120 | 80 |
| Kecepatan maks | 200 | 120 |

## Masalah yang diketahui

- Di lintasan zigzag robot kadang masih keluar jalur. Penyetelan ditunda karena
  lintasan sedang diperbaiki.
- Memori sensor terluar bisa memilih arah belok yang salah di zigzag pendek.
- Komentar di awal `node_nano.ino` menyebut motor kiri di pin 5 & 6, padahal
  kodenya memakai pin 9 & 10.

## Dashboard (Docker)

```powershell
docker compose -f mosquitto/docker-compose.yml up -d
docker compose -f dashboard/docker-compose.yml up -d --build
```

Buka `http://localhost:8080`. Detail ada di [dashboard/README.md](dashboard/README.md).

## Dokumentasi

- [DOKUMENTASI_TEKNIS.md](DOKUMENTASI_TEKNIS.md): pin, sambungan, dan komunikasi data.
- [CHANGELOG.md](CHANGELOG.md): riwayat perubahan. **v1.4.0 adalah versi lomba.**
