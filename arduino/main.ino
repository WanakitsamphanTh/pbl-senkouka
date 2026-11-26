/*
 * ============================================================
 * ESP32 用プログラム
 *   1. INTERVAL_MS ごとにアナログセンサーの値を読み、MQTT で送信する
 *   2. サーバから撮影命令（MQTT）が来たら、C328R カメラで撮影し、
 *      JPEG を HTTP でサーバ（app.py の /upload）に送る
 *
 * 必要なもの（Arduino IDE）:
 *   - ボードマネージャ: 「esp32 by Espressif Systems」
 *   - ライブラリマネージャ: 「PubSubClient」（Nick O'Leary）
 *   ※ WiFi.h / HTTPClient.h は ESP32 に最初から入っています
 * ============================================================
 */
#include <WiFi.h>
#include <HTTPClient.h>
#include <PubSubClient.h>

/* ==================== ここを変更 ==================== */
// WiFi
const char *WIFI_SSID     = "YOUR_WIFI_SSID";
const char *WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";

// MQTT ブローカ（Mosquitto が動いている PC の IP アドレス）
const char *MQTT_HOST     = "192.168.0.10";
const int   MQTT_PORT     = 1883;
const char *MQTT_USER     = "";   // ブローカにパスワードを設定していなければ空のまま
const char *MQTT_PASSWORD = "";

// 画像を送るサーバ（app.py が動いている PC の IP アドレスとポート）
const char *UPLOAD_URL    = "http://192.168.0.10:5000/upload";

// ピン番号
// ※ ESP32 では WiFi 使用中は ADC2（GPIO 0,2,4,12-15,25-27）が使えないので、
//    センサーは ADC1 のピン（GPIO 32〜39）につなぐこと
constexpr int SENSOR_PIN = 34;
constexpr int CAMERA_RX  = 16;    // ESP32 の RX ← カメラの TX
constexpr int CAMERA_TX  = 17;    // ESP32 の TX → カメラの RX

// センサーを読む間隔（ミリ秒）
constexpr unsigned long INTERVAL_MS = 1000;
/* ==================================================== */

// MQTT のトピック名（サーバ側 config.py と必ず同じにすること）
const char *TOPIC_SENSOR = "sensor/value";
const char *TOPIC_CAMERA = "camera/trigger";

// カメラの設定（old/old.ino と同じ）
constexpr long   CAMERA_BAUD  = 14400;
constexpr int    PACKAGE_SIZE = 64;        // 1パッケージのバイト数
constexpr size_t MAX_JPEG     = 100000;    // 受け付ける JPEG の最大サイズ（バイト）

WiFiClient   wifiClient;
PubSubClient mqtt(wifiClient);
HardwareSerial camSerial(2);               // カメラは ESP32 の UART2 を使う

unsigned long lastSend = 0;                // 最後にセンサー値を送った時刻
unsigned long lastMqttTry = 0;             // 最後に MQTT 接続を試した時刻
volatile bool photoRequested = false;      // 撮影命令が来たら true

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

  String clientId = "esp32-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  Serial.print("MQTT 接続中... ");
  bool ok = strlen(MQTT_USER) > 0
              ? mqtt.connect(clientId.c_str(), MQTT_USER, MQTT_PASSWORD)
              : mqtt.connect(clientId.c_str());
  if (ok) {
    Serial.println("成功");
    mqtt.subscribe(TOPIC_CAMERA);  // 撮影命令を受け取れるように購読
  } else {
    Serial.printf("失敗 (state=%d)\n", mqtt.state());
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
  camSerial.write(cmd, 6);
}

// カメラから n バイト読む（timeoutMs 以内に揃わなければ false）
bool camRead(uint8_t *buf, size_t n, unsigned long timeoutMs) {
  size_t got = 0;
  unsigned long start = millis();
  while (got < n) {
    if (camSerial.available()) {
      buf[got++] = camSerial.read();
    } else if (millis() - start > timeoutMs) {
      return false;
    }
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
  while (camSerial.available()) camSerial.read();  // 古い受信データを捨てる
  camSend(id, p1, p2, p3, p4);
  return camWaitAck(id);
}

// カメラと同期する（最大 60 回 SYNC を送る）
bool camSync() {
  for (int i = 0; i < 60; i++) {
    while (camSerial.available()) camSerial.read();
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

// 撮影して JPEG を受け取る。成功したら *outBuf に malloc したデータ、*outLen に長さが入る
// （使い終わったら free(*outBuf) すること）
bool capturePhoto(uint8_t **outBuf, size_t *outLen) {
  if (!camSync())                            { Serial.println("Sync failed.");         return false; }
  delay(500);  // 同期直後は画像が安定しないので少し待つ
  // INITIAL: JPEG(0x07), プレビュー 160x120(0x03), JPEG 640x480(0x07)
  if (!camCommand(0x01, 0x00, 0x07, 0x03, 0x07)) { Serial.println("Initial failed.");      return false; }
  // SET PACKAGE SIZE: 64 バイト
  if (!camCommand(0x06, 0x08, PACKAGE_SIZE & 0xFF, PACKAGE_SIZE >> 8, 0)) { Serial.println("Package size failed."); return false; }
  // SET LIGHT FREQUENCY: 50Hz（東日本）。西日本(60Hz)なら 0x01 に変更
  if (!camCommand(0x13, 0x00, 0, 0, 0))      { Serial.println("Light frequency failed."); return false; }
  // SNAPSHOT: 圧縮画像(0x00), スキップフレーム 0
  if (!camCommand(0x05, 0x00, 0, 0, 0))      { Serial.println("Snapshot failed.");     return false; }
  // GET PICTURE: スナップショット画像(0x01)
  if (!camCommand(0x04, 0x01, 0, 0, 0))      { Serial.println("Get picture failed.");  return false; }

  // DATA コマンド（AA 0A 01 長さ[3バイト]）で画像の全体サイズが届く
  uint8_t r[6];
  if (!camRead(r, 6, 1000) || r[1] != 0x0A) { Serial.println("No data header.");      return false; }
  size_t total = r[3] | (r[4] << 8) | ((uint32_t)r[5] << 16);
  if (total == 0 || total > MAX_JPEG)       { Serial.printf("Bad size: %u\n", total); return false; }

  uint8_t *buf = (uint8_t *)malloc(total);
  if (!buf)                                 { Serial.println("Out of memory.");       return false; }

  // パッケージを 1 つずつ要求して受け取る
  // 1パッケージ = ID(2) + データ長(2) + データ + 検査コード(2)
  const size_t dataPerPkg = PACKAGE_SIZE - 6;
  const uint16_t pkgCount = (total + dataPerPkg - 1) / dataPerPkg;
  size_t received = 0;
  uint8_t pkg[PACKAGE_SIZE];

  for (uint16_t id = 0; id < pkgCount; id++) {
    camSend(0x0E, 0x00, 0x00, id & 0xFF, id >> 8);  // 「パッケージ id をください」
    if (!camRead(pkg, 4, 1000)) { free(buf); Serial.println("Package timeout."); return false; }
    size_t len = pkg[2] | (pkg[3] << 8);
    if (len > dataPerPkg || received + len > total || !camRead(pkg + 4, len + 2, 1000)) {
      free(buf); Serial.println("Package error."); return false;
    }
    memcpy(buf + received, pkg + 4, len);
    received += len;
    mqtt.loop();  // 受信に時間がかかるので、途中で MQTT の接続を維持する
  }
  camSend(0x0E, 0x00, 0x00, 0xF0, 0xF0);  // 「全部受け取った」と伝える

  *outBuf = buf;
  *outLen = received;
  return true;
}

// 撮影してサーバにアップロードする
void takePhotoAndUpload() {
  Serial.println("撮影開始");
  uint8_t *jpeg = nullptr;
  size_t len = 0;
  if (!capturePhoto(&jpeg, &len)) return;  // 失敗したらサーバ側が「画像なし」でメールを送る
  Serial.printf("撮影成功: %u bytes\n", len);

  HTTPClient http;
  http.begin(UPLOAD_URL);
  http.addHeader("Content-Type", "image/jpeg");
  http.setTimeout(10000);
  int code = http.POST(jpeg, len);
  Serial.printf("アップロード結果: %d\n", code);
  http.end();
  free(jpeg);
}

/* ==================== setup / loop ==================== */

void setup() {
  Serial.begin(115200);
  camSerial.begin(CAMERA_BAUD, SERIAL_8N1, CAMERA_RX, CAMERA_TX);
  analogReadResolution(12);  // 0〜4095 の値になる

  // WiFi に接続（つながるまで待つ。切れたら自動で再接続される）
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("WiFi 接続中");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.print("\nWiFi 接続成功: ");
  Serial.println(WiFi.localIP());

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqttMessage);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) return;  // WiFi が切れている間は何もしない

  connectMqtt();
  mqtt.loop();  // MQTT の受信処理（これを呼ばないと撮影命令が届かない）

  // INTERVAL_MS ごとにセンサー値を送信
  unsigned long now = millis();
  if (now - lastSend >= INTERVAL_MS) {
    lastSend = now;
    int value = analogRead(SENSOR_PIN);
    char payload[32];
    snprintf(payload, sizeof(payload), "{\"value\":%d}", value);
    mqtt.publish(TOPIC_SENSOR, payload);
    Serial.println(payload);
  }

  // 撮影命令が来ていたら撮影
  if (photoRequested) {
    photoRequested = false;
    takePhotoAndUpload();
  }
}
