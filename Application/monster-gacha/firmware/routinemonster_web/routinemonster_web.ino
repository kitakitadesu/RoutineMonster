/*
 * Routine Monster + Web Controller
 * --------------------------------
 * ต่อยอดจาก routinemonster.ino ให้คุยกับเว็บ monster-gacha ผ่าน Bluetooth อย่างเดียว
 *   (BLE ชื่อ "RoutineMonster" · ใช้กับ Chrome / Edge บนคอมหรือ Android · ไม่ต้องใช้ WiFi)
 *
 * ⚠️ Bluetooth ทำให้โค้ดใหญ่: ก่อน Upload ให้ตั้ง
 *    Tools → Partition Scheme → "Huge APP (3MB No OTA/1MB SPIFFS)"
 *
 * ไลบรารีที่ต้องติดตั้งเพิ่ม (Arduino IDE → Library Manager):
 *   - ArduinoJson  โดย Benoit Blanchon (เวอร์ชัน 7)
 *   (ของเดิม: MFRC522, Adafruit GFX, Adafruit GC9A01A, DFRobotDFPlayerMini, ESP32Servo)
 *
 * การทำงาน:
 *   - เว็บเชื่อมอยู่: แปะเหรียญ → ส่ง UID ไปให้เว็บ → เว็บคิดแต้มตามชนิดเหรียญ
 *                    → ครบเกณฑ์เว็บสั่ง "servo" กลับมา → หุ่นฉลอง + จ่ายกาชาปอง
 *   - เว็บไม่ได้เชื่อม: นับเองเหมือนเดิม (1 เหรียญ = 1 Token ครบ targetTokens จ่ายเลย)
 *   - เวลาหลับ: บอร์ดรับเวลาจากเว็บทุกครั้งที่เชื่อม Bluetooth แล้วหลับเองตามตารางที่เว็บตั้งไว้
 *               ปิดเว็บไปแล้วก็ยังทำงาน (ตั้งค่าถูกเก็บลงหน่วยความจำบอร์ด)
 *               ถ้าบอร์ดรีสตาร์ต เวลาจะหาย ต้องเปิดเว็บเชื่อมอีกครั้งเพื่อตั้งเวลาใหม่
 */

#include <SPI.h>
#include <MFRC522.h>
#include <Adafruit_GFX.h>
#include <Adafruit_GC9A01A.h>
#include <DFRobotDFPlayerMini.h>
#include <ESP32Servo.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <time.h>
#include <sys/time.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLE2902.h>

// ==========================================
// 0. ตั้งค่า Bluetooth
// ==========================================
const char* BLE_NAME = "RoutineMonster";      // ชื่อที่เห็นตอนเลือกอุปกรณ์ Bluetooth ในเว็บ
// UUID แบบ Nordic UART (เว็บต้องใช้ค่าเดียวกัน)
#define BLE_SERVICE_UUID "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
#define BLE_RX_UUID      "6e400002-b5a3-f393-e0a9-e50e24dcca9e"   // เว็บ → บอร์ด (write)
#define BLE_TX_UUID      "6e400003-b5a3-f393-e0a9-e50e24dcca9e"   // บอร์ด → เว็บ (notify)
#define TIMEZONE "ICT-7"                    // เวลาประเทศไทย (UTC+7)

// ==========================================
// 1. ตั้งค่าขาเชื่อมต่อ (PIN DEFINITIONS)
// ==========================================
#define TFT_DC          27
#define TFT_RST         26
#define TFT_CS_L        14  // จอตาซ้าย
#define TFT_CS_R        4   // จอตาขวา

#define RFID_SS         5   // ขา CS ของ RFID
#define RFID_RST        25  // ขา RST ของ RFID

#define DF_RX           16  // ต่อเข้าขา TX ของ DFPlayer
#define DF_TX           17  // ต่อผ่านตัวต้านทาน 1kΩ เข้าขา RX ของ DFPlayer

#define SERVO_GACHA_PIN 33  // ขาสัญญาณ PWM ของ Servo กาชาปอง

// ==========================================
// 2. ตั้งค่าจำนวน Token, จังหวะ Servo และไฟล์เสียง
// ==========================================
int targetTokens = 5;  // ค่าเริ่มต้น (เว็บจะส่งค่าใหม่มาทับ และจำไว้ในบอร์ด)

const int SERVO_CLOSE_ANGLE = 180;  // องศาปิดช่อง (180 องศา)
const int SERVO_OPEN_ANGLE  = 0;    // องศาหมุนจ่ายกาชาปอง (0 องศา)
const unsigned long SERVO_OPEN_MS  = 2000;   // เวลาค้างตอนผลักจ่ายกาชาปอง (มิลลิวินาที)
const unsigned long SERVO_CLOSE_MS = 2000;   // เวลาค้างหลังดึงกลับตำแหน่งปิด (มิลลิวินาที)
const unsigned long CHEW_DURATION_MS = 1800; // ระยะเวลาเคี้ยวก่อนเข้า Big Reaction

#define SND_BOOT    1  // 0001.mp3 : เสียงทักทายตอนเปิดเครื่อง
#define SND_CHEW    2  // 0002.mp3 : เสียงเคี้ยวตอนสแกนเหรียญ
#define SND_REWARD  3  // 0003.mp3 : เสียงฉลองใหญ่เมื่อสะสมครบและจ่ายกาชาปอง

// ==========================================
// 3. ออบเจกต์และตัวแปรสถานะ
// ==========================================
Adafruit_GC9A01A tftL(TFT_CS_L, TFT_DC, TFT_RST);
Adafruit_GC9A01A tftR(TFT_CS_R, TFT_DC, -1);
MFRC522 rfid(RFID_SS, RFID_RST);
DFRobotDFPlayerMini myDFPlayer;
Servo gachaServo;
Preferences prefs;

enum MonsterState { STATE_IDLE, STATE_CHEWING, STATE_REWARD, STATE_POSE };

MonsterState currentState = STATE_IDLE;
bool hasAudio = false;
int tokenCount = 0;

unsigned long stateStartTime = 0;
unsigned long lastAnimTime = 0;
unsigned long nextBlinkInterval = 3000;
bool animToggle = false;

int servoStage = 0;
unsigned long servoStageTime = 0;
int pendingDispense = 0;          // จำนวนลูกที่เว็บสั่งจ่ายแต่ยังไม่ได้หมุน
String dispenseReason = "local";

// ---- ค่าที่ตั้งจากเว็บ (เก็บใน Preferences) ----
String   eyeTheme  = "classic";   // classic / cat / cyborg / heart / ring (เนตรวงแหวน)
String   eyeAnim   = "look";      // look / blink / wiggle / still
uint16_t irisColor = GC9A01A_CYAN;
bool     sleepEnabled = true;
int      sleepStartMin = 20 * 60 + 30;
int      sleepEndMin   = 7 * 60;
bool     sleepMute = true;
bool     remoteSleeping = false;  // ใช้เมื่อบอร์ดยังไม่ได้เวลาจากเว็บ
int      monsterLevel = 1;

bool isSleeping = false;
int lookX = 0, lookY = 0;
unsigned long lastLookTime = 0, nextLookInterval = 2000;
unsigned long lastSleepCheck = 0;

// ท่าทางที่ปลดล็อก (bit ตาม PoseId) และจังหวะการเล่น
uint8_t poseMask = 0;
int curPose = -1, requestedPose = -1;
unsigned long nextPoseTime = 0;
const unsigned long POSE_DURATION_MS = 2400;

// ==========================================
// 4. ฟังก์ชันช่วย
// ==========================================
void attachGachaServo() {
  if (!gachaServo.attached()) {
    gachaServo.setPeriodHertz(50);
    gachaServo.attach(SERVO_GACHA_PIN, 550, 2350);
  }
}

void detachGachaServo() {
  if (gachaServo.attached()) gachaServo.detach();
}

// ---- Bluetooth (BLE) ----
BLEServer* bleServer = nullptr;
BLECharacteristic* bleTx = nullptr;
volatile bool bleConnected = false;
struct BleChunk { uint8_t len; char data[200]; };
QueueHandle_t bleQueue;           // ข้อมูลที่เว็บส่งมา (รับใน task ของ BLE แล้วไปประมวลผลใน loop)
String bleLine;                   // ต่อชิ้นข้อความจนเจอ '\n'

bool webConnected() { return bleConnected; }

// ส่งข้อความหาเว็บทาง Bluetooth
void broadcast(String out) {
  if (bleConnected && bleTx) {
    out += '\n';                                     // เว็บใช้ '\n' แยกแต่ละข้อความ
    for (size_t i = 0; i < out.length(); i += 20) {   // ส่งทีละ 20 ไบต์ (ขนาดเล็กสุดของ BLE)
      size_t n = min((size_t)20, out.length() - i);
      bleTx->setValue((uint8_t*)out.c_str() + i, n);
      bleTx->notify();
      delay(5);
    }
  }
}

bool isMuted() { return isSleeping && sleepMute; }

void playSound(int track) {
  if (hasAudio && !isMuted()) myDFPlayer.play(track);
}

// "#3fa9f5" → RGB565
uint16_t hexTo565(const char* hex) {
  if (!hex || hex[0] != '#' || strlen(hex) < 7) return GC9A01A_CYAN;
  long v = strtol(hex + 1, nullptr, 16);
  uint8_t r = (v >> 16) & 0xFF, g = (v >> 8) & 0xFF, b = v & 0xFF;
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

// "20:30" → 1230
int hhmmToMin(const char* s, int fallback) {
  int h, m;
  if (s && sscanf(s, "%d:%d", &h, &m) == 2) return h * 60 + m;
  return fallback;
}

void sendEvent(const char* event) {
  JsonDocument doc;
  doc["event"] = event;
  String out; serializeJson(doc, out);
  broadcast(out);
}

// ==========================================
// 5. วาดดวงตา
// ==========================================
void drawSparkle(Adafruit_GC9A01A &eye, int cx, int cy, int size, uint16_t color) {
  if (size <= 0) return;
  eye.drawFastVLine(cx, cy - size, size * 2 + 1, color);
  eye.drawFastHLine(cx - size, cy, size * 2 + 1, color);
  if (size >= 4) {
    int half = size / 2;
    eye.fillTriangle(cx, cy - size, cx - half / 2, cy, cx + half / 2, cy, color);
    eye.fillTriangle(cx, cy + size, cx - half / 2, cy, cx + half / 2, cy, color);
    eye.fillTriangle(cx - size, cy, cx, cy - half / 2, cx, cy + half / 2, color);
    eye.fillTriangle(cx + size, cy, cx, cy - half / 2, cx, cy + half / 2, color);
  }
}

void clearBlackArea(Adafruit_GC9A01A &eye, int cx, int cy, int maxSize) {
  eye.fillRect(cx - maxSize, cy - maxSize, maxSize * 2 + 1, maxSize * 2 + 1, GC9A01A_BLACK);
}

void drawProgressDots(Adafruit_GC9A01A &eye, int current, int total) {
  int maxDots = (total > 10) ? 10 : total;
  int spacing = 16;
  int startX = 120 - ((maxDots - 1) * spacing) / 2;
  int y = 204;
  eye.fillRect(30, y - 7, 180, 15, GC9A01A_BLACK); // ล้างจุดเดิมก่อนวาดใหม่
  for (int i = 0; i < maxDots; i++) {
    int x = startX + (i * spacing);
    if (i < current) {
      eye.fillCircle(x, y, 5, GC9A01A_YELLOW);
      eye.fillCircle(x - 1, y - 1, 2, GC9A01A_WHITE);
    } else {
      eye.drawCircle(x, y, 5, 0x055F);
    }
  }
}

// ---- เนตรวงแหวน (ring): ม่านตาแดง + จุดลูกน้ำ 3 จุด / ร่างกลีบดาว ----
const uint16_t R_RED = 0xD000, R_DARK = 0x7800, R_DEEP = 0x5000;
float ringSpin(float speed) { return millis() * speed; }   // มุมหมุนตามเวลา (สองตาหมุนพร้อมกัน)

// จุดลูกน้ำ (tomoe): หัวกลม + หางโค้งเรียวลง
void drawTomoe(Adafruit_GC9A01A &eye, float x, float y, float s, float ang, uint16_t color) {
  for (int j = 10; j >= 1; j--) {
    float a = ang + j * 0.25, d = s * (0.55 + j * 0.1);
    int r = (int)(s * (1 - j / 11.0) * 0.75 + 0.5); if (r < 1) r = 1;
    eye.fillCircle(x + cos(a) * d, y + sin(a) * d, r, color);
  }
  eye.fillCircle(x, y, (int)s, color);
}

// ม่านตาแดง + วงด้านใน + จุดลูกน้ำ 3 จุดหมุนรอบ
void drawRingIris(Adafruit_GC9A01A &eye, int cx, int cy, int r, float spin) {
  eye.fillCircle(cx, cy, r, R_RED);
  eye.drawCircle(cx, cy, r, R_DARK); eye.drawCircle(cx, cy, r - 1, R_DARK);
  int rr = r * 6 / 10;
  eye.drawCircle(cx, cy, rr, R_DEEP); eye.drawCircle(cx, cy, rr - 1, R_DEEP);
  eye.fillCircle(cx, cy, r * 22 / 100, GC9A01A_BLACK);
  for (int k = 0; k < 3; k++) {
    float a = spin + k * 2.0944;
    drawTomoe(eye, cx + cos(a) * rr, cy + sin(a) * rr, r * 0.13, a + 2.0, GC9A01A_BLACK);
  }
}

// กลีบรูปเลนส์ (ใช้ทำร่างกลีบดาว)
void lensPoint(int i, int n, float len, float w, bool upper, float &x, float &y) {
  float u = -1 + 2.0 * i / n;
  x = u * len; y = (upper ? 1 : -1) * w * (1 - u * u);
}
void fillLens(Adafruit_GC9A01A &eye, int cx, int cy, float len, float w, float ang, uint16_t color, uint16_t edge) {
  const int N = 14; float ca = cos(ang), sa = sin(ang);
  float px[2 * N], py[2 * N];
  for (int i = 0; i < N; i++) { float x, y; lensPoint(i, N, len, w, true, x, y);  px[i] = x; py[i] = y; }
  for (int i = 0; i < N; i++) { float x, y; lensPoint(N - i, N, len, w, false, x, y); px[N + i] = x; py[N + i] = y; }
  int sx[2 * N], sy[2 * N];
  for (int i = 0; i < 2 * N; i++) { sx[i] = cx + px[i] * ca - py[i] * sa; sy[i] = cy + px[i] * sa + py[i] * ca; }
  for (int i = 0; i < 2 * N; i++) {
    int j = (i + 1) % (2 * N);
    eye.fillTriangle(cx, cy, sx[i], sy[i], sx[j], sy[j], color);
  }
  for (int i = 0; i < 2 * N; i++) {
    int j = (i + 1) % (2 * N);
    eye.drawLine(sx[i], sy[i], sx[j], sy[j], edge);
    eye.drawLine(sx[i] + 1, sy[i], sx[j] + 1, sy[j], edge);
  }
}
// ร่างกลีบดาว: กลีบเลนส์ 3 อันไขว้กัน (6 แฉก) + แกนกลางแดงเข้ม + รูม่านตาดำ
void drawRingStar(Adafruit_GC9A01A &eye, int cx, int cy, int r, float ang) {
  eye.fillCircle(cx, cy, r, GC9A01A_BLACK);
  for (int k = 0; k < 3; k++) fillLens(eye, cx, cy, r * 0.97, r * 0.36, ang + k * 1.0472, R_RED, GC9A01A_BLACK);
  for (int k = 0; k < 3; k++) fillLens(eye, cx, cy, r * 0.97, r * 0.36, ang + k * 1.0472, R_RED, GC9A01A_BLACK); // วาดซ้ำให้เส้นไขว้ชัด
  eye.fillCircle(cx, cy, r * 30 / 100, R_DARK);
  eye.fillCircle(cx, cy, r * 13 / 100, GC9A01A_BLACK);
}

// 5.1 ตาปกติ ตามธีมที่เลือกจากเว็บ
//     full=false ใช้ตอนกลอกตา: ไม่ล้างทั้งจอ ลดการกระพริบของภาพ
void drawEyeOpen(Adafruit_GC9A01A &eye, bool full = true) {
  int cx = 120 + lookX, cy = 120 + lookY;

  if (eyeTheme == "ring") {                             // เนตรวงแหวน
    if (full) eye.fillScreen(GC9A01A_BLACK);
    else eye.fillCircle(120, 120, 112, GC9A01A_BLACK);
    eye.drawCircle(120, 120, 112, R_DEEP);
    drawRingIris(eye, cx, cy, 90, ringSpin(0.0015));
    eye.fillCircle(cx - 32, cy - 36, 6, GC9A01A_WHITE);
    return;
  }

  if (eyeTheme == "cyborg") {
    if (full) eye.fillScreen(GC9A01A_BLACK);
    else eye.fillCircle(120, 120, 112, GC9A01A_BLACK);
    eye.drawCircle(120, 120, 112, 0x2945);
    eye.drawCircle(cx, cy, 78, irisColor);
    eye.drawCircle(cx, cy, 77, irisColor);
    eye.drawCircle(cx, cy, 76, irisColor);
    for (int k = 0; k < 8; k++) {                       // จุดสแกนรอบวง
      float a = k * 0.785398;
      eye.fillCircle(cx + cos(a) * 58, cy + sin(a) * 58, 6, irisColor);
    }
    eye.drawCircle(cx, cy, 38, irisColor);
    eye.drawCircle(cx, cy, 37, irisColor);
    eye.fillCircle(cx, cy, 20, irisColor);
    eye.fillCircle(cx, cy, 8, GC9A01A_WHITE);
    return;
  }

  if (full) eye.fillScreen(GC9A01A_BLACK);
  eye.fillCircle(120, 120, 88, GC9A01A_WHITE);          // ตาขาว

  if (eyeTheme == "cat") {
    eye.fillCircle(cx, cy, 62, irisColor);
    eye.fillCircle(cx, cy, 40, 0xFFF4);                 // แสงเหลืองกลางตา
    eye.fillCircle(cx, cy, 34, irisColor);
    eye.fillRoundRect(cx - 9, cy - 52, 18, 104, 9, GC9A01A_BLACK); // รูม่านตาแนวตั้ง
    eye.fillCircle(cx - 24, cy - 28, 8, GC9A01A_WHITE);
  } else if (eyeTheme == "heart") {
    eye.fillCircle(cx - 22, cy - 14, 27, irisColor);
    eye.fillCircle(cx + 22, cy - 14, 27, irisColor);
    eye.fillTriangle(cx - 47, cy - 6, cx + 47, cy - 6, cx, cy + 50, irisColor);
    eye.fillCircle(cx - 26, cy - 22, 8, GC9A01A_WHITE);
  } else { // classic
    eye.fillCircle(cx, cy, 46, irisColor);              // ม่านตา
    eye.fillCircle(cx, cy, 22, GC9A01A_BLACK);          // รูม่านตา
    eye.fillCircle(cx - 18, cy - 22, 12, GC9A01A_WHITE);// แววตา
  }
}

// 5.2 กะพริบตา
void drawEyeBlink(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.fillRoundRect(35, 112, 170, 16, 8, eyeTheme == "cyborg" ? irisColor : (eyeTheme == "ring" ? R_RED : GC9A01A_WHITE));
}

// 5.3 ตาหลับ (Sleep Schedule)
void drawEyeSleep(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  for (int deg = 25; deg <= 155; deg += 3) {
    float rad = deg * 0.0174533;
    eye.fillCircle(120 + cos(rad) * 60, 90 + sin(rad) * 60, 5, 0x8C71);
  }
  eye.setTextColor(0x8C71);
  eye.setTextSize(3);
  eye.setCursor(160, 50); eye.print("z");
  eye.setTextSize(2);
  eye.setCursor(185, 35); eye.print("z");
}

// 5.4 Reaction ปกติ: ตายิ้มเรืองแสง
void drawEyeSmileBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.drawCircle(120, 120, 114, 0x0339);
  eye.drawCircle(120, 120, 112, 0x055F);

  eye.fillRoundRect(34, 108, 32, 15, 7, 0xF810);
  eye.fillRoundRect(174, 108, 32, 15, 7, 0xF810);

  int arcCenterX = 120, arcCenterY = 92, arcRadius = 54;
  for (int deg = 25; deg <= 155; deg += 3) {
    float rad = deg * 0.0174533;
    eye.fillCircle(arcCenterX + cos(rad) * arcRadius, arcCenterY + sin(rad) * arcRadius, 13, GC9A01A_YELLOW);
  }
  for (int deg = 25; deg <= 155; deg += 3) {
    float rad = deg * 0.0174533;
    eye.fillCircle(arcCenterX + cos(rad) * arcRadius, arcCenterY + sin(rad) * arcRadius, 7, GC9A01A_WHITE);
  }
  drawProgressDots(eye, tokenCount, targetTokens);
}

void updateSmileSparkles(Adafruit_GC9A01A &eye, bool frame) {
  clearBlackArea(eye, 72, 52, 11);
  clearBlackArea(eye, 168, 52, 11);
  clearBlackArea(eye, 120, 176, 11);
  if (frame) {
    drawSparkle(eye, 72, 52, 11, GC9A01A_YELLOW);
    drawSparkle(eye, 168, 52, 6, GC9A01A_CYAN);
    drawSparkle(eye, 120, 176, 11, GC9A01A_WHITE);
  } else {
    drawSparkle(eye, 72, 52, 6, GC9A01A_WHITE);
    drawSparkle(eye, 168, 52, 11, GC9A01A_YELLOW);
    drawSparkle(eye, 120, 176, 6, GC9A01A_CYAN);
  }
}

// 5.5 Big Reaction: ตาโตประกายอัญมณี
void drawEyeRewardBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.fillRoundRect(16, 136, 30, 14, 7, 0xF810);
  eye.fillRoundRect(194, 136, 30, 14, 7, 0xF810);
  eye.fillCircle(120, 120, 95, GC9A01A_WHITE);
  eye.fillCircle(120, 120, 67, 0x03DF);
  eye.fillCircle(120, 120, 58, 0x06FF);
  eye.fillCircle(120, 132, 46, 0x57FF);
  eye.fillCircle(120, 120, 44, GC9A01A_BLACK);
  eye.fillCircle(80, 80, 11, GC9A01A_WHITE);
  eye.fillCircle(156, 156, 6, GC9A01A_WHITE);
}

void updateRewardSparkles(Adafruit_GC9A01A &eye, bool frame) {
  if (frame) {
    eye.drawCircle(120, 120, 117, GC9A01A_MAGENTA);
    eye.drawCircle(120, 120, 116, GC9A01A_MAGENTA);
    eye.drawCircle(120, 120, 113, GC9A01A_YELLOW);
    eye.drawCircle(120, 120, 110, GC9A01A_CYAN);
  } else {
    eye.drawCircle(120, 120, 117, GC9A01A_YELLOW);
    eye.drawCircle(120, 120, 116, GC9A01A_YELLOW);
    eye.drawCircle(120, 120, 113, GC9A01A_CYAN);
    eye.drawCircle(120, 120, 110, GC9A01A_MAGENTA);
  }
  eye.fillCircle(120, 120, 43, GC9A01A_BLACK);
  if (frame) {
    drawSparkle(eye, 120, 120, 32, GC9A01A_YELLOW);
    drawSparkle(eye, 120, 120, 16, GC9A01A_WHITE);
    drawSparkle(eye, 99, 103, 6, GC9A01A_CYAN);
    drawSparkle(eye, 141, 137, 6, GC9A01A_CYAN);
  } else {
    drawSparkle(eye, 120, 120, 22, GC9A01A_WHITE);
    drawSparkle(eye, 120, 120, 11, GC9A01A_CYAN);
    drawSparkle(eye, 99, 103, 9, GC9A01A_YELLOW);
    drawSparkle(eye, 141, 137, 9, GC9A01A_YELLOW);
  }
}

// ตาตอนว่าง: หลับหรือลืมตา ตามสถานะ
void setBothEyesIdle() {
  if (isSleeping) { drawEyeSleep(tftL); drawEyeSleep(tftR); }
  else            { drawEyeOpen(tftL);  drawEyeOpen(tftR); }
}
// ==========================================
// 5.6 รีแอคชั่นแยกตามธีมดวงตา
//     classic = ตายิ้ม / ตาอัญมณี (แบบเดิม)
//     cat     = ตาแมวยิ้ม ^ ^ เด้งดึ๋ง / รูม่านตาขยายตื่นเต้น
//     cyborg  = ไฟวิ่งรอบวง + แกนกลางเต้น / เป้าล็อกเป้าหมายกะพริบ
//     heart   = หัวใจเต้นตุบๆ / หัวใจใหญ่ + หัวใจดวงเล็กหมุนรอบ
// ==========================================
void drawHeart(Adafruit_GC9A01A &eye, int cx, int cy, int s, uint16_t color) {
  eye.fillCircle(cx - s / 2, cy - s / 3, s / 2 + 1, color);
  eye.fillCircle(cx + s / 2, cy - s / 3, s / 2 + 1, color);
  eye.fillTriangle(cx - s - 1, cy - s / 4, cx + s + 1, cy - s / 4, cx, cy + s, color);
}

uint16_t dim565(uint16_t c) { return (c >> 1) & 0x7BEF; } // ลดความสว่างครึ่งหนึ่ง

// ---- CAT ----
void drawCatHappy(Adafruit_GC9A01A &eye, int dy, uint16_t color) {
  for (int i = 0; i <= 20; i++) {             // ตาโค้ง ^ หนาๆ
    eye.fillCircle(60 + i * 3, 140 + dy - i * 5 / 2, 9, color);
    eye.fillCircle(180 - i * 3, 140 + dy - i * 5 / 2, 9, color);
  }
}
void drawCatChewBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.fillRoundRect(28, 158, 30, 12, 6, 0xF810);   // แก้มชมพู
  eye.fillRoundRect(182, 158, 30, 12, 6, 0xF810);
  drawProgressDots(eye, tokenCount, targetTokens);
}
void updateCatChew(Adafruit_GC9A01A &eye, bool frame) {
  eye.fillRect(48, 72, 145, 82, GC9A01A_BLACK);
  drawCatHappy(eye, frame ? 0 : -6, irisColor);    // เด้งขึ้นลง
  clearBlackArea(eye, 50, 58, 9);
  clearBlackArea(eye, 190, 58, 9);
  drawSparkle(eye, 50, 58, frame ? 9 : 4, GC9A01A_YELLOW);
  drawSparkle(eye, 190, 58, frame ? 4 : 9, GC9A01A_WHITE);
}
void drawCatRewardBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.fillCircle(120, 120, 95, irisColor);
  eye.fillCircle(120, 120, 64, GC9A01A_BLACK);     // รูม่านตาขยายสุด (ตื่นเต้น)
  eye.fillCircle(92, 88, 16, GC9A01A_WHITE);
  eye.fillCircle(152, 152, 8, GC9A01A_WHITE);
}
void updateCatReward(Adafruit_GC9A01A &eye, bool frame) {
  uint16_t a = frame ? GC9A01A_YELLOW : irisColor, b = frame ? irisColor : GC9A01A_YELLOW;
  eye.drawCircle(120, 120, 117, a); eye.drawCircle(120, 120, 116, a);
  eye.drawCircle(120, 120, 112, b); eye.drawCircle(120, 120, 111, b);
  clearBlackArea(eye, 136, 116, 15);
  drawSparkle(eye, 136, 116, frame ? 15 : 8, frame ? GC9A01A_WHITE : GC9A01A_YELLOW);
}

// ---- CYBORG ----
void drawCyborgChewBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.drawCircle(120, 120, 112, 0x2945);
  for (int r = 76; r <= 78; r++) eye.drawCircle(120, 120, r, irisColor);
  drawProgressDots(eye, tokenCount, targetTokens);
}
void updateCyborgChew(Adafruit_GC9A01A &eye, bool frame) {
  for (int k = 0; k < 8; k++) {                      // ไฟวิ่งรอบวง
    float a = k * 0.785398;
    bool lit = ((k % 2) == 0) == frame;
    eye.fillCircle(120 + cos(a) * 58, 120 + sin(a) * 58, 7, lit ? irisColor : dim565(dim565(irisColor)));
  }
  eye.fillCircle(120, 120, 30, GC9A01A_BLACK);      // แกนกลางเต้น
  eye.fillCircle(120, 120, frame ? 28 : 16, irisColor);
  eye.fillCircle(120, 120, 6, GC9A01A_WHITE);
}
void drawCyborgRewardBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.drawFastHLine(20, 120, 200, irisColor);       // เป้าเล็ง
  eye.drawFastVLine(120, 20, 200, irisColor);
  eye.drawCircle(120, 120, 88, irisColor);
  eye.drawCircle(120, 120, 60, irisColor);
}
void updateCyborgReward(Adafruit_GC9A01A &eye, bool frame) {
  uint16_t a = frame ? irisColor : GC9A01A_WHITE, b = frame ? GC9A01A_WHITE : irisColor;
  for (int r = 100; r <= 103; r++) eye.drawCircle(120, 120, r, a);
  for (int r = 108; r <= 110; r++) eye.drawCircle(120, 120, r, b);
  eye.fillCircle(120, 120, 32, GC9A01A_BLACK);
  eye.fillCircle(120, 120, frame ? 30 : 18, frame ? GC9A01A_WHITE : irisColor);
}

// ---- HEART ----
void drawHeartChewBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.fillRoundRect(16, 150, 30, 12, 6, 0xF810);
  eye.fillRoundRect(194, 150, 30, 12, 6, 0xF810);
  drawProgressDots(eye, tokenCount, targetTokens);
}
void updateHeartChew(Adafruit_GC9A01A &eye, bool frame) {
  int s = frame ? 58 : 46;                           // หัวใจเต้นตุบๆ
  eye.fillRect(50, 45, 141, 131, GC9A01A_BLACK);
  drawHeart(eye, 120, 105, s, irisColor);
  eye.fillCircle(120 - s / 2, 105 - s / 2, s / 7, GC9A01A_WHITE);
}
void drawHeartRewardBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  drawHeart(eye, 120, 110, 70, irisColor);
  eye.fillCircle(88, 80, 10, GC9A01A_WHITE);
}
void updateHeartReward(Adafruit_GC9A01A &eye, bool frame) {
  for (int k = 0; k < 12; k++) {                     // หัวใจเล็กสลับกันวิบวับรอบๆ
    float a = k * 0.523599 - 1.5708;
    bool on = ((k % 2) == 0) == frame;
    uint16_t c = on ? ((k % 4 < 2) ? GC9A01A_YELLOW : 0xF810) : GC9A01A_BLACK;
    drawHeart(eye, 120 + cos(a) * 100, 122 + sin(a) * 100, 9, c);
  }
}

// ---- RING (เนตรวงแหวน) ----
void drawRingChewBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.fillRoundRect(22, 158, 28, 11, 5, 0xF810);     // แก้มชมพูนิดๆ ให้ยังน่ารัก
  eye.fillRoundRect(190, 158, 28, 11, 5, 0xF810);
  drawProgressDots(eye, tokenCount, targetTokens);
}
void updateRingChew(Adafruit_GC9A01A &eye, bool frame) {
  // จุดลูกน้ำหมุนเร็ว + ม่านตาเต้นตุบ
  drawRingIris(eye, 120, 100, frame ? 76 : 70, ringSpin(0.008));
  if (!frame) for (int r = 71; r <= 77; r++) eye.drawCircle(120, 100, r, GC9A01A_BLACK);  // ลบขอบตอนหดเล็ก
}
void drawRingRewardBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
}
void updateRingReward(Adafruit_GC9A01A &eye, bool frame) {
  // เปลี่ยนร่างเป็นกลีบดาว หมุน + วงแสงกะพริบ
  drawRingStar(eye, 120, 120, 100, ringSpin(0.004));
  uint16_t a = frame ? R_RED : GC9A01A_WHITE, b = frame ? GC9A01A_WHITE : R_RED;
  for (int r = 106; r <= 108; r++) eye.drawCircle(120, 120, r, a);
  for (int r = 112; r <= 114; r++) eye.drawCircle(120, 120, r, b);
}

// ---- ตัวเลือกตามธีม ----
void drawChewBase(Adafruit_GC9A01A &eye) {
  if      (eyeTheme == "ring")   drawRingChewBase(eye);
  else if (eyeTheme == "cat")    drawCatChewBase(eye);
  else if (eyeTheme == "cyborg") drawCyborgChewBase(eye);
  else if (eyeTheme == "heart")  drawHeartChewBase(eye);
  else                           drawEyeSmileBase(eye);
}
void updateChew(Adafruit_GC9A01A &eye, bool frame) {
  if      (eyeTheme == "ring")   updateRingChew(eye, frame);
  else if (eyeTheme == "cat")    updateCatChew(eye, frame);
  else if (eyeTheme == "cyborg") updateCyborgChew(eye, frame);
  else if (eyeTheme == "heart")  updateHeartChew(eye, frame);
  else                           updateSmileSparkles(eye, frame);
}
void drawRewardBase(Adafruit_GC9A01A &eye) {
  if      (eyeTheme == "ring")   drawRingRewardBase(eye);
  else if (eyeTheme == "cat")    drawCatRewardBase(eye);
  else if (eyeTheme == "cyborg") drawCyborgRewardBase(eye);
  else if (eyeTheme == "heart")  drawHeartRewardBase(eye);
  else                           drawEyeRewardBase(eye);
}
void updateReward(Adafruit_GC9A01A &eye, bool frame) {
  if      (eyeTheme == "ring")   updateRingReward(eye, frame);
  else if (eyeTheme == "cat")    updateCatReward(eye, frame);
  else if (eyeTheme == "cyborg") updateCyborgReward(eye, frame);
  else if (eyeTheme == "heart")  updateHeartReward(eye, frame);
  else                           updateRewardSparkles(eye, frame);
}

void setBothEyesBlink()  { drawEyeBlink(tftL); drawEyeBlink(tftR); }
void setBothEyesSmileStart() {
  drawChewBase(tftL); drawChewBase(tftR);
  updateChew(tftL, true); updateChew(tftR, true);
}
void setBothEyesRewardStart() {
  drawRewardBase(tftL); drawRewardBase(tftR);
  updateReward(tftL, true); updateReward(tftR, true);
}

// ==========================================
// 5.7 ท่าทาง 6 แบบ: สุ่มเล่นเองทุก 8–15 วินาทีตอนว่าง หรือ Admin สั่งจากเว็บ
//     id: happy=ยิ้มตาหยี  wink=ขยิบตา  star=ตาเป็นดาว
//         heart=ตาหัวใจ    fire=ตาไฟลุก  crown=มงกุฎเรืองแสง
// ==========================================
enum PoseId { P_HAPPY, P_WINK, P_STAR, P_HEART, P_FIRE, P_CROWN, POSE_COUNT };
const char* POSE_NAMES[POSE_COUNT] = { "happy", "wink", "star", "heart", "fire", "crown" };

int poseIdFromStr(const char* s) {
  if (!s) return -1;
  for (int i = 0; i < POSE_COUNT; i++) if (!strcmp(s, POSE_NAMES[i])) return i;
  return -1;
}

void fillStar(Adafruit_GC9A01A &eye, int cx, int cy, int rOut, int rIn, uint16_t color) {
  int px[10], py[10];
  for (int i = 0; i < 10; i++) {
    float a = -1.5708 + i * 0.6283185;
    int r = (i % 2) ? rIn : rOut;
    px[i] = cx + cos(a) * r; py[i] = cy + sin(a) * r;
  }
  for (int i = 0; i < 10; i++) eye.fillTriangle(cx, cy, px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10], color);
}

// ---- ท่าทางเปลี่ยนตามธีมตา: 0=classic 1=cat 2=cyborg 3=heart ----
int themeIdx() {
  if (eyeTheme == "cat")    return 1;
  if (eyeTheme == "cyborg") return 2;
  if (eyeTheme == "heart")  return 3;
  if (eyeTheme == "ring")   return 4;
  return 0;
}
const uint16_t C_PINK = 0xF810, C_CREAM = 0xFFF4, C_ORANGE = 0xFB00, C_FLAME = 0xF9A0;

// สีเส้นตาโค้ง (ยิ้มตาหยี / ขยิบตา)
uint16_t poseLineColor() {
  int t = themeIdx();
  return t == 0 ? GC9A01A_WHITE : (t == 3 ? C_PINK : (t == 4 ? R_RED : irisColor));
}

// แก้ม: classic=แก้มชมพู  cat=หนวดแมว  cyborg=แถบไฟ  heart=หัวใจดวงเล็ก
void drawCheeks(Adafruit_GC9A01A &eye, int y) {
  switch (themeIdx()) {
    case 1:
      for (int k = 0; k < 3; k++) {
        eye.drawLine(18, y - 8 + k * 9, 58, y - 2 + k * 5, irisColor);
        eye.drawLine(18, y - 7 + k * 9, 58, y - 1 + k * 5, irisColor);
        eye.drawLine(222, y - 8 + k * 9, 182, y - 2 + k * 5, irisColor);
        eye.drawLine(222, y - 7 + k * 9, 182, y - 1 + k * 5, irisColor);
      }
      break;
    case 2:
      eye.fillRect(26, y, 28, 5, irisColor);  eye.fillRect(26, y + 8, 18, 3, irisColor);
      eye.fillRect(186, y, 28, 5, irisColor); eye.fillRect(196, y + 8, 18, 3, irisColor);
      break;
    case 3:
      drawHeart(eye, 42, y + 4, 11, C_PINK); drawHeart(eye, 198, y + 4, 11, C_PINK);
      break;
    case 4:   // เนตรวงแหวน: จุดลูกน้ำแดงที่แก้ม
      drawTomoe(eye, 40, y + 4, 7, 0.6, R_RED); drawTomoe(eye, 200, y + 4, 7, 2.5, R_RED);
      break;
    default:
      eye.fillRoundRect(26, y, 32, 13, 6, C_PINK); eye.fillRoundRect(182, y, 32, 13, 6, C_PINK);
  }
}

// ประกายวิบวับ: ธีมหัวใจเป็นหัวใจดวงเล็ก ธีมไซบอร์กใช้สีม่านตา
void twinkle(Adafruit_GC9A01A &eye, int x, int y, int size, uint16_t color) {
  clearBlackArea(eye, x, y, 12);
  int t = themeIdx();
  if (t == 4)      { clearBlackArea(eye, x, y, 18); drawTomoe(eye, x, y, size * 0.4 + 2, ringSpin(0.01), R_RED); }
  else if (t == 3) drawHeart(eye, x, y, size * 3 / 4 + 2, color == GC9A01A_YELLOW ? GC9A01A_YELLOW : C_PINK);
  else if (t == 2) drawSparkle(eye, x, y, size, irisColor);
  else             drawSparkle(eye, x, y, size, color);
}

// พื้นตาสำหรับท่าดาว/หัวใจ และสีที่ใช้ล้างตรงกลาง
uint16_t poseInnerColor() { int t = themeIdx(); return t == 1 ? C_CREAM : ((t == 2 || t == 4) ? GC9A01A_BLACK : GC9A01A_WHITE); }
void poseBg(Adafruit_GC9A01A &eye) {
  int t = themeIdx();
  if (t == 1)      { eye.fillCircle(120, 120, 95, irisColor); eye.fillCircle(120, 120, 74, C_CREAM); }
  else if (t == 4) { for (int r = 91; r <= 95; r++) eye.drawCircle(120, 120, r, R_RED); eye.drawCircle(120, 120, 112, R_DEEP); }
  else if (t == 2) { for (int r = 91; r <= 95; r++) eye.drawCircle(120, 120, r, irisColor); eye.drawCircle(120, 120, 112, 0x2945); }
  else             { eye.fillCircle(120, 120, 95, GC9A01A_WHITE); }
}

// รูปทรง: ไซบอร์กวาดเป็นเส้นขอบเรืองแสง ธีมอื่นทึบ
void shapeStar(Adafruit_GC9A01A &eye, int ro, int ri, uint16_t color) {
  fillStar(eye, 120, 120, ro, ri, color);
  if (themeIdx() == 2) fillStar(eye, 120, 120, ro - 9, ri - 5, GC9A01A_BLACK);
}
void shapeHeart(Adafruit_GC9A01A &eye, int s, uint16_t color) {
  drawHeart(eye, 120, 118, s, color);
  if (themeIdx() == 2) drawHeart(eye, 120, 118, s - 10, GC9A01A_BLACK);
}
void catSlit(Adafruit_GC9A01A &eye, int h) { eye.fillRoundRect(115, 120 - h / 2, 10, h, 5, GC9A01A_BLACK); }

void drawCrown(Adafruit_GC9A01A &eye, bool frame) {
  int t = themeIdx();
  uint16_t c = (t == 2) ? (frame ? irisColor : GC9A01A_WHITE) : (frame ? GC9A01A_YELLOW : 0xFFF0);
  eye.fillTriangle(75, 42, 97, 42, 80, 10, c);
  eye.fillTriangle(103, 42, 137, 42, 120, 4, c);
  eye.fillTriangle(143, 42, 165, 42, 160, 10, c);
  eye.fillRect(75, 40, 91, 14, c);
  uint16_t g1 = (t == 1) ? irisColor : (t == 4 ? R_RED : (frame ? GC9A01A_RED : GC9A01A_CYAN));
  uint16_t g2 = (t == 1 || t == 4) ? (frame ? GC9A01A_WHITE : R_RED) : (frame ? GC9A01A_CYAN : GC9A01A_MAGENTA);
  if (t == 3) {                                       // อัญมณีรูปหัวใจ
    drawHeart(eye, 80, 12, 5, frame ? C_PINK : GC9A01A_WHITE);
    drawHeart(eye, 120, 7, 6, frame ? GC9A01A_WHITE : C_PINK);
    drawHeart(eye, 160, 12, 5, frame ? C_PINK : GC9A01A_WHITE);
    drawHeart(eye, 120, 48, 5, C_PINK);
  } else {
    eye.fillCircle(80, 10, 4, g1); eye.fillCircle(120, 4, 5, g2); eye.fillCircle(160, 10, 4, g1);
    eye.fillCircle(98, 47, 3, (t == 2 || t == 4) ? GC9A01A_BLACK : GC9A01A_MAGENTA);
    eye.fillCircle(120, 47, 3, (t == 2 || t == 4) ? GC9A01A_BLACK : GC9A01A_RED);
    eye.fillCircle(142, 47, 3, (t == 2 || t == 4) ? GC9A01A_BLACK : GC9A01A_MAGENTA);
  }
}

void drawFire(Adafruit_GC9A01A &eye, bool frame) {
  int t = themeIdx();
  uint16_t outer = (t == 2) ? irisColor : (t == 4 ? R_RED : C_FLAME);
  uint16_t inner = (t == 2) ? GC9A01A_WHITE : (t == 4 ? GC9A01A_BLACK : GC9A01A_YELLOW);   // เนตรวงแหวน: ไฟดำขอบแดง
  eye.fillRect(25, 0, 190, 102, GC9A01A_BLACK);      // ล้างเฉพาะส่วนเปลวไฟ
  int h[5] = { 45, 70, 85, 70, 45 };
  for (int i = 0; i < 5; i++) {
    int x = 64 + i * 28, hh = h[i] + (((i % 2) == frame) ? 12 : -8);
    eye.fillTriangle(x - 18, 102, x + 18, 102, x + (frame ? 4 : -4), 102 - hh, outer);
    eye.fillTriangle(x - 10, 102, x + 10, 102, x + (frame ? -3 : 3), 102 - hh * 2 / 3, inner);
  }
  switch (t) {
    case 1:   // แมว: ม่านตาไฟ + รูม่านตาแนวตั้ง
      eye.fillCircle(120, 145, 52, irisColor);
      eye.fillCircle(120, 145, 38, C_ORANGE);
      eye.fillCircle(120, 145, 22, GC9A01A_YELLOW);
      eye.fillRoundRect(114, 113, 12, 64, 6, GC9A01A_BLACK);
      break;
    case 2:   // ไซบอร์ก: วงแหวนนีออน
      eye.fillCircle(120, 145, 52, GC9A01A_BLACK);
      for (int r = 48; r <= 52; r++) eye.drawCircle(120, 145, r, irisColor);
      eye.drawCircle(120, 145, 32, GC9A01A_WHITE);
      eye.fillCircle(120, 145, frame ? 16 : 11, irisColor);
      break;
    case 4:   // เนตรวงแหวน: ม่านตาแดง จุดลูกน้ำหมุนเร็ว
      eye.fillCircle(120, 145, 54, GC9A01A_BLACK);
      drawRingIris(eye, 120, 145, 52, ringSpin(0.008));
      break;
    case 3:   // หัวใจ: ม่านตาไฟรูปหัวใจ
      eye.fillCircle(120, 145, 52, C_ORANGE);
      drawHeart(eye, 120, 148, 28, GC9A01A_YELLOW);
      drawHeart(eye, 120, 148, 12, C_PINK);
      break;
    default:  // คลาสสิก
      eye.fillCircle(120, 145, 52, C_ORANGE);
      eye.fillCircle(120, 145, 32, GC9A01A_YELLOW);
      eye.fillCircle(120, 145, 13, GC9A01A_BLACK);
  }
  if (t != 2 && t != 4) eye.fillCircle(104, 128, 6, GC9A01A_WHITE);
}

void drawPoseBase(Adafruit_GC9A01A &eye, int pose, bool isLeft) {
  eye.fillScreen(GC9A01A_BLACK);
  uint16_t line = poseLineColor();
  switch (pose) {
    case P_HAPPY:
      drawCheeks(eye, 160);
      for (int deg = 200; deg <= 340; deg += 4) {      // ตายิ้มโค้ง ∩
        float r = deg * 0.0174533;
        eye.fillCircle(120 + cos(r) * 58, 150 + sin(r) * 58, 10, line);
      }
      if (themeIdx() == 2) {                            // ไซบอร์ก: เส้นสแกนใต้ตา
        eye.drawFastHLine(60, 156, 120, irisColor); eye.drawFastHLine(70, 160, 100, irisColor);
      }
      break;
    case P_WINK:
      if (isLeft) {                                     // ตาซ้ายหลับ
        for (int deg = 20; deg <= 160; deg += 4) {
          float r = deg * 0.0174533;
          eye.fillCircle(120 + cos(r) * 58, 85 + sin(r) * 58, 8, line);
        }
        drawCheeks(eye, 170);
      } else {
        lookX = lookY = 0; drawEyeOpen(eye);            // ตาขวาลืม (ตามธีม)
      }
      break;
    case P_STAR:
    case P_HEART:
      poseBg(eye);
      break;
    case P_FIRE:
      break;
    case P_CROWN:
      lookX = lookY = 0; drawEyeOpen(eye);
      break;
  }
}

void updatePose(Adafruit_GC9A01A &eye, int pose, bool isLeft, bool frame) {
  int t = themeIdx();
  switch (pose) {
    case P_HAPPY:
      twinkle(eye, 58, 62, frame ? 10 : 5, GC9A01A_YELLOW);
      twinkle(eye, 182, 62, frame ? 5 : 10, GC9A01A_CYAN);
      break;
    case P_WINK:
      if (!isLeft) twinkle(eye, 200, 44, frame ? 11 : 6, GC9A01A_YELLOW);
      break;
    case P_STAR: {
      eye.fillCircle(120, 120, 72, poseInnerColor());
      uint16_t mainC = (t == 2) ? irisColor : (t == 3 ? C_PINK : (t == 4 ? R_RED : GC9A01A_YELLOW));
      shapeStar(eye, frame ? 66 : 54, frame ? 28 : 23, mainC);
      if (t == 0 || t == 3) fillStar(eye, 120, 120, frame ? 30 : 24, frame ? 13 : 10, t == 3 ? GC9A01A_WHITE : 0xFD20);
      if (t == 1) catSlit(eye, frame ? 40 : 30);
      if (t == 2) eye.fillCircle(120, 120, frame ? 8 : 5, GC9A01A_WHITE);
      if (t == 4) {                                     // ดาวแดง + รูม่านตา + ลูกน้ำ 3 จุด
        eye.drawCircle(120, 120, 30, GC9A01A_BLACK); eye.drawCircle(120, 120, 29, GC9A01A_BLACK);
        eye.fillCircle(120, 120, 11, GC9A01A_BLACK);
        for (int k = 0; k < 3; k++) { float a = ringSpin(0.006) + k * 2.0944; drawTomoe(eye, 120 + cos(a) * 30, 120 + sin(a) * 30, 5, a + 2.0, GC9A01A_BLACK); }
      }
      if (t != 2 && t != 4) eye.fillCircle(100, 96, 6, GC9A01A_WHITE);
      break;
    }
    case P_HEART: {
      eye.fillCircle(120, 120, 80, poseInnerColor());
      int s = frame ? 52 : 44;
      shapeHeart(eye, s, t == 2 ? irisColor : (t == 4 ? R_RED : C_PINK));
      if (t == 3) drawHeart(eye, 120, 118, s / 2, irisColor);   // หัวใจซ้อนหัวใจ
      if (t == 1) catSlit(eye, s);
      if (t == 4) {                                     // หัวใจแดง + ลูกน้ำ 3 จุดหมุน
        eye.fillCircle(120, 112, 9, GC9A01A_BLACK);
        for (int k = 0; k < 3; k++) { float a = ringSpin(0.006) + k * 2.0944; drawTomoe(eye, 120 + cos(a) * 24, 112 + sin(a) * 24, 4, a + 2.0, GC9A01A_BLACK); }
      }
      if (t != 2 && t != 4) eye.fillCircle(98, 96, 7, GC9A01A_WHITE);
      break;
    }
    case P_FIRE:
      drawFire(eye, frame);
      break;
    case P_CROWN:
      drawCrown(eye, frame);
      break;
  }
}

void startPose(int pose, unsigned long now);   // ประกาศไว้ก่อน (ใช้ใน loop)

void triggerRewardSequence(unsigned long now) {
  currentState = STATE_REWARD;
  stateStartTime = now;
  lastAnimTime = now;
  animToggle = true;
  servoStage = 0;
  setBothEyesRewardStart();
  if (dispenseReason != "test") playSound(SND_REWARD);
  Serial.printf("[REWARD] Dispense (%s)\n", dispenseReason.c_str());
}

// ==========================================
// 6. เวลาหลับ
// ==========================================
bool computeSleeping() {
  if (!sleepEnabled) return false;
  struct tm t;
  if (getLocalTime(&t, 10)) {
    int m = t.tm_hour * 60 + t.tm_min;
    return (sleepStartMin <= sleepEndMin) ? (m >= sleepStartMin && m < sleepEndMin)
                                          : (m >= sleepStartMin || m < sleepEndMin);
  }
  return remoteSleeping; // ยังไม่ได้เวลาจากเน็ต ใช้สถานะที่เว็บส่งมาแทน
}

void updateSleep(bool force) {
  bool s = computeSleeping();
  if (s != isSleeping || force) {
    isSleeping = s;
    Serial.printf("[SLEEP] %s\n", isSleeping ? "sleeping" : "awake");
    if (currentState == STATE_IDLE) { lookX = lookY = 0; setBothEyesIdle(); }
  }
}

// ==========================================
// 7. บันทึก/โหลดค่าตั้ง
// ==========================================
void loadPrefs() {
  prefs.begin("monster", true);
  targetTokens  = prefs.getInt("target", targetTokens);
  eyeTheme      = prefs.getString("theme", eyeTheme);
  eyeAnim       = prefs.getString("anim", eyeAnim);
  irisColor     = prefs.getUShort("iris", irisColor);
  sleepEnabled  = prefs.getBool("slpOn", sleepEnabled);
  sleepStartMin = prefs.getInt("slpS", sleepStartMin);
  sleepEndMin   = prefs.getInt("slpE", sleepEndMin);
  sleepMute     = prefs.getBool("slpMute", sleepMute);
  monsterLevel  = prefs.getInt("level", monsterLevel);
  poseMask      = prefs.getUChar("poses", poseMask);
  prefs.end();
}

void savePrefs() {
  prefs.begin("monster", false);
  prefs.putInt("target", targetTokens);
  prefs.putString("theme", eyeTheme);
  prefs.putString("anim", eyeAnim);
  prefs.putUShort("iris", irisColor);
  prefs.putBool("slpOn", sleepEnabled);
  prefs.putInt("slpS", sleepStartMin);
  prefs.putInt("slpE", sleepEndMin);
  prefs.putBool("slpMute", sleepMute);
  prefs.putInt("level", monsterLevel);
  prefs.putUChar("poses", poseMask);
  prefs.end();
}

// ==========================================
// 8. รับคำสั่งจากเว็บ
// ==========================================
void handleCommand(uint8_t* payload, size_t len) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, len)) { Serial.println("[BLE] bad JSON"); return; }
  const char* cmd = doc["cmd"] | "";
  Serial.printf("[BLE] cmd=%s\n", cmd);

  if (!strcmp(cmd, "servo")) {                       // จ่ายกาชาปอง 1 ลูก
    dispenseReason = (const char*)(doc["reason"] | "auto");
    pendingDispense++;
  }
  else if (!strcmp(cmd, "time")) {                   // เวลาจากเว็บ (ใช้ตอนไม่มีอินเทอร์เน็ต)
    long long ep = doc["epoch"] | 0LL;
    if (ep > 1600000000LL) { struct timeval tv = { (time_t)ep, 0 }; settimeofday(&tv, nullptr); Serial.println("[TIME] set from web"); }
  }
  else if (!strcmp(cmd, "progress")) {               // แต้มปัจจุบัน / เกณฑ์
    tokenCount = doc["points"] | tokenCount;
    int th = doc["threshold"] | targetTokens;
    if (th > 0 && th != targetTokens) { targetTokens = th; savePrefs(); }
    if (currentState == STATE_CHEWING) {
      drawProgressDots(tftL, tokenCount, targetTokens);
      drawProgressDots(tftR, tokenCount, targetTokens);
    }
  }
  else if (!strcmp(cmd, "eyes")) {                   // ธีมดวงตา
    eyeTheme  = (const char*)(doc["theme"] | "classic");
    eyeAnim   = (const char*)(doc["anim"]  | "look");
    irisColor = hexTo565(doc["iris"] | "#00FFFF");
    savePrefs();
    if (currentState == STATE_IDLE) { lookX = lookY = 0; setBothEyesIdle(); }
  }
  else if (!strcmp(cmd, "sleep")) {                  // ตารางเวลาหลับ
    sleepEnabled  = doc["enabled"] | true;
    sleepStartMin = hhmmToMin(doc["start"] | "", sleepStartMin);
    sleepEndMin   = hhmmToMin(doc["end"]   | "", sleepEndMin);
    sleepMute     = doc["mute"] | true;
    savePrefs();
    updateSleep(true);
  }
  else if (!strcmp(cmd, "state")) {                  // สถานะหลับจากเว็บ (สำรอง)
    remoteSleeping = doc["sleeping"] | false;
    updateSleep(false);
  }
  else if (!strcmp(cmd, "level")) {                  // เลเวล + ท่าที่ปลดล็อก
    monsterLevel = doc["level"] | 1;
    poseMask = 0;
    for (JsonVariant v : doc["poses"].as<JsonArray>()) {
      int id = poseIdFromStr(v.as<const char*>());
      if (id >= 0) poseMask |= (1 << id);
    }
    savePrefs();
    Serial.printf("[LEVEL] %d  poses=0x%02X\n", monsterLevel, poseMask);
  }
  else if (!strcmp(cmd, "pose")) {                   // เล่นท่าทันที (กดจากเว็บ)
    requestedPose = poseIdFromStr(doc["id"] | "");
  }
}

class BleServerCb : public BLEServerCallbacks {
  void onConnect(BLEServer*) override { bleConnected = true; Serial.println("[BLE] web connected"); }
  void onDisconnect(BLEServer*) override {
    bleConnected = false; Serial.println("[BLE] web disconnected");
    BLEDevice::startAdvertising();                  // ให้เชื่อมใหม่ได้
  }
};
class BleRxCb : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    auto v = c->getValue();
    const char* p = v.c_str(); size_t len = v.length();
    for (size_t i = 0; i < len; i += sizeof(BleChunk::data)) {
      BleChunk ch; ch.len = min(len - i, sizeof(ch.data));
      memcpy(ch.data, p + i, ch.len);
      xQueueSend(bleQueue, &ch, 0);
    }
  }
};

void setupBle() {
  bleQueue = xQueueCreate(24, sizeof(BleChunk));
  BLEDevice::init(BLE_NAME);
  bleServer = BLEDevice::createServer();
  bleServer->setCallbacks(new BleServerCb());
  BLEService* svc = bleServer->createService(BLE_SERVICE_UUID);
  bleTx = svc->createCharacteristic(BLE_TX_UUID, BLECharacteristic::PROPERTY_NOTIFY);
  bleTx->addDescriptor(new BLE2902());
  BLECharacteristic* rx = svc->createCharacteristic(BLE_RX_UUID,
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  rx->setCallbacks(new BleRxCb());
  svc->start();
  BLEAdvertising* adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(BLE_SERVICE_UUID);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
  Serial.printf("[OK] Bluetooth: %s (เปิดเว็บ → การเชื่อมต่อ → Bluetooth)\n", BLE_NAME);
}

// เอาข้อความที่มาทาง Bluetooth ไปทำงาน (เรียกใน loop)
void pollBle() {
  BleChunk ch;
  while (xQueueReceive(bleQueue, &ch, 0) == pdTRUE) {
    for (uint8_t i = 0; i < ch.len; i++) {
      char c = ch.data[i];
      if (c == '\n') {
        if (bleLine.length()) handleCommand((uint8_t*)bleLine.c_str(), bleLine.length());
        bleLine = "";
      } else if (bleLine.length() < 1024) bleLine += c;
    }
  }
}

// ==========================================
// 9. SETUP
// ==========================================
void setup() {
  Serial.begin(115200);
  Serial.println("\n=== Routine Monster (Web) Booting ===");
  loadPrefs();
  setenv("TZ", TIMEZONE, 1); tzset();          // โซนเวลาไทย (เวลาจริงได้จากเว็บตอนเชื่อม)

  ESP32PWM::allocateTimer(0);
  attachGachaServo();
  gachaServo.write(SERVO_CLOSE_ANGLE);
  delay(500);
  detachGachaServo();
  Serial.println("[OK] Gacha Servo Ready");

  SPI.begin(18, 19, 23);
  tftL.begin();
  tftR.begin();
  tftL.setRotation(0);
  tftR.setRotation(0);
  setBothEyesIdle();
  Serial.println("[OK] Dual Eyes Ready");

  rfid.PCD_Init();
  rfid.PCD_SetAntennaGain(rfid.RxGain_max);
  byte v = rfid.PCD_ReadRegister(rfid.VersionReg);
  if (v == 0x00 || v == 0xFF) Serial.println("[ERROR] RFID not found! Check wiring.");
  else Serial.printf("[OK] RFID Ready (Firmware: 0x%02X)\n", v);

  Serial2.begin(9600, SERIAL_8N1, DF_RX, DF_TX);
  delay(400);
  if (myDFPlayer.begin(Serial2)) {
    hasAudio = true;
    delay(200);
    myDFPlayer.EQ(DFPLAYER_EQ_ROCK);
    myDFPlayer.volume(25);
    delay(100);
    playSound(SND_BOOT);
    Serial.println("[OK] DFPlayer Audio Ready");
  } else {
    Serial.println("[WARN] DFPlayer not found (Running without audio)");
  }

  // ---- Bluetooth ----
  setupBle();

  updateSleep(true);
  lastAnimTime = millis();
  nextPoseTime = millis() + 10000;
  Serial.printf("=== Ready! Target: %d tokens ('t' = test dispense) ===\n", targetTokens);
}

void startPose(int pose, unsigned long now) {
  if (pose < 0 || pose >= POSE_COUNT) return;
  currentState = STATE_POSE;
  curPose = pose;
  stateStartTime = now;
  lastAnimTime = now;
  animToggle = true;
  drawPoseBase(tftL, pose, true);  drawPoseBase(tftR, pose, false);
  updatePose(tftL, pose, true, true); updatePose(tftR, pose, false, true);
  Serial.printf("[POSE] %s\n", POSE_NAMES[pose]);
}

// ==========================================
// 10. MAIN LOOP
// ==========================================
void loop() {
  unsigned long now = millis();
  pollBle();

  if (now - lastSleepCheck >= 1000) { lastSleepCheck = now; updateSleep(false); }

  // Serial Monitor: ตัวเลข = เปลี่ยนเป้า, 't' = ทดสอบจ่าย
  if (Serial.available() > 0) {
    char c = Serial.peek();
    if (c == 't' || c == 'T') {
      Serial.read();
      dispenseReason = "test";
      pendingDispense++;
    } else {
      int newTarget = Serial.parseInt();
      if (newTarget > 0) {
        targetTokens = newTarget;
        tokenCount = 0;
        savePrefs();
        Serial.printf("[CONFIG] Updated targetTokens to: %d\n", targetTokens);
      }
    }
    while (Serial.available() > 0) Serial.read();
  }

  // มีคำสั่งจ่ายค้างอยู่ (เช่น กดจ่ายพิเศษจากเว็บ) → ฉลองเมื่อหุ่นว่าง
  // ถ้ากำลังเคี้ยวอยู่ จะรอให้เคี้ยวจบก่อน (ดู STATE_CHEWING)
  if (pendingDispense > 0 && currentState == STATE_IDLE) {
    pendingDispense--;
    triggerRewardSequence(now);
  }

  switch (currentState) {
    case STATE_IDLE: {
      if (!isSleeping) {
        // กะพริบตา
        unsigned long blinkGap = (eyeAnim == "blink") ? nextBlinkInterval / 2 : nextBlinkInterval;
        if (eyeAnim != "still" && !animToggle && (now - lastAnimTime >= blinkGap)) {
          setBothEyesBlink();
          animToggle = true;
          lastAnimTime = now;
        } else if (animToggle && (now - lastAnimTime >= 150)) {
          drawEyeOpen(tftL); drawEyeOpen(tftR);
          animToggle = false;
          lastAnimTime = now;
          nextBlinkInterval = random(2500, 5000);
        }
        // กลอกตา
        if (!animToggle && (eyeAnim == "look" || eyeAnim == "wiggle") && now - lastLookTime >= nextLookInterval) {
          if (eyeAnim == "look") { lookX = random(-24, 25); lookY = random(-12, 13); nextLookInterval = random(1500, 3500); }
          else                   { lookX = random(-7, 8);   lookY = random(-5, 6);   nextLookInterval = 250; }
          drawEyeOpen(tftL, false); drawEyeOpen(tftR, false);
          lastLookTime = now;
        }
      }

      // เล่นท่า: Admin สั่งมาจากเว็บ หรือสุ่มเองทุก 8–15 วินาทีตอนว่าง
      if (!isSleeping && !animToggle) {
        if (requestedPose >= 0) {
          int p = requestedPose; requestedPose = -1;
          startPose(p, now);
          break;
        }
        if (now >= nextPoseTime) {                    // สุ่มจากทั้ง 6 ท่า
          startPose(random(0, POSE_COUNT), now);
          break;
        }
      }

      if (rfid.PICC_IsNewCardPresent() && rfid.PICC_ReadCardSerial()) {
        // อ่าน UID เป็นข้อความ เช่น "A1B2C3D4" (ใช้เป็น "รหัสเหรียญ" ในเว็บ)
        char uid[24] = {0};
        for (byte i = 0; i < rfid.uid.size && i < 10; i++) sprintf(uid + i * 2, "%02X", rfid.uid.uidByte[i]);
        Serial.printf("[RFID] Token UID: %s\n", uid);
        rfid.PICC_HaltA();
        rfid.PCD_StopCrypto1();

        if (webConnected()) {
          // ให้เว็บคิดแต้ม แล้วเว็บจะส่ง progress / servo กลับมา
          JsonDocument doc;
          doc["event"] = "coin";
          doc["coin"] = uid;
          String out; serializeJson(doc, out);
          broadcast(out);
        } else {
          tokenCount++; // โหมดออฟไลน์: นับเอง
          Serial.printf("[PROGRESS] Tokens: %d / %d\n", tokenCount, targetTokens);
          if (tokenCount >= targetTokens) {
            dispenseReason = "local";
            pendingDispense++;  // จ่ายหลังเคี้ยวจบ
          }
        }
        // เข้าโหมดเคี้ยวก่อนทุกครั้ง (รวมถึงเหรียญครั้งสุดท้าย)
        currentState = STATE_CHEWING;
        stateStartTime = now;
        lastAnimTime = now;
        animToggle = true;
        setBothEyesSmileStart();
        playSound(SND_CHEW);
      }
      break;
    }

    case STATE_POSE: {
      if (now - lastAnimTime >= 200) {
        animToggle = !animToggle;
        updatePose(tftL, curPose, true, animToggle);
        updatePose(tftR, curPose, false, animToggle);
        lastAnimTime = now;
      }
      if (now - stateStartTime >= POSE_DURATION_MS) {
        currentState = STATE_IDLE;
        animToggle = false;
        lastAnimTime = now;
        nextPoseTime = now + random(8000, 15000);
        lookX = lookY = 0;
        setBothEyesIdle();
      }
      break;
    }

    case STATE_CHEWING: {
      if (now - lastAnimTime >= 250) {
        animToggle = !animToggle;
        updateChew(tftL, animToggle);
        updateChew(tftR, animToggle);
        lastAnimTime = now;
      }
      // เคี้ยวครบเวลา: ถ้ามีคำสั่งจ่าย (ครบแต้ม) ต่อด้วย Big Reaction ทันที
      if (now - stateStartTime >= CHEW_DURATION_MS) {
        if (pendingDispense > 0) {
          pendingDispense--;
          triggerRewardSequence(now);
          break;
        }
        currentState = STATE_IDLE;
        animToggle = false;
        lastAnimTime = now;
        lookX = lookY = 0;
        setBothEyesIdle();
      }
      break;
    }

    case STATE_REWARD: {
      if (servoStage == 0) {
        attachGachaServo();
        gachaServo.write(SERVO_OPEN_ANGLE); // หมุนจ่ายกาชาปอง (0°)
        servoStageTime = now;
        servoStage = 1;
        Serial.printf("[SERVO] Move to %d deg -> waiting %lums\n", SERVO_OPEN_ANGLE, SERVO_OPEN_MS);
      } else if (servoStage == 1 && (now - servoStageTime >= SERVO_OPEN_MS)) {
        gachaServo.write(SERVO_CLOSE_ANGLE); // หมุนกลับตำแหน่งปิด (180°)
        servoStageTime = now;
        servoStage = 2;
        Serial.printf("[SERVO] Return to %d deg -> waiting %lums\n", SERVO_CLOSE_ANGLE, SERVO_CLOSE_MS);
      } else if (servoStage == 2 && (now - servoStageTime >= SERVO_CLOSE_MS)) {
        detachGachaServo();
        servoStage = 3;
      }

      if (now - lastAnimTime >= 130) {
        animToggle = !animToggle;
        updateReward(tftL, animToggle);
        updateReward(tftR, animToggle);
        lastAnimTime = now;
      }

      if (servoStage == 3) {
        sendEvent("servo_done");
        if (!webConnected()) tokenCount = 0; // โหมดออฟไลน์เริ่มนับใหม่ (ออนไลน์ เว็บเป็นคนส่งแต้มมาให้)
        currentState = STATE_IDLE;
        animToggle = false;
        lastAnimTime = now;
        lookX = lookY = 0;
        setBothEyesIdle();
        rfid.PCD_Init();
        Serial.println("=== Ready for next round ===");
      }
      break;
    }
  }
}
