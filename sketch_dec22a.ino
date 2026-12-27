// ESP32 智慧垃圾桶：BLE 近端連線 + Wi-Fi / Firebase 雲端同步
// TRIG -> GPIO 25；ECHO -> GPIO 26。ECHO 必須先降壓，否則保持安全鎖關閉。

#define ENABLE_USER_AUTH
#define ENABLE_DATABASE
#include <WiFi.h>
#include <FirebaseClient.h>
#include <ESP_SSLClient.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <Preferences.h>
#include <time.h>
#include "gtsr1.h"

const int TRIG_PIN = 25;
const int ECHO_PIN = 26;

// 未完成 ECHO 降壓分壓前保持 false；不要直接接 5V ECHO 到 GPIO。
const bool ECHO_LEVEL_SHIFT_INSTALLED = false;

const char* WIFI_SSID = "填入你的2.4GHz_WiFi名稱";
const char* WIFI_PASSWORD = "填入你的WiFi密碼";
const char* FIREBASE_API_KEY = "AIzaSyAkdc4ipyFICd3rxc7yl2D00ynpuOgQ-4o";
const char* FIREBASE_DATABASE_URL = "https://smart-trash-bin-268e2-default-rtdb.asia-southeast1.firebasedatabase.app";
const char* FIREBASE_ROOT_PATH = "/bins/smart-trash-bin";

const float MIN_FULL_DISTANCE_CM = 2.0f;
const float MAX_FULL_DISTANCE_CM = 100.0f;
const float EMPTY_BIN_DISTANCE_CM = 40.0f; // 空桶校正距離，用來估算使用率。
float fullDistanceCm = 10.0f;
const unsigned long ECHO_TIMEOUT_US = 30000UL;
const unsigned long SENSOR_INTERVAL_MS = 1000UL;
const unsigned long BLE_NOTIFY_INTERVAL_MS = 2000UL;
const unsigned long CLOUD_WRITE_INTERVAL_MS = 5000UL;
const unsigned long CLOUD_THRESHOLD_READ_INTERVAL_MS = 15000UL;

#define BIN_SERVICE_UUID "7c2a0001-6d5b-4a8c-9b2e-5a0c00000001"
#define BIN_STATUS_UUID  "7c2a0002-6d5b-4a8c-9b2e-5a0c00000001"

ESP_SSLClient sslClient;
using AsyncClient = AsyncClientClass;
AsyncClient firebaseClient(sslClient);
FirebaseApp firebaseApp;
RealtimeDatabase database;
UserAccount firebaseUser(FIREBASE_API_KEY);
BLECharacteristic* statusCharacteristic = nullptr;
Preferences preferences;

bool wifiConnected = false;
bool haveMeasurement = false;
float lastDistanceCm = -1.0f;
bool lastFull = false;
unsigned long lastSensorMs = 0;
unsigned long lastBleNotifyMs = 0;
unsigned long lastCloudWriteMs = 0;
unsigned long lastThresholdReadMs = 0;
unsigned long lastHistoryWriteMs = 0;

float calculateFillPercent(float distanceCm) {
  float percent = (EMPTY_BIN_DISTANCE_CM - distanceCm) * 100.0f / EMPTY_BIN_DISTANCE_CM;
  if (percent < 0.0f) percent = 0.0f;
  if (percent > 100.0f) percent = 100.0f;
  return percent;
}

String statusJson() {
  String json = "{\"sensor_enabled\":";
  json += ECHO_LEVEL_SHIFT_INSTALLED ? "true" : "false";
  json += ",\"distance_cm\":";
  if (haveMeasurement) json += String(lastDistanceCm, 1);
  else json += "null";
  json += ",\"full\":";
  json += (haveMeasurement && lastFull) ? "true" : "false";
  json += ",\"threshold_cm\":" + String(fullDistanceCm, 1);
  json += ",\"fill_percent\":" + String(haveMeasurement ? calculateFillPercent(lastDistanceCm) : 0.0f, 1);
  json += ",\"updated_at\":" + String((unsigned long long)time(nullptr) * 1000ULL) + "}";
  return json;
}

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

void authResult(AsyncResult& result) {
  if (result.isError()) {
    Serial.print("Firebase 驗證錯誤：");
    Serial.println(result.error().message());
  }
  if (result.isEvent()) {
    Serial.print("Firebase 驗證：");
    Serial.println(result.eventLog().message());
  }
}

void thresholdResult(AsyncResult& result) {
  if (!result.available()) return;
  String value = String(result.c_str());
  value.replace("\"", "");
  const float requested = value.toFloat();
  if (requested >= MIN_FULL_DISTANCE_CM && requested <= MAX_FULL_DISTANCE_CM && fabsf(requested - fullDistanceCm) > 0.01f) {
    fullDistanceCm = requested;
    preferences.putFloat("full_cm", fullDistanceCm);
    Serial.printf("Firebase 門檻同步：%.1f cm\n", fullDistanceCm);
    if (statusCharacteristic) statusCharacteristic->setValue(statusJson().c_str());
  }
}

void connectWifiAndFirebase() {
  if (String(WIFI_SSID).startsWith("填入你的")) {
    Serial.println("請先在程式填入 2.4 GHz Wi-Fi 名稱與密碼；BLE 仍可使用");
    return;
  }
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("連線 Wi-Fi");
  const unsigned long startMs = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startMs < 20000UL) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Wi-Fi 尚未連線；BLE 繼續運作，稍後會重試");
    WiFi.disconnect(true);
    return;
  }
  wifiConnected = true;
  Serial.print("Wi-Fi IP：");
  Serial.println(WiFi.localIP());

  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  const unsigned long timeStart = millis();
  while (time(nullptr) < 1700000000 && millis() - timeStart < 10000UL) delay(100);
  sslClient.setCACert(GTS_ROOT_R1);
  sslClient.setBufferSizes(4096, 1024);
  signup(firebaseClient, firebaseApp, getAuth(firebaseUser), authResult, "anonymousAuth");
  firebaseApp.getApp<RealtimeDatabase>(database);
  database.url(FIREBASE_DATABASE_URL);
}

class StatusCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* characteristic) override {
    String value = characteristic->getValue().c_str();
    const float requested = value.toFloat();
    if (requested >= MIN_FULL_DISTANCE_CM && requested <= MAX_FULL_DISTANCE_CM) {
      fullDistanceCm = requested;
      preferences.putFloat("full_cm", fullDistanceCm);
      Serial.printf("BLE 門檻更新：%.1f cm\n", fullDistanceCm);
      characteristic->setValue(statusJson().c_str());
      characteristic->notify();
    } else {
      Serial.println("拒絕門檻設定：請使用 2 至 100 cm");
    }
  }
};

void setup() {
  Serial.begin(115200);
  delay(500);
  preferences.begin("smart-bin", false);
  fullDistanceCm = preferences.getFloat("full_cm", 10.0f);
  Serial.println("ESP32 智慧垃圾桶啟動：BLE + Firebase Wi-Fi");
  Serial.printf("滿載門檻：%.1f cm\n", fullDistanceCm);

  if (ECHO_LEVEL_SHIFT_INSTALLED) {
    pinMode(TRIG_PIN, OUTPUT);
    digitalWrite(TRIG_PIN, LOW);
    pinMode(ECHO_PIN, INPUT);
    Serial.println("HC-SR04 測距已啟用");
  } else {
    Serial.println("ECHO 安全鎖關閉：目前不測距");
  }

  BLEDevice::init("SmartBin-ESP32");
  BLEServer* bleServer = BLEDevice::createServer();
  BLEService* service = bleServer->createService(BIN_SERVICE_UUID);
  statusCharacteristic = service->createCharacteristic(
    BIN_STATUS_UUID,
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY | BLECharacteristic::PROPERTY_WRITE
  );
  statusCharacteristic->addDescriptor(new BLE2902());
  statusCharacteristic->setCallbacks(new StatusCallbacks());
  statusCharacteristic->setValue(statusJson().c_str());
  service->start();
  BLEAdvertising* advertising = BLEDevice::getAdvertising();
  advertising->addServiceUUID(BIN_SERVICE_UUID);
  advertising->setScanResponse(true);
  BLEDevice::startAdvertising();
  Serial.println("BLE 已啟動：SmartBin-ESP32");

  connectWifiAndFirebase();
}

void loop() {
  firebaseApp.loop();
  const unsigned long now = millis();
  if (WiFi.status() != WL_CONNECTED && strlen(WIFI_SSID) > 0 && !String(WIFI_SSID).startsWith("填入你的")) {
    wifiConnected = false;
    static unsigned long lastWifiRetryMs = 0;
    if (now - lastWifiRetryMs > 15000UL) {
      lastWifiRetryMs = now;
      WiFi.reconnect();
    }
  } else if (WiFi.status() == WL_CONNECTED) {
    wifiConnected = true;
  }

  if (ECHO_LEVEL_SHIFT_INSTALLED && now - lastSensorMs >= SENSOR_INTERVAL_MS) {
    lastSensorMs = now;
    const float measured = measureDistanceCm();
    if (measured >= 0.0f) {
      lastDistanceCm = measured;
      lastFull = measured <= fullDistanceCm;
      haveMeasurement = true;
      Serial.printf("距離：%.1f cm | 使用率：%.0f%% | %s\n", lastDistanceCm, calculateFillPercent(lastDistanceCm), lastFull ? "垃圾桶已滿" : "垃圾桶尚有空間");
    } else {
      haveMeasurement = false;
      Serial.println("無有效回波");
    }
  }

  if (statusCharacteristic && now - lastBleNotifyMs >= BLE_NOTIFY_INTERVAL_MS) {
    lastBleNotifyMs = now;
    statusCharacteristic->setValue(statusJson().c_str());
    statusCharacteristic->notify();
  }

  if (wifiConnected && firebaseApp.ready()) {
    if (now - lastCloudWriteMs >= CLOUD_WRITE_INTERVAL_MS) {
      lastCloudWriteMs = now;
      const String json = statusJson();
      database.set<object_t>(firebaseClient, String(FIREBASE_ROOT_PATH) + "/current", object_t(json.c_str()));
      if (now - lastHistoryWriteMs >= 60000UL) {
        lastHistoryWriteMs = now;
        database.set<object_t>(firebaseClient, String(FIREBASE_ROOT_PATH) + "/history/" + String((unsigned long)time(nullptr)), object_t(json.c_str()));
      }
    }
    if (now - lastThresholdReadMs >= CLOUD_THRESHOLD_READ_INTERVAL_MS) {
      lastThresholdReadMs = now;
      database.get(firebaseClient, String(FIREBASE_ROOT_PATH) + "/settings/fullDistanceCm", thresholdResult, false, "thresholdRead");
    }
  }
  delay(5);
}
