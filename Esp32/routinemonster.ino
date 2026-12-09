#include <SPI.h>
#include <MFRC522.h>
#include <Adafruit_GFX.h>
#include <Adafruit_GC9A01A.h>
#include <DFRobotDFPlayerMini.h>

// ==========================================
// 1. ตั้งค่าขาเชื่อมต่อ (PIN DEFINITIONS)
// ==========================================
#define TFT_DC    27
#define TFT_RST   26
#define TFT_CS_L  14  // จอตาซ้าย
#define TFT_CS_R  4   // จอตาขวา

#define RFID_SS   5   // ขา CS ของ RFID
#define RFID_RST  25  // ขา RST ของ RFID

#define DF_RX     16  // ต่อเข้าขา TX ของ DFPlayer
#define DF_TX     17  // ต่อเข้าขา RX ของ DFPlayer

// ==========================================
// 2. ตั้งค่าเงื่อนไขการเล่นและไฟล์เสียง
// ==========================================
const int TOKENS_PER_REWARD = 1; // จำนวนเหรียญต่อการฉลองรางวัล 1 ครั้ง

#define SND_BOOT    1  // 0001.mp3 : เสียงทักทายตอนเปิดเครื่อง
#define SND_CHEW    2  // 0002.mp3 : เสียงเคี้ยว / ดีใจตอนสแกนผ่าน
#define SND_REWARD  3  // 0003.mp3 : เสียงฉลองเมื่อสะสมเหรียญครบ

// ==========================================
// 3. ออบเจกต์และตัวแปรสถานะ
// ==========================================
Adafruit_GC9A01A tftL(TFT_CS_L, TFT_DC, TFT_RST);
Adafruit_GC9A01A tftR(TFT_CS_R, TFT_DC, -1); // ใส่ -1 เพื่อไม่ให้รีเซ็ตซ้ำจนจอซ้ายดับ
MFRC522 rfid(RFID_SS, RFID_RST);
DFRobotDFPlayerMini myDFPlayer;

enum MonsterState {
  STATE_IDLE,     // ตาปกติ + กะพริบตาอัตโนมัติ
  STATE_CHEWING,  // ตายิ้มเรืองแสง + แสงดาววิบวับ
  STATE_REWARD    // ตาเป็นประกายดาวฉลองรางวัล
};

MonsterState currentState = STATE_IDLE;
bool hasAudio = false;
int tokenCount = 0;

unsigned long stateStartTime = 0;
unsigned long lastAnimTime = 0;
unsigned long nextBlinkInterval = 3000;
bool animToggle = false;

// ==========================================
// 4. ฟังก์ชันวาดแสงวิบวับและอารมณ์ดวงตา
// ==========================================

// วาดประกายแสง 4 แฉก (✦)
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

// ลบพื้นที่ประกายแสงเดิมเฉพาะจุด (ไม่กระพริบทั้งจอ)
void clearSparkleArea(Adafruit_GC9A01A &eye, int cx, int cy, int maxSize) {
  eye.fillRect(cx - maxSize, cy - maxSize, maxSize * 2 + 1, maxSize * 2 + 1, GC9A01A_BLACK);
}

// 4.1 ตาปกติ (ลืมตา)
void drawEyeOpen(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.fillCircle(120, 120, 88, GC9A01A_WHITE);  // ตาขาว
  eye.fillCircle(120, 120, 46, GC9A01A_CYAN);   // ม่านตา
  eye.fillCircle(120, 120, 22, GC9A01A_BLACK);  // รูม่านตา
  eye.fillCircle(102, 98, 12, GC9A01A_WHITE);   // แววตา
}

// 4.2 กะพริบตา
void drawEyeBlink(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.fillRoundRect(35, 112, 170, 16, 8, GC9A01A_WHITE);
}

// 4.3 โครงตายิ้มเรืองแสง (กลับด้านให้โค้งยิ้มขึ้นพอดีกับตัวจอ)
void drawEyeSmileBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);

  // วงแหวนแสงฟุ้งรอบขอบจอ
  eye.drawCircle(120, 120, 114, 0x0339);
  eye.drawCircle(120, 120, 112, 0x055F);

  // แก้มชมพูระเรื่อ (อยู่ใต้หางตายิ้ม)
  eye.fillRoundRect(42, 74, 36, 18, 9, 0xF810);
  eye.fillRoundRect(162, 74, 36, 18, 9, 0xF810);

  // เส้นตายิ้มโค้งหนา (ชั้นแสงเหลืองทอง + แกนแสงสีขาวสว่าง)
  int arcCenterX = 120;
  int arcCenterY = 88;
  int arcRadius  = 56;

  for (int deg = 25; deg <= 155; deg += 3) {
    float rad = deg * 0.0174533;
    int x = arcCenterX + cos(rad) * arcRadius;
    int y = arcCenterY + sin(rad) * arcRadius;
    eye.fillCircle(x, y, 14, GC9A01A_YELLOW);
  }
  for (int deg = 25; deg <= 155; deg += 3) {
    float rad = deg * 0.0174533;
    int x = arcCenterX + cos(rad) * arcRadius;
    int y = arcCenterY + sin(rad) * arcRadius;
    eye.fillCircle(x, y, 8, GC9A01A_WHITE);
  }
}

// อัปเดตแสงวิบวับรอบตายิ้ม (สลับจังหวะ 2 เฟรม)
void updateSmileSparkles(Adafruit_GC9A01A &eye, bool frame) {
  clearSparkleArea(eye, 62, 55, 12);
  clearSparkleArea(eye, 178, 55, 12);
  clearSparkleArea(eye, 120, 180, 16);

  if (frame) {
    drawSparkle(eye, 62, 55, 12, GC9A01A_YELLOW);
    drawSparkle(eye, 178, 55, 6, GC9A01A_CYAN);
    drawSparkle(eye, 120, 180, 16, GC9A01A_WHITE);
  } else {
    drawSparkle(eye, 62, 55, 6, GC9A01A_WHITE);
    drawSparkle(eye, 178, 55, 12, GC9A01A_YELLOW);
    drawSparkle(eye, 120, 180, 8, GC9A01A_CYAN);
  }
}

// 4.4 ตาเป็นประกายดาวฉลองรางวัล
void drawEyeRewardBase(Adafruit_GC9A01A &eye) {
  eye.fillScreen(GC9A01A_BLACK);
  eye.drawCircle(120, 120, 114, GC9A01A_MAGENTA);
  eye.drawCircle(120, 120, 111, GC9A01A_YELLOW);
  eye.fillCircle(120, 120, 88, GC9A01A_WHITE);   // ตาขาว
  eye.fillCircle(120, 120, 56, 0x05FF);          // ม่านตาสีฟ้าสว่าง
  eye.fillCircle(120, 120, 34, GC9A01A_BLACK);   // รูม่านตา
  eye.fillCircle(90, 90, 12, GC9A01A_WHITE);     // แววตาหลัก
  eye.fillCircle(150, 148, 7, GC9A01A_WHITE);    // แววตารอง
}

void updateRewardSparkles(Adafruit_GC9A01A &eye, bool frame) {
  clearSparkleArea(eye, 120, 120, 22);
  if (frame) {
    drawSparkle(eye, 120, 120, 22, GC9A01A_YELLOW);
    drawSparkle(eye, 120, 120, 12, GC9A01A_WHITE);
  } else {
    drawSparkle(eye, 120, 120, 14, GC9A01A_WHITE);
  }
}

// ฟังก์ชันสั่งแสดงผลพร้อมกัน 2 จอ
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

// ==========================================
// 5. SETUP
// ==========================================
void setup() {
  Serial.begin(115200);
  Serial.println("\n=== Routine Monster Booting ===");

  SPI.begin(18, 19, 23);
  tftL.begin();
  tftR.begin();
  tftL.setRotation(0);
  tftR.setRotation(0);
  setBothEyesOpen();
  Serial.println("[OK] Dual Eyes Ready");

  rfid.PCD_Init();
  rfid.PCD_SetAntennaGain(rfid.RxGain_max);
  byte v = rfid.PCD_ReadRegister(rfid.VersionReg);
  if (v == 0x00 || v == 0xFF) {
    Serial.println("[ERROR] RFID not found! Check wiring.");
  } else {
    Serial.printf("[OK] RFID Ready (Firmware: 0x%02X)\n", v);
  }

  Serial2.begin(9600, SERIAL_8N1, DF_RX, DF_TX);
  delay(400);
  if (myDFPlayer.begin(Serial2)) {
    hasAudio = true;
    delay(200);
    myDFPlayer.EQ(DFPLAYER_EQ_ROCK);
    myDFPlayer.volume(30);
    delay(100);
    playSound(SND_BOOT);
    Serial.println("[OK] DFPlayer Audio Ready");
  } else {
    Serial.println("[WARN] DFPlayer not found (Running without audio)");
  }

  lastAnimTime = millis();
  Serial.println("=== System Ready! Tap RFID Token ===");
}

// ==========================================
// 6. MAIN LOOP (STATE MACHINE)
// ==========================================
void loop() {
  unsigned long now = millis();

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
        Serial.printf("[PROGRESS] Tokens: %d / %d\n", tokenCount, TOKENS_PER_REWARD);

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
      // กะพริบแสงดาว 4 แฉกรอบตายิ้มทุก 250ms
      if (now - lastAnimTime >= 250) {
        animToggle = !animToggle;
        updateSmileSparkles(tftL, animToggle);
        updateSmileSparkles(tftR, animToggle);
        lastAnimTime = now;
      }

      if (now - stateStartTime >= 2200) {
        if (tokenCount >= TOKENS_PER_REWARD) {
          currentState = STATE_REWARD;
          stateStartTime = now;
          lastAnimTime = now;
          animToggle = true;
          setBothEyesRewardStart();
          playSound(SND_REWARD);
          Serial.println("[REWARD] Goal reached! Celebrating...");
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
      // กะพริบประกายดาวกลางดวงตาทุก 220ms
      if (now - lastAnimTime >= 220) {
        animToggle = !animToggle;
        updateRewardSparkles(tftL, animToggle);
        updateRewardSparkles(tftR, animToggle);
        lastAnimTime = now;
      }

      if (now - stateStartTime >= 2500) {
        tokenCount = 0;
        currentState = STATE_IDLE;
        animToggle = false;
        lastAnimTime = now;
        setBothEyesOpen();
        Serial.println("=== Ready for next round ===");
      }
      break;
    }
  }
}