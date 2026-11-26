# センサー異常検知システム（プロトタイプ）

ESP32 でセンサー値を読み、MQTT でサーバに送ります。サーバは z-score で異常を判定し、
異常ならカメラで撮影して **写真付きメール** で通知します。ブラウザで時系列グラフも見られます。

```
ESP32 ──MQTT sensor/value──▶ Mosquitto（ブローカ）──▶ サーバ app.py（z-score 判定・保存）
  ▲                                                        │ |z| > 3 なら
  └───────────── MQTT camera/trigger（撮影命令）───────────┘
ESP32 ──HTTP POST /upload（JPEG）──▶ サーバ ──▶ 画像保存 ──▶ メール送信
ブラウザ ──http://<サーバIP>:5000──▶ グラフ画面
```

## フォルダ構成

| パス | 内容 |
|---|---|
| `arduino/main.ino` | ESP32 のプログラム（センサー送信・カメラ撮影・画像アップロード） |
| `server/app.py` | **サーバ本体（これを起動）**。Web 画面と MQTT 受信を同時に動かす |
| `server/config.py` | **サーバの設定（ブローカの場所、メール、しきい値など）** |
| `server/detection.py` | z-score による異常検知 |
| `server/camera.py` | 撮影命令の送信・画像の保存 |
| `server/notify.py` | メール送信 |
| `server/db.py` | センサー値の保存（SQLite、`server/data.db`） |
| `server/mqtt.py` | MQTT 接続の共通処理 |
| `server/static/index.html` | グラフ画面 |
| `server/fake_sensor.py` | ESP32 がなくてもテストできる偽センサー |
| `old/old.ino` | 以前の Arduino UNO 用カメラプログラム（参考用） |

## 動かし方

### 1. MQTT ブローカ（Mosquitto）を起動

```bash
sudo apt install mosquitto
```

Mosquitto 2 は初期設定だと **同じPCからしか接続できません**。ESP32 から接続するため、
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

### 3. ESP32 なしでテスト（任意）

別のターミナルで:

```bash
cd server
python fake_sensor.py
```

約 30 秒ごとにスパイク（異常値）が送られ、グラフに赤い点が出て、`test.jpg` が撮影画像として表示されます。

### 4. ESP32 に書き込む

1. Arduino IDE のボードマネージャで **esp32 by Espressif Systems** をインストール
2. ライブラリマネージャで **PubSubClient** をインストール
3. `arduino/main.ino` の「ここを変更」部分（WiFi、サーバの IP、ピン番号）を書き換える
4. ボード「ESP32 Dev Module」を選んで書き込み、シリアルモニタ（115200bps）で動作を確認

## 変更が必要な場所

| 何を | どこで |
|---|---|
| WiFi の SSID / パスワード | `arduino/main.ino` の `WIFI_SSID`, `WIFI_PASSWORD` |
| サーバの IP アドレス | `arduino/main.ino` の `MQTT_HOST`, `UPLOAD_URL` |
| ピン番号 | `arduino/main.ino` の `SENSOR_PIN`, `CAMERA_RX`, `CAMERA_TX` |
| メール設定 | `server/config.py` の `SMTP_～`, `MAIL_FROM`, `MAIL_TO` |
| 異常のしきい値など | `server/config.py` の `WINDOW`, `THRESHOLD`, `COOLDOWN_SEC` |

### 配線（ESP32）

- センサー → `SENSOR_PIN`（初期値 GPIO34）。**WiFi 使用中は ADC2 のピンが使えない**ので GPIO32〜39 を使うこと。ESP32 のピンは 3.3V までなので、5V のセンサーは分圧すること
- カメラ TX → `CAMERA_RX`（初期値 GPIO16）、カメラ RX → `CAMERA_TX`（初期値 GPIO17）、GND 共通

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
