#include <WiFi.h>
#include <WebServer.h>
#include <SPIFFS.h>

// ---------- 引脚定义（按你的要求） ----------
#define TARGET_RST    4
#define TARGET_GPIO0  0
#define BUTTON        23   // 物理启动按钮
#define LED           2   // 禁用 LED

// ---------- Wi-Fi 连接 ----------
const char* ssid     = "AppFan";
const char* password = "19909090";

// ---------- Web 服务器 ----------
WebServer server(80);

// 固件固定路径（每次上传覆盖）
const char* FIRMWARE_PATH = "/firmware.bin";

// ---------- 极简 HTML 页面 ----------
const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<title>ESP32 烧录器</title>
</head>
<body>
<h3>ESP32 离线烧录器 (目标 ESP8266)</h3>
<form method="POST" action="/upload" enctype="multipart/form-data">
  <input type="file" name="file" accept=".bin"><br><br>
  <input type="submit" value="上传固件">
</form>
<br>
<form method="POST" action="/flash">
  <input type="submit" value="开始烧录" onclick="return confirm('确定烧录吗？')">
</form>
<p style="color:red">烧录时网页会断开，完成后设备自动重启并复位目标板。</p>
</body>
</html>
)rawliteral";

// ---------- 目标板进入下载模式 ----------
void enterDownloadMode() {
  digitalWrite(TARGET_GPIO0, LOW);
  digitalWrite(TARGET_RST, LOW);
  delay(50);
  digitalWrite(TARGET_RST, HIGH);
  delay(200);
  digitalWrite(TARGET_GPIO0, HIGH);
}

// ---------- SLIP 帧发送 (使用 Serial) ----------
void slipSend(uint8_t *data, size_t len) {
  Serial.write(0xC0);
  for (size_t i = 0; i < len; i++) {
    if (data[i] == 0xC0) {
      Serial.write(0xDB); Serial.write(0xDC);
    } else if (data[i] == 0xDB) {
      Serial.write(0xDB); Serial.write(0xDD);
    } else {
      Serial.write(data[i]);
    }
  }
  Serial.write(0xC0);
}

// ---------- 同步目标板 ----------
bool syncTarget() {
  uint8_t syncPacket[36] = {
    0x07,0x07,0x12,0x20,
    0x55,0x55,0x55,0x55, 0x55,0x55,0x55,0x55,
    0x55,0x55,0x55,0x55, 0x55,0x55,0x55,0x55,
    0x55,0x55,0x55,0x55, 0x55,0x55,0x55,0x55,
    0x55,0x55,0x55,0x55, 0x55,0x55,0x55,0x55
  };
  slipSend(syncPacket, sizeof(syncPacket));
  unsigned long start = millis();
  while (millis() - start < 1000) {
    if (Serial.available() >= 8) return true;
  }
  return false;
}

// ---------- 执行烧录 ----------
void flashFirmware() {
  File f = SPIFFS.open(FIRMWARE_PATH, "r");
  if (!f) {
    // 烧录期间不可使用 Serial.print，此处仅作静默处理
    return;
  }

  enterDownloadMode();
  Serial.begin(115200);   // 目标板下载波特率

  if (!syncTarget()) {
    f.close();
    return;
  }

  size_t total = f.size();
  uint32_t packSize = 0x400;
  uint32_t blocks = (total + packSize - 1) / packSize;

  uint8_t flashBegin[] = {
    0x02, 0x00,
    (uint8_t)(total & 0xFF), (uint8_t)((total >> 8) & 0xFF),
    (uint8_t)((total >> 16) & 0xFF), (uint8_t)((total >> 24) & 0xFF),
    (uint8_t)(packSize & 0xFF), (uint8_t)((packSize >> 8) & 0xFF),
    (uint8_t)((packSize >> 16) & 0xFF), (uint8_t)((packSize >> 24) & 0xFF),
    (uint8_t)(blocks & 0xFF), (uint8_t)((blocks >> 8) & 0xFF),
    (uint8_t)((blocks >> 16) & 0xFF), (uint8_t)((blocks >> 24) & 0xFF),
    0x00, 0x00
  };
  slipSend(flashBegin, sizeof(flashBegin));
  delay(100);

  uint8_t buffer[0x400];
  for (uint32_t seq = 0; seq < blocks; seq++) {
    uint8_t dataHeader[] = {
      0x03, 0x00,
      (uint8_t)(packSize & 0xFF), (uint8_t)((packSize >> 8) & 0xFF),
      (uint8_t)((packSize >> 16) & 0xFF), (uint8_t)((packSize >> 24) & 0xFF),
      (uint8_t)(seq & 0xFF), (uint8_t)((seq >> 8) & 0xFF),
      (uint8_t)((seq >> 16) & 0xFF), (uint8_t)((seq >> 24) & 0xFF),
      0x00, 0x00, 0x00, 0x00
    };

    size_t len = f.read(buffer, packSize);
    for (size_t i = len; i < packSize; i++) buffer[i] = 0xFF;

    Serial.write(0xC0);
    Serial.write(dataHeader, sizeof(dataHeader));
    for (size_t i = 0; i < packSize; i++) {
      if (buffer[i] == 0xC0) { Serial.write(0xDB); Serial.write(0xDC); }
      else if (buffer[i] == 0xDB) { Serial.write(0xDB); Serial.write(0xDD); }
      else Serial.write(buffer[i]);
    }
    Serial.write(0xC0);
    delay(5);
  }

  f.close();

  uint8_t flashEnd[] = {0x04, 0x00};
  slipSend(flashEnd, sizeof(flashEnd));
  delay(100);
  digitalWrite(TARGET_RST, LOW);
  delay(50);
  digitalWrite(TARGET_RST, HIGH);
}

// ---------- 初始化 ----------
void setup() {
  // 控制引脚
  pinMode(TARGET_RST, OUTPUT);
  pinMode(TARGET_GPIO0, OUTPUT);
  digitalWrite(TARGET_RST, HIGH);
  digitalWrite(TARGET_GPIO0, HIGH);

  // 按钮引脚（内部上拉，按下为低电平）
  pinMode(BUTTON, INPUT_PULLUP);

  // LED 禁用时无需配置

  // 初始化串口0（仅用于启动信息，烧录时不再输出）
  Serial.begin(115200);

  // 挂载 SPIFFS
  if (!SPIFFS.begin(true)) {
    Serial.println("SPIFFS 挂载失败");
    return;
  }

  // 连接 Wi-Fi
  WiFi.begin(ssid, password);
  Serial.print("连接 Wi-Fi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  Serial.print("IP: ");
  Serial.println(WiFi.localIP());

  // Web 路由
  server.on("/", []() {
    server.send(200, "text/html", index_html);
  });

  server.on("/upload", HTTP_POST, []() {
    server.send(200, "text/html", "上传成功！<br><a href='/'>返回</a>");
  }, []() {
    HTTPUpload& upload = server.upload();
    if (upload.status == UPLOAD_FILE_START) {
      File f = SPIFFS.open(FIRMWARE_PATH, "w");
      if (f) f.close();
    } else if (upload.status == UPLOAD_FILE_WRITE) {
      File f = SPIFFS.open(FIRMWARE_PATH, "a");
      if (f) {
        f.write(upload.buf, upload.currentSize);
        f.close();
      }
    }
  });

  server.on("/flash", []() {
    server.send(200, "text/html", "烧录启动，观察目标板。<br>设备即将重启。");
    delay(200);
    flashFirmware();
    delay(3000);
    ESP.restart();
  });

  server.begin();
}

// ---------- 主循环 ----------
void loop() {
  server.handleClient();

  // 检测物理按钮按下（消抖）
  static unsigned long lastPress = 0;
  if (digitalRead(BUTTON) == LOW) {
    if (millis() - lastPress > 300) {   // 300ms 防抖
      lastPress = millis();
      // 检查固件是否存在
      if (SPIFFS.exists(FIRMWARE_PATH)) {
        flashFirmware();
        delay(3000);
        ESP.restart();
      }
    }
  }
}