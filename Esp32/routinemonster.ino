#include <SPI.h>
#include <MFRC522.h>
#include <Adafruit_GFX.h>
#include <Adafruit_GC9A01A.h>
#include <DFRobotDFPlayerMini.h>
#include <ESP32Servo.h>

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
int targetTokens = 5;  // <--- กำหนดจำนวนครั้งที่ต้องแปะ RFID ก่อนจ่ายกาชาปอง

const int SERVO_CLOSE_ANGLE = 180;  // องศาปิดช่อง (180 องศา)
const int SERVO_OPEN_ANGLE  = 0;    // องศาหมุนจ่ายกาชาปอง (0 องศา)
const unsigned long SERVO_OPEN_MS  = 2000; // เวลาค้างตอนผลักจ่ายกาชาปอง (มิลลิวินาที)
const unsigned long SERVO_CLOSE_MS = 2000; // เวลาค้างหลังดึงกลับตำแหน่งปิด (มิลลิวินาที)
const unsigned long CHEW_DURATION_MS = 1800; // ระยะเวลาเคี้ยวก่อนเข้า Big Reaction

#define SND_BOOT    1  // 0001.mp3 : เสียงทักทายตอนเปิดเครื่อง
#define SND_CHEW    2  // 0002.mp3 : เสียงเคี้ยวตอนสแกนเหรียญ
#define SND_REWARD  3  // 0003.mp3 : เสียงฉลองใหญ่เมื่อสะสมครบและจ่ายกาชาปอง

// ==========================================
// 3. ออบเจกต์และตัวแปรสถานะ
// ==========================================
Adafruit_GC9A01A tftL(TFT_CS_L, TFT_DC, TFT_RST);
Adafruit_GC9A01A tftR(TFT_CS_R, TFT_DC, -1); // ใส่ -1 เพื่อไม่ให้รีเซ็ตซ้ำจนจอซ้ายดับ
MFRC522 rfid(RFID_SS, RFID_RST);
DFRobotDFPlayerMini myDFPlayer;
Servo gachaServo;

enum MonsterState {
  STATE_IDLE,     // ตาปกติ + กะพริบตาอัตโนมัติ
  STATE_CHEWING,  // ตายิ้มเรืองแสง + เสียงเคี้ยว (ทำงานทุกครั้งที่แปะเหรียญ)
  STATE_REWARD    // Big Reaction: ตาประกายอัญมณีวิบวับ + หมุน Servo จ่ายกาชาปอง
};

MonsterState currentState = STATE_IDLE;
bool hasAudio = false;
int tokenCount = 0;

unsigned long stateStartTime = 0;
unsigned long lastAnimTime = 0;
unsigned long nextBlinkInterval = 3000;
bool animToggle = false;

// ตัวแปรควบคุมจังหวะ Servo แบบไม่บล็อกหน้าจอ
int servoStage = 0;
unsigned long servoStageTime = 0;

// ==========================================
// 4. ฟังก์ชันควบคุม Servo
// ==========================================
void attachGachaServo() {
  if (!gachaServo.attached()) {
    gachaServo.setPeriodHertz(50);
    gachaServo.attach(SERVO_GACHA_PIN, 550, 2350);
  }
}

void detachGachaServo() {
  if (gachaServo.attached()) {
    gachaServo.detach();
  }
}

// ==========================================
// 5. ฟังก์ชันวาดแสงวิบวับและอารมณ์ดวงตา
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

// วาดจุดบอกความคืบหน้าจำนวน Token ด้านล่างจอ (เช่น 1/5 ... 5/5)
void drawProgressDots(Adafruit_GC9A01A &eye, int current, int total) {
  int maxDots = (total > 10) ? 10 : total;
  int spacing = 16;
  int startX = 120 - ((maxDots - 1) * spacing) / 2;
  int y = 204;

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

// 5.1 ตาปกติ (ลืมตา)
void drawEyeOpen(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.fillCircle(120, 120, 88, GC9A01A_WHITE);  // ตาขาว
  eye.fillCircle(120, 120, 46, GC9A01A_CYAN);   // ม่านตา
  eye.fillCircle(120, 120, 22, GC9A01A_BLACK);  // รูม่านตา
  eye.fillCircle(102, 98, 12, GC9A01A_WHITE);   // แววตา
}

// 5.2 กะพริบตา
void drawEyeBlink(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.fillRoundRect(35, 112, 170, 16, 8, GC9A01A_WHITE);
}

// 5.3 ตายิ้มเรืองแสง (จังหวะเคี้ยว Token)
void drawEyeSmileBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.drawCircle(120, 120, 114, 0x0339);
  eye.drawCircle(120, 120, 112, 0x055F);

  eye.fillRoundRect(34, 108, 32, 15, 7, 0xF810);
  eye.fillRoundRect(174, 108, 32, 15, 7, 0xF810);

  int arcCenterX = 120;
  int arcCenterY = 92;
  int arcRadius  = 54;

  for (int deg = 25; deg <= 155; deg += 3) {
    float rad = deg * 0.0174533;
    int x = arcCenterX + cos(rad) * arcRadius;
    int y = arcCenterY + sin(rad) * arcRadius;
    eye.fillCircle(x, y, 13, GC9A01A_YELLOW);
  }
  for (int deg = 25; deg <= 155; deg += 3) {
    float rad = deg * 0.0174533;
    int x = arcCenterX + cos(rad) * arcRadius;
    int y = arcCenterY + sin(rad) * arcRadius;
    eye.fillCircle(x, y, 7, GC9A01A_WHITE);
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

// 5.4 Big Reaction: ตาโตประกายอัญมณี (ไร้กรอบสีดำตัดทับตาขาว)
void drawEyeRewardBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);

  eye.fillRoundRect(16, 136, 30, 14, 7, 0xF810);
  eye.fillRoundRect(194, 136, 30, 14, 7, 0xF810);

  eye.fillCircle(120, 120, 95, GC9A01A_WHITE); // ตาขาว
  eye.fillCircle(120, 120, 67, 0x03DF);        // ขอบม่านตาสีน้ำเงินเข้ม
  eye.fillCircle(120, 120, 58, 0x06FF);        // ม่านตาสีฟ้าสด
  eye.fillCircle(120, 132, 46, 0x57FF);        // แสงสะท้อนช่วงล่างม่านตา
  eye.fillCircle(120, 120, 44, GC9A01A_BLACK); // รูม่านตาดำ

  eye.fillCircle(80, 80, 11, GC9A01A_WHITE);   // แววตาหลัก
  eye.fillCircle(156, 156, 6, GC9A01A_WHITE);  // แววตารอง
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

void setBothEyesOpen() {
  drawEyeOpen(tftL);
  drawEyeOpen(tftR);
}

void setBothEyesBlink() {
  drawEyeBlink(tftL);
  drawEyeBlink(tftR);
}

void setBothEyesSmileStart() {
  drawEyeSmileBase(tftL);
  drawEyeSmileBase(tftR);
  updateSmileSparkles(tftL, true);
  updateSmileSparkles(tftR, true);
}

void setBothEyesRewardStart() {
  drawEyeRewardBase(tftL);
  drawEyeRewardBase(tftR);
  updateRewardSparkles(tftL, true);
  updateRewardSparkles(tftR, true);
}

void playSound(int track) {
  if (hasAudio) {
    myDFPlayer.play(track);
  }
}

void triggerRewardSequence(unsigned long now) {
  currentState = STATE_REWARD;
  stateStartTime = now;
  lastAnimTime = now;
  animToggle = true;
  servoStage = 0;
  setBothEyesRewardStart();
  playSound(SND_REWARD);
  Serial.println("[REWARD] Chew finished -> Starting Big reaction & Gacha dispense!");
}

// ==========================================
// 6. SETUP
// ==========================================
void setup() {
  Serial.begin(115200);
  Serial.println("\n=== Routine Monster Booting ===");

  // ตั้งค่า Servo ให้อยู่ตำแหน่งปิดช่อง (180 องศา) แล้วตัดพักสัญญาณ
  ESP32PWM::allocateTimer(0);
  attachGachaServo();
  gachaServo.write(SERVO_CLOSE_ANGLE);
  delay(500);
  detachGachaServo();
  Serial.printf("[OK] Gacha Servo Ready (%d deg)\n", SERVO_CLOSE_ANGLE);

  // ตั้งค่าจอตาคู่ GC9A01
  SPI.begin(18, 19, 23);
  tftL.begin();
  tftR.begin();
  tftL.setRotation(0);
  tftR.setRotation(0);
  setBothEyesOpen();
  Serial.println("[OK] Dual Eyes Ready");

  // ตั้งค่า RFID-RC522
  rfid.PCD_Init();
  rfid.PCD_SetAntennaGain(rfid.RxGain_max);
  byte v = rfid.PCD_ReadRegister(rfid.VersionReg);
  if (v == 0x00 || v == 0xFF) {
    Serial.println("[ERROR] RFID not found! Check wiring.");
  } else {
    Serial.printf("[OK] RFID Ready (Firmware: 0x%02X)\n", v);
  }

  // ตั้งค่าเสียง DFPlayer Mini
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

  lastAnimTime = millis();
  Serial.printf("=== System Ready! Target: %d tokens (Type number to change, or 't' to test Gacha) ===\n", targetTokens);
}

// ==========================================
// 7. MAIN LOOP (STATE MACHINE)
// ==========================================
void loop() {
  unsigned long now = millis();

  // พิมพ์ตัวเลขใน Serial Monitor เพื่อเปลี่ยนจำนวน Token หรือพิมพ์ 't' เพื่อทดสอบจ่ายกาชาปองทันที
  if (Serial.available() > 0) {
    char c = Serial.peek();
    if (c == 't' || c == 'T') {
      Serial.read();
      triggerRewardSequence(now);
    } else {
      int newTarget = Serial.parseInt();
      if (newTarget > 0) {
        targetTokens = newTarget;
        tokenCount = 0;
        Serial.printf("[CONFIG] Updated targetTokens to: %d\n", targetTokens);
      }
    }
    while (Serial.available() > 0) Serial.read();
  }

  switch (currentState) {
    case STATE_IDLE: {
      if (!animToggle && (now - lastAnimTime >= nextBlinkInterval)) {
        setBothEyesBlink();
        animToggle = true;
        lastAnimTime = now;
      } else if (animToggle && (now - lastAnimTime >= 150)) {
        setBothEyesOpen();
        animToggle = false;
        lastAnimTime = now;
        nextBlinkInterval = random(2500, 5000);
      }

      if (rfid.PICC_IsNewCardPresent() && rfid.PICC_ReadCardSerial()) {
        Serial.print("[RFID] Token Detected! UID:");
        for (byte i = 0; i < rfid.uid.size; i++) {
          Serial.printf(" %02X", rfid.uid.uidByte[i]);
        }
        Serial.println();

        rfid.PICC_HaltA();
        rfid.PCD_StopCrypto1();

        tokenCount++;
        Serial.printf("[PROGRESS] Tokens: %d / %d\n", tokenCount, targetTokens);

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

    case STATE_CHEWING: {
      if (now - lastAnimTime >= 250) {
        animToggle = !animToggle;
        updateSmileSparkles(tftL, animToggle);
        updateSmileSparkles(tftR, animToggle);
        lastAnimTime = now;
      }

      // พอเคี้ยวครบเวลาที่กำหนด: ถ้าครบจำนวน Token แล้วให้ต่อด้วย Big Reaction ทันที
      if (now - stateStartTime >= CHEW_DURATION_MS) {
        if (tokenCount >= targetTokens) {
          triggerRewardSequence(now);
        } else {
          currentState = STATE_IDLE;
          animToggle = false;
          lastAnimTime = now;
          setBothEyesOpen();
        }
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
      } 
      else if (servoStage == 1 && (now - servoStageTime >= SERVO_OPEN_MS)) {
        gachaServo.write(SERVO_CLOSE_ANGLE); // หมุนกลับตำแหน่งปิด (180°)
        servoStageTime = now;
        servoStage = 2;
        Serial.printf("[SERVO] Return to %d deg -> waiting %lums\n", SERVO_CLOSE_ANGLE, SERVO_CLOSE_MS);
      } 
      else if (servoStage == 2 && (now - servoStageTime >= SERVO_CLOSE_MS)) {
        detachGachaServo(); // ตัดสัญญาณพักมอเตอร์เมื่อครบจังหวะ
        servoStage = 3;
      }

      if (now - lastAnimTime >= 130) {
        animToggle = !animToggle;
        updateRewardSparkles(tftL, animToggle);
        updateRewardSparkles(tftR, animToggle);
        lastAnimTime = now;
      }

      if (servoStage == 3) {
        tokenCount = 0;
        currentState = STATE_IDLE;
        animToggle = false;
        lastAnimTime = now;
        setBothEyesOpen();
        rfid.PCD_Init();
        Serial.println("=== Ready for next round ===");
      }
      break;
    }
  }
}