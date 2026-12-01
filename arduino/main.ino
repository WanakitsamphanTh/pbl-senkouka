/*
 * ============================================================
 * Arduino Mega 2560 + ESP-WROOM-02 用プログラム
 *   1. INTERVAL_MS ごとにアナログセンサーの値を読み、MQTT で送信する
 *   2. サーバから撮影命令（MQTT）が来たら、C328R カメラで撮影し、
 *      JPEG を HTTP でサーバ（app.py の /upload）に送る
 *      ※ Mega の RAM は 8KB しかないので、画像は全部ためずに
 *        カメラから受け取りながら少しずつサーバに送る
 *
 * 必要なもの:
 *   - Arduino IDE のボード「Arduino Mega or Mega 2560」
 *   - ライブラリマネージャ: 「PubSubClient」（Nick O'Leary）
 *   - AT ファームウェアが入った ESP-WROOM-02（処理は Esp8266At.h）
 * ============================================================
 */
#include <PubSubClient.h>
#include "Esp8266At.h"

/* ==================== ここを変更 ==================== */
// WiFi（ESP-WROOM-02 は 2.4GHz のみ対応）
const char *WIFI_SSID     = "YOUR_WIFI_SSID";
const char *WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";

// MQTT ブローカ（Mosquitto が動いている PC の IP アドレス）
const char *MQTT_HOST     = "192.168.0.10";
const int   MQTT_PORT     = 1883;
const char *MQTT_USER     = "";   // ブローカにパスワードを設定していなければ空のまま
const char *MQTT_PASSWORD = "";

// 画像を送るサーバ（app.py が動いている PC の IP アドレスとポート）
const char *UPLOAD_HOST   = "192.168.0.10";
const int   UPLOAD_PORT   = 5000;

// ピン番号とシリアルポート
constexpr int SENSOR_PIN = A0;
#define ESP_SERIAL Serial1          // RX1=19 ← ESP の TXD、TX1=18 → ESP の RXD
#define CAM_SERIAL Serial2          // RX2=17 ← カメラの TX、TX2=16 → カメラの RX
constexpr long ESP_BAUD = 115200;   // AT ファームウェアの通信速度

// センサーを読む間隔（ミリ秒）
constexpr unsigned long INTERVAL_MS = 1000;
/* ==================================================== */

// MQTT のトピック名（サーバ側 config.py と必ず同じにすること）
const char *TOPIC_SENSOR = "sensor/value";
const char *TOPIC_CAMERA = "camera/trigger";

// カメラの設定（old/old.ino と同じ）
constexpr long     CAMERA_BAUD  = 14400;
constexpr int      PACKAGE_SIZE = 64;                // 1パッケージのバイト数
constexpr int      DATA_PER_PKG = PACKAGE_SIZE - 6;  // そのうち画像データのバイト数
constexpr uint32_t MAX_JPEG     = 100000;            // 受け付ける JPEG の最大サイズ（バイト）

// サーバに 1 回で送るバイト数（パッケージ 10 個分）
constexpr size_t UPLOAD_CHUNK = DATA_PER_PKG * 10;

Esp8266At    esp(ESP_SERIAL);
AtClient     mqttSocket(esp, 0);           // 接続 0 番: MQTT
AtClient     httpSocket(esp, 1);           // 接続 1 番: 画像アップロード
PubSubClient mqtt(mqttSocket);

unsigned long lastSend = 0;                // 最後にセンサー値を送った時刻
unsigned long lastMqttTry = 0;             // 最後に MQTT 接続を試した時刻
unsigned long lastWifiOk = 0;              // 最後に WiFi がつながっていた時刻
bool photoRequested = false;               // 撮影命令が来たら true

/* ==================== WiFi ==================== */

// ESP を使える状態にする。WiFi につながっていれば true
bool ensureWifi() {
  esp.pump();

  if (esp.needsReset()) {
    Serial.print(F("ESP 初期化中... "));
    if (!esp.reset()) {
      Serial.println(F("失敗（配線・電源・通信速度を確認）"));
      delay(2000);
      return false;
    }
    Serial.println(F("成功"));
    lastWifiOk = millis() - 30000;  // すぐに WiFi 接続を始める
  }

  if (esp.wifiConnected()) {
    lastWifiOk = millis();
    return true;
  }

  // 切れた直後は ESP の自動再接続に任せ、30秒つながらなければ接続し直す
  if (millis() - lastWifiOk < 30000) return false;
  Serial.print(F("WiFi 接続中... "));
  bool ok = esp.join(WIFI_SSID, WIFI_PASSWORD);
  lastWifiOk = millis();
  if (ok) {
    Serial.println(F("成功"));
    esp.printIp();
  } else {
    Serial.println(F("失敗"));
    lastWifiOk -= 25000;  // 5秒後に再挑戦
  }
  return ok;
}

/* ==================== MQTT ==================== */

// MQTT でメッセージを受け取ったときに呼ばれる関数
void onMqttMessage(char *topic, byte *payload, unsigned int length) {
  if (strcmp(topic, TOPIC_CAMERA) == 0) {
    // ここでは撮影せず、フラグを立てるだけ（撮影は loop() の中で行う）
    photoRequested = true;
  }
}

// MQTT に接続する（失敗しても止まらず、5秒後に再挑戦する）
void connectMqtt() {
  if (mqtt.connected() || millis() - lastMqttTry < 5000) return;
  lastMqttTry = millis();

  const char *clientId = "arduino-mega-sensor";
  Serial.print(F("MQTT 接続中... "));
  bool ok = strlen(MQTT_USER) > 0
              ? mqtt.connect(clientId, MQTT_USER, MQTT_PASSWORD)
              : mqtt.connect(clientId);
  if (ok) {
    Serial.println(F("成功"));
    mqtt.subscribe(TOPIC_CAMERA);  // 撮影命令を受け取れるように購読
  } else {
    Serial.print(F("失敗 state="));
    Serial.println(mqtt.state());
  }
}

/* ==================== カメラ（C328R） ====================
 * C328R は 6 バイトのコマンドでやりとりする（先頭は必ず 0xAA）。
 * 手順: 同期(SYNC) → 初期設定 → パッケージサイズ → 電源周波数
 *       → 撮影(SNAPSHOT) → 画像要求(GET PICTURE) → データをパッケージ単位で受信
 * ========================================================= */

// カメラにコマンドを送る
void camSend(uint8_t id, uint8_t p1, uint8_t p2, uint8_t p3, uint8_t p4) {
  uint8_t cmd[6] = {0xAA, id, p1, p2, p3, p4};
  CAM_SERIAL.write(cmd, 6);
}

// カメラから n バイト読む（timeoutMs 以内に揃わなければ false）
bool camRead(uint8_t *buf, size_t n, unsigned long timeoutMs) {
  size_t got = 0;
  unsigned long start = millis();
  while (got < n) {
    if (CAM_SERIAL.available()) {
      buf[got++] = CAM_SERIAL.read();
    } else if (millis() - start > timeoutMs) {
      return false;
    }
    esp.pump();  // 待っている間も ESP の受信を処理する
  }
  return true;
}

// コマンド id に対する ACK（AA 0E id ...）が返ってくるのを待つ
bool camWaitAck(uint8_t id, unsigned long timeoutMs = 500) {
  uint8_t r[6];
  if (!camRead(r, 6, timeoutMs)) return false;
  return r[0] == 0xAA && r[1] == 0x0E && r[2] == id;
}

// コマンドを送って ACK を待つ
bool camCommand(uint8_t id, uint8_t p1, uint8_t p2, uint8_t p3, uint8_t p4) {
  while (CAM_SERIAL.available()) CAM_SERIAL.read();  // 古い受信データを捨てる
  camSend(id, p1, p2, p3, p4);
  return camWaitAck(id);
}

// カメラと同期する（最大 60 回 SYNC を送る）
bool camSync() {
  for (int i = 0; i < 60; i++) {
    while (CAM_SERIAL.available()) CAM_SERIAL.read();
    camSend(0x0D, 0, 0, 0, 0);                     // SYNC
    if (camWaitAck(0x0D, 50)) {
      uint8_t r[6];
      // ACK の後にカメラからも SYNC が来るので、それに ACK を返す
      if (camRead(r, 6, 200) && r[1] == 0x0D) {
        camSend(0x0E, 0x0D, 0, 0, 0);
        return true;
      }
    }
  }
  return false;
}

// エラーを表示して 0 を返す
uint32_t camFail(const __FlashStringHelper *message) {
  Serial.println(message);
  return 0;
}

// 撮影して、画像の受信を始められる状態にする。成功したら JPEG のサイズ、失敗したら 0
uint32_t camStartPicture() {
  if (!camSync())                              return camFail(F("Sync failed."));
  delay(500);  // 同期直後は画像が安定しないので少し待つ
  // INITIAL: JPEG(0x07), プレビュー 160x120(0x03), JPEG 640x480(0x07)
  if (!camCommand(0x01, 0x00, 0x07, 0x03, 0x07)) return camFail(F("Initial failed."));
  // SET PACKAGE SIZE: 64 バイト
  if (!camCommand(0x06, 0x08, PACKAGE_SIZE & 0xFF, PACKAGE_SIZE >> 8, 0)) return camFail(F("Package size failed."));
  // SET LIGHT FREQUENCY: 50Hz（東日本）。西日本(60Hz)なら 0x01 に変更
  if (!camCommand(0x13, 0x00, 0, 0, 0))        return camFail(F("Light frequency failed."));
  // SNAPSHOT: 圧縮画像(0x00), スキップフレーム 0
  if (!camCommand(0x05, 0x00, 0, 0, 0))        return camFail(F("Snapshot failed."));
  // GET PICTURE: スナップショット画像(0x01)
  if (!camCommand(0x04, 0x01, 0, 0, 0))        return camFail(F("Get picture failed."));

  // DATA コマンド（AA 0A 01 長さ[3バイト]）で画像の全体サイズが届く
  uint8_t r[6];
  if (!camRead(r, 6, 1000) || r[1] != 0x0A)    return camFail(F("No data header."));
  uint32_t total = r[3] | ((uint32_t)r[4] << 8) | ((uint32_t)r[5] << 16);
  if (total == 0 || total > MAX_JPEG)          return camFail(F("Bad size."));
  return total;
}

// パッケージを 1 つ要求して受け取る。画像データを dest に入れ、そのバイト数を返す（失敗は 0）
// 1パッケージ = ID(2) + データ長(2) + データ + 検査コード(2)
size_t camReadPackage(uint16_t id, uint8_t *dest, uint32_t remaining) {
  uint8_t pkg[PACKAGE_SIZE];
  camSend(0x0E, 0x00, 0x00, id & 0xFF, id >> 8);  // 「パッケージ id をください」
  if (!camRead(pkg, 4, 1000)) return camFail(F("Package timeout."));
  size_t len = pkg[2] | (pkg[3] << 8);
  if (len > DATA_PER_PKG || len > remaining || !camRead(pkg + 4, len + 2, 1000)) {
    return camFail(F("Package error."));
  }
  memcpy(dest, pkg + 4, len);
  return len;
}

// カメラに画像の受信終了を伝える
void camEndPicture() {
  camSend(0x0E, 0x00, 0x00, 0xF0, 0xF0);
}

/* ==================== 撮影とアップロード ==================== */

// カメラから画像を受け取りながらサーバに送る。全部送れたら true
bool streamPicture(uint32_t total) {
  static uint8_t chunk[UPLOAD_CHUNK];

  // HTTP のヘッダを送る
  int n = snprintf_P((char *)chunk, sizeof(chunk),
                     PSTR("POST /upload HTTP/1.1\r\n"
                          "Host: %s:%d\r\n"
                          "Content-Type: image/jpeg\r\n"
                          "Content-Length: %lu\r\n"
                          "Connection: close\r\n\r\n"),
                     UPLOAD_HOST, UPLOAD_PORT, (unsigned long)total);
  if (httpSocket.write(chunk, n) != (size_t)n) return false;

  // 本文（JPEG）を送る。chunk がいっぱいになるたびにサーバへ送る
  uint32_t received = 0;
  size_t filled = 0;
  for (uint16_t id = 0; received < total; id++) {
    size_t len = camReadPackage(id, chunk + filled, total - received);
    if (len == 0) return false;
    filled += len;
    received += len;

    if (filled + DATA_PER_PKG > sizeof(chunk) || received == total) {
      if (httpSocket.write(chunk, filled) != filled) return false;
      filled = 0;
    }
    mqtt.loop();  // 受信に時間がかかるので、途中で MQTT の接続を維持する
  }
  return true;
}

// サーバの返事の 1 行目（例: "HTTP/1.1 200 OK"）から結果コードを読む。失敗は -1
int readHttpStatus(unsigned long timeoutMs) {
  char status[16];
  uint8_t len = 0;
  unsigned long start = millis();
  while (millis() - start < timeoutMs) {
    int c = httpSocket.read();
    if (c >= 0) {
      status[len++] = c;
      if (len == 12) {           // "HTTP/1.1 200" の 12 文字
        status[len] = '\0';
        return atoi(status + 9);
      }
    } else if (!httpSocket.connected()) {
      break;
    }
    mqtt.loop();
  }
  return -1;
}

// 撮影してサーバにアップロードする
// 失敗したらサーバ側が「画像なし」でメールを送る
void takePhotoAndUpload() {
  Serial.println(F("撮影開始"));
  uint32_t total = camStartPicture();
  if (total == 0) return;
  Serial.print(F("撮影成功 bytes="));
  Serial.println(total);

  if (!httpSocket.connect(UPLOAD_HOST, UPLOAD_PORT)) {
    Serial.println(F("サーバに接続できません"));
    camEndPicture();
    return;
  }

  bool sent = streamPicture(total);
  camEndPicture();
  if (sent) {
    Serial.print(F("アップロード結果: "));
    Serial.println(readHttpStatus(10000));
  } else {
    Serial.println(F("アップロード失敗"));
  }
  httpSocket.stop();
}

/* ==================== setup / loop ==================== */

void setup() {
  Serial.begin(115200);
  CAM_SERIAL.begin(CAMERA_BAUD);
  esp.begin(ESP_BAUD);

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqttMessage);
  mqtt.setKeepAlive(60);  // 画像の送信中に切断されないように長めにする
}

void loop() {
  if (!ensureWifi()) return;  // WiFi が切れている間は何もしない

  connectMqtt();
  mqtt.loop();  // MQTT の受信処理（これを呼ばないと撮影命令が届かない）

  // INTERVAL_MS ごとにセンサー値を送信
  unsigned long now = millis();
  if (now - lastSend >= INTERVAL_MS) {
    lastSend = now;
    int value = analogRead(SENSOR_PIN);  // 0〜1023
    char payload[32];
    snprintf_P(payload, sizeof(payload), PSTR("{\"value\":%d}"), value);
    if (mqtt.connected()) mqtt.publish(TOPIC_SENSOR, payload);
    Serial.println(payload);
  }

  // 撮影命令が来ていたら撮影
  if (photoRequested) {
    photoRequested = false;
    takePhotoAndUpload();
  }
}
