// ESP32 智慧垃圾桶：HC-SR04 + BLE + Wi-Fi 狀態 API
// TRIG -> GPIO 25；ECHO -> GPIO 26（必須先降壓到 ESP32 可承受的電位）

#include <WiFi.h>
#include <WebServer.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>

const int TRIG_PIN = 25;
const int ECHO_PIN = 26;

// 安全鎖：ECHO 尚未經降壓分壓前保持 false。安全接好後才改成 true。
const bool ECHO_LEVEL_SHIFT_INSTALLED = false;

// 依垃圾桶安裝位置調整：感測器距離小於等於此值時判定滿載。
const float FULL_DISTANCE_CM = 10.0f;
const unsigned long ECHO_TIMEOUT_US = 30000UL;
const unsigned long SENSOR_INTERVAL_MS = 1000UL;
const unsigned long BLE_NOTIFY_INTERVAL_MS = 2000UL;

// Wi-Fi 選項：填入 2.4 GHz Wi-Fi 名稱與密碼；留空則略過 Wi-Fi，BLE 仍可使用。
const char* WIFI_SSID = "";
const char* WIFI_PASSWORD = "";

// 網頁 BLE UUID（須與 index.html 一致）。
#define BIN_SERVICE_UUID "7c2a0001-6d5b-4a8c-9b2e-5a0c00000001"
#define BIN_STATUS_UUID  "7c2a0002-6d5b-4a8c-9b2e-5a0c00000001"

WebServer server(80);
BLECharacteristic* statusCharacteristic = nullptr;
bool wifiConnected = false;
bool haveMeasurement = false;
float lastDistanceCm = -1.0f;
bool lastFull = false;
unsigned long lastSensorMs = 0;
unsigned long lastBleNotifyMs = 0;

float measureDistanceCm() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(3);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  const unsigned long duration = pulseIn(ECHO_PIN, HIGH, ECHO_TIMEOUT_US);
  if (duration == 0) return -1.0f;
  return (duration * 0.0343f) / 2.0f;
}

String statusJson() {
  String json = "{\"sensor_enabled\":";
  json += ECHO_LEVEL_SHIFT_INSTALLED ? "true" : "false";
  json += ",\"distance_cm\":";
  if (haveMeasurement) json += String(lastDistanceCm, 1);
  else json += "null";
  json += ",\"full\":";
  json += (haveMeasurement && lastFull) ? "true" : "false";
  json += ",\"threshold_cm\":" + String(FULL_DISTANCE_CM, 1);
  json += ",\"wifi_connected\":";
  json += wifiConnected ? "true" : "false";
  json += "}";
  return json;
}

void sendStatus() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
  server.send(200, "application/json; charset=utf-8", statusJson());
}

void startWifiApi() {
  if (strlen(WIFI_SSID) == 0) {
    Serial.println("Wi-Fi 未設定：填入 WIFI_SSID / WIFI_PASSWORD 後即可啟用 API");
    return;
  }
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("連線 Wi-Fi");
  const unsigned long startMs = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startMs < 20000UL) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Wi-Fi 連線逾時；BLE 仍可使用");
    WiFi.mode(WIFI_OFF);
    return;
  }
  wifiConnected = true;
  server.on("/status", HTTP_GET, sendStatus);
  server.on("/status", HTTP_OPTIONS, sendStatus);
  server.onNotFound([]() {
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.send(404, "application/json; charset=utf-8", "{\"error\":\"not_found\",\"hint\":\"GET /status\"}");
  });
  server.begin();
  Serial.print("Wi-Fi API：http://");
  Serial.print(WiFi.localIP());
  Serial.println("/status");
}

void startBle() {
  BLEDevice::init("SmartBin-ESP32");
  BLEServer* bleServer = BLEDevice::createServer();
  BLEService* service = bleServer->createService(BIN_SERVICE_UUID);
  statusCharacteristic = service->createCharacteristic(
    BIN_STATUS_UUID,
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
  );
  statusCharacteristic->addDescriptor(new BLE2902());
  statusCharacteristic->setValue(statusJson().c_str());
  service->start();
  BLEAdvertising* advertising = BLEDevice::getAdvertising();
  advertising->addServiceUUID(BIN_SERVICE_UUID);
  advertising->setScanResponse(true);
  BLEDevice::startAdvertising();
  Serial.println("BLE 已啟動：SmartBin-ESP32");
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("ESP32 智慧垃圾桶啟動");
  Serial.println("序列埠速率：115200 baud");

  if (ECHO_LEVEL_SHIFT_INSTALLED) {
    pinMode(TRIG_PIN, OUTPUT);
    digitalWrite(TRIG_PIN, LOW);
    pinMode(ECHO_PIN, INPUT);
    Serial.println("HC-SR04 測距已啟用");
  } else {
    // 不設定 ECHO 腳位、不送 TRIG、不呼叫 pulseIn，避免未降壓訊號進入 ESP32。
    Serial.println("安全鎖已啟用：感測器尚未測距");
  }

  startBle();
  startWifiApi();
  Serial.println("BLE 與 Wi-Fi 可擇一連線；Wi-Fi API 為 /status");
}

void loop() {
  if (wifiConnected) server.handleClient();

  const unsigned long now = millis();
  if (ECHO_LEVEL_SHIFT_INSTALLED && now - lastSensorMs >= SENSOR_INTERVAL_MS) {
    lastSensorMs = now;
    const float measured = measureDistanceCm();
    if (measured >= 0.0f) {
      lastDistanceCm = measured;
      lastFull = measured <= FULL_DISTANCE_CM;
      haveMeasurement = true;
      Serial.print("距離：");
      Serial.print(lastDistanceCm, 1);
      Serial.print(" cm | ");
      Serial.println(lastFull ? "垃圾桶已滿" : "垃圾桶尚有空間");
    } else {
      haveMeasurement = false;
      Serial.println("無有效回波，請檢查 HC-SR04 接線");
    }
  }

  if (statusCharacteristic != nullptr && now - lastBleNotifyMs >= BLE_NOTIFY_INTERVAL_MS) {
    lastBleNotifyMs = now;
    statusCharacteristic->setValue(statusJson().c_str());
    statusCharacteristic->notify();
  }
  delay(5);
}
