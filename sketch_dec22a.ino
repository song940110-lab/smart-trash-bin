// ESP32 智慧垃圾桶：HC-SR04 + BLE（不使用 Wi-Fi）
// TRIG -> GPIO 25；ECHO -> GPIO 26，必須先降壓到 ESP32 可承受的電位。

#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <Preferences.h>

const int TRIG_PIN = 25;
const int ECHO_PIN = 26;

// ECHO 尚未完成降壓分壓前務必保持 false。
const bool ECHO_LEVEL_SHIFT_INSTALLED = false;

float fullDistanceCm = 10.0f;
const float MIN_FULL_DISTANCE_CM = 2.0f;
const float MAX_FULL_DISTANCE_CM = 100.0f;
const unsigned long ECHO_TIMEOUT_US = 30000UL;
const unsigned long SENSOR_INTERVAL_MS = 1000UL;
const unsigned long BLE_NOTIFY_INTERVAL_MS = 2000UL;

#define BIN_SERVICE_UUID "7c2a0001-6d5b-4a8c-9b2e-5a0c00000001"
#define BIN_STATUS_UUID  "7c2a0002-6d5b-4a8c-9b2e-5a0c00000001"

BLECharacteristic* statusCharacteristic = nullptr;
Preferences preferences;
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
  json += ",\"threshold_cm\":" + String(fullDistanceCm, 1) + "}";
  return json;
}

class StatusCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* characteristic) override {
    String value = characteristic->getValue().c_str();
    const float requested = value.toFloat();
    if (requested >= MIN_FULL_DISTANCE_CM && requested <= MAX_FULL_DISTANCE_CM) {
      fullDistanceCm = requested;
      preferences.putFloat("full_cm", fullDistanceCm);
      Serial.print("手機已更新滿載門檻：");
      Serial.print(fullDistanceCm, 1);
      Serial.println(" cm");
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

  Serial.println();
  Serial.println("ESP32 智慧垃圾桶啟動（BLE）");
  Serial.println("序列埠速率：115200 baud");
  Serial.print("滿載門檻：");
  Serial.print(fullDistanceCm, 1);
  Serial.println(" cm");

  if (ECHO_LEVEL_SHIFT_INSTALLED) {
    pinMode(TRIG_PIN, OUTPUT);
    digitalWrite(TRIG_PIN, LOW);
    pinMode(ECHO_PIN, INPUT);
    Serial.println("HC-SR04 測距已啟用");
  } else {
    // 不設定 ECHO 腳位、不送 TRIG、不讀 ECHO。
    Serial.println("安全鎖已啟用：感測器尚未測距");
  }

  BLEDevice::init("SmartBin-ESP32");
  BLEServer* bleServer = BLEDevice::createServer();
  BLEService* service = bleServer->createService(BIN_SERVICE_UUID);
  statusCharacteristic = service->createCharacteristic(
    BIN_STATUS_UUID,
    BLECharacteristic::PROPERTY_READ |
    BLECharacteristic::PROPERTY_NOTIFY |
    BLECharacteristic::PROPERTY_WRITE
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
}

void loop() {
  const unsigned long now = millis();
  if (ECHO_LEVEL_SHIFT_INSTALLED && now - lastSensorMs >= SENSOR_INTERVAL_MS) {
    lastSensorMs = now;
    const float measured = measureDistanceCm();
    if (measured >= 0.0f) {
      lastDistanceCm = measured;
      lastFull = measured <= fullDistanceCm;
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
