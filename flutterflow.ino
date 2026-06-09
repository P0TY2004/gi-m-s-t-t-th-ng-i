/************************************************************
 ESP32 FINAL - SMART SCHEDULING + DELTA DATA PROCESSING
************************************************************/

#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>

/* ================= WIFI & THINGSBOARD ================= */
const char* ssid = "Galaxy A14 5G 4783";
const char* password = "88888889";
const char* server = "http://eu.thingsboard.cloud";
const char* token  = "Io5RWzUc7n91HwOv3803";

/* ================= UART ================= */
#define RXD2 16
#define TXD2 17

/* ================= SCHEDULE SETTINGS ================= */
bool appEnabled = true; // Bật tắt tay
bool sched_en = false;  // Kích hoạt lịch trình
int h_on1 = 7, h_off1 = 12; // Ca 1
int h_on2 = 13, h_off2 = 17; // Ca 2

/* ================= STATE & DATA ================= */
bool currentStmState = true; // Trạng thái hiện tại đang điều khiển STM32
int lastStmTiltCount = 0;    // Dùng để tính delta nghiêng
int hourlyCount[24] = {0};   // Mảng lưu số lần nghiêng theo giờ
int totalTilt = 0;

/* ================= TIME ================= */
int lastDay = -1, lastMonth = -1, lastYear = -1;

/* ================= TIMER ================= */
unsigned long lastAttrTime = 0;
unsigned long lastTeleTime = 0;

/* ===================================================== */
void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.print("Connecting WiFi");
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500); Serial.print(".");
  }
  Serial.println("\nWiFi Connected");
}

/* ===================================================== */
void initTime() {
  // Múi giờ Việt Nam: UTC+7
  configTime(7 * 3600, 0, "pool.ntp.org");
  Serial.println("NTP Sync started...");
}

int getHour() {
  struct tm t;
  if (!getLocalTime(&t)) return -1;
  return t.tm_hour;
}

/* ===================================================== */
void checkNewDay() {
  struct tm t;
  if (!getLocalTime(&t)) return;

  int d = t.tm_mday;
  int m = t.tm_mon + 1;
  int y = t.tm_year + 1900;

  if (lastDay == -1) {
    lastDay = d; lastMonth = m; lastYear = y; return;
  }

  if (d != lastDay || m != lastMonth || y != lastYear) {
    memset(hourlyCount, 0, sizeof(hourlyCount));
    totalTilt = 0;
    // Không reset lastStmTiltCount vì STM32 không tắt nguồn
    lastDay = d; lastMonth = m; lastYear = y;
    Serial.println("NEW DAY -> RESET DAILY DATA");
  }
}

/* ===================================================== */
/* ĐỌC DỮ LIỆU TỪ STM32 & CỘNG DỒN ĐÚNG CÁCH */
void readSTM32() {
  while (Serial2.available()) {
    String data = Serial2.readStringUntil('\n');
    data.trim();
    
    StaticJsonDocument<128> doc;
    if (deserializeJson(doc, data)) return; // Bỏ qua nếu lỗi

    if (doc.containsKey("tilt")) {
      int currentTilt = doc["tilt"];
      
      // Nếu có biến động tăng (nghiêng thêm)
      if (currentStmState && currentTilt > lastStmTiltCount) {
        int delta = currentTilt - lastStmTiltCount; // Chỉ lấy phần tăng thêm
        int h = getHour();

        if (h >= 0 && h < 24) {
          hourlyCount[h] += delta;
          totalTilt += delta;
        }
        lastStmTiltCount = currentTilt;
      } 
      // Xử lý nếu STM32 bị reset cứng
      else if (currentTilt < lastStmTiltCount) {
        lastStmTiltCount = currentTilt;
      }
    }
  }
}

/* ===================================================== */
/* KIỂM TRA LỊCH TRÌNH VÀ GỬI LỆNH XUỐNG STM32 */
void evaluateSchedule() {
  bool targetState = false;

  if (sched_en) {
    int h = getHour();
    if (h != -1) {
      // Nằm trong ca 1 HOẶC ca 2 thì BẬT
      if ((h >= h_on1 && h < h_off1) || (h >= h_on2 && h < h_off2)) {
        targetState = true;
      } else {
        targetState = false;
      }
    } else {
      targetState = appEnabled; // Lỗi giờ NTP thì fallback về điều khiển tay
    }
  } else {
    // Không dùng lịch trình -> Dùng công tắc bật tắt bằng tay
    targetState = appEnabled;
  }

  // Nếu trạng thái mục tiêu khác trạng thái hiện tại -> Gửi lệnh đổi
  if (targetState != currentStmState) {
    currentStmState = targetState;
    Serial2.write(currentStmState ? '1' : '0');
    Serial.println(currentStmState ? "COMMAND: STM32 ON" : "COMMAND: STM32 OFF");
  }
}

/* ===================================================== */
/* LẤY CẤU HÌNH TỪ APP THÔNG QUA THINGSBOARD (ATTRIBUTES) */
void getAttribute() {
  if (WiFi.status() != WL_CONNECTED) return;

  HTTPClient http;
  // Lấy Shared Attributes (do App cấu hình)
  String url = String(server) + "/api/v1/" + token + "/attributes?sharedKeys=appEnabled,sched_en,h_on1,h_off1,h_on2,h_off2";
  http.begin(url);
  
  if (http.GET() == 200) {
    String payload = http.getString();
    StaticJsonDocument<512> doc;
    if (!deserializeJson(doc, payload)) {
      // Parse JSON từ ThingsBoard
      if (doc.containsKey("shared")) {
        JsonObject shared = doc["shared"];
        if (shared.containsKey("appEnabled")) appEnabled = shared["appEnabled"];
        if (shared.containsKey("sched_en")) sched_en = shared["sched_en"];
        if (shared.containsKey("h_on1")) h_on1 = shared["h_on1"];
        if (shared.containsKey("h_off1")) h_off1 = shared["h_off1"];
        if (shared.containsKey("h_on2")) h_on2 = shared["h_on2"];
        if (shared.containsKey("h_off2")) h_off2 = shared["h_off2"];
      }
    }
  }
  http.end();
  
  // Sau khi cập nhật thông số, tiến hành kiểm tra lịch trình luôn
  evaluateSchedule();
}

/* ===================================================== */
/* GỬI DỮ LIỆU ĐO LÊN THINGSBOARD ĐỂ APP VẼ BIỂU ĐỒ */
void sendTelemetry() {
  if (WiFi.status() != WL_CONNECTED) return;

  HTTPClient http;
  String url = String(server) + "/api/v1/" + token + "/telemetry";
  http.begin(url);
  http.addHeader("Content-Type", "application/json");

  StaticJsonDocument<768> doc;
  doc["stm_status"] = currentStmState; // Trạng thái STM đang chạy hay tắt
  doc["total"] = totalTilt;
  
  // Gửi mảng giờ (h0 -> h23)
  for (int i = 0; i < 24; i++) {
    doc["h" + String(i)] = hourlyCount[i];
  }

  char buffer[768];
  serializeJson(doc, buffer);
  http.POST(buffer);
  http.end();
}

/* ===================================================== */
void setup() {
  Serial.begin(115200);
  Serial2.begin(115200, SERIAL_8N1, RXD2, TXD2);

  connectWiFi();
  initTime();
  
  // Khởi động ép gửi lệnh tay 1 lần
  Serial2.write(currentStmState ? '1' : '0'); 
}

void loop() {
  connectWiFi();
  readSTM32();
  checkNewDay();

  // Mỗi 10 giây lấy cấu hình (Lịch trình) một lần
  if (millis() - lastAttrTime > 10000) {
    lastAttrTime = millis();
    getAttribute();
  }

  // Mỗi 5 giây đẩy dữ liệu lên để App theo dõi
  if (millis() - lastTeleTime > 5000) {
    lastTeleTime = millis();
    sendTelemetry();
  }

  delay(10);
}