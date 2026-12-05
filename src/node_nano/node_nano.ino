// Arduino Uno / Nano ATmega328P
// 2 BTS7960 untuk 2 dinamo DC + FAN pemadam (modul MOSFET, PWM), dikendalikan ESP32
//
// Sambungan (satu arah): TX ESP32 (GPIO17) -> D2 Nano, GND <-> GND
// D3 dipakai SoftwareSerial sebagai TX, tidak perlu disambung.
//
// Motor 1 (pin 5 & 6)  = roda KIRI
// Motor 2 (pin 9 & 10) = roda KANAN
// Jika arah putar salah, ubah balikMotor1 / balikMotor2.
// Jika kiri-kanan tertukar, tukar isi motorKiri dan motorKanan.
//
// FAN pemadam (modul MOSFET): SIG/PWM -> D11, GND modul -> GND Nano.
//   V+ / VIN modul -> sumber fan (sesuai tegangan fan), motor fan ke output modul.
//   PWM D11 dibuat 31 kHz supaya fan tidak berbunyi "nging".
//
// Format perintah (diakhiri '\n'):
//   M200,-150 -> motor kiri +200, motor kanan -150 (rentang -255..255, minus = mundur)
//   M200,-150,180 -> sama, ditambah fan PWM 180 (0..255). Angka ketiga boleh tidak ada.
//   K200      -> fan saja PWM 200 (K0 = mati)
//   F200      -> keduanya maju PWM 200
//   B200      -> keduanya mundur PWM 200
//   S         -> berhenti halus
//   X         -> berhenti darurat (langsung 0)
//   P         -> heartbeat saja
// Tanpa perintah selama batasWatchdog ms -> motor & fan berhenti otomatis.

#include <SoftwareSerial.h>

const byte pinRxNano = 2;
const byte pinTxNano = 3;
SoftwareSerial linkESP(pinRxNano, pinTxNano);

const unsigned long jedaRamp      = 3;
const int           langkahRamp   = 51;   // hampir tanpa ramp, supaya PID responsif
const unsigned long jedaBalikArah = 20;
const unsigned long batasWatchdog = 300;  // ESP32 mati -> motor berhenti cepat

const byte pinFan     = 11;              // PWM Timer2 (pin 5,6,9,10 sudah dipakai motor)
const int  langkahFan = 3;               // soft-start: naik 3 per 3 ms (~0,25 detik ke penuh)
int fanTarget   = 0;                     // 0..255
int fanSekarang = 0;

struct Motor {
  byte pinKanan;     // RPWM BTS7960
  byte pinKiri;      // LPWM BTS7960
  bool balik;        // balik arah putar
  int  sekarang;     // PWM bertanda saat ini (-255..255)
  int  target;       // PWM bertanda tujuan
  int  arahTerakhir; // 1 maju, -1 mundur, 0 belum pernah
  unsigned long waktuNol;
};

Motor motorKiri  = {9, 10, false, 0, 0, 0, 0};
Motor motorKanan = {5, 6,  false, 0, 0, 0, 0};

unsigned long waktuRamp = 0;
unsigned long waktuPerintahTerakhir = 0;

char bufPerintah[24];
byte idxBuf = 0;

void tulisMotor(Motor &m, int nilai) {
  bool maju = nilai >= 0;
  if (m.balik) maju = !maju;
  int pwm = constrain(abs(nilai), 0, 255);

  // Matikan pin lawan dulu sebelum memberi PWM
  if (maju) {
    analogWrite(m.pinKiri, 0);
    analogWrite(m.pinKanan, pwm);
  } else {
    analogWrite(m.pinKanan, 0);
    analogWrite(m.pinKiri, pwm);
  }
}

void tulisFan(int nilai) {
  fanSekarang = constrain(nilai, 0, 255);
  analogWrite(pinFan, fanSekarang);
}

// Soft-start fan: naik bertahap supaya lonjakan arus tidak membuat board reset; turun langsung
void updateFan() {
  if (fanSekarang == fanTarget) return;
  if (fanTarget < fanSekarang) tulisFan(fanTarget);
  else tulisFan(min(fanTarget, fanSekarang + langkahFan));
}

void setFan(int nilai) {
  nilai = constrain(nilai, 0, 255);
  if (nilai != fanTarget) { Serial.print("Fan "); Serial.println(nilai); }
  fanTarget = nilai;
}

void berhentiDarurat() {
  unsigned long sekarang = millis();
  fanTarget = 0;
  tulisFan(0);
  Motor *semua[2] = {&motorKiri, &motorKanan};
  for (byte i = 0; i < 2; i++) {
    semua[i]->target = 0;
    semua[i]->sekarang = 0;
    semua[i]->waktuNol = sekarang;
    analogWrite(semua[i]->pinKanan, 0);
    analogWrite(semua[i]->pinKiri, 0);
  }
}

// Naik/turun PWM perlahan. Saat ganti arah, PWM turun ke 0,
// lalu diam jedaBalikArah ms sebelum berputar ke arah sebaliknya.
void updateMotor(Motor &m, unsigned long sekarang) {
  if (m.sekarang == m.target) return;

  if (m.sekarang == 0) {
    int arahTarget = (m.target > 0) ? 1 : -1;
    if (arahTarget != m.arahTerakhir && sekarang - m.waktuNol < jedaBalikArah) {
      return;  // tunggu poros diam sebelum balik arah
    }
    m.arahTerakhir = arahTarget;
  }

  // Kalau ganti arah, turun dulu sampai 0
  int tujuan = m.target;
  if ((m.sekarang > 0 && m.target < 0) || (m.sekarang < 0 && m.target > 0)) {
    tujuan = 0;
  }

  int selisih = tujuan - m.sekarang;
  m.sekarang += constrain(selisih, -langkahRamp, langkahRamp);
  if (m.sekarang == 0) m.waktuNol = sekarang;

  tulisMotor(m, m.sekarang);
}

void setTarget(int kiri, int kanan) {
  kiri  = constrain(kiri, -255, 255);
  kanan = constrain(kanan, -255, 255);

  if (kiri != motorKiri.target || kanan != motorKanan.target) {
    Serial.print("Target kiri ");
    Serial.print(kiri);
    Serial.print(" | kanan ");
    Serial.println(kanan);
  }

  motorKiri.target  = kiri;
  motorKanan.target = kanan;
}

void prosesPerintah(char *buf) {
  char cmd  = toupper(buf[0]);
  int nilai = constrain(atoi(buf + 1), 0, 255);

  switch (cmd) {
    case 'M': {
      char *koma = strchr(buf, ',');
      if (koma == NULL) return;  // format salah, abaikan
      setTarget(atoi(buf + 1), atoi(koma + 1));
      char *koma2 = strchr(koma + 1, ',');
      if (koma2 != NULL) setFan(atoi(koma2 + 1));   // angka ketiga = fan
      break;
    }
    case 'K': setFan(nilai); break;
    case 'F': setTarget(nilai, nilai);   break;
    case 'B': setTarget(-nilai, -nilai); break;
    case 'S': setTarget(0, 0);           break;
    case 'X':
      berhentiDarurat();
      Serial.println("STOP DARURAT");
      break;
    case 'P': break;
    default: return;  // perintah tidak dikenal, abaikan
  }

  waktuPerintahTerakhir = millis();
}

void bacaPerintah() {
  while (linkESP.available()) {
    char c = linkESP.read();
    if (c == '\r') continue;

    if (c == '\n') {
      bufPerintah[idxBuf] = '\0';
      if (idxBuf > 0) prosesPerintah(bufPerintah);
      idxBuf = 0;
    } else if (idxBuf < sizeof(bufPerintah) - 1) {
      bufPerintah[idxBuf++] = c;
    } else {
      idxBuf = 0;  // terlalu panjang, buang
    }
  }
}

void cekWatchdog() {
  bool bergerak = motorKiri.target != 0 || motorKanan.target != 0 || fanTarget != 0;
  if (bergerak && millis() - waktuPerintahTerakhir > batasWatchdog) {
    setTarget(0, 0);
    setFan(0);
    Serial.println("TIMEOUT: tidak ada perintah dari ESP32, motor berhenti");
  }
}

void setup() {
  pinMode(motorKiri.pinKanan, OUTPUT);
  pinMode(motorKiri.pinKiri, OUTPUT);
  pinMode(motorKanan.pinKanan, OUTPUT);
  pinMode(motorKanan.pinKiri, OUTPUT);
  pinMode(pinFan, OUTPUT);
  digitalWrite(pinFan, LOW);

  // PWM pin 11 (Timer2) jadi ~31 kHz: fan tidak berisik.
  // Timer2 tidak dipakai motor (pin 5,6 = Timer0, pin 9,10 = Timer1), jadi aman.
  // Kalau MOSFET modul terasa panas, hapus baris ini (kembali ke ~490 Hz).
  TCCR2B = (TCCR2B & 0b11111000) | 0x01;

  berhentiDarurat();

  Serial.begin(115200);
  linkESP.begin(38400);
  Serial.println("Nano siap (motor + fan D11), menunggu perintah dari ESP32...");
}

void loop() {
  bacaPerintah();

  unsigned long sekarang = millis();
  if (sekarang - waktuRamp >= jedaRamp) {
    waktuRamp = sekarang;
    updateMotor(motorKiri, sekarang);
    updateMotor(motorKanan, sekarang);
    updateFan();
  }

  cekWatchdog();
}