// ESP32 Line Follower + PID + Remote Joystick + Monitoring Realtime + LCD 2.4"
// HP sambung ke WiFi "ESP32-RC" (sandi 12345678), buka http://192.168.4.1
//
// Sensor garis ZRF (8 sensor lewat multiplexer 74HC4052):
//   Gnd  -> GND
//   Vcc  -> 3V3 ESP32  (JANGAN 5V, output sensor bisa > 3,3V)
//   out1 -> GPIO34
//   out2 -> GPIO35
//   in1  -> GPIO25
//   in2  -> GPIO26
//
// LCD 2.4" ILI9341 SPI (240x320):
//   VCC -> 5V step-down (atau 3V3 jika jumper J1 LCD disolder)
//   GND -> GND
//   CS  -> GPIO5     RESET -> GPIO22    DC  -> GPIO4
//   SDI(MOSI) -> GPIO23   SCK -> GPIO18   LED -> 3V3
//   SDO(MISO) -> GPIO19 (boleh tidak disambung)
//
// Ke Nano (satu arah): GPIO17 (TX2) -> D2 Nano, GND <-> GND
// Baud ke Nano 38400 -> di kode Nano ganti linkESP.begin(38400)
//
// Suara mesin 4 silinder - MAX98357A (I2S):
//   VIN -> 5V step-down   GND -> GND
//   BCLK -> GPIO32   LRC -> GPIO21   DIN -> GPIO27   (LRC pindah dari 33 ke 21)
//   GAIN & SD biarkan tidak disambung, speaker 4Ω 3W ke + dan -
//   (GPIO25/26 TIDAK dipakai karena sudah untuk multiplexer sensor)
//
// KLAKSON: tahan tombol KLAKSON di web (atau tombol H di keyboard).
// Layar: mata ikut belokan & makin "serius" saat ngebut, marka jalan bergerak,
//        bar RPM di atas, kedip acak, melirik iseng saat diam.
//
// Sensor api (3x modul flame, pakai pin A0 / analog):
//   VCC -> 3V3 (JANGAN 5V)   GND -> GND
//   kiri -> GPIO36 (VP)   tengah -> GPIO39 (VN)   kanan -> GPIO33
// Fan pemadam: dikendalikan ARDUINO NANO pin D11 (PWM) lewat modul MOSFET.
//   ESP32 mengirim kecepatan fan ke Nano sebagai angka ketiga: "M kiri,kanan,fan".
//   Pakai program Nano versi fan (nano_motor_fan.ino).
//
// Pin ESP32 yang masih kosong: 13, 14
// (hindari 0, 2, 12, 15 = pin strapping saat boot; 34-39 hanya input)
//
// Library: bawaan ESP32 (WiFi, WebServer, Preferences)
//          + "Adafruit ILI9341" dari Library Manager (Adafruit GFX ikut terpasang)

#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include "suara_klakson.h"    // rekaman telolet
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  #include <ESP_I2S.h>        // core ESP32 versi 3.x
#else
  #include <driver/i2s.h>     // core ESP32 versi 2.x
#endif

// Tipe data mata (harus di atas sebelum fungsi apa pun, karena Arduino IDE
// membuat prototipe fungsi otomatis di bagian atas program)
struct MataRobot {
  int px, py, pr;   // posisi & ukuran pupil
  float buka;       // 1 = terbuka, kecil = kedip
  float fokus;      // 0..1 kelopak miring "serius"
  uint16_t warna;   // warna pupil
  bool kaget;
};

// ================== PENGATURAN ==================
const char *namaWiFi  = "ESP32-RC";
const char *sandiWiFi = "12345678";

#define RXD2 16
#define TXD2 17
const long BAUD_NANO = 38400;

const int PIN_OUT1 = 34;  // ADC1 (tetap bisa dipakai saat WiFi aktif)
const int PIN_OUT2 = 35;  // ADC1
const int PIN_IN1  = 25;
const int PIN_IN2  = 26;

#define TFT_CS   5
#define TFT_DC   4
#define TFT_RST  22   // SCK = GPIO18, MOSI = GPIO23 (SPI bawaan ESP32)

const int JUMLAH_SENSOR = 8;

// Urutan sensor dari KIRI ke KANAN (isi dengan nomor mentah #0..#7).
// #0..#3 = out1 kanal 0..3, #4..#7 = out2 kanal 0..3.
// Cara cek: buka web, gerakkan garis dari kiri ke kanan di bawah sensor,
// catat urutan nomor # yang menyala, lalu isi di sini.
int urutanSensor[JUMLAH_SENSOR] = {2, 3, 1, 0, 5, 6, 4, 7};

const uint32_t PERIODE_KONTROL_MS = 5;     // loop PID 200 Hz
const uint32_t HEARTBEAT_MS       = 100;   // kirim ulang ke Nano
const uint32_t BATAS_WEB_MS       = 600;   // mode manual: HP hilang -> berhenti
const uint32_t LAMA_KALIBRASI_MS  = 5000;  // durasi kalibrasi
const uint32_t BATAS_HILANG_MS    = 1000;  // garis hilang selama ini -> berhenti
const int      AMBANG_GARIS       = 300;   // 0..1000, di atas ini = sensor di atas garis

// Putar balik di ujung jalur: garis hilang saat posisinya masih di sekitar tengah.
// Kalau garis hilang di pinggir sensor, dianggap tikungan tajam (belok ke arah itu).
const float    GALAT_UJUNG        = 50;    // |galat| terakhir di bawah ini = ujung jalur (0..100)
const uint32_t JEDA_UJUNG_MS      = 120;   // maju lurus dulu, supaya celah kecil tidak dianggap ujung
const int      PWM_PUTAR_BALIK    = 110;   // kecepatan putar di tempat
const uint32_t MIN_PUTAR_BALIK_MS = 250;   // putar minimal segini sebelum mencari garis
const uint32_t BATAS_PUTAR_BALIK_MS = 3000; // garis tidak ketemu selama ini -> berhenti
const uint32_t MEMORI_SIKU_MS     = 300;   // sensor paling pinggir kena garis dalam waktu ini = tikungan, bukan ujung
// =================================================

enum Mode { MODE_MANUAL = 0, MODE_AUTO = 1, MODE_KALIBRASI = 2 };
volatile int mode = MODE_MANUAL;

// Parameter PID (bisa diubah dari web, tersimpan di flash)
volatile float Kp = 1.5, Ki = 0.0, Kd = 8.0;
volatile int   kecDasar = 120, kecMaks = 200;
volatile bool  balikSensor = false;

uint16_t calMin[JUMLAH_SENSOR], calMax[JUMLAH_SENSOR];
volatile bool sudahKalibrasi = false;

// Data realtime (ditulis tugas kontrol, dibaca web & LCD)
volatile uint16_t nilaiMentah[JUMLAH_SENSOR];  // urutan kiri -> kanan
volatile int      nilaiNorm[JUMLAH_SENSOR];    // 0..1000, urutan kiri -> kanan
volatile float    posisi = 3500, galat = 0, koreksi = 0;
volatile int      outKiri = 0, outKanan = 0;
volatile float    frekLoop = 0;
volatile bool     garisHilang = false, adaGarisNow = false;

volatile int      manualKiri = 0, manualKanan = 0;
volatile uint32_t waktuWeb = 0;
volatile uint32_t mulaiKalibrasi = 0;
volatile bool     mintaStopDarurat = false;
volatile bool     mintaSimpanKal = false;
volatile int      kodePesan = 0;
volatile int      ambangApi = 500;      // sensor api: di atas ini = ada api (0..1000), diubah dari web
volatile bool     pemadamAktif = true;  // pemadam lilin otomatis saat AUTO, diubah dari web
volatile int      kecFan = 100;         // kecepatan fan 0..100 %, diubah dari web
volatile int      ambangDekat = 850;    // nilai api di sensor tengah untuk berhenti & meniup (jarak tiup)

const char *teksPesan[] = {
  "Siap  -  web: 192.168.4.1",
  "Robot jalan (AUTO)",
  "Robot berhenti",
  "STOP darurat",
  "Kalibrasi: geser sensor melewati garis",
  "Kalibrasi selesai & tersimpan",
  "Garis hilang, robot berhenti",
  "PID tersimpan",
  "Belum kalibrasi, hasil bisa kacau",
  "Api terdeteksi! Mendekati api...",
  "Meniup lilin...",
  "Lilin padam! Kembali ke garis",
  "Api tidak padam / hilang, kembali ke garis",
  "Api hilang, mundur mencari lagi...",
  "Garis tidak ketemu, robot berhenti",
  "Ujung jalur, putar balik"
};

Preferences pref;
WebServer server(80);
Adafruit_ILI9341 tft = Adafruit_ILI9341(TFT_CS, TFT_DC, TFT_RST);

// ================== SUARA MESIN 4 SILINDER ==================
#define I2S_BCLK 32
#define I2S_LRC  21
#define I2S_DOUT 27
#define SR_AUDIO 22050
#define BUF_AUDIO 256

const bool  SUARA_AKTIF = true;    // false = matikan semua suara
const bool  IDLE_SAAT_DIAM = true; // true: tetap langsam saat robot diam
const float RPM_IDLE   = 850.0f;
const float RPM_MAX    = 7000.0f;
const float MASTER_VOL = 0.7f;     // volume utama 0..1
const float MIN_VOL    = 0.20f;    // volume saat langsam (relatif)
const int   PWM_PENUH_SUARA = 200; // PWM segini dianggap "gas pol" (samakan dengan kecepatan maks robot)
const bool  PAKAI_GIGI = false;    // true = efek pindah gigi (tapi di kecepatan tertentu suara bisa turun)
const int   JML_GIGI   = 4;
const float RASIO[JML_GIGI] = {1.00f, 0.62f, 0.45f, 0.36f};
const float RPM_NAIK_GIGI  = 6300.0f;
const float RPM_TURUN_GIGI = 3000.0f;
const float AKSELERASI = 0.15f;
const float CYL_GAIN[4] = {1.00f, 0.90f, 0.96f, 0.86f};
const float CYL_RES[4]  = {190.0f, 205.0f, 182.0f, 214.0f};
const float DECAY_MS_IDLE = 6.0f;  // letupan saat langsam
const float DECAY_MS_MAX  = 2.5f;  // letupan di RPM tinggi (lebih pendek = tetap nendang)

volatile int  targetSuara = 0;     // 0..255
volatile bool mesinNyala  = true;
volatile int  gigiSekarang = 1, rpmSekarang = 0;

#if ESP_ARDUINO_VERSION_MAJOR >= 3
I2SClass i2sOut;
#endif

void setEngineSpeed(int pwm) { targetSuara = constrain(abs(pwm) * 255 / PWM_PENUH_SUARA, 0, 255); }
void setEngineOn(bool on)    { mesinNyala = on; }

// ---------- KLAKSON ----------
// Suara telolet disimpan di suara_klakson.h (satu folder dengan file ini).
// Butuh flash lebih besar: Tools > Partition Scheme > "Huge APP" kalau sketch kepenuhan.
const float KLAKSON_VOL = 0.8f;     // 0..0.82 (0.8 = hampir maksimum, KERAS)
volatile uint32_t klaksonSampai = 0; // klakson bunyi sampai waktu ini (diperpanjang selama tombol ditahan)
bool klaksonAktif() { return (int32_t)(klaksonSampai - millis()) > 0; }

static uint32_t rngSuara = 987654321;
static inline float rand11() {
  rngSuara = rngSuara * 1664525UL + 1013904223UL;
  return (int32_t)rngSuara / 2147483648.0f;
}

void tulisAudio(int16_t *buf, size_t bytes) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  i2sOut.write((uint8_t *)buf, bytes);
#else
  size_t ditulis;
  i2s_write(I2S_NUM_0, buf, bytes, &ditulis, portMAX_DELAY);
#endif
}

void tugasSuara(void *) {
  static int16_t buf[BUF_AUDIO * 2];
  const float dt = (float)BUF_AUDIO / SR_AUDIO;
  const float K = (RPM_MAX - RPM_IDLE) / RASIO[JML_GIGI - 1];

  float vSpeed = 0, rpm = RPM_IDLE, load = 0, shiftCut = 1;
  int gear = 0, lastFire = 3;
  float crank = 0, env[4] = {0}, osc[4] = {0};
  float gate = 0, hp = 0, hpPrev = 0, lp = 0;
  float tinEnv = 0, tinPos = 0;    // tinPos = posisi putar di KLAKSON_DATA

  for (;;) {
    float t = targetSuara / 255.0f;
    float diff = t - vSpeed, step = AKSELERASI * dt;
    vSpeed += constrain(diff, -step * 1.5f, step);
    load += (constrain(diff * 4.0f, 0.0f, 1.0f) - load) * 0.15f;

    float rpmTarget;
    if (PAKAI_GIGI) {
      float r = RPM_IDLE + vSpeed * RASIO[gear] * K;
      if (gear < JML_GIGI - 1 && r > RPM_NAIK_GIGI) { gear++; shiftCut = 0.35f; }
      else if (gear > 0 && r < RPM_TURUN_GIGI &&
               RPM_IDLE + vSpeed * RASIO[gear - 1] * K < RPM_NAIK_GIGI - 500) gear--;
      rpmTarget = RPM_IDLE + vSpeed * RASIO[gear] * K;
    } else {
      rpmTarget = RPM_IDLE + vSpeed * (RPM_MAX - RPM_IDLE);
    }
    rpmTarget = constrain(rpmTarget + load * 400.0f, RPM_IDLE, RPM_MAX);
    gigiSekarang = gear + 1;
    rpmSekarang = (int)rpm;

    bool tin = klaksonAktif();
    bool on = SUARA_AKTIF && mesinNyala && (IDLE_SAAT_DIAM || targetSuara > 0 || vSpeed > 0.01f);
    float rpmNorm = (rpm - RPM_IDLE) / (RPM_MAX - RPM_IDLE);
    float decayMs = DECAY_MS_IDLE - (DECAY_MS_IDLE - DECAY_MS_MAX) * rpmNorm;
    float decayK  = expf(-1.0f / (decayMs * 0.001f * SR_AUDIO));
    float lpK     = 0.45f + 0.40f * rpmNorm;               // makin tinggi RPM makin "terang"
    float volDasar = MASTER_VOL * (MIN_VOL + (1.0f - MIN_VOL) * (0.7f * vSpeed + 0.3f * rpmNorm))
                     * (1.0f + 0.25f * load);              // keras-pelan ikut KECEPATAN, bukan cuma RPM

    for (int i = 0; i < BUF_AUDIO; i++) {
      rpm += (rpmTarget - rpm) * 0.0006f;
      shiftCut += (1.0f - shiftCut) * 0.0004f;
      gate += ((on ? 1.0f : 0.0f) - gate) * 0.0004f;

      crank += rpm / 120.0f / SR_AUDIO;        // 1 siklus = 720° engkol
      if (crank >= 1.0f) crank -= 1.0f;
      int fireIdx = (int)(crank * 4.0f);       // firing order 1-3-4-2
      if (fireIdx != lastFire) {
        lastFire = fireIdx;
        env[fireIdx] = CYL_GAIN[fireIdx] * (0.88f + 0.12f * (rand11() * 0.5f + 0.5f));
        osc[fireIdx] = 0;
      }

      float s = 0;
      for (int c = 0; c < 4; c++) {
        if (env[c] < 0.0005f) continue;
        osc[c] += CYL_RES[c] * (1.0f + 0.35f * rpmNorm) / SR_AUDIO;
        if (osc[c] >= 1.0f) osc[c] -= 1.0f;
        float ph = TWO_PI * osc[c];
        s += env[c] * (0.55f + 0.75f * sinf(ph) + 0.35f * rpmNorm * sinf(2.0f * ph));
        env[c] *= decayK;
      }
      s += rand11() * (0.04f + 0.10f * rpmNorm + 0.10f * load);

      hp = 0.995f * (hp + s - hpPrev);
      hpPrev = s;
      lp += (hp - lp) * lpK;

      float y = lp * volDasar * shiftCut * gate;
      y = tanhf(y * 1.6f) * 0.78f;                         // saturasi halus, lebih "nendang" & tidak pecah

      // Klakson: putar rekaman telolet (diulang kalau ditahan), mesin dikecilkan
      tinEnv += ((tin ? 1.0f : 0.0f) - tinEnv) * (tin ? 0.01f : 0.004f);
      if (tinEnv > 0.001f) {
        // Interpolasi, karena rekaman 11025 Hz sedangkan speaker 22050 Hz
        uint32_t p = (uint32_t)tinPos;
        float frak = tinPos - p;
        float a = KLAKSON_DATA[p], b = KLAKSON_DATA[(p + 1) % KLAKSON_PANJANG];
        float horn = (a + (b - a) * frak) / 127.0f;
        tinPos += (float)KLAKSON_RATE / SR_AUDIO;
        if (tinPos >= KLAKSON_PANJANG) tinPos -= KLAKSON_PANJANG;
        y = y * (1.0f - 0.9f * tinEnv) + horn * tinEnv * KLAKSON_VOL;
      } else {
        tinPos = 0;                    // tekan berikutnya mulai dari awal lagi
      }
      int16_t v = (int16_t)constrain(y * 40000.0f, -32767.0f, 32767.0f);
      buf[2 * i] = v;
      buf[2 * i + 1] = v;
    }
    tulisAudio(buf, sizeof(buf));
  }
}

void setupSuara() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  i2sOut.setPins(I2S_BCLK, I2S_LRC, I2S_DOUT);
  if (!i2sOut.begin(I2S_MODE_STD, SR_AUDIO, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO)) {
    Serial.println("I2S gagal dimulai, suara mati");
    return;
  }
#else
  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = SR_AUDIO;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.dma_buf_count = 6;
  cfg.dma_buf_len = BUF_AUDIO;
  cfg.tx_desc_auto_clear = true;
  i2s_pin_config_t pins = {};
  pins.bck_io_num = I2S_BCLK;
  pins.ws_io_num = I2S_LRC;
  pins.data_out_num = I2S_DOUT;
  pins.data_in_num = I2S_PIN_NO_CHANGE;
  i2s_driver_install(I2S_NUM_0, &cfg, 0, NULL);
  i2s_set_pin(I2S_NUM_0, &pins);
#endif
  // Core 0 (bersama WiFi). Loop PID tetap sendiri di core 1, jadi tidak terganggu.
  xTaskCreatePinnedToCore(tugasSuara, "suara", 4096, NULL, 3, NULL, 0);
}

// ================== SENSOR ==================
void bacaSensor(uint16_t raw[JUMLAH_SENSOR]) {
  for (int ch = 0; ch < 4; ch++) {
    digitalWrite(PIN_IN1, ch & 1);
    digitalWrite(PIN_IN2, (ch >> 1) & 1);
    delayMicroseconds(20);          // tunggu multiplexer stabil
    analogRead(PIN_OUT1);           // bacaan pertama dibuang
    raw[ch]     = analogRead(PIN_OUT1);
    raw[ch + 4] = analogRead(PIN_OUT2);
  }
}

// Normalisasi 0..1000 + hitung posisi garis (0..7000, tengah 3500)
bool olahSensor(const uint16_t raw[JUMLAH_SENSOR], float &posOut) {
  long jumlah = 0, bobot = 0;
  bool ada = false;

  for (int i = 0; i < JUMLAH_SENSOR; i++) {
    int idx = urutanSensor[i];
    int r = raw[idx];
    int rentang = (int)calMax[idx] - (int)calMin[idx];
    int n = 0;
    if (rentang > 50) {
      n = (long)(r - calMin[idx]) * 1000 / rentang;
      n = constrain(n, 0, 1000);
    }
    if (balikSensor) n = 1000 - n;

    nilaiMentah[i] = r;
    nilaiNorm[i] = n;

    if (n > AMBANG_GARIS) ada = true;
    if (n > 50) {  // abaikan noise kecil
      jumlah += n;
      bobot  += (long)n * i * 1000;
    }
  }

  if (ada && jumlah > 0) posOut = (float)bobot / jumlah;
  return ada;
}

// ================== PENYIMPANAN ==================
void muatPengaturan() {
  pref.begin("lf", true);
  Kp = pref.getFloat("kp", Kp);
  Ki = pref.getFloat("ki", Ki);
  Kd = pref.getFloat("kd", Kd);
  kecDasar = pref.getInt("base", kecDasar);
  kecMaks  = pref.getInt("max", kecMaks);
  balikSensor = pref.getBool("inv", balikSensor);
  ambangApi = pref.getInt("amb", ambangApi);
  ambangDekat = pref.getInt("dkt", ambangDekat);
  kecFan = pref.getInt("fpw", kecFan);
  pemadamAktif = pref.getBool("pem", pemadamAktif);
  if (pref.getBytesLength("cmin") == sizeof(calMin) && pref.getBytesLength("cmax") == sizeof(calMax)) {
    pref.getBytes("cmin", calMin, sizeof(calMin));
    pref.getBytes("cmax", calMax, sizeof(calMax));
    sudahKalibrasi = true;
  } else {
    for (int i = 0; i < JUMLAH_SENSOR; i++) { calMin[i] = 0; calMax[i] = 4095; }
  }
  pref.end();
}

void simpanPID() {
  pref.begin("lf", false);
  pref.putFloat("kp", Kp);
  pref.putFloat("ki", Ki);
  pref.putFloat("kd", Kd);
  pref.putInt("base", kecDasar);
  pref.putInt("max", kecMaks);
  pref.putBool("inv", balikSensor);
  pref.putInt("amb", ambangApi);
  pref.putInt("dkt", ambangDekat);
  pref.putInt("fpw", kecFan);
  pref.putBool("pem", pemadamAktif);
  pref.end();
}

void simpanKalibrasi() {
  pref.begin("lf", false);
  pref.putBytes("cmin", calMin, sizeof(calMin));
  pref.putBytes("cmax", calMax, sizeof(calMax));
  pref.end();
}

// ================== SENSOR API & PEMADAM LILIN (MENGIKUTI API) ==================
const int PIN_FLAME[3] = {36, 39, 33};     // kiri (VP), tengah (VN), kanan - semua ADC1

// Kecepatan saat mengikuti api (PWM). PWM_DEKATI_MIN harus cukup supaya robot masih bisa bergerak.
const int PWM_DEKATI_MAX = 110;             // saat api masih jauh (baru terdeteksi)
const int PWM_DEKATI_MIN = 45;              // saat api sudah sangat dekat -> merayap
const int PWM_BELOK_API  = 80;              // kekuatan belok mengarahkan badan ke api
const int PWM_PUTAR      = 90;              // putar di tempat (lurus ke api / cari garis)
const int PWM_MUNDUR     = 90;              // mundur setelah lilin padam / mencari api lagi

const uint32_t BATAS_DEKATI_MS   = 8000;    // maksimal waktu mendekati api
const uint32_t TAHAN_PADAM_MS    = 1000;    // api harus hilang selama ini baru dianggap padam
const uint32_t BATAS_TIUP_MS     = 10000;   // maksimal meniup
const uint32_t BATAS_CARI_API_MS = 1200;    // api hilang saat didekati: mundur pelan maks segini
const uint32_t BATAS_MUNDUR_MS   = 2500;    // maksimal mundur kembali
const uint32_t BATAS_GARIS_MS    = 3000;    // maksimal putar mencari garis
const uint32_t JEDA_ABAIKAN_MS   = 2500;    // setelah selesai, abaikan sensor api sebentar
const bool     KLAKSON_SAAT_API  = true;    // "tin!" pendek saat api terdeteksi

enum StatusPadam { P_CARI, P_DEKATI, P_TIUP, P_MUNDUR, P_CARI_GARIS, P_LANJUT, P_CARI_API };

volatile int  apiKuat[3] = {0, 0, 0};       // 0..1000 (makin besar = api makin dekat)
volatile int  statusPadam = P_CARI;
volatile int  jumlahPadam = 0;
volatile bool fanManual = false, fanOtomatis = false;
volatile float progresDekat = 0;            // 0 = baru terdeteksi, 1 = sudah sampai jarak tiup

float apiHalus[3] = {0, 0, 0};
uint32_t waktuStatus = 0, waktuApiTerakhir = 0, waktuMulaiDekati = 0, lamaDekati = 0, waktuHilangApi = 0;
float jumlahBelok = 0;                       // catatan arah belok selama mendekati (untuk kembali ke garis)
bool apiTerlihatSaatTiup = false;

// Modul flame: nilai analog TURUN saat ada api -> dibalik jadi 0..1000
void bacaApi() {
  for (int i = 0; i < 3; i++) {
    analogRead(PIN_FLAME[i]);                // bacaan pertama dibuang (sisa pin sebelumnya)
    int raw = analogRead(PIN_FLAME[i]);
    int k = (4095 - raw) * 1000 / 4095;
    apiHalus[i] += (k - apiHalus[i]) * 0.3f; // haluskan sedikit
    apiKuat[i] = (int)apiHalus[i];
  }
}

int apiTerkuat() { return max((int)apiKuat[0], max((int)apiKuat[1], (int)apiKuat[2])); }

void gantiStatus(int s, uint32_t now) {
  statusPadam = s;
  waktuStatus = now;
  if (s == P_TIUP) { waktuApiTerakhir = now; apiTerlihatSaatTiup = apiTerkuat() > ambangApi; }
  if (s == P_DEKATI && waktuMulaiDekati == 0) { waktuMulaiDekati = now; jumlahBelok = 0; }
  if (s == P_MUNDUR) lamaDekati = waktuMulaiDekati ? now - waktuMulaiDekati : 0;
  if (s == P_LANJUT || s == P_CARI) waktuMulaiDekati = 0;
  if (s != P_TIUP) fanOtomatis = false;
}

// Mengarahkan badan ke api: hasil -1..1 (positif = api di kanan)
float arahApi() {
  int maks = max(1, apiTerkuat());
  return constrain((apiKuat[2] - apiKuat[0]) / (float)maks, -1.0f, 1.0f);
}

// Dipanggil tiap loop kontrol saat mode AUTO.
// Return true = pemadam mengambil alih motor (PID line follower dilewati).
bool prosesPemadam(uint32_t now, bool ada, float e, int &l, int &r) {
  int kt = apiKuat[1];
  int maks = apiTerkuat();
  uint32_t lama = now - waktuStatus;

  switch (statusPadam) {
    case P_CARI:
      if (pemadamAktif && maks > ambangApi) {
        gantiStatus(P_DEKATI, now);
        kodePesan = 9;
        if (KLAKSON_SAAT_API) klaksonSampai = millis() + 250;
        return prosesPemadam(now, ada, e, l, r);
      }
      return false;

    case P_DEKATI: {                         // IKUTI API: belok ke arah api, makin dekat makin pelan
      float arah = arahApi();
      float p = constrain((maks - ambangApi) / (float)max(1, ambangDekat - ambangApi), 0.0f, 1.0f);
      progresDekat = p;
      int maju = PWM_DEKATI_MAX - (int)((PWM_DEKATI_MAX - PWM_DEKATI_MIN) * p);
      if (fabsf(arah) > 0.6f) maju = 0;      // api jauh di samping: putar dulu di tempat
      int belok = (int)(arah * (maju == 0 ? PWM_PUTAR : PWM_BELOK_API));
      l = maju + belok;
      r = maju - belok;
      jumlahBelok += arah;

      if (maks < ambangApi / 2) {            // api hilang dari pandangan
        if (waktuHilangApi == 0) waktuHilangApi = now;
        l = r = 0;
        if (now - waktuHilangApi > 300) { waktuHilangApi = 0; gantiStatus(P_CARI_API, now); kodePesan = 13; }
        return true;
      }
      waktuHilangApi = 0;

      // Sudah cukup dekat & api di depan -> berhenti & tiup
      if ((kt >= ambangDekat && kt >= maks * 0.9f) || maks >= 990 || lama > BATAS_DEKATI_MS) {
        l = r = 0;
        gantiStatus(P_TIUP, now);
        kodePesan = 10;
      }
      return true;
    }

    case P_CARI_API:                         // kebablasan / api hilang: mundur pelan cari lagi
      l = r = -PWM_MUNDUR * 2 / 3;
      if (maks > ambangApi * 6 / 10) { gantiStatus(P_DEKATI, now); kodePesan = 9; }
      else if (lama > BATAS_CARI_API_MS) { l = r = 0; gantiStatus(P_MUNDUR, now); kodePesan = 12; }
      return true;

    case P_TIUP: {                           // fan nyala, badan tetap menghadap api
      fanOtomatis = true;
      progresDekat = 1;
      float arah = arahApi();
      l = r = 0;
      if (maks > ambangApi / 2 && fabsf(arah) > 0.3f) {   // koreksi kecil biar tetap menghadap api
        l = (int)(arah * PWM_PUTAR * 0.7f);
        r = -l;
      }
      if (maks > ambangApi / 2) waktuApiTerakhir = now;
      bool hilang = now - waktuApiTerakhir > TAHAN_PADAM_MS;
      if (hilang || lama > BATAS_TIUP_MS) {
        l = r = 0;
        bool padam = hilang && apiTerlihatSaatTiup;   // hanya dihitung kalau api memang sempat terlihat
        if (padam) jumlahPadam = jumlahPadam + 1;
        kodePesan = padam ? 11 : 12;
        gantiStatus(P_MUNDUR, now);
      }
      return true;
    }

    case P_MUNDUR: {                         // mundur kembali kira-kira sejauh tadi maju
      l = r = -PWM_MUNDUR;
      uint32_t batas = min((uint32_t)(lamaDekati * 7 / 10), BATAS_MUNDUR_MS);
      if ((lama > 200 && ada && fabsf(e) < 40) || lama > batas) {
        l = r = 0;
        gantiStatus(P_CARI_GARIS, now);
      }
      return true;
    }

    case P_CARI_GARIS: {                     // putar berlawanan arah belokan tadi sampai garis ketemu
      int arah = (jumlahBelok > 0) ? -1 : 1;
      l = arah * PWM_PUTAR;
      r = -arah * PWM_PUTAR;
      if (ada && fabsf(e) < 40 && lama > 150) {
        l = r = 0;
        gantiStatus(P_LANJUT, now);
      } else if (lama > BATAS_GARIS_MS) {
        l = r = 0;
        gantiStatus(P_CARI, now);
        mode = MODE_MANUAL;                  // menyerah: berhenti, aman
        manualKiri = manualKanan = 0;
        kodePesan = 14;
      }
      return true;
    }

    case P_LANJUT:                           // jalan normal, api diabaikan sebentar
      progresDekat = 0;
      if (lama > JEDA_ABAIKAN_MS) gantiStatus(P_CARI, now);
      return false;
  }
  return false;
}

// ================== TUGAS KONTROL (200 Hz) ==================
void tugasKontrol(void *param) {
  TickType_t waktuLalu = xTaskGetTickCount();
  float galatLalu = 0, integral = 0;
  uint32_t waktuHilang = 0, waktuKirim = 0, waktuHz = millis(), hitungLoop = 0;
  int kirimL = 9999, kirimR = 9999, kirimF = 9999;
  int modeLalu = -1;
  float galatHilang = 0;            // galat terakhir sebelum garis hilang
  bool putarBalik = false;
  uint32_t waktuPutarBalik = 0;
  uint32_t waktuSikuKiri = 0, waktuSikuKanan = 0;  // terakhir sensor paling pinggir kena garis

  for (;;) {
    vTaskDelayUntil(&waktuLalu, pdMS_TO_TICKS(PERIODE_KONTROL_MS));
    uint32_t sekarang = millis();

    uint16_t raw[JUMLAH_SENSOR];
    bacaSensor(raw);
    bacaApi();

    int m = mode;

    // --- Kalibrasi: catat nilai min & max tiap sensor ---
    if (m == MODE_KALIBRASI) {
      for (int i = 0; i < JUMLAH_SENSOR; i++) {
        if (raw[i] < calMin[i]) calMin[i] = raw[i];
        if (raw[i] > calMax[i]) calMax[i] = raw[i];
      }
      if (sekarang - mulaiKalibrasi >= LAMA_KALIBRASI_MS) {
        sudahKalibrasi = true;
        mintaSimpanKal = true;
        mode = m = MODE_MANUAL;
        kodePesan = 5;
      }
    }

    float pos = posisi;
    bool ada = olahSensor(raw, pos);
    adaGarisNow = ada;
    float galatSekarang = (pos - 3500.0f) / 35.0f;  // -100 .. +100 (positif = garis di kanan)

    if (m != modeLalu) {  // reset PID saat ganti mode
      integral = 0;
      galatLalu = ada ? galatSekarang : 0;
      garisHilang = false;
      putarBalik = false;
      modeLalu = m;
      gantiStatus(P_CARI, sekarang); // ganti mode: batalkan proses pemadam (fan ikut mati)
    }

    int l = 0, r = 0;

    bool ambilAlih = (m == MODE_AUTO) && prosesPemadam(sekarang, ada, galatSekarang, l, r);
    if (ambilAlih) {                 // sedang memadamkan lilin: PID diistirahatkan
      integral = 0;
      galatLalu = ada ? galatSekarang : 0;
      garisHilang = false;
      putarBalik = false;
      galat = ada ? galatSekarang : 0;
      koreksi = 0;
    } else if (m == MODE_AUTO) {
      float e = 0;
      if (ada) {
        e = galatSekarang;
        garisHilang = false;
        if (!putarBalik) {
          if (nilaiNorm[0] > AMBANG_GARIS) waktuSikuKiri = sekarang;
          if (nilaiNorm[JUMLAH_SENSOR - 1] > AMBANG_GARIS) waktuSikuKanan = sekarang;
        }
      } else {
        if (!garisHilang) {
          garisHilang = true;
          waktuHilang = sekarang;
          galatHilang = galatLalu;
          // Sudut tajam (zigzag): posisi terakhir bisa di tengah, tapi sisi pinggir sempat kena
          bool kiri  = waktuSikuKiri  && sekarang - waktuSikuKiri  <= MEMORI_SIKU_MS;
          bool kanan = waktuSikuKanan && sekarang - waktuSikuKanan <= MEMORI_SIKU_MS;
          if (kiri || kanan) galatHilang = (kanan && (!kiri || waktuSikuKanan > waktuSikuKiri)) ? 100 : -100;
        }
        // Hilang di pinggir (tikungan tajam): belok tajam ke arah terakhir garis terlihat
        e = (galatHilang >= 0) ? 100 : -100;
      }

      bool ujung = !ada && fabsf(galatHilang) < GALAT_UJUNG;
      if (!putarBalik && ujung && sekarang - waktuHilang >= JEDA_UJUNG_MS) {
        putarBalik = true;
        waktuPutarBalik = sekarang;
        kodePesan = 15;
      }

      if (putarBalik) {
        uint32_t lama = sekarang - waktuPutarBalik;
        integral = 0;
        koreksi = 0;
        galat = ada ? galatSekarang : 0;
        if (ada && lama >= MIN_PUTAR_BALIK_MS && fabsf(galatSekarang) < 40) {
          // Garis ketemu lagi di tengah: lanjut PID pada loop berikutnya
          putarBalik = false;
          garisHilang = false;
          galatLalu = galatSekarang;
          waktuSikuKiri = waktuSikuKanan = 0;
          kodePesan = 1;
        } else if (lama > BATAS_PUTAR_BALIK_MS) {
          putarBalik = false;
          mode = MODE_MANUAL;
          manualKiri = manualKanan = 0;
          kodePesan = 14;
        } else {
          int arah = (galatHilang >= 0) ? 1 : -1;   // 1 = putar ke kanan
          l = arah * PWM_PUTAR_BALIK;
          r = -arah * PWM_PUTAR_BALIK;
        }
      } else if (ujung) {
        l = r = kecDasar;             // jeda sebelum putar balik: tetap lurus
        galat = 0;
        koreksi = 0;
      } else if (garisHilang && sekarang - waktuHilang > BATAS_HILANG_MS) {
        mode = MODE_MANUAL;
        manualKiri = manualKanan = 0;
        kodePesan = 6;
        koreksi = 0;
      } else {
        integral = constrain(integral + e, -2000.0f, 2000.0f);
        float k = Kp * e + Ki * integral + Kd * (e - galatLalu);
        galatLalu = e;

        int maks = kecMaks;
        l = constrain((int)(kecDasar + k), -maks, maks);
        r = constrain((int)(kecDasar - k), -maks, maks);
        galat = e;
        koreksi = k;
      }
    } else if (m == MODE_MANUAL) {
      if (sekarang - waktuWeb > BATAS_WEB_MS) { manualKiri = 0; manualKanan = 0; }
      l = manualKiri;
      r = manualKanan;
      galat = ada ? galatSekarang : 0;
      koreksi = 0;
    }
    // MODE_KALIBRASI: motor diam (l = r = 0)

    if (ada) posisi = pos;

    // Zona pelan: api mulai terasa (60% ambang) -> kecepatan line follower dikurangi setengah,
    // supaya saat api benar-benar terdeteksi robot tidak kebablasan
    if (m == MODE_AUTO && !ambilAlih && !putarBalik && statusPadam == P_CARI && pemadamAktif &&
        apiTerkuat() > ambangApi * 6 / 10) { l /= 2; r /= 2; }

    if (m != MODE_AUTO) fanOtomatis = false;
    int f = (fanManual || fanOtomatis) ? kecFan * 255 / 100 : 0;   // PWM fan untuk Nano

    // --- Kirim ke Nano ---
    if (mintaStopDarurat) {
      mintaStopDarurat = false;
      Serial2.print("X\n");
      l = r = 0;
      kirimL = kirimR = kirimF = 0;
      waktuKirim = sekarang;
    } else if (l != kirimL || r != kirimR || f != kirimF || sekarang - waktuKirim >= HEARTBEAT_MS) {
      Serial2.printf("M%d,%d,%d\n", l, r, f);
      kirimL = l;
      kirimR = r;
      kirimF = f;
      waktuKirim = sekarang;
    }
    outKiri = l;
    outKanan = r;
    setEngineSpeed((abs(l) + abs(r)) / 2);   // suara mesin ikut kecepatan rata-rata roda

    // --- Hitung frekuensi loop ---
    hitungLoop++;
    if (sekarang - waktuHz >= 1000) {
      frekLoop = hitungLoop * 1000.0f / (sekarang - waktuHz);
      hitungLoop = 0;
      waktuHz = sekarang;
    }
  }
}

// ================== LCD 2.4" ==================
const char *NAMA_MODE_LCD[] = {"MANUAL", "AUTO", "KALIBRASI"};

const int MATA_W = 100, MATA_H = 100, MATA_Y = 60;
const int MATA_X[2] = {45, 175};
const int PUPIL_R = 22;
const int GESER_MAKS = MATA_W / 2 - PUPIL_R - 6;

const int JALAN_Y = 163, JALAN_H = 12, JARAK_MARKA = 36;   // strip marka jalan
const int RPM_X = 118, RPM_Y = 9, RPM_W = 110, RPM_H = 10; // bar RPM di bar status

const int BAR_X0 = 11, BAR_Y = 178, BAR_W = 32, BAR_H = 36, BAR_JARAK = 6;
const uint16_t WARNA_LATAR_BAR = 0x2104;
const uint16_t WARNA_ASPAL = 0x2104;

int lcdMode = -1, lcdPesan = -1;
int barLalu[JUMLAH_SENSOR];
uint32_t waktuLCD = 0;

GFXcanvas16 *kanvasMata = nullptr, *kanvasJalan = nullptr;
MataRobot mataLalu = {9999, 0, 0, 0, 0, 0, false};
uint32_t kedipBerikut = 0, kedipMulai = 0, waktuGerak = 0;
float posJalan = 0;
int jalanLalu = -1, rpmLaluW = -1;
int apiLalu[3] = {-1, -1, -1};
const int API_X = 238, API_Y = 8, API_W = 24, API_H = 12, API_JARAK = 3;   // indikator api di bar status
uint16_t warnaStatusFg = ILI9341_BLACK;

void gambarSatuMata(Adafruit_GFX &g, int ox, int oy, int i, const MataRobot &m) {
  g.fillRect(ox, oy, MATA_W, MATA_H, ILI9341_BLACK);
  int h = max(8, (int)(MATA_H * m.buka));
  int atas = oy + (MATA_H - h) / 2;
  g.fillRoundRect(ox, atas, MATA_W, h, min(28, h / 2), ILI9341_WHITE);
  if (h <= 30) return;                              // sedang kedip

  int cx = ox + MATA_W / 2 + m.px, cy = oy + MATA_H / 2 + m.py;
  g.fillCircle(cx, cy, m.pr, m.warna);
  g.fillCircle(cx - m.pr / 3, cy - m.pr / 3 - 1, max(4, m.pr / 4), ILI9341_WHITE);   // kilau

  if (m.fokus > 0.02f) {                            // kelopak "serius" saat ngebut
    int dalam = (int)(m.fokus * 42), luar = (int)(m.fokus * 14);
    int L = ox - 1, R = ox + MATA_W, T = atas - 1;
    int yL = T + (i == 0 ? luar : dalam);           // mata kiri: sisi kiri = luar
    int yR = T + (i == 0 ? dalam : luar);
    g.fillTriangle(L, T, R, T, R, yR, ILI9341_BLACK);
    g.fillTriangle(L, T, R, yR, L, yL, ILI9341_BLACK);
  }
}

void gambarStatus(int m) {
  uint16_t bg = (m == MODE_AUTO) ? ILI9341_GREEN : (m == MODE_KALIBRASI) ? ILI9341_BLUE : ILI9341_DARKGREY;
  warnaStatusFg = (m == MODE_KALIBRASI) ? ILI9341_WHITE : ILI9341_BLACK;
  tft.fillRect(0, 0, 320, 28, bg);
  tft.setTextSize(2);
  tft.setTextColor(warnaStatusFg);
  tft.setCursor(8, 6);
  tft.print(NAMA_MODE_LCD[m]);
  for (int i = 0; i < 3; i++) {
    tft.drawRect(API_X + i * (API_W + API_JARAK) - 1, API_Y - 1, API_W + 2, API_H + 2, warnaStatusFg);
    apiLalu[i] = -1;
  }
  tft.drawRect(RPM_X - 1, RPM_Y - 1, RPM_W + 2, RPM_H + 2, warnaStatusFg);
  tft.fillRect(RPM_X, RPM_Y, RPM_W, RPM_H, ILI9341_BLACK);
  rpmLaluW = 0;
}

// Bar RPM: hijau -> kuning -> merah, digambar bertahap (tanpa kedip)
void gambarRPM() {
  float n = (rpmSekarang - RPM_IDLE) / (RPM_MAX - RPM_IDLE);
  int w = constrain((int)(n * RPM_W), 0, RPM_W);
  if (w == rpmLaluW) return;
  if (w > rpmLaluW) {
    const int z1 = RPM_W * 60 / 100, z2 = RPM_W * 85 / 100;
    const int za[3] = {0, z1, z2}, zb[3] = {z1, z2, RPM_W};
    const uint16_t zc[3] = {ILI9341_GREEN, ILI9341_YELLOW, ILI9341_RED};
    for (int z = 0; z < 3; z++) {
      int a = max(rpmLaluW, za[z]), b = min(w, zb[z]);
      if (b > a) tft.fillRect(RPM_X + a, RPM_Y, b - a, RPM_H, zc[z]);
    }
  } else {
    tft.fillRect(RPM_X + w, RPM_Y, rpmLaluW - w, RPM_H, ILI9341_BLACK);
  }
  rpmLaluW = w;
}

void gambarPesan(int kode) {
  tft.fillRect(0, 32, 320, 12, ILI9341_BLACK);
  tft.setTextSize(1);
  tft.setTextColor(ILI9341_LIGHTGREY);
  tft.setCursor(8, 34);
  tft.print(teksPesan[kode]);
}

void gambarBar(int i, int n) {
  int x = BAR_X0 + i * (BAR_W + BAR_JARAK);
  int h = (long)n * BAR_H / 1000;
  bool aktif = n > AMBANG_GARIS;
  int kunci = h * 2 + (aktif ? 1 : 0);
  if (kunci == barLalu[i]) return;  // tidak berubah, lewati
  barLalu[i] = kunci;
  tft.fillRect(x, BAR_Y, BAR_W, BAR_H - h, WARNA_LATAR_BAR);
  tft.fillRect(x, BAR_Y + BAR_H - h, BAR_W, h, aktif ? ILI9341_ORANGE : ILI9341_DARKGREY);
}

// Indikator 3 sensor api (kiri, tengah, kanan) di bar status: hitam -> oranye -> merah
void gambarApi() {
  for (int i = 0; i < 3; i++) {
    int k = apiKuat[i];
    int lv = (k > ambangApi) ? 9 : constrain(k * 8 / max(1, (int)ambangApi), 0, 8);
    if (lv == apiLalu[i]) continue;
    apiLalu[i] = lv;
    uint16_t w;
    if (lv == 9)      w = ILI9341_RED;
    else if (lv == 0) w = ILI9341_BLACK;
    else              w = tft.color565(lv * 30, lv * 16, 0);    // makin terang makin dekat
    tft.fillRect(API_X + i * (API_W + API_JARAK), API_Y, API_W, API_H, w);
  }
}

// Strip jalan: marka bergerak sesuai kecepatan; teks "TIIIN!" saat klakson, "FUUUH~" saat meniup
void gambarJalan(float spd, int arah, int spesial, uint32_t now) {
  bool tin = spesial != 0;
  int kunci;
  if (tin) {
    kunci = 100000 * spesial + (int)((now / 120) % 2);   // teks berkedip
  } else {
    posJalan += arah * spd * 14.0f;
    posJalan = fmodf(posJalan + JARAK_MARKA * 100.0f, (float)JARAK_MARKA);
    kunci = (int)posJalan;
  }
  if (kunci == jalanLalu) return;
  jalanLalu = kunci;

  Adafruit_GFX &g = kanvasJalan ? (Adafruit_GFX &)*kanvasJalan : (Adafruit_GFX &)tft;
  int oy = kanvasJalan ? 0 : JALAN_Y;
  if (tin) {
    bool nyala = kunci & 1;
    uint16_t c = (spesial == 1) ? ILI9341_YELLOW : ILI9341_CYAN;
    g.fillRect(0, oy, 320, JALAN_H, nyala ? c : ILI9341_BLACK);
    g.setTextSize(1);
    g.setTextColor(nyala ? ILI9341_BLACK : c);
    g.setCursor(70, oy + 2);
    g.print(spesial == 1 ? "TIIIN!   TIIIN!   TIIIN!" : "FUUUH~   FUUUH~   FUUUH~");
  } else {
    g.fillRect(0, oy, 320, JALAN_H, WARNA_ASPAL);
    for (int x = (int)posJalan - JARAK_MARKA; x < 320; x += JARAK_MARKA)
      g.fillRect(x, oy + 5, 20, 2, ILI9341_WHITE);
  }
  if (kanvasJalan) tft.drawRGBBitmap(0, JALAN_Y, kanvasJalan->getBuffer(), 320, JALAN_H);
}

bool mataSama(const MataRobot &a, const MataRobot &b) {
  return a.px == b.px && a.py == b.py && a.pr == b.pr && fabsf(a.buka - b.buka) < 0.01f &&
         fabsf(a.fokus - b.fokus) < 0.02f && a.warna == b.warna;
}

void setupLCD() {
  tft.begin(40000000);
  tft.setRotation(1);  // landscape 320x240, coba 3 jika terbalik
  tft.fillScreen(ILI9341_BLACK);
  for (int i = 0; i < JUMLAH_SENSOR; i++) barLalu[i] = -1;

  // Kanvas = gambar di memori dulu, baru dikirim ke layar -> animasi tanpa kedip
  kanvasMata = new GFXcanvas16(MATA_W, MATA_H);
  if (kanvasMata && !kanvasMata->getBuffer()) { delete kanvasMata; kanvasMata = nullptr; }
  kanvasJalan = new GFXcanvas16(320, JALAN_H);
  if (kanvasJalan && !kanvasJalan->getBuffer()) { delete kanvasJalan; kanvasJalan = nullptr; }
  kedipBerikut = millis() + 2000;
}

void updateLCD() {
  if (millis() - waktuLCD < 50) return;  // sekitar 20 kali per detik
  uint32_t now = millis();
  waktuLCD = now;

  int m = mode;
  if (m != lcdMode) { gambarStatus(m); lcdMode = m; lcdPesan = -1; }
  if (kodePesan != lcdPesan) { lcdPesan = kodePesan; gambarPesan(lcdPesan); }
  gambarRPM();
  gambarApi();

  // --- Data gerak ---
  int l = outKiri, r = outKanan;
  float spd = constrain((abs(l) + abs(r)) / 2.0f / PWM_PENUH_SUARA, 0.0f, 1.0f);
  bool jalan = spd > 0.05f;
  int arah = (l + r >= 0) ? 1 : -1;
  float belok = constrain((l - r) / (2.0f * PWM_PENUH_SUARA), -1.0f, 1.0f);   // + = belok kanan
  bool tin = klaksonAktif();
  if (jalan || adaGarisNow) waktuGerak = now;

  // --- Ekspresi mata ---
  MataRobot e = {0, 0, PUPIL_R, 1.0f, 0.0f, ILI9341_BLACK, false};
  if (m == MODE_AUTO && garisHilang) e.warna = ILI9341_RED;
  else if (m == MODE_KALIBRASI)      e.warna = ILI9341_BLUE;

  if (m == MODE_AUTO || adaGarisNow) {
    e.px = constrain((int)(galat / 100.0f * GESER_MAKS), -GESER_MAKS, GESER_MAKS);  // ikut garis
  } else if (jalan) {
    e.px = (int)(belok * GESER_MAKS);                                            // ikut arah belok
  } else if (now - waktuGerak > 3000) {
    e.px = (int)(sinf(now * 0.0012f) * GESER_MAKS * 0.8f);                       // iseng melirik
    e.py = (int)(cosf(now * 0.0009f) * 6);
  }
  if (jalan) {
    e.fokus = spd;                                   // makin ngebut, makin "serius"
    e.py += -(int)(spd * 5);
  }
  // Api: pupil oranye & melirik ke arah api; saat meniup mata "serius"
  int ps = statusPadam;
  bool urusApi = (m == MODE_AUTO) && (ps == P_DEKATI || ps == P_TIUP || ps == P_CARI_API);
  int apiMaks = max(apiKuat[0], max(apiKuat[1], apiKuat[2]));
  if (urusApi || apiMaks > ambangApi) {
    e.warna = 0xFD20;                                    // oranye
    e.px = constrain((apiKuat[2] - apiKuat[0]) * GESER_MAKS / max(1, apiMaks), -GESER_MAKS, GESER_MAKS);
    e.py = 0;
    if (m == MODE_AUTO && ps == P_DEKATI) { e.fokus = 0.3f + 0.4f * progresDekat; e.pr = PUPIL_R + (int)(4 * progresDekat); }  // makin dekat makin fokus
    if (m == MODE_AUTO && ps == P_TIUP) e.fokus = 0.6f;
  }
  if (tin) { e.pr = 13; e.fokus = 0; e.kaget = true; }   // kaget dengar klakson sendiri
  int spesial = tin ? 1 : ((fanManual || fanOtomatis) ? 2 : 0);

  if (now >= kedipBerikut) { kedipMulai = now; kedipBerikut = now + 2500 + random(3500); }
  if (!tin && now - kedipMulai < 140) e.buka = 0.1f;
  e.fokus = roundf(e.fokus * 20) / 20;

  if (!mataSama(e, mataLalu)) {
    for (int i = 0; i < 2; i++) {
      if (kanvasMata) {
        gambarSatuMata(*kanvasMata, 0, 0, i, e);
        tft.drawRGBBitmap(MATA_X[i], MATA_Y, kanvasMata->getBuffer(), MATA_W, MATA_H);
      } else {
        gambarSatuMata(tft, MATA_X[i], MATA_Y, i, e);
      }
    }
    mataLalu = e;
  }

  gambarJalan(spd, arah, spesial, now);

  for (int i = 0; i < JUMLAH_SENSOR; i++) gambarBar(i, nilaiNorm[i]);

  char teks[32];
  snprintf(teks, sizeof(teks), "L%+4d  R%+4d  %3dHz", (int)outKiri, (int)outKanan, (int)frekLoop);
  tft.setTextSize(2);
  tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);  // latar hitam menimpa teks lama
  tft.setCursor(30, 222);
  tft.print(teks);
}

// ================== HALAMAN WEB ==================
const char halamanRC[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="id">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<title>Line Follower</title>
<style>
:root{--bg:#0f1216;--panel:#181d23;--btn:#232a33;--line:#2e3742;--txt:#e8edf2;--dim:#8a96a3;--acc:#f5a524;--ok:#3ccf91;--bad:#ef5350;--blue:#4ea1ff}
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
html,body{overscroll-behavior:none}
body{margin:0;background:var(--bg);color:var(--txt);font-family:system-ui,-apple-system,"Segoe UI",Roboto,sans-serif;-webkit-user-select:none;user-select:none;-webkit-touch-callout:none;display:flex;justify-content:center}
.wrap{width:100%;max-width:760px;padding:14px;display:flex;flex-direction:column;gap:12px}
header{display:flex;justify-content:space-between;align-items:center}
h1{font-size:18px;margin:0}
h2{font-size:12px;letter-spacing:1px;color:var(--dim);margin:0 0 10px;font-weight:600}
.st{font-size:13px;display:flex;align-items:center;gap:6px;color:var(--dim)}
.dot{width:9px;height:9px;border-radius:50%;background:var(--bad)}
.dot.on{background:var(--ok)}
.card{background:var(--panel);border:1px solid var(--line);border-radius:14px;padding:12px}
.modebar{display:flex;align-items:center;justify-content:space-between;gap:10px;margin-bottom:10px}
.badge{font-weight:700;font-size:13px;letter-spacing:1px;padding:6px 10px;border-radius:8px;background:var(--btn)}
.badge.auto{background:var(--ok);color:#06210f}
.badge.kal{background:var(--blue);color:#061424}
#msg{font-size:12px;color:var(--dim);text-align:right}
.btns{display:grid;grid-template-columns:1fr 1fr 1fr;gap:10px}
.btns button,#simpan{height:52px;border-radius:12px;border:1px solid var(--line);background:var(--btn);color:var(--txt);font-size:15px;font-weight:700;letter-spacing:1px}
#start{background:#173a2a;border-color:#22583f;color:#7ff0b8}
#end{background:#3a2f17;border-color:#5c4920;color:#ffd27f}
#kal{background:#172c44;border-color:#22456b;color:#9cc8ff}
button:active{filter:brightness(1.3)}
.bars{display:grid;grid-template-columns:repeat(8,1fr);gap:6px;height:130px}
.sb{display:flex;flex-direction:column;align-items:center;gap:4px}
.tube{flex:1;width:100%;background:var(--btn);border-radius:6px;position:relative;overflow:hidden}
.tube i{position:absolute;left:0;right:0;bottom:0;height:0;background:#56626f}
.tube i.on{background:var(--acc)}
.sv{font-size:11px;font-variant-numeric:tabular-nums}
.sn{font-size:10px;color:var(--dim)}
.track{height:16px;background:var(--btn);border-radius:8px;position:relative;margin:12px 0 10px}
.track:after{content:"";position:absolute;left:50%;top:-3px;bottom:-3px;width:2px;background:var(--line)}
#mk{position:absolute;top:-4px;width:24px;height:24px;margin-left:-12px;border-radius:50%;background:var(--acc);left:50%;transition:left .08s linear;box-shadow:0 0 0 3px rgba(245,165,36,.2)}
#mk.lost{background:var(--bad)}
.stats{display:grid;grid-template-columns:repeat(3,1fr);gap:8px}
.stat{background:var(--btn);border-radius:10px;padding:8px}
.stat span{display:block;font-size:10px;color:var(--dim);letter-spacing:.5px}
.stat b{font-size:16px;font-variant-numeric:tabular-nums}
.pid{display:grid;grid-template-columns:repeat(4,1fr);gap:8px}
.pid label{font-size:11px;color:var(--dim);display:flex;flex-direction:column;gap:4px}
.pid input{width:100%;height:40px;border-radius:10px;border:1px solid var(--line);background:var(--btn);color:var(--txt);font-size:15px;padding:0 8px;-webkit-user-select:text;user-select:text}
.pidbawah{display:flex;flex-wrap:wrap;gap:10px;align-items:center;margin-top:10px}
.apibar{display:grid;grid-template-columns:repeat(3,1fr);gap:10px;height:110px}
.tube i.api{background:#ff7043}
.tube b{position:absolute;left:0;right:0;height:2px;background:rgba(255,255,255,.6)}
#fan{width:100%;height:48px;margin-top:10px;border-radius:12px;border:1px solid #22456b;background:#172c44;color:#9cc8ff;font-size:15px;font-weight:700;letter-spacing:1px}
#fan.on{background:#4ea1ff;color:#061424}
.cek{display:flex;align-items:center;gap:8px;font-size:13px;color:var(--dim);flex:1}
.cek input{width:20px;height:20px;accent-color:var(--acc)}
#simpan{height:44px;padding:0 20px;background:var(--acc);color:#111;border:none}
.sticks{display:grid;grid-template-columns:1fr 1fr;gap:12px;transition:opacity .2s}
.sticks.mati{opacity:.35;pointer-events:none}
.zone{height:250px;display:flex;flex-direction:column;align-items:center;gap:8px;background:var(--btn);border-radius:12px;padding:10px}
.lbl{font-size:12px;color:var(--dim);display:flex;justify-content:space-between;width:100%}
.lbl b{color:var(--txt);font-variant-numeric:tabular-nums}
.area{flex:1;width:100%;display:flex;align-items:center;justify-content:center}
.stick{position:relative;touch-action:none;background:var(--panel);border:1px solid var(--line);border-radius:999px}
.stick.v{width:90px;height:200px}
.stick.h{width:100%;max-width:240px;height:90px}
.knob{position:absolute;left:50%;top:50%;width:72px;height:72px;margin:-36px 0 0 -36px;border-radius:50%;background:radial-gradient(circle at 35% 30%,#4a5562,#2c343e);border:2px solid #56626f;pointer-events:none;transition:transform .12s ease-out}
.stick.aktif .knob{transition:none;border-color:var(--acc)}
.row{display:flex;justify-content:space-between;font-size:13px;color:var(--dim);margin-top:10px}
.row b{color:var(--txt)}
input[type=range]{width:100%;accent-color:var(--acc);height:26px}
#stop{width:100%;height:58px;border-radius:14px;border:1px solid #5a2a2d;background:#3a1d1f;color:#ff8a80;font-size:17px;font-weight:700;letter-spacing:2px;touch-action:none}
#stop.act{background:var(--bad);color:#fff}
#klakson{width:100%;height:64px;border-radius:14px;border:1px solid #6b5a12;background:#3d3410;color:#ffe066;font-size:18px;font-weight:700;letter-spacing:2px;touch-action:none}
#klakson.act{background:#ffd60a;color:#222}
.hint{font-size:11px;color:var(--dim);text-align:center;line-height:1.5}
@media (max-width:480px){.pid{grid-template-columns:repeat(3,1fr)}.stats{grid-template-columns:repeat(3,1fr)}}
</style>
</head>
<body>
<div class="wrap">
  <header>
    <h1>Line Follower</h1>
    <div class="st"><span class="dot" id="dot"></span><span id="stx">Menghubungkan...</span></div>
  </header>

  <div class="card">
    <div class="modebar"><span class="badge" id="mode">MANUAL</span><span id="msg">-</span></div>
    <div class="btns">
      <button id="start">START</button>
      <button id="end">END</button>
      <button id="kal">KALIBRASI</button>
    </div>
  </div>

  <div class="card">
    <h2>SENSOR (KIRI &rarr; KANAN)</h2>
    <div class="bars" id="bars"></div>
    <div class="track"><div id="mk"></div></div>
    <div class="stats">
      <div class="stat"><span>POSISI</span><b id="pos">-</b></div>
      <div class="stat"><span>ERROR</span><b id="err">-</b></div>
      <div class="stat"><span>KOREKSI PID</span><b id="kor">-</b></div>
      <div class="stat"><span>MOTOR KIRI</span><b id="ml">0</b></div>
      <div class="stat"><span>MOTOR KANAN</span><b id="mr">0</b></div>
      <div class="stat"><span>LOOP</span><b id="hz">-</b></div>
    </div>
  </div>

  <div class="card">
    <h2>SENSOR API &amp; PEMADAM</h2>
    <div class="apibar">
      <div class="sb"><div class="tube"><i id="fa0"></i><b id="ta0"></b></div><div class="sv" id="va0">0</div><div class="sn">KIRI</div></div>
      <div class="sb"><div class="tube"><i id="fa1"></i><b id="ta1"></b></div><div class="sv" id="va1">0</div><div class="sn">TENGAH</div></div>
      <div class="sb"><div class="tube"><i id="fa2"></i><b id="ta2"></b></div><div class="sv" id="va2">0</div><div class="sn">KANAN</div></div>
    </div>
    <div class="row"><span>Status pemadam</span><b id="pst">-</b></div>
    <div class="row"><span>Lilin padam</span><b id="jp">0</b></div>
    <button id="fan">FAN: MATI</button>
  </div>

  <div class="card">
    <h2>PID</h2>
    <div class="pid">
      <label>Kp<input id="kp" type="number" step="any" inputmode="decimal"></label>
      <label>Ki<input id="ki" type="number" step="any" inputmode="decimal"></label>
      <label>Kd<input id="kd" type="number" step="any" inputmode="decimal"></label>
      <label>Kec. dasar<input id="base" type="number" min="0" max="255" inputmode="numeric"></label>
      <label>Kec. maks<input id="max" type="number" min="0" max="255" inputmode="numeric"></label>
      <label>Ambang api<input id="amb" type="number" min="0" max="1000" inputmode="numeric"></label>
      <label>Jarak tiup<input id="dkt" type="number" min="0" max="1000" inputmode="numeric"></label>
      <label>Fan (%)<input id="fpw" type="number" min="0" max="100" inputmode="numeric"></label>
    </div>
    <div class="pidbawah">
      <label class="cek"><input type="checkbox" id="inv">Balik sensor (garis harus terlihat oranye)</label>
      <label class="cek"><input type="checkbox" id="pem">Pemadam lilin otomatis (AUTO)</label>
      <button id="simpan">SIMPAN</button>
    </div>
  </div>

  <div class="card">
    <h2>MANUAL (NONAKTIF SAAT AUTO)</h2>
    <div class="sticks" id="sticks">
      <div class="zone">
        <div class="lbl"><span>GAS</span><b id="vg">0%</b></div>
        <div class="area"><div class="stick v" id="sg"><div class="knob"></div></div></div>
      </div>
      <div class="zone">
        <div class="lbl"><span>BELOK</span><b id="vb">0%</b></div>
        <div class="area"><div class="stick h" id="sb"><div class="knob"></div></div></div>
      </div>
    </div>
    <div class="row"><span>PWM maksimum manual</span><b id="vs">200</b></div>
    <input type="range" id="spd" min="0" max="255" value="200">
    <div class="row"><span>Kekuatan belok</span><b id="vt">70%</b></div>
    <input type="range" id="trn" min="0" max="100" value="70">
  </div>

  <button id="klakson">KLAKSON (TAHAN)</button>
  <button id="stop">STOP DARURAT</button>
  <div class="hint">Kalibrasi: tekan KALIBRASI lalu geser robot pelan ke kiri-kanan melewati garis selama 5 detik.<br>
  Keyboard: W/S gas, A/D belok, H = klakson, Spasi = STOP.</div>
</div>

<script>
var $ = function(id){ return document.getElementById(id); };
var gas = 0, belok = 0, sibuk = false, isiPID = false, modeNow = 0;
var NAMA_MODE = ["MANUAL", "AUTO", "KALIBRASI"];
var NAMA_PADAM = ["Mencari api", "Mengikuti api", "Meniup lilin", "Mundur", "Mencari garis", "Lanjut jalan", "Api hilang, mundur mencari"];

// --- Bar sensor ---
var isiBar = "";
for (var i = 0; i < 8; i++) {
  isiBar += '<div class="sb"><div class="tube"><i id="f' + i + '"></i></div><div class="sv" id="v' + i + '">0</div><div class="sn" id="n' + i + '">#' + i + '</div></div>';
}
$("bars").innerHTML = isiBar;

// --- Joystick satu sumbu ---
function buatStick(el, sumbu, ubah){
  var knob = el.querySelector(".knob"), idJari = null;
  function jarak(){
    var r = el.getBoundingClientRect();
    return ((sumbu === "y" ? r.height : r.width) - knob.offsetWidth) / 2;
  }
  function gambar(v){
    var j = jarak();
    knob.style.transform = sumbu === "y" ? "translateY(" + (-v * j) + "px)" : "translateX(" + (v * j) + "px)";
  }
  function dariPosisi(e){
    var r = el.getBoundingClientRect(), j = jarak();
    var v = sumbu === "y" ? -(e.clientY - (r.top + r.height / 2)) / j : (e.clientX - (r.left + r.width / 2)) / j;
    v = Math.max(-1, Math.min(1, v));
    gambar(v);
    ubah(Math.abs(v) < 0.08 ? 0 : v);
  }
  function selesai(e){
    if (e.pointerId !== idJari) return;
    idJari = null; el.classList.remove("aktif"); gambar(0); ubah(0, true);
  }
  el.addEventListener("pointerdown", function(e){
    if (idJari !== null) return;
    e.preventDefault(); idJari = e.pointerId; el.setPointerCapture(idJari);
    el.classList.add("aktif"); dariPosisi(e);
  });
  el.addEventListener("pointermove", function(e){ if (e.pointerId === idJari) dariPosisi(e); });
  el.addEventListener("pointerup", selesai);
  el.addEventListener("pointercancel", selesai);
  el.addEventListener("lostpointercapture", selesai);
  return { gambar: gambar, dipegang: function(){ return idJari !== null; } };
}

function hitungManual(){
  if (modeNow !== 0) return [0, 0];
  var s = +$("spd").value, b = belok * $("trn").value / 100;
  var l = gas + b, r = gas - b, m = Math.max(1, Math.abs(l), Math.abs(r));
  return [Math.round(l / m * s), Math.round(r / m * s)];
}

// --- Komunikasi ---
function status(ok){
  $("dot").classList.toggle("on", ok);
  $("stx").textContent = ok ? "Terhubung" : "Terputus";
}

function ambil(url, paksa, tanganiData){
  if (sibuk && !paksa) return;
  sibuk = true;
  var c = new AbortController();
  var to = setTimeout(function(){ c.abort(); }, 500);
  fetch(url, {signal: c.signal, cache: "no-store"})
    .then(function(x){ if (!x.ok) throw 0; return x.json(); })
    .then(function(d){ status(true); tampilData(d); })
    .catch(function(){ status(false); })
    .finally(function(){ clearTimeout(to); sibuk = false; });
}

function poll(paksa){
  var v = hitungManual();
  ambil("/data?l=" + v[0] + "&r=" + v[1], paksa);
}

function tampilData(d){
  modeNow = d.m;
  var b = $("mode");
  b.textContent = NAMA_MODE[d.m] + (d.m === 2 ? " " + Math.ceil(d.cal / 1000) + "s" : "");
  b.className = "badge" + (d.m === 1 ? " auto" : d.m === 2 ? " kal" : "");
  $("msg").textContent = d.msg;
  $("sticks").classList.toggle("mati", d.m !== 0);

  for (var i = 0; i < 8; i++) {
    var f = $("f" + i);
    f.style.height = (d.n[i] / 10) + "%";
    f.className = d.n[i] > d.th ? "on" : "";
    $("v" + i).textContent = d.n[i];
    $("n" + i).textContent = "#" + d.idx[i] + " " + d.raw[i];
  }

  var mk = $("mk");
  mk.style.left = (d.pos / 70) + "%";
  mk.className = d.ada ? "" : "lost";

  $("pos").textContent = d.ada ? Math.round(d.pos) : "hilang";
  $("err").textContent = d.e.toFixed(1);
  $("kor").textContent = d.k.toFixed(1);
  $("ml").textContent = d.l;
  $("mr").textContent = d.r;
  $("hz").textContent = Math.round(d.hz) + " Hz";

  for (var a = 0; a < 3; a++) {
    var fa = $("fa" + a);
    fa.style.height = (d.f[a] / 10) + "%";
    fa.className = d.f[a] > d.amb ? "api" : "";
    $("ta" + a).style.bottom = (d.amb / 10) + "%";
    $("va" + a).textContent = d.f[a];
  }
  $("pst").textContent = d.pem ? NAMA_PADAM[d.ps] + (d.ps === 1 ? " (" + d.pg + "%)" : "") : "Nonaktif";
  $("jp").textContent = d.jp;
  $("fan").textContent = "FAN: " + (d.fan ? "NYALA" : "MATI");
  $("fan").classList.toggle("on", !!d.fan);

  if (!isiPID) {  // isi form PID sekali saja saat halaman dibuka
    isiPID = true;
    $("kp").value = d.kp; $("ki").value = d.ki; $("kd").value = d.kd;
    $("base").value = d.base; $("max").value = d.max; $("inv").checked = !!d.inv;
    $("amb").value = d.amb; $("dkt").value = d.dkt; $("fpw").value = d.fpw; $("pem").checked = !!d.pem;
  }
}

// --- Tombol ---
function tombol(id, url){
  $(id).addEventListener("click", function(){ ambil(url, true); });
}
tombol("start", "/start");
tombol("end", "/end");
tombol("kal", "/kal");

$("simpan").addEventListener("click", function(){
  var q = "kp=" + $("kp").value + "&ki=" + $("ki").value + "&kd=" + $("kd").value +
          "&base=" + $("base").value + "&max=" + $("max").value + "&inv=" + ($("inv").checked ? 1 : 0) +
          "&amb=" + $("amb").value + "&dkt=" + $("dkt").value + "&fpw=" + $("fpw").value + "&pem=" + ($("pem").checked ? 1 : 0);
  ambil("/pid?" + q, true);
});

$("inv").addEventListener("change", function(){ $("simpan").click(); });
$("pem").addEventListener("change", function(){ $("simpan").click(); });
tombol("fan", "/fan");

var stickGas = buatStick($("sg"), "y", function(v, lepas){ gas = v; $("vg").textContent = Math.round(v * 100) + "%"; if (lepas) poll(true); });
var stickBelok = buatStick($("sb"), "x", function(v, lepas){ belok = v; $("vb").textContent = Math.round(v * 100) + "%"; if (lepas) poll(true); });

function stopDarurat(){
  gas = 0; belok = 0; kunci = {};
  stickGas.gambar(0); stickBelok.gambar(0);
  ambil("/stop", true);
  $("stop").classList.add("act");
  setTimeout(function(){ $("stop").classList.remove("act"); }, 200);
}
$("stop").addEventListener("pointerdown", function(e){ e.preventDefault(); stopDarurat(); });

// --- Klakson: bunyi selama ditahan ---
var tinAktif = false, tinTimer = null;
function kirimKlakson(on){ fetch("/klakson?on=" + (on ? 1 : 0), {cache: "no-store"}).catch(function(){}); }
function klakson(on){
  if (on === tinAktif) return;
  tinAktif = on;
  $("klakson").classList.toggle("act", on);
  kirimKlakson(on);
  clearInterval(tinTimer);
  if (on) tinTimer = setInterval(function(){ kirimKlakson(true); }, 250);  // perpanjang selama ditahan
}
var tbKlakson = $("klakson");
tbKlakson.addEventListener("pointerdown", function(e){ e.preventDefault(); tbKlakson.setPointerCapture(e.pointerId); klakson(true); });
["pointerup", "pointercancel", "lostpointercapture"].forEach(function(ev){ tbKlakson.addEventListener(ev, function(){ klakson(false); }); });
document.addEventListener("contextmenu", function(e){ if (e.target.tagName !== "INPUT") e.preventDefault(); });

$("spd").addEventListener("input", function(){ $("vs").textContent = this.value; });
$("trn").addEventListener("input", function(){ $("vt").textContent = this.value + "%"; });

// --- Keyboard ---
var kunci = {};
var dipakai = ["KeyW","KeyS","KeyA","KeyD","ArrowUp","ArrowDown","ArrowLeft","ArrowRight"];
function dariKeyboard(){
  if (!stickGas.dipegang()) {
    gas = (kunci.KeyW || kunci.ArrowUp ? 1 : 0) - (kunci.KeyS || kunci.ArrowDown ? 1 : 0);
    stickGas.gambar(gas);
  }
  if (!stickBelok.dipegang()) {
    belok = (kunci.KeyD || kunci.ArrowRight ? 1 : 0) - (kunci.KeyA || kunci.ArrowLeft ? 1 : 0);
    stickBelok.gambar(belok);
  }
  poll(true);
}
document.addEventListener("keydown", function(e){
  if (e.target.tagName === "INPUT" && e.target.type !== "range") return;
  if (e.code === "Space"){ e.preventDefault(); stopDarurat(); return; }
  if (e.code === "KeyH"){ e.preventDefault(); klakson(true); return; }
  if (dipakai.indexOf(e.code) < 0) return;
  e.preventDefault();
  if (kunci[e.code]) return;
  kunci[e.code] = true; dariKeyboard();
});
document.addEventListener("keyup", function(e){
  if (e.code === "KeyH") { klakson(false); return; }
  if (dipakai.indexOf(e.code) < 0) return;
  kunci[e.code] = false; dariKeyboard();
});

function amankan(){ klakson(false); kunci = {}; gas = 0; belok = 0; stickGas.gambar(0); stickBelok.gambar(0); poll(true); }
window.addEventListener("blur", amankan);
document.addEventListener("visibilitychange", function(){ if (document.hidden) amankan(); });

// Ambil data realtime + kirim joystick tiap 100 ms
setInterval(function(){ poll(false); }, 100);
poll(true);
</script>
</body>
</html>
)rawliteral";

// ================== HANDLER WEB ==================
void kirimData() {
  char buf[900];
  int n = 0;
  int m = mode;
  uint32_t sisaKal = 0;
  if (m == MODE_KALIBRASI) {
    uint32_t lewat = millis() - mulaiKalibrasi;
    sisaKal = lewat < LAMA_KALIBRASI_MS ? LAMA_KALIBRASI_MS - lewat : 0;
  }

  n += snprintf(buf + n, sizeof(buf) - n, "{\"m\":%d,\"msg\":\"%s\",\"cal\":%u,\"th\":%d,\"n\":[",
                m, teksPesan[kodePesan], (unsigned)sisaKal, AMBANG_GARIS);
  for (int i = 0; i < JUMLAH_SENSOR; i++)
    n += snprintf(buf + n, sizeof(buf) - n, "%s%d", i ? "," : "", nilaiNorm[i]);
  n += snprintf(buf + n, sizeof(buf) - n, "],\"raw\":[");
  for (int i = 0; i < JUMLAH_SENSOR; i++)
    n += snprintf(buf + n, sizeof(buf) - n, "%s%u", i ? "," : "", nilaiMentah[i]);
  n += snprintf(buf + n, sizeof(buf) - n, "],\"idx\":[");
  for (int i = 0; i < JUMLAH_SENSOR; i++)
    n += snprintf(buf + n, sizeof(buf) - n, "%s%d", i ? "," : "", urutanSensor[i]);
  n += snprintf(buf + n, sizeof(buf) - n,
                "],\"pos\":%.0f,\"ada\":%d,\"e\":%.2f,\"k\":%.2f,\"l\":%d,\"r\":%d,\"hz\":%.0f,"
                "\"kp\":%g,\"ki\":%g,\"kd\":%g,\"base\":%d,\"max\":%d,\"inv\":%d,"
                "\"f\":[%d,%d,%d],\"amb\":%d,\"dkt\":%d,\"fpw\":%d,\"pg\":%d,\"pem\":%d,\"ps\":%d,\"jp\":%d,\"fan\":%d}",
                (float)posisi, adaGarisNow ? 1 : 0, (float)galat, (float)koreksi, outKiri, outKanan, (float)frekLoop,
                (float)Kp, (float)Ki, (float)Kd, (int)kecDasar, (int)kecMaks, balikSensor ? 1 : 0,
                (int)apiKuat[0], (int)apiKuat[1], (int)apiKuat[2], (int)ambangApi, (int)ambangDekat, (int)kecFan, (int)(progresDekat * 100), pemadamAktif ? 1 : 0,
                (int)statusPadam, (int)jumlahPadam, (fanManual || fanOtomatis) ? 1 : 0);

  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", buf);
}

void handleRoot() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html", halamanRC);
}

void handleData() {
  waktuWeb = millis();
  if (mode == MODE_MANUAL && server.hasArg("l") && server.hasArg("r")) {
    manualKiri  = constrain((int)server.arg("l").toInt(), -255, 255);
    manualKanan = constrain((int)server.arg("r").toInt(), -255, 255);
  }
  kirimData();
}

void handleStart() {
  waktuWeb = millis();
  if (mode != MODE_KALIBRASI) {
    manualKiri = manualKanan = 0;
    mode = MODE_AUTO;
    kodePesan = sudahKalibrasi ? 1 : 8;
    fanManual = false;
  }
  kirimData();
}

void handleEnd() {
  waktuWeb = millis();
  fanManual = false;
  mode = MODE_MANUAL;
  manualKiri = manualKanan = 0;
  kodePesan = 2;
  kirimData();
}

void handleStop() {
  waktuWeb = millis();
  fanManual = false;
  mode = MODE_MANUAL;
  manualKiri = manualKanan = 0;
  mintaStopDarurat = true;
  kodePesan = 3;
  kirimData();
}

void handleKal() {
  waktuWeb = millis();
  if (mode != MODE_AUTO) {
    manualKiri = manualKanan = 0;
    for (int i = 0; i < JUMLAH_SENSOR; i++) { calMin[i] = 4095; calMax[i] = 0; }
    mulaiKalibrasi = millis();
    mode = MODE_KALIBRASI;
    kodePesan = 4;
  }
  kirimData();
}

void handleKlakson() {
  if (server.hasArg("on") && server.arg("on").toInt() == 1) klaksonSampai = millis() + 600;  // aman: mati sendiri kalau HP putus
  else klaksonSampai = 0;
  server.send(200, "text/plain", "ok");
}

void handleFan() {               // tombol FAN di web: nyala/mati manual (untuk tes)
  waktuWeb = millis();
  fanManual = !fanManual;
  kirimData();
}

void handlePID() {
  waktuWeb = millis();
  if (server.hasArg("kp"))   Kp = server.arg("kp").toFloat();
  if (server.hasArg("ki"))   Ki = server.arg("ki").toFloat();
  if (server.hasArg("kd"))   Kd = server.arg("kd").toFloat();
  if (server.hasArg("base")) kecDasar = constrain((int)server.arg("base").toInt(), 0, 255);
  if (server.hasArg("max"))  kecMaks  = constrain((int)server.arg("max").toInt(), 0, 255);
  if (server.hasArg("inv"))  balikSensor = server.arg("inv").toInt() != 0;
  if (server.hasArg("amb"))  ambangApi = constrain((int)server.arg("amb").toInt(), 0, 1000);
  if (server.hasArg("fpw"))  kecFan = constrain((int)server.arg("fpw").toInt(), 0, 100);
  if (server.hasArg("dkt"))  ambangDekat = constrain((int)server.arg("dkt").toInt(), 0, 1000);
  if (ambangDekat <= ambangApi) ambangDekat = min(1000, (int)ambangApi + 100);   // jarak tiup harus lebih dekat
  if (server.hasArg("pem"))  pemadamAktif = server.arg("pem").toInt() != 0;
  simpanPID();
  kodePesan = 7;
  kirimData();
}

// ================== SETUP & LOOP ==================
void setup() {
  Serial.begin(115200);
  Serial2.begin(BAUD_NANO, SERIAL_8N1, RXD2, TXD2);

  pinMode(PIN_IN1, OUTPUT);
  pinMode(PIN_IN2, OUTPUT);
  analogReadResolution(12);  // 0..4095, rentang baca default 0 - ~3,3V

  muatPengaturan();

  WiFi.mode(WIFI_AP);
  WiFi.softAP(namaWiFi, sandiWiFi);
  WiFi.setSleep(false);

  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.on("/start", handleStart);
  server.on("/end", handleEnd);
  server.on("/stop", handleStop);
  server.on("/kal", handleKal);
  server.on("/pid", handlePID);
  server.on("/klakson", handleKlakson);
  server.on("/fan", handleFan);
  server.onNotFound([]() { server.send(404, "text/plain", "Tidak ditemukan"); });
  server.begin();

  Serial.println();
  Serial.print("WiFi: ");
  Serial.println(namaWiFi);
  Serial.print("Buka di browser: http://");
  Serial.println(WiFi.softAPIP());

  setupLCD();
  setupSuara();

  // Loop kontrol berjalan terpisah agar tidak terganggu web
  xTaskCreatePinnedToCore(tugasKontrol, "kontrol", 4096, NULL, 2, NULL, 1);
}

void loop() {
  server.handleClient();
  updateLCD();

  if (mintaSimpanKal) {
    mintaSimpanKal = false;
    simpanKalibrasi();
    Serial.println("Kalibrasi tersimpan");
  }
  delay(1);
}