#include <WiFi.h>
#include <WiFiManager.h>
#include <PubSubClient.h>
#include <Wire.h>

// 1. CẤU HÌNH EMQX PUBLIC BROKER
const char* mqtt_server = "broker.emqx.io";
const int mqtt_port = 1883;

// 2. KHAI BÁO TOPIC NGẮN GỌN (Khớp với PREFIX = "iot_nhom3" trong index.html)
const char* TOPIC_SENSOR     = "iot_nhom3/sensor";
const char* TOPIC_STATUS_LED = "iot_nhom3/status/led";
const char* TOPIC_ONLINE     = "iot_nhom3/status/online";
const char* TOPIC_CMD_LED    = "iot_nhom3/cmd/led";
const char* TOPIC_CONFIG     = "iot_nhom3/config";

WiFiClient espClient;
PubSubClient client(espClient);

// Biến lưu giá trị cũ để so sánh thay đổi
float lastTemp = -999.0;
int lastSoil   = -999;
bool ledState  = false;
bool daGuiLanDau = false;

// Biến cấu hình nhận từ tab Thiết lập
bool autoMode = false; // false = Thủ công (MANUAL), true = Tự động (AUTO)
int soilMin   = 30;    // Độ ẩm đất dưới ngưỡng này sẽ tự bật LED khi ở chế độ AUTO
float tempMax = 35.0;  // Ngưỡng cảnh báo nhiệt độ

unsigned long lastReadTime = 0;
const unsigned long readInterval = 1000;      // Đọc nội bộ I2C mỗi 1 giây
unsigned long lastReconnectTime = 0;

// --- HÀM GỬI LỆNH BẬT/TẮT LED XUỐNG ARDUINO VÀ BROADCAST LÊN WEB ---
void dieuKhienLED(bool bat, bool epGui = false) {
  if (!epGui && bat == ledState) return;

  ledState = bat;
  Wire.beginTransmission(7);
  Wire.print(bat ? "L1" : "L0");
  Wire.endTransmission();

  if (client.connected()) {
    client.publish(TOPIC_STATUS_LED, bat ? "1" : "0", true);
  }
  Serial.println(bat ? "-> LED: BAT (L1)" : "-> LED: TAT (L0)");
}

// --- HÀM CALLBACK: NHẬN LỆNH & CẤU HÌNH TỪ WEB ---
void callback(char* topic, byte* payload, unsigned int length) {
  String msg = "";
  for (unsigned int i = 0; i < length; i++) {
    msg += (char)payload[i];
  }
  msg.trim();
  String topicStr = String(topic);

  Serial.println("Nhan MQTT [" + topicStr + "]: " + msg);

  if (topicStr == TOPIC_CMD_LED) {
    if (msg == "1") dieuKhienLED(true, true);
    else if (msg == "0") dieuKhienLED(false, true);
  }
  else if (topicStr == TOPIC_CONFIG) {
    int p1 = msg.indexOf(',');
    int p2 = msg.indexOf(',', p1 + 1);
    if (p1 != -1 && p2 != -1) {
      String modeStr = msg.substring(0, p1);
      soilMin = msg.substring(p1 + 1, p2).toInt();
      tempMax = msg.substring(p2 + 1).toFloat();
      autoMode = (modeStr == "AUTO");

      Serial.println("-> Cap nhat cau hinh: Mode=" + modeStr + " | SoilMin=" + String(soilMin) + " | TempMax=" + String(tempMax));
    }
  }
}

// --- HÀM KẾT NỐI BROKER (CÓ LWT BÁO OFFLINE TỰ ĐỘNG) ---
void ketNoiMQTT() {
  Serial.print("Dang ket noi EMQX Broker...");
  String clientId = "ESP32_Nhom3_" + String(random(0xffff), HEX);

  if (client.connect(clientId.c_str(), TOPIC_ONLINE, 0, true, "offline")) {
    Serial.println("Thanh cong!");

    client.publish(TOPIC_ONLINE, "online", true);
    client.publish(TOPIC_STATUS_LED, ledState ? "1" : "0", true);

    client.subscribe(TOPIC_CMD_LED);
    client.subscribe(TOPIC_CONFIG);
  } else {
    Serial.print("That bai, rc=");
    Serial.println(client.state());
  }
}

// --- HÀM ĐỌC I2C TỪ ARDUINO VÀ PUBLISH NGAY KHI CÓ BẤT KỲ THAY ĐỔI NÀO ---
void kiemTraVaDayDuLieu() {
  String data = "";
  Wire.requestFrom(7, 16);
  while (Wire.available()) {
    char c = Wire.read();
    if (c != 255) data += c;
  }
  data.trim();

  if (!data.startsWith("T:")) return;

  int commaIndex = data.indexOf(',');
  int sIndex = data.indexOf("S:");
  if (commaIndex == -1 || sIndex == -1) return;

  float nhietDo = data.substring(2, commaIndex).toFloat();
  int doAmDat   = data.substring(sIndex + 2).toInt();

  // Kiểm tra chế độ Tự động (AUTO)
  if (autoMode) {
    if (doAmDat < soilMin && !ledState) {
      dieuKhienLED(true);
    } else if (doAmDat >= soilMin && ledState) {
      dieuKhienLED(false);
    }
  }

  // CHỈ PUBLISH KHI NHIỆT ĐỘ HOẶC ĐỘ ẨM THAY ĐỔI (TĂNG HAY GIẢM ĐỀU GỬI)
  bool coThayDoi = (!daGuiLanDau) ||
                   (nhietDo != lastTemp) ||
                   (doAmDat != lastSoil);

  if (coThayDoi && client.connected()) {
    lastTemp = nhietDo;
    lastSoil = doAmDat;
    daGuiLanDau = true;

    String jsonPayload = "{\"temp\":" + String(nhietDo, 1) + ",\"soil\":" + String(doAmDat) + "}";
    client.publish(TOPIC_SENSOR, jsonPayload.c_str(), true);

    Serial.println("-> [PUSH] Du lieu thay doi, da gui: " + jsonPayload);
  }
}

void setup() {
  Serial.begin(9600);
  Wire.begin();

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);

  WiFiManager wm;
  wm.setConnectTimeout(15);
  bool res = wm.autoConnect("Wifi_ESP32");
  if (!res) {
    ESP.restart();
  }

  WiFi.setAutoReconnect(true);
  WiFi.persistent(true);
  Serial.println("WiFi OK! IP: " + WiFi.localIP().toString());

  client.setServer(mqtt_server, mqtt_port);
  client.setCallback(callback);
}

void loop() {
  unsigned long now = millis();

  if (WiFi.status() == WL_CONNECTED) {
    if (!client.connected()) {
      if (lastReconnectTime == 0 || now - lastReconnectTime >= 5000) {
        lastReconnectTime = now;
        ketNoiMQTT();
      }
    } else {
      client.loop();

      if (now - lastReadTime >= readInterval) {
        lastReadTime = now;
        kiemTraVaDayDuLieu();
      }
    }
  }
}