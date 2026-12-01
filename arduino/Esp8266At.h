/*
 * ============================================================
 * ESP-WROOM-02（ESP8266）を AT コマンドで使うための処理
 *
 *   Esp8266At : モジュール本体（リセット、WiFi 接続、TCP の送受信）
 *   AtClient  : TCP 接続 1 本分。Arduino の Client と同じ使い方ができるので、
 *               PubSubClient（MQTT）にそのまま渡せる
 *
 * 前提: モジュールに Espressif 公式の AT ファームウェアが入っていること
 *
 * 受信データ（+IPD）はいつ届くか分からないので、ESP から来る文字はすべて
 * pump() で処理する。コマンドの応答待ちの間も pump() を使うので取りこぼさない。
 * ============================================================
 */
#pragma once

#include <Arduino.h>
#include <Client.h>

class Esp8266At {
 public:
  static const uint8_t LINKS = 2;           // 同時に使う TCP 接続の数
  static const uint16_t RX_SIZE = 256;      // 接続ごとの受信バッファ（バイト）

  explicit Esp8266At(HardwareSerial &serial) : io(serial) {}

  void begin(unsigned long baud) { io.begin(baud); }

  // モジュールをリセットして初期設定する
  bool reset() {
    clearLinks();
    wifiUp = false;
    command(F("AT+RST"), 2000);
    waitFor(EV_READY, 5000);
    pause(500);

    bool ok = false;
    for (uint8_t i = 0; i < 5 && !ok; i++) ok = command(F("AT"), 500);
    ok = ok && command(F("ATE0"), 1000)          // コマンドのエコーを止める
            && command(F("AT+CWMODE=1"), 1000)   // ステーションモード
            && command(F("AT+CIPMUX=1"), 1000);  // 複数接続を有効にする
    rebooted = false;
    timeouts = 0;
    initialized = ok;
    return ok;
  }

  // WiFi に接続する
  bool join(const char *ssid, const char *password) {
    startCommand();
    io.print(F("AT+CWJAP="));
    printQuoted(ssid);
    io.print(',');
    printQuoted(password);
    io.print(F("\r\n"));
    if (waitFor(EV_OK | EV_ERROR, 20000) != EV_OK) return false;
    wifiUp = true;
    return true;
  }

  bool wifiConnected() const { return wifiUp; }

  // リセットが必要か（未初期化、勝手に再起動した、応答がなくなった）
  bool needsReset() const { return !initialized || rebooted || timeouts >= 3; }

  void printIp() {
    echoIp = true;
    command(F("AT+CIFSR"), 1000);
    echoIp = false;
  }

  bool open(uint8_t id, const char *host, uint16_t port) {
    pump();
    links[id].head = links[id].tail = 0;
    links[id].open = false;
    startCommand();
    io.print(F("AT+CIPSTART="));
    io.print(id);
    io.print(F(",\"TCP\","));
    printQuoted(host);
    io.print(',');
    io.print(port);
    io.print(F("\r\n"));
    if (waitFor(EV_OK | EV_ERROR, 10000) != EV_OK) {
      close(id);  // 中途半端な接続が残っていたら閉じる
      return false;
    }
    links[id].open = true;
    return true;
  }

  // len バイト送る（len は 2048 まで）
  bool send(uint8_t id, const uint8_t *data, size_t len) {
    pump();
    if (!links[id].open || len == 0) return false;
    startCommand();
    io.print(F("AT+CIPSEND="));
    io.print(id);
    io.print(',');
    io.print(len);
    io.print(F("\r\n"));
    if (waitFor(EV_PROMPT | EV_ERROR, 2000) != EV_PROMPT) return false;

    events = 0;
    for (size_t i = 0; i < len; i++) {
      io.write(data[i]);
      pump();  // 送信中に届いたデータで受信バッファがあふれないようにする
    }
    return waitFor(EV_SEND_OK | EV_ERROR, 5000) == EV_SEND_OK;
  }

  void close(uint8_t id) {
    startCommand();
    io.print(F("AT+CIPCLOSE="));
    io.print(id);
    io.print(F("\r\n"));
    waitFor(EV_OK | EV_ERROR, 2000);
    links[id].open = false;
    links[id].head = links[id].tail = 0;
  }

  bool isOpen(uint8_t id) {
    pump();
    return links[id].open;
  }

  int available(uint8_t id) {
    pump();
    return (links[id].head + RX_SIZE - links[id].tail) % RX_SIZE;
  }

  int peek(uint8_t id) {
    if (available(id) == 0) return -1;
    return links[id].buf[links[id].tail];
  }

  int read(uint8_t id) {
    int c = peek(id);
    if (c >= 0) links[id].tail = (links[id].tail + 1) % RX_SIZE;
    return c;
  }

  // ESP から届いている文字を処理する（待たずにすぐ戻る）
  void pump() {
    for (uint8_t n = 0; n < 64 && io.available(); n++) handle(io.read());
  }

 private:
  enum : uint8_t {
    EV_OK = 1, EV_ERROR = 2, EV_PROMPT = 4, EV_SEND_OK = 8, EV_READY = 16
  };

  struct Link {
    bool open;
    uint16_t head, tail;
    uint8_t buf[RX_SIZE];
  };

  HardwareSerial &io;
  Link links[LINKS] = {};
  char line[48];             // 受信中の 1 行
  uint8_t lineLen = 0;
  uint16_t dataLeft = 0;     // +IPD の残りバイト数
  uint8_t dataLink = 0;      // +IPD の接続番号
  uint8_t events = 0;        // 受け取った応答（EV_～）
  uint8_t timeouts = 0;      // 応答がなかった回数（連続）
  bool wifiUp = false;
  bool initialized = false;
  bool rebooted = false;
  bool echoIp = false;

  void clearLinks() {
    for (uint8_t i = 0; i < LINKS; i++) {
      links[i].open = false;
      links[i].head = links[i].tail = 0;
    }
  }

  // timeoutMs 以内に mask のどれかが届くのを待つ。届かなければ 0
  uint8_t waitFor(uint8_t mask, unsigned long timeoutMs) {
    unsigned long start = millis();
    while (millis() - start < timeoutMs) {
      pump();
      if (events & mask) {
        timeouts = 0;
        return events & mask;
      }
    }
    if (timeouts < 255) timeouts++;
    return 0;
  }

  // ms ミリ秒待つ（その間も受信は処理する）
  void pause(unsigned long ms) {
    unsigned long start = millis();
    while (millis() - start < ms) pump();
  }

  void startCommand() {
    pump();
    events = 0;
  }

  bool command(const __FlashStringHelper *cmd, unsigned long timeoutMs) {
    startCommand();
    io.print(cmd);
    io.print(F("\r\n"));
    return waitFor(EV_OK | EV_ERROR, timeoutMs) == EV_OK;
  }

  // " , \ は \ を付けて送る必要がある
  void printQuoted(const char *s) {
    io.print('"');
    for (; *s; s++) {
      if (*s == '"' || *s == ',' || *s == '\\') io.print('\\');
      io.print(*s);
    }
    io.print('"');
  }

  void handle(char c) {
    // +IPD の本文はそのまま受信バッファに入れる
    if (dataLeft > 0) {
      dataLeft--;
      if (dataLink < LINKS) {
        Link &l = links[dataLink];
        uint16_t next = (l.head + 1) % RX_SIZE;
        if (next != l.tail) {  // いっぱいなら捨てる
          l.buf[l.head] = c;
          l.head = next;
        }
      }
      return;
    }

    if (c == '\n') {
      line[lineLen] = '\0';
      handleLine();
      lineLen = 0;
      return;
    }
    if (c == '\r') return;
    if (lineLen == 0) {
      if (c == '>') { events |= EV_PROMPT; return; }  // 送信データの入力待ち
      if (c == ' ') return;
    }
    if (lineLen < sizeof(line) - 1) line[lineLen++] = c;

    // 受信データ: "+IPD,<接続番号>,<長さ>:<データ>"（改行を待たずに処理する）
    if (c == ':' && strncmp_P(line, PSTR("+IPD,"), 5) == 0) {
      line[lineLen] = '\0';
      char *p;
      dataLink = strtoul(line + 5, &p, 10);
      dataLeft = (*p == ',') ? strtoul(p + 1, nullptr, 10) : 0;
      lineLen = 0;
    }
  }

  void handleLine() {
    if (!strcmp_P(line, PSTR("OK")))                   events |= EV_OK;
    else if (!strcmp_P(line, PSTR("ERROR")) ||
             !strcmp_P(line, PSTR("FAIL")) ||
             !strcmp_P(line, PSTR("SEND FAIL")) ||
             !strncmp_P(line, PSTR("busy"), 4))        events |= EV_ERROR;
    else if (!strcmp_P(line, PSTR("SEND OK")))         events |= EV_SEND_OK;
    else if (!strcmp_P(line, PSTR("ready")))           { events |= EV_READY; rebooted = true; clearLinks(); wifiUp = false; }
    else if (!strcmp_P(line, PSTR("WIFI GOT IP")))     wifiUp = true;
    else if (!strcmp_P(line, PSTR("WIFI DISCONNECT"))) { wifiUp = false; clearOpenFlags(); }
    else if (echoIp && !strncmp_P(line, PSTR("+CIFSR:STAIP"), 12)) Serial.println(line);
    else if (line[0] >= '0' && line[0] < '0' + LINKS && line[1] == ',') {
      // "0,CLOSED" や "0,CONNECT FAIL"
      if (!strcmp_P(line + 2, PSTR("CLOSED")) || !strcmp_P(line + 2, PSTR("CONNECT FAIL")))
        links[line[0] - '0'].open = false;
    }
  }

  // 接続だけ切れた扱いにする（受信済みのデータは残す）
  void clearOpenFlags() {
    for (uint8_t i = 0; i < LINKS; i++) links[i].open = false;
  }
};

class AtClient : public Client {
 public:
  AtClient(Esp8266At &esp, uint8_t id) : esp(esp), id(id) {}

  int connect(IPAddress ip, uint16_t port) override {
    char host[16];
    snprintf_P(host, sizeof(host), PSTR("%u.%u.%u.%u"), ip[0], ip[1], ip[2], ip[3]);
    return connect(host, port);
  }
  int connect(const char *host, uint16_t port) override { return esp.open(id, host, port); }

  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t *buf, size_t size) override {
    return esp.send(id, buf, size) ? size : 0;
  }

  int available() override { return esp.available(id); }
  int read() override { return esp.read(id); }
  int read(uint8_t *buf, size_t size) override {
    size_t n = 0;
    while (n < size && esp.available(id) > 0) buf[n++] = esp.read(id);
    return n;
  }
  int peek() override { return esp.peek(id); }
  void flush() override {}
  void stop() override { if (esp.isOpen(id)) esp.close(id); }
  // 切断されても、未読のデータがある間は「接続中」とする
  uint8_t connected() override { return esp.isOpen(id) || esp.available(id) > 0; }
  operator bool() override { return connected(); }

 private:
  Esp8266At &esp;
  uint8_t id;
};
