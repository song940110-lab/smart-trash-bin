// ESP32 智慧垃圾桶：HC-SR04 距離與滿載判斷
// 接線：TRIG -> GPIO 25；ECHO -> GPIO 26（必須先做 5V 降至約 3.3V 的分壓）

const int TRIG_PIN = 25;
const int ECHO_PIN = 26;

// 安全鎖：尚未替 ECHO 完成降壓分壓前保持 false。
// 確認 ECHO 經分壓後才將此值改成 true，然後重新編譯上傳。
const bool ECHO_LEVEL_SHIFT_INSTALLED = false;

// 桶內頂端到垃圾表面的距離小於或等於此值時判定滿載，請依桶深調整（單位：公分）。
const float FULL_DISTANCE_CM = 10.0;

const unsigned long ECHO_TIMEOUT_US = 30000UL;
const unsigned long MEASURE_INTERVAL_MS = 1000UL;
unsigned long lastMeasureMs = 0;

float measureDistanceCm() {
  // 送出約 10 微秒的 TRIG 脈波。
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(3);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  // 等待 ECHO 回波；逾時表示本次沒有收到有效回波。
  const unsigned long duration = pulseIn(ECHO_PIN, HIGH, ECHO_TIMEOUT_US);
  if (duration == 0) {
    return -1.0;
  }

  // 聲速約 0.0343 公分/微秒；往返時間除以二得到單程距離。
  return (duration * 0.0343f) / 2.0f;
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
    // 不設定 ECHO 為輸入、不送出 TRIG 脈波、不讀取 ECHO。
    Serial.println("安全鎖已啟用：目前不進行測距");
    Serial.println("ECHO 完成降壓分壓後，將 ECHO_LEVEL_SHIFT_INSTALLED 改為 true");
  }
}

void loop() {
  if (!ECHO_LEVEL_SHIFT_INSTALLED) {
    delay(1000);
    return;
  }

  const unsigned long now = millis();
  if (now - lastMeasureMs < MEASURE_INTERVAL_MS) {
    return;
  }
  lastMeasureMs = now;

  const float distanceCm = measureDistanceCm();
  if (distanceCm < 0.0f) {
    Serial.println("距離：無有效回波；請檢查感測器與接線");
    return;
  }

  Serial.print("距離：");
  Serial.print(distanceCm, 1);
  Serial.print(" cm | ");
  if (distanceCm <= FULL_DISTANCE_CM) {
    Serial.println("垃圾桶已滿");
  } else {
    Serial.println("垃圾桶尚有空間");
  }
}
