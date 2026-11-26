# ============================================================
# 設定ファイル
# 「ここを変更」と書いてある値は、自分の環境に合わせて書き換えてください。
# ============================================================
import os

HERE = os.path.dirname(os.path.abspath(__file__))  # このファイルがあるフォルダ

# ---------- MQTT ブローカ（Mosquitto） ----------
# ここを変更: ブローカが動いているPCのホスト名 / IPアドレス
# （このサーバと同じPCで Mosquitto を動かすなら "localhost" のままでOK）
MQTT_HOST = "localhost"
MQTT_PORT = 1883
# ここを変更: ブローカにユーザ名/パスワードを設定した場合のみ記入（空ならログインしない）
MQTT_USER = ""
MQTT_PASSWORD = ""

# MQTT のトピック名（ESP32 側の main.ino と必ず同じにすること）
TOPIC_SENSOR = "sensor/value"     # ESP32 → サーバ：センサー値
TOPIC_CAMERA = "camera/trigger"   # サーバ → ESP32：撮影命令

# ---------- Web サーバ（UI と画像アップロード） ----------
WEB_PORT = 5000

# ---------- 異常検知（z-score） ----------
WINDOW = 60          # 平均・標準偏差を計算するのに使う「直近の値の個数」
MIN_SAMPLES = 30     # この個数たまるまでは判定しない（最初は平均が不安定なため）
THRESHOLD = 3.0      # |z| がこの値を超えたら「異常」
COOLDOWN_SEC = 60    # 一度通知したら、この秒数は再通知しない（メールの連打防止）
CAMERA_TIMEOUT_SEC = 60  # 撮影命令から画像が届くまで待つ秒数。届かなければ画像なしでメール
                         # （14400bps だと 640x480 の JPEG 受信に 20〜40 秒かかるので短くしすぎないこと）

# ---------- メール通知（SMTP） ----------
# ここを変更: Gmail の場合は smtp.gmail.com / 587 / TLS=True
#   パスワードには「アプリパスワード」を使う（通常のログインパスワードは不可）
# 空文字のままだとメールは送らず、画面に表示するだけになります。
SMTP_HOST = ""
SMTP_PORT = 587
SMTP_USE_TLS = True          # テスト用の Mailpit を使うときは False
SMTP_USER = ""               # ここを変更: 送信元アカウント
SMTP_PASSWORD = ""           # ここを変更: アプリパスワード
MAIL_FROM = ""               # ここを変更: 送信元アドレス（通常は SMTP_USER と同じ）
MAIL_TO = ""                 # ここを変更: 通知を受け取るアドレス

# ---------- 保存先 ----------
DB_PATH = os.path.join(HERE, "data.db")    # センサー値を保存する SQLite ファイル
IMAGE_DIR = os.path.join(HERE, "images")   # 撮影画像を保存するフォルダ
