#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <DHT.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

// ─────────────────────────────────────────────────────────────
//  CẤU HÌNH WIFI
// ─────────────────────────────────────────────────────────────
#define WIFI_SSID       "Chào cậu !"
#define WIFI_PASSWORD   "chungtalabanbe"

// ─────────────────────────────────────────────────────────────
//  CẤU HÌNH MQTT
//  Dùng broker public để test đồ án. Khi làm thật nên dùng broker riêng có tài khoản/mật khẩu.
// ─────────────────────────────────────────────────────────────
#define MQTT_HOST       "broker.hivemq.com"
#define MQTT_PORT       1883
#define MQTT_CLIENT_ID  "esp32-fire-alarm-salzleron25"

// Topic phải trùng với file HTML
#define TOPIC_STATUS       "esp32/firealarm/salzleron25/status"
#define TOPIC_LOGS         "esp32/firealarm/salzleron25/logs"
#define TOPIC_CMD          "esp32/firealarm/salzleron25/cmd"
#define TOPIC_AVAILABILITY "esp32/firealarm/salzleron25/availability"

// ─────────────────────────────────────────────────────────────
//  CHÂN KẾT NỐI PHẦN CỨNG
//  Đã loại bỏ buzzer khỏi dự án.
// ─────────────────────────────────────────────────────────────
#define PIN_DHT       26
#define PIN_MQ2       32
#define PIN_FLAME     27
#define I2C_SDA       22
#define I2C_SCL       21
#define DHT_TYPE      DHT11

// ─────────────────────────────────────────────────────────────
//  NGƯỠNG CẢNH BÁO
// ─────────────────────────────────────────────────────────────
#define TEMP_DANGER   55.0f
#define TEMP_WARN     45.0f
#define GAS_DANGER    2800
#define GAS_WARN      1800

// ─────────────────────────────────────────────────────────────
//  ĐỐI TƯỢNG PHẦN CỨNG / MẠNG
// ─────────────────────────────────────────────────────────────
DHT dht(PIN_DHT, DHT_TYPE);
LiquidCrystal_I2C lcd(0x27, 16, 2);   // Nếu LCD trắng, thử đổi 0x27 thành 0x3F
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);

// ─────────────────────────────────────────────────────────────
//  BIẾN TRẠNG THÁI TOÀN CỤC
// ─────────────────────────────────────────────────────────────
float g_temp = 0;
float g_humi = 0;
int   g_gas = 0;
bool  g_flame = false;
bool  g_alarmActive = false;
String g_alarmReason = "";

unsigned long g_lastRead = 0;
unsigned long g_lastLcdSwitch = 0;
unsigned long g_lastMqttPublish = 0;
unsigned long g_lastMqttReconnect = 0;
int g_lcdPage = 0;

struct LogEntry {
  String msg;
  unsigned long ts;
};
LogEntry g_log[10];
int g_logHead = 0;
int g_logCount = 0;

// ─────────────────────────────────────────────────────────────
//  CUSTOM LCD CHARACTERS
// ─────────────────────────────────────────────────────────────
byte LCD_FIRE[8]   = {0b00100,0b01110,0b11111,0b11111,0b11111,0b01110,0b00100,0b00000};
byte LCD_DROP[8]   = {0b00100,0b00100,0b01110,0b01110,0b11111,0b11111,0b01110,0b00000};
byte LCD_THERMO[8] = {0b00100,0b01010,0b01010,0b01110,0b11111,0b11111,0b01110,0b00000};
byte LCD_GAS[8]    = {0b11111,0b10001,0b10101,0b10001,0b10101,0b10001,0b11111,0b00000};

// ─────────────────────────────────────────────────────────────
//  KHAI BÁO HÀM
// ─────────────────────────────────────────────────────────────
void connectWiFi();
void connectMQTT();
void mqttCallback(char* topic, byte* payload, unsigned int length);
void readSensors();
void evaluateDanger();
void updateLCD();
void pushLog(const String& msg);
String buildStatusJson();
String buildLogsJson();
void publishStatus();
void publishLogs();
String uptimeStr();

// ═════════════════════════════════════════════════════════════
//  SETUP
// ═════════════════════════════════════════════════════════════
void setup() {
  Serial.begin(115200);
  Serial.println("\n=== ESP32 FIRE ALARM MQTT - NO BUZZER ===");

  pinMode(PIN_FLAME, INPUT);

  Wire.begin(I2C_SDA, I2C_SCL);
  lcd.init();
  lcd.backlight();
  lcd.createChar(0, LCD_FIRE);
  lcd.createChar(1, LCD_DROP);
  lcd.createChar(2, LCD_THERMO);
  lcd.createChar(3, LCD_GAS);

  lcd.clear();
  lcd.setCursor(1, 0); lcd.print("FIRE ALARM");
  lcd.setCursor(2, 1); lcd.print("MQTT MODE");
  delay(2000);

  dht.begin();

  connectWiFi();

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(mqttCallback);
  mqtt.setBufferSize(1024);   // JSON status/logs cần buffer lớn hơn mặc định
  connectMQTT();

  lcd.clear();
  lcd.setCursor(0, 0); lcd.print("System READY");
  lcd.setCursor(0, 1); lcd.print("No buzzer mode");
  delay(1500);
  lcd.clear();
}

// ═════════════════════════════════════════════════════════════
//  LOOP
// ═════════════════════════════════════════════════════════════
void loop() {
  unsigned long now = millis();

  if (WiFi.status() != WL_CONNECTED) {
    connectWiFi();
  }

  if (!mqtt.connected()) {
    if (now - g_lastMqttReconnect >= 5000UL) {
      g_lastMqttReconnect = now;
      connectMQTT();
    }
  } else {
    mqtt.loop();
  }

  if (now - g_lastRead >= 2000UL) {
    g_lastRead = now;
    readSensors();
    evaluateDanger();
    publishStatus();
  }

  if (now - g_lastMqttPublish >= 5000UL) {
    g_lastMqttPublish = now;
    publishLogs();
  }

  if (now - g_lastLcdSwitch >= 3000UL) {
    g_lastLcdSwitch = now;
    updateLCD();
    g_lcdPage = (g_lcdPage + 1) % 3;
  }
}

// ═════════════════════════════════════════════════════════════
//  WIFI
// ═════════════════════════════════════════════════════════════
void connectWiFi() {
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print("Connecting WiFi");
  Serial.print("[WiFi] Connecting to ");
  Serial.println(WIFI_SSID);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 30) {
    delay(500);
    Serial.print('.');
    lcd.setCursor(tries % 16, 1); lcd.print('.');
    tries++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n[WiFi] OK. IP: " + WiFi.localIP().toString());
    lcd.clear();
    lcd.setCursor(0, 0); lcd.print("WiFi OK");
    lcd.setCursor(0, 1); lcd.print(WiFi.localIP().toString());
    delay(1500);
  } else {
    Serial.println("\n[WiFi] FAILED");
    lcd.clear();
    lcd.setCursor(0, 0); lcd.print("WiFi FAILED");
    lcd.setCursor(0, 1); lcd.print("Retrying...");
    delay(1500);
  }
}

// ═════════════════════════════════════════════════════════════
//  MQTT
// ═════════════════════════════════════════════════════════════
void connectMQTT() {
  if (WiFi.status() != WL_CONNECTED) return;

  lcd.clear();
  lcd.setCursor(0, 0); lcd.print("MQTT connecting");
  Serial.print("[MQTT] Connecting to ");
  Serial.print(MQTT_HOST);
  Serial.print(":");
  Serial.println(MQTT_PORT);

  // Last Will: nếu ESP32 mất kết nối đột ngột, broker sẽ giữ trạng thái offline
  bool ok = mqtt.connect(
    MQTT_CLIENT_ID,
    TOPIC_AVAILABILITY,
    1,
    true,
    "offline"
  );

  if (ok) {
    Serial.println("[MQTT] Connected");
    mqtt.publish(TOPIC_AVAILABILITY, "online", true);
    mqtt.subscribe(TOPIC_CMD);
    publishStatus();
    publishLogs();

    lcd.clear();
    lcd.setCursor(0, 0); lcd.print("MQTT OK");
    lcd.setCursor(0, 1); lcd.print("Data online");
    delay(1000);
  } else {
    Serial.print("[MQTT] Failed. State = ");
    Serial.println(mqtt.state());
    lcd.clear();
    lcd.setCursor(0, 0); lcd.print("MQTT FAILED");
    lcd.setCursor(0, 1); lcd.print("Retry later");
    delay(1000);
  }
}

void mqttCallback(char* topic, byte* payload, unsigned int length) {
  String msg = "";
  for (unsigned int i = 0; i < length; i++) {
    msg += (char)payload[i];
  }

  Serial.println("[MQTT CMD] " + String(topic) + " => " + msg);

  // HTML có thể gửi lệnh này để yêu cầu ESP32 publish dữ liệu ngay
  if (String(topic) == TOPIC_CMD && msg == "request_status") {
    publishStatus();
    publishLogs();
  }
}

// ═════════════════════════════════════════════════════════════
//  ĐỌC CẢM BIẾN
// ═════════════════════════════════════════════════════════════
void readSensors() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();

  if (!isnan(t)) g_temp = t;
  if (!isnan(h)) g_humi = h;

  g_gas = analogRead(PIN_MQ2);

  // Nhiều module flame: LOW = có lửa, HIGH = không có lửa
  g_flame = (digitalRead(PIN_FLAME) == LOW);

  Serial.printf("[Sensor] T=%.1fC H=%.1f%% Gas=%d Flame=%s\n",
                g_temp, g_humi, g_gas, g_flame ? "YES" : "NO");
}

// ═════════════════════════════════════════════════════════════
//  ĐÁNH GIÁ CẢNH BÁO - KHÔNG CÒI BUZZER
// ═════════════════════════════════════════════════════════════
void evaluateDanger() {
  bool danger = g_flame || (g_temp >= TEMP_DANGER) || (g_gas >= GAS_DANGER);

  if (danger) {
    if (!g_alarmActive) {
      g_alarmReason = "";
      if (g_flame) g_alarmReason += "PHAT HIEN LUA! ";
      if (g_temp >= TEMP_DANGER) g_alarmReason += "NHIET DO " + String(g_temp, 1) + "C! ";
      if (g_gas >= GAS_DANGER) g_alarmReason += "KHI GAS=" + String(g_gas) + "! ";

      g_alarmActive = true;
      pushLog(g_alarmReason);
    }
  } else {
    if (g_alarmActive) {
      pushLog("Binh thuong tro lai");
    }
    g_alarmActive = false;
    g_alarmReason = "";
  }
}

// ═════════════════════════════════════════════════════════════
//  LCD - CHỈ HIỂN THỊ CẢNH BÁO, KHÔNG PHÁT CÒI
// ═════════════════════════════════════════════════════════════
void updateLCD() {
  lcd.clear();

  if (g_alarmActive) {
    lcd.setCursor(0, 0);
    lcd.write(byte(0));
    lcd.print(" CANH BAO!");

    lcd.setCursor(0, 1);
    if (g_flame) {
      lcd.print(">>> CO LUA! <<<");
    } else if (g_gas >= GAS_DANGER) {
      lcd.print("KHI GAS: ");
      lcd.print(g_gas);
    } else if (g_temp >= TEMP_DANGER) {
      lcd.print("NHIET: ");
      lcd.print(g_temp, 1);
      lcd.print((char)223);
      lcd.print("C");
    }
    return;
  }

  switch (g_lcdPage) {
    case 0:
      lcd.setCursor(0, 0); lcd.write(byte(2)); lcd.print(" Nhiet: ");
      lcd.print(g_temp, 1); lcd.print((char)223); lcd.print("C");
      lcd.setCursor(0, 1); lcd.write(byte(1)); lcd.print(" Do am: ");
      lcd.print(g_humi, 0); lcd.print("%");
      break;

    case 1:
      lcd.setCursor(0, 0); lcd.write(byte(3)); lcd.print(" Gas: ");
      lcd.print(g_gas);
      lcd.setCursor(0, 1); lcd.write(byte(0)); lcd.print(" Lua: ");
      lcd.print(g_flame ? "CO LUA" : "Khong");
      break;

    case 2:
      lcd.setCursor(0, 0); lcd.print("MQTT:");
      lcd.print(mqtt.connected() ? " Online" : " Offline");
      lcd.setCursor(0, 1);
      lcd.print(WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "No WiFi");
      break;
  }
}

// ═════════════════════════════════════════════════════════════
//  LOG
// ═════════════════════════════════════════════════════════════
void pushLog(const String& msg) {
  g_log[g_logHead % 10] = {msg, millis() / 1000};
  g_logHead++;
  if (g_logCount < 10) g_logCount++;

  Serial.println("[LOG] " + msg);
  publishLogs();
}

// ═════════════════════════════════════════════════════════════
//  TẠO JSON GỬI LÊN MQTT
// ═════════════════════════════════════════════════════════════
String buildStatusJson() {
  StaticJsonDocument<768> doc;

  doc["temperature"] = g_temp;
  doc["humidity"] = g_humi;
  doc["gasValue"] = g_gas;
  doc["flameDetected"] = g_flame;
  doc["alarmActive"] = g_alarmActive;
  doc["alarmReason"] = g_alarmReason;
  doc["uptime"] = uptimeStr();
  doc["rssi"] = WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0;
  doc["ip"] = WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "No WiFi";
  doc["mqtt"] = mqtt.connected() ? "online" : "offline";

  doc["level"]["temp"]  = g_temp >= TEMP_DANGER ? "danger" : g_temp >= TEMP_WARN ? "warn" : "safe";
  doc["level"]["gas"]   = g_gas >= GAS_DANGER ? "danger" : g_gas >= GAS_WARN ? "warn" : "safe";
  doc["level"]["flame"] = g_flame ? "danger" : "safe";

  String out;
  serializeJson(doc, out);
  return out;
}

String buildLogsJson() {
  StaticJsonDocument<1024> doc;
  JsonArray arr = doc.createNestedArray("logs");

  int start = (g_logCount >= 10) ? g_logHead % 10 : 0;
  for (int i = 0; i < g_logCount; i++) {
    int idx = (start + i) % 10;
    JsonObject e = arr.createNestedObject();
    e["msg"] = g_log[idx].msg;
    e["ts"] = g_log[idx].ts;
  }

  String out;
  serializeJson(doc, out);
  return out;
}

void publishStatus() {
  if (!mqtt.connected()) return;
  String payload = buildStatusJson();
  bool ok = mqtt.publish(TOPIC_STATUS, payload.c_str(), true); // retained = true
  Serial.println(ok ? "[MQTT] Status published" : "[MQTT] Status publish failed");
}

void publishLogs() {
  if (!mqtt.connected()) return;
  String payload = buildLogsJson();
  bool ok = mqtt.publish(TOPIC_LOGS, payload.c_str(), true); // retained = true
  Serial.println(ok ? "[MQTT] Logs published" : "[MQTT] Logs publish failed");
}

// ═════════════════════════════════════════════════════════════
//  HELPER
// ═════════════════════════════════════════════════════════════
String uptimeStr() {
  unsigned long s = millis() / 1000;
  unsigned long m = s / 60; s %= 60;
  unsigned long h = m / 60; m %= 60;
  unsigned long d = h / 24; h %= 24;

  char buf[32];
  if (d > 0) sprintf(buf, "%lud %02lu:%02lu:%02lu", d, h, m, s);
  else sprintf(buf, "%02lu:%02lu:%02lu", h, m, s);

  return String(buf);
}
