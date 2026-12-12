# Dokumentasi Teknis Line Follower

Disusun dari kode di repo ini. Rangkaian fisik (catu daya, sambungan driver ke
motor) tidak ada di kode, jadi cocokkan dengan robot aslinya.

## 1. Diagram sistem

```mermaid
flowchart LR
  subgraph ROBOT
    SG[8 sensor garis] --> MUX[74HC4052] -->|analog| ESP[ESP32]
    FL[3 sensor api] -->|analog| ESP
    ESP -->|SPI| LCD[LCD ILI9341]
    ESP -->|I2S| AMP[MAX98357A] --> SPK[Speaker]
    ESP -->|UART 38400, satu arah| NANO[Arduino Nano]
    NANO -->|PWM| DRV[2x BTS7960] --> MOT[Motor kiri dan kanan]
    NANO -->|PWM 31 kHz| MOS[Modul MOSFET] --> FAN[Fan]
  end
  HP[HP / browser] <-->|WiFi AP, HTTP| ESP
```

## 2. Pin ESP32

| GPIO | Arah | Sambungan | Keterangan |
|---|---|---|---|
| 34 | input (ADC1) | Sensor garis `out1` | Hanya bisa input |
| 35 | input (ADC1) | Sensor garis `out2` | Hanya bisa input |
| 25 | output | Sensor garis `in1` | Bit 0 pemilih kanal |
| 26 | output | Sensor garis `in2` | Bit 1 pemilih kanal |
| 36 (VP) | input (ADC1) | Sensor api kiri | Hanya bisa input |
| 39 (VN) | input (ADC1) | Sensor api tengah | Hanya bisa input |
| 33 | input (ADC1) | Sensor api kanan | |
| 5 | output | LCD `CS` | |
| 4 | output | LCD `DC` | |
| 22 | output | LCD `RESET` | |
| 23 | output | LCD `SDI/MOSI` | SPI bawaan |
| 18 | output | LCD `SCK` | SPI bawaan |
| 19 | input | LCD `SDO/MISO` | Boleh tidak disambung |
| 32 | output | Amplifier `BCLK` | I2S |
| 21 | output | Amplifier `LRC` | I2S |
| 27 | output | Amplifier `DIN` | I2S |
| 17 (TX2) | output | Nano `D2` | Perintah motor dan fan |
| 16 (RX2) | input | tidak disambung | Dibuka oleh `Serial2`, tidak dipakai |

Masih kosong: GPIO 13 dan 14. Hindari 0, 2, 12, 15 (pin strapping saat boot).

## 3. Pin Arduino Nano

| Pin | Sambungan | Keterangan |
|---|---|---|
| D2 | TX2 ESP32 (GPIO17) | RX SoftwareSerial |
| D3 | tidak disambung | TX SoftwareSerial |
| D9 | BTS7960 kiri, `RPWM` | Timer1 |
| D10 | BTS7960 kiri, `LPWM` | Timer1 |
| D5 | BTS7960 kanan, `RPWM` | Timer0 |
| D6 | BTS7960 kanan, `LPWM` | Timer0 |
| D11 | Modul MOSFET fan, `SIG` | Timer2, sekitar 31 kHz |
| GND | GND ESP32 | Wajib tersambung |

Pin `R_EN` dan `L_EN` BTS7960 tidak dikendalikan kode, jadi harus diaktifkan
lewat rangkaian (umumnya disambung ke 5V).

## 4. Catu daya

| Komponen | Tegangan |
|---|---|
| Sensor garis dan sensor api | **3V3** (5V bisa merusak input ESP32) |
| LCD `VCC` | 5V, atau 3V3 kalau jumper J1 disolder. `LED` ke 3V3 |
| Amplifier `VIN` | 5V dari step-down |
| Fan | Sesuai tegangan fan, lewat modul MOSFET |

Semua GND harus tersambung jadi satu.

## 5. Pembacaan sensor garis

Dua output multiplexer membaca 4 kanal, total 8 sensor.

| Kanal | `in2` (GPIO26) | `in1` (GPIO25) | Dari `out1` | Dari `out2` |
|---|---|---|---|---|
| 0 | 0 | 0 | #0 | #4 |
| 1 | 0 | 1 | #1 | #5 |
| 2 | 1 | 0 | #2 | #6 |
| 3 | 1 | 1 | #3 | #7 |

Urutan fisik dari kiri ke kanan (`urutanSensor`): `#2, #3, #1, #0, #5, #6, #4, #7`.

Setelah ganti kanal ada jeda 20 mikrodetik, dan bacaan pertama `out1` dibuang.

## 6. Komunikasi ESP32 ke Nano

UART 38400 baud, 8N1, **satu arah**. Nano tidak membalas, jadi ESP32 tidak tahu
apakah perintah diterima. Tiap perintah diakhiri `\n`.

| Perintah | Arti | Dikirim ESP32 |
|---|---|---|
| `M<kiri>,<kanan>,<fan>` | Motor -255..255, fan 0..255 | Ya |
| `X` | Berhenti darurat | Ya |
| `K<n>` | Fan saja | Tidak |
| `F<n>` / `B<n>` | Maju / mundur | Tidak |
| `S` | Berhenti halus | Tidak |
| `P` | Heartbeat | Tidak |

Contoh: `M120,-40,0` berarti kiri maju 120, kanan mundur 40, fan mati.

Aturan waktu:

- `M` dikirim saat nilainya berubah, atau paling lambat tiap 100 ms.
- Watchdog Nano: 300 ms tanpa perintah, motor dan fan dimatikan.
- Ganti arah motor: PWM turun ke 0, ditahan 20 ms, baru berbalik.
- PWM motor berubah maksimal 51 per 3 ms. Fan naik 3 per 3 ms.

```mermaid
sequenceDiagram
  participant E as ESP32
  participant N as Nano
  loop tiap 5 ms
    E->>E: baca sensor, hitung PID
    E->>N: M kiri,kanan,fan (jika berubah atau sudah 100 ms)
  end
  Note over N: tanpa perintah 300 ms = motor berhenti
```

## 7. Komunikasi HP ke ESP32 (WiFi + HTTP)

ESP32 menjadi access point `ESP32-RC` (sandi `12345678`), alamat `192.168.4.1`.

| Endpoint | Parameter | Fungsi |
|---|---|---|
| `/` | | Halaman web |
| `/data` | `l`, `r` (-255..255) | Ambil status. Di mode MANUAL sekaligus mengirim joystick |
| `/start` | | Mode AUTO |
| `/end` | | Kembali ke MANUAL |
| `/stop` | | STOP darurat |
| `/kal` | | Kalibrasi 5 detik (ditolak saat AUTO) |
| `/pid` | `kp ki kd base max inv amb dkt fpw pem` | Ubah dan simpan pengaturan |
| `/klakson` | `on=1` / `on=0` | Klakson |
| `/fan` | | Nyala/mati fan manual |

Aturan waktu:

- Halaman memanggil `/data` tiap 100 ms.
- Mode MANUAL: tanpa permintaan 600 ms, motor berhenti.
- Klakson mati sendiri 600 ms setelah `on=1` terakhir (diperpanjang tiap 250 ms).

### Isi JSON status

| Kunci | Isi |
|---|---|
| `m` | Mode: 0 manual, 1 auto, 2 kalibrasi |
| `msg` | Pesan status |
| `cal` | Sisa waktu kalibrasi (ms) |
| `th` | Ambang garis |
| `n`, `raw`, `idx` | Nilai sensor 0..1000, nilai mentah, urutan sensor |
| `pos`, `ada` | Posisi garis 0..7000, garis terlihat |
| `e`, `k` | Error dan koreksi PID |
| `l`, `r`, `hz` | PWM kiri, PWM kanan, frekuensi loop |
| `kp ki kd base max inv` | Pengaturan PID dan motor |
| `f`, `amb`, `dkt`, `fpw` | 3 nilai sensor api, ambang api, jarak tiup, kecepatan fan (%) |
| `pg`, `pem`, `ps`, `jp`, `fan` | Progres mendekat (%), pemadam aktif, status pemadam, jumlah padam, fan menyala |

## 8. MQTT dan dashboard (Docker)

> **Kode firmware ESP32 di repo ini belum membaca MQTT.** Robot yang dipakai
> lomba sudah online di broker dengan firmware lain yang belum ada di repo, jadi
> bagian ini mengikuti kontrak topik dashboard, bukan kode firmware.

```mermaid
flowchart LR
  B[Browser] -->|HTTP 8080 / HTTPS 8443| NG[nginx lf-dashboard]
  NG -->|WebSocket /mqtt ke 9001| MQ[Mosquitto lf-mosquitto]
  E[ESP32, direncanakan] -.->|MQTT 1883| MQ
```

| Port | Layanan |
|---|---|
| 1883 | MQTT |
| 9001 | MQTT lewat WebSocket |
| 9883 | Dashboard bawaan Mosquitto (hanya dari PC server) |
| 8080 / 8443 | Dashboard line follower, HTTP / HTTPS |

Topik (prefix bawaan `robot`):

| Topik | Arah | Isi |
|---|---|---|
| `robot/status` | ESP32 ke dashboard | JSON seperti `/data` |
| `robot/online` | ESP32 ke dashboard | `1` / `0` (retained, last will `0`) |
| `robot/cmd/mode` | dashboard ke ESP32 | `start`, `end`, `stop`, `kal` |
| `robot/cmd/drive` | dashboard ke ESP32 | `kiri,kanan` |
| `robot/cmd/fan` | dashboard ke ESP32 | `toggle` |
| `robot/cmd/horn` | dashboard ke ESP32 | `1` / `0` |
| `robot/cmd/pid` | dashboard ke ESP32 | JSON `{kp,ki,kd,base,max,amb,dkt,fpw}` |

Menjalankan:

```powershell
docker compose -f mosquitto/docker-compose.yml up -d
docker compose -f dashboard/docker-compose.yml up -d --build
```

Broker menerima koneksi tanpa password.

## 9. Pembagian tugas di ESP32

| Tugas | Core | Prioritas | Periode | Isi |
|---|---|---|---|---|
| `kontrol` | 1 | 2 | 5 ms | Sensor, PID, pemadam, kirim ke Nano |
| `suara` | 0 | 3 | terus-menerus | Suara mesin dan klakson (22050 Hz) |
| `loop()` | 1 | 1 | sekitar 1 ms | Web server, LCD (tiap 50 ms), simpan kalibrasi |

Pengaturan PID dan kalibrasi disimpan di flash (`Preferences`, namespace `lf`).
