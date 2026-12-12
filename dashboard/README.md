# Dashboard Line Follower

Dashboard web statis (nginx) yang bicara ke robot lewat MQTT:

```
Browser (dashboard) --WebSocket--> Mosquitto (Docker) <--MQTT 1883-- ESP32
```

## Menjalankan

```powershell
cd dashboard
docker compose up -d --build
```

| Alamat | Pakai untuk |
|---|---|
| `http://localhost:8080` | PC yang menjalankan Docker |
| `https://IP-PC:8443` | Perangkat lain (HP, laptop lain) — kamera hanya jalan lewat HTTPS |

Browser hanya mengizinkan kamera di `localhost` atau HTTPS.

## HTTPS untuk perangkat lain

Saat pertama jalan, container membuat sertifikat **self-signed** (disimpan di
volume `certs`). Browser akan memperingatkan sekali; pilih **Lanjutkan /
Advanced > Proceed**, setelah itu kamera bisa dipakai. Agar sertifikat memuat IP
PC (peringatan lebih ringan), isi IP-nya dan buat ulang sertifikat:

```powershell
$env:CERT_IPS = "192.168.1.10"      # ganti dengan IP PC di WiFi (cek: ipconfig)
docker compose down -v; docker compose up -d --build
```

Untuk sertifikat tanpa peringatan, buat dengan [mkcert](https://github.com/FiloSottile/mkcert)
lalu pasang `cert.pem` dan `key.pem` ke volume `/certs` (ganti volume `certs`
di `docker-compose.yml` dengan folder `./certs:/certs`).

Windows Firewall harus mengizinkan port **8443** (dan 8080) masuk. Jalankan
sekali di PowerShell **Administrator**:

```powershell
New-NetFirewallRule -DisplayName "LF Dashboard" -Direction Inbound -Protocol TCP -LocalPort 8080,8443 -Action Allow -Profile Private
```

## Stik fisik (gamepad)

Colok stik USB atau pasangkan stik Bluetooth ke perangkat yang membuka
dashboard, lalu tekan salah satu tombolnya. Di panel **Stik fisik**, klik
**Ubah** lalu tekan tombol atau gerakkan analog untuk meng-assign.

Bawaan: analog kiri maju/mundur, analog kanan belok, A klakson, B stop,
X fan, Y kalibrasi, Start auto, Select manual.

Gamepad hanya dibaca saat tab dashboard aktif. Browser membutuhkan
`localhost` atau HTTPS.

## Mosquitto perlu listener WebSocket

Dashboard tidak bisa bicara MQTT TCP biasa, jadi Mosquitto harus membuka port
WebSocket **9001** dan port itu harus dipublish ke host (`9001:9001`). Lihat
`mosquitto.conf.contoh`, pasang sebagai `/mosquitto/config/mosquitto.conf`.

Halaman HTTPS tidak boleh memakai `ws://`, jadi nginx menjadi jembatan:
browser -> `wss://IP-PC:8443/mqtt` -> nginx -> `mqtt-host:9001`.
Perangkat lain tidak perlu menjangkau port 9001. URL bawaan dashboard sudah
memakai `/mqtt` di origin yang sama. URL, prefix topik, dan akun bisa diubah
dari tombol ⚙ (tersimpan di browser).

Catatan: `mqtt.js` dimuat dari CDN jsdelivr, jadi PC perlu internet saat halaman
dibuka. Untuk pemakaian offline, simpan filenya di folder ini dan ganti tag
`<script>` di `index.html`.

## Kontrak topik (prefix default `robot`)

| Topik | Arah | Isi |
|---|---|---|
| `robot/status` | ESP32 -> dashboard | JSON yang sama dengan `/data` di web bawaan ESP32, sekitar 5-10x/detik |
| `robot/online` | ESP32 -> dashboard | `1` / `0` (retained, last will `0`) |
| `robot/cmd/mode` | dashboard -> ESP32 | `start`, `end`, `stop`, `kal` |
| `robot/cmd/drive` | dashboard -> ESP32 | `kiri,kanan` (-255..255), dikirim 10x/detik selama tombol ditahan |
| `robot/cmd/fan` | dashboard -> ESP32 | `toggle` |
| `robot/cmd/horn` | dashboard -> ESP32 | `1` / `0` (diulang tiap 250 ms selama ditahan) |
| `robot/cmd/pid` | dashboard -> ESP32 | JSON `{kp,ki,kd,base,max,amb,dkt,fpw}`, plus `pem` (0/1) dari sakelar Pemadam otomatis |

Aturan keselamatan untuk firmware nanti: berhenti kalau `cmd/drive` diam > 600 ms
(sama seperti web bawaan).

## Status

Sisi dashboard selesai dan sudah diuji dengan Mosquitto sementara. Firmware ESP32
**belum** diubah: ia belum subscribe/publish topik di atas.
Deteksi api di dashboard memakai ambang HSV, perlu disetel dengan slider di
panel kamera. Belum diuji dengan webcam asli.

## Pemicu otomatis (lilin menyala -> robot START)

Letakkan laptop/kamera dekat lilin. Di panel kamera, centang **Pemicu otomatis**.
Saat api terlihat terus selama waktu konfirmasi (default 1,5 detik), dashboard
mengirim `start` ke `robot/cmd/mode` (QoS 1), diulang sampai 5x hingga
`robot/status` melaporkan mode AUTO (`m = 1`). Setelah itu pemicu menunggu jeda
(default 30 detik) sebelum bisa memicu lagi. Kalau robot tidak merespons, status
berubah menjadi GAGAL dan perlu **Reset**.

Syarat: tab dashboard tetap terbuka dan terlihat (browser memperlambat tab yang
tersembunyi) dan kamera menyala; layar dijaga tidak tidur lewat Wake Lock.
Dashboard tidak mengirim data posisi api; satu-satunya pesan dari deteksi adalah `start`.
