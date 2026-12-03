/*
 * ============================================================
 *   SMART POWER METER - ESP32 + PZEM-004T + Firebase
 * ============================================================
 *   Firebase Data Structure (node: pzem):
 *     voltage    : float  (ditulis ESP32)
 *     current    : float  (ditulis ESP32)
 *     power      : float  (ditulis ESP32)
 *     energy     : float  (ditulis ESP32)
 *     frequency  : float  (ditulis ESP32)
 *     pf         : float  (ditulis ESP32)
 *     relay      : string → "ON" (dashboard tulis) / ESP32 baca & tulis status
 *
 *   ALUR KONTROL:
 *   Dashboard tulis relay="ON"/"OFF"
 *   ESP32 baca → jalankan → tulis balik relay="ON"/"OFF_MANUAL"/"OFF_OVERLOAD"
 *   Dashboard baca relay → tampilkan status badge
 * ============================================================
 */

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <PZEM004Tv30.h>

// ── PIN ──────────────────────────────────────────────────────
#define RXD2       16
#define TXD2       17
#define RELAY_PIN  26

// ── WIFI ─────────────────────────────────────────────────────
const char* ssid     = "Trip pinang";
const char* password = "12345678";

// ── FIREBASE ─────────────────────────────────────────────────
// URL lengkap dengan region + path ke node sensor
const char* FB_BASE    = "https://smart-power-meter-f72c9-default-rtdb.asia-southeast1.firebasedatabase.app";
const char* FB_PATH_S1 = "/pzem.json";    // Sensor 1
// const char* FB_PATH_S2 = "/pzem2.json"; // Sensor 2 (aktifkan jika ada)

// ── OBJEK SENSOR ─────────────────────────────────────────────
HardwareSerial   pzemSerial(2);
PZEM004Tv30      pzem(&pzemSerial, RXD2, TXD2);
WiFiClientSecure client;

// ── STATE ─────────────────────────────────────────────────────
float         powerLimit           = 2200.0; // Watt, batas overload (sesuaikan kapasitas strip)
bool          sedangTerjadiOverload = false;
unsigned long waktuMulaiMati       = 0;
const unsigned long JEDA_CEK_BEBAN  = 5000; // ms

unsigned long waktuTerakhirKirim   = 0;
const unsigned long INTERVAL_FB    = 2000;  // ms

String relayStatus = "ON";   // Status aktual relay hardware
String perintahWeb = "ON";   // Perintah dari dashboard

// ─────────────────────────────────────────────────────────────
// WIFI
// ─────────────────────────────────────────────────────────────
void connectWiFi() {
  Serial.println("\n[WIFI] Menghubungkan ke: " + String(ssid));
  WiFi.disconnect(true);
  delay(500);
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);

  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 30) {
    delay(500);
    Serial.print(".");
    tries++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n[WIFI] ✅ Terhubung! IP: " + WiFi.localIP().toString());
  } else {
    Serial.println("\n[WIFI] ❌ Gagal. Cek SSID/password.");
  }
}

// ─────────────────────────────────────────────────────────────
// BACA PERINTAH DARI FIREBASE (field: relay)
// Dashboard menulis "ON" atau "OFF" ke field ini
// ─────────────────────────────────────────────────────────────
void bacaPerintahWeb() {
  HTTPClient http;
  String url = String(FB_BASE) + FB_PATH_S1;
  http.begin(client, url);
  http.setTimeout(5000);

  int code = http.GET();
  if (code == 200) {
    String payload = http.getString();
    Serial.println("[GET] " + payload);

    // Cek nilai field "relay" dari Firebase
    // Dashboard hanya menulis: "ON" atau "OFF"
    // ESP32 juga menulis: "ON", "OFF_MANUAL", "OFF_OVERLOAD", dll.
    //
    // Cara parse: cek apakah ada "relay":"ON" (tepat) → ON
    //             selain itu → OFF (termasuk OFF_MANUAL, OFF_OVERLOAD, dst)
    
    if (payload.indexOf("\"relay\":\"ON\"") != -1) {
      perintahWeb = "ON";
      Serial.println("[GET] Perintah: ON");
    } else if (payload.indexOf("\"relay\":\"OFF") != -1) {
      // Cocok dengan "OFF", "OFF_MANUAL", "OFF_OVERLOAD", "OFF_COOLDOWN"
      // Hanya set OFF jika bukan kondisi overload (agar overload bisa pulih sendiri)
      if (!sedangTerjadiOverload) {
        perintahWeb = "OFF";
        Serial.println("[GET] Perintah: OFF");
      }
    } else {
      // Tidak ada field relay atau nilai lain → default ON
      perintahWeb = "ON";
      Serial.println("[GET] relay tidak ditemukan, default: ON");
    }

  } else {
    Serial.println("[GET] ❌ Error HTTP: " + String(code));
    Serial.println("[GET] URL: " + url);
  }
  http.end();
}

// ─────────────────────────────────────────────────────────────
// KIRIM DATA SENSOR + STATUS RELAY KE FIREBASE
// ─────────────────────────────────────────────────────────────
void kirimData(float v, float i, float p, float e, float f, float pf) {
  HTTPClient http;
  String url = String(FB_BASE) + FB_PATH_S1;
  http.begin(client, url);
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(5000);

  // Ganti NaN dengan 0 agar JSON valid
  float V  = isnan(v)  ? 0.0 : v;
  float I  = isnan(i)  ? 0.0 : i;
  float P  = isnan(p)  ? 0.0 : p;
  float E  = isnan(e)  ? 0.0 : e;
  float F  = isnan(f)  ? 0.0 : f;
  float PF = isnan(pf) ? 0.0 : pf;

  String json = "{";
  json += "\"voltage\":"   + String(V,  2) + ",";
  json += "\"current\":"   + String(I,  3) + ",";
  json += "\"power\":"     + String(P,  2) + ",";
  json += "\"energy\":"    + String(E,  3) + ",";
  json += "\"frequency\":" + String(F,  2) + ",";
  json += "\"pf\":"        + String(PF, 2) + ",";
  json += "\"relay\":\""   + relayStatus + "\"";  // Status aktual hardware
  json += "}";

  int code = http.sendRequest("PATCH", json);
  if (code == 200 || code == 204) {
    Serial.println("[PATCH] ✅ Terkirim (HTTP " + String(code) + ")");
  } else {
    Serial.println("[PATCH] ❌ Gagal (HTTP " + String(code) + ")");
  }
  http.end();
}

// ─────────────────────────────────────────────────────────────
// SETUP
// ─────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== SMART POWER METER ESP32 READY ===");

  pzemSerial.begin(9600, SERIAL_8N1, RXD2, TXD2);
  delay(100);

  pinMode(RELAY_PIN, OUTPUT);
  digitalWrite(RELAY_PIN, HIGH); // Awal: relay ON

  client.setInsecure(); // Nonaktifkan verifikasi SSL
  connectWiFi();

  // Inisialisasi Firebase: set relay = "ON" agar dashboard sinkron
  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    http.begin(client, String(FB_BASE) + FB_PATH_S1);
    http.addHeader("Content-Type", "application/json");
    http.sendRequest("PATCH", "{\"relay\":\"ON\"}");
    http.end();
    Serial.println("[INIT] Firebase relay diset ke ON");
  }

  Serial.println("✅ Sistem Siap!\n");
}

// ─────────────────────────────────────────────────────────────
// LOOP
// ─────────────────────────────────────────────────────────────
void loop() {
  // Reconnect WiFi otomatis
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[WIFI] Terputus, mencoba ulang...");
    connectWiFi();
  }

  // Baca sensor PZEM
  float voltage   = pzem.voltage();
  float current   = pzem.current();
  float power     = pzem.power();
  float energy    = pzem.energy();
  float frequency = pzem.frequency();
  float pf        = pzem.pf();
  bool  dataValid = (!isnan(voltage) && !isnan(power) && !isnan(current));

  // ═══════════════════════════════════════════════════════════
  // PRIORITAS 1: PROTEKSI OVERLOAD (otomatis, override web)
  // ═══════════════════════════════════════════════════════════
  if (dataValid && !sedangTerjadiOverload && power > powerLimit) {
    digitalWrite(RELAY_PIN, LOW);
    sedangTerjadiOverload = true;
    waktuMulaiMati = millis();
    relayStatus = "OFF_OVERLOAD";
    Serial.println("⚠️  OVERLOAD! Daya=" + String(power,1) + "W. Relay OFF.");

  } else if (sedangTerjadiOverload) {
    if (millis() - waktuMulaiMati >= JEDA_CEK_BEBAN) {
      // Coba nyalakan sementara untuk cek beban
      digitalWrite(RELAY_PIN, HIGH);
      delay(200);
      float cekPower = pzem.power();

      if (!isnan(cekPower) && cekPower > powerLimit) {
        digitalWrite(RELAY_PIN, LOW);
        waktuMulaiMati = millis();
        relayStatus = "OFF_STILL_OVERLOAD";
        Serial.println("❌ Beban masih overload, tahan OFF.");
      } else {
        // Beban dicabut → pulih, ikuti perintah web
        sedangTerjadiOverload = false;
        relayStatus = "ON";
        perintahWeb  = "ON"; // Reset ke ON saat pulih
        Serial.println("✅ Pulih dari overload.");
      }
    } else {
      digitalWrite(RELAY_PIN, LOW);
      relayStatus = "OFF_COOLDOWN";
    }

  // ═══════════════════════════════════════════════════════════
  // PRIORITAS 2: KONTROL DARI DASHBOARD WEB
  // ═══════════════════════════════════════════════════════════
  } else {
    if (perintahWeb == "OFF") {
      digitalWrite(RELAY_PIN, LOW);
      relayStatus = "OFF_MANUAL";
    } else {
      digitalWrite(RELAY_PIN, HIGH);
      relayStatus = "ON";
    }
  }

  // ═══════════════════════════════════════════════════════════
  // KOMUNIKASI FIREBASE (setiap INTERVAL_FB ms)
  // ═══════════════════════════════════════════════════════════
  if (millis() - waktuTerakhirKirim >= INTERVAL_FB) {
    waktuTerakhirKirim = millis();

    if (WiFi.status() == WL_CONNECTED) {
      bacaPerintahWeb();                             // 1. Baca relay/perintah
      kirimData(voltage,current,power,energy,frequency,pf); // 2. Kirim sensor

      // 3. Log serial
      Serial.println("\n======= [ MONITOR ] =======");
      if (!dataValid) Serial.println("[!] Sensor PZEM tidak terdeteksi/AC off");
      Serial.printf("Tegangan   : %.2f V\n",  isnan(voltage)   ? 0 : voltage);
      Serial.printf("Arus       : %.3f A\n",  isnan(current)   ? 0 : current);
      Serial.printf("Daya       : %.2f W\n",  isnan(power)     ? 0 : power);
      Serial.printf("Energi     : %.3f kWh\n",isnan(energy)    ? 0 : energy);
      Serial.printf("Frekuensi  : %.2f Hz\n", isnan(frequency) ? 0 : frequency);
      Serial.printf("PF         : %.2f\n",    isnan(pf)        ? 0 : pf);
      Serial.println("Perintah Web: " + perintahWeb);
      Serial.println("Status Relay: " + relayStatus);
      Serial.println("===========================\n");
    }
  }

  delay(50);
}
