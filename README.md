# センサー異常検知システム（プロトタイプ）

Arduino Mega でセンサー値を読み、WiFi モジュール ESP-WROOM-02 経由の MQTT でサーバに送ります。サーバは z-score で異常を判定し、
異常ならカメラで撮影して **写真付きメール** で通知します。ブラウザで時系列グラフも見られます。

```
Mega  ──MQTT sensor/value──▶ Mosquitto（ブローカ）──▶ サーバ app.py（z-score 判定・保存）
  ▲                                                        │ |z| > 3 なら
  └───────────── MQTT camera/trigger（撮影命令）───────────┘
Mega  ──HTTP POST /upload（JPEG）──▶ サーバ ──▶ 画像保存 ──▶ メール送信
ブラウザ ──http://<サーバIP>:5000──▶ グラフ画面
```

## フォルダ構成

| パス | 内容 |
|---|---|
| `arduino/main.ino` | Arduino Mega のプログラム（センサー送信・カメラ撮影・画像アップロード） |
| `arduino/Esp8266At.h` | ESP-WROOM-02 を AT コマンドで使う処理（WiFi・TCP 通信） |
| `server/app.py` | **サーバ本体（これを起動）**。Web 画面と MQTT 受信を同時に動かす |
| `server/config.py` | **サーバの設定（ブローカの場所、メール、しきい値など）** |
| `server/detection.py` | z-score による異常検知 |
| `server/camera.py` | 撮影命令の送信・画像の保存 |
| `server/notify.py` | メール送信 |
| `server/db.py` | センサー値の保存（SQLite、`server/data.db`） |
| `server/mqtt.py` | MQTT 接続の共通処理 |
| `server/static/index.html` | グラフ画面 |
| `server/fake_sensor.py` | マイコンがなくてもテストできる偽センサー |
| `old/old.ino` | 以前の Arduino UNO 用カメラプログラム（参考用） |

## 動かし方

### 1. MQTT ブローカ（Mosquitto）を起動

```bash
sudo apt install mosquitto
```

Mosquitto 2 は初期設定だと **同じPCからしか接続できません**。ESP-WROOM-02 から接続するため、
`/etc/mosquitto/conf.d/local.conf` を作って次の2行を書き、再起動します。

```
listener 1883
allow_anonymous true
```

```bash
sudo systemctl restart mosquitto
```

（Docker を使う場合: `docker run -p 1883:1883 eclipse-mosquitto:2 mosquitto -c /mosquitto-no-auth.conf`）

### 2. サーバを起動

```bash
cd server
pip install -r requirements.txt
python app.py
```

`connected` と表示されれば MQTT に接続できています。
ブラウザで **http://localhost:5000** を開くとグラフが見られます。

### 3. マイコンなしでテスト（任意）

別のターミナルで:

```bash
cd server
python fake_sensor.py
```

約 30 秒ごとにスパイク（異常値）が送られ、グラフに赤い点が出て、`test.jpg` が撮影画像として表示されます。

### 4. Arduino Mega に書き込む

1. ライブラリマネージャで **PubSubClient** をインストール
2. `arduino/main.ino` の「ここを変更」部分（WiFi、サーバの IP、ピン番号）を書き換える
3. ボード「Arduino Mega or Mega 2560」を選んで書き込み、シリアルモニタ（115200bps）で動作を確認

`main.ino` と `Esp8266At.h` は同じフォルダに置いてください。Arduino IDE で開くときに `main` フォルダへの移動を求められたら、`Esp8266At.h` も同じ `main` フォルダに入れます。

ESP-WROOM-02 には Espressif 公式の **AT ファームウェア**（通信速度 115200bps）が必要です。通信速度が違う場合は `main.ino` の `ESP_BAUD` を合わせてください。

## 変更が必要な場所

| 何を | どこで |
|---|---|
| WiFi の SSID / パスワード（2.4GHz のみ） | `arduino/main.ino` の `WIFI_SSID`, `WIFI_PASSWORD` |
| サーバの IP アドレス | `arduino/main.ino` の `MQTT_HOST`, `UPLOAD_HOST` |
| ピン番号・シリアルポート | `arduino/main.ino` の `SENSOR_PIN`, `ESP_SERIAL`, `CAM_SERIAL` |
| メール設定 | `server/config.py` の `SMTP_～`, `MAIL_FROM`, `MAIL_TO` |
| 異常のしきい値など | `server/config.py` の `WINDOW`, `THRESHOLD`, `COOLDOWN_SEC` |

### 配線（Arduino Mega）

| Mega | 接続先 | 注意 |
|---|---|---|
| A0 | センサー出力 | 0〜5V |
| 19 (RX1) | ESP の TXD | 直結でよい |
| 18 (TX1) | ESP の RXD | **分圧して 3.3V にする**（例: 直列 1kΩ、GND 側 2kΩ） |
| 17 (RX2) | カメラの TX | |
| 16 (TX2) | カメラの RX | **分圧して 3.3V にする** |
| GND | ESP・カメラ・電源の GND | すべて共通にする |

- ESP-WROOM-02 の電源は **3.3V で 500mA 程度流せる電源（レギュレータ）** を使うこと。Mega の 3.3V ピンは 50mA までなので足りません
- モジュール単体で使う場合は、EN・RST・IO0・IO2 を 10kΩ で 3.3V に、IO15 を 10kΩ で GND につなぐこと（変換基板では配線済みの場合があります）
- カメラの電源電圧はカメラの仕様書で確認すること

### Gmail で通知する場合

1. Google アカウントで 2 段階認証を有効にする
2. 「アプリパスワード」を作成する
3. `config.py` に次のように書く

```python
SMTP_HOST = "smtp.gmail.com"
SMTP_PORT = 587
SMTP_USE_TLS = True
SMTP_USER = "自分のアドレス@gmail.com"
SMTP_PASSWORD = "作成したアプリパスワード"
MAIL_FROM = "自分のアドレス@gmail.com"
MAIL_TO = "通知を受け取るアドレス"
```

`SMTP_HOST` が空のときはメールを送らず、内容をターミナルに表示するだけです。

## z-score の判定方法

```
z = (今の値 - 直近 WINDOW 個の平均) / 直近 WINDOW 個の標準偏差
```

- `|z| > THRESHOLD`（初期値 3.0）なら異常として扱い、グラフに赤い点を表示します
- 異常になったら撮影してメールを送ります。ただし `COOLDOWN_SEC`（初期値 60 秒）の間は再通知しません
- データが `MIN_SAMPLES` 個たまるまでは判定しません
- 撮影命令から `CAMERA_TIMEOUT_SEC` 秒たっても画像が届かなければ、画像なしでメールを送ります

誤報が多いときは `THRESHOLD` を大きく、見逃しが多いときは小さくしてください。

## 注意（プロトタイプのため）

- 認証がないので、**学内・自宅などの信頼できるネットワークだけで使ってください**
- カメラは 14400bps のため、640x480 の画像を受信するのに 20〜40 秒ほどかかります
