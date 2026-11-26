# ============================================================
# メインプログラム（これを起動する）
#     python app.py
#
# 1つのプログラムで次の2つを同時に動かします。
#   - MQTT : センサー値を受信して異常検知（detection.py）※裏のスレッドで動く
#   - Web  : グラフ画面の表示、データ取得 API、ESP32 からの画像アップロード受付
#
# 起動後、ブラウザで http://localhost:5000 を開くとグラフが見られます。
# ============================================================
import os
import threading
import time

from flask import Flask, jsonify, request, send_from_directory

import camera
import config
import db
import detection
import mqtt
import notify

HERE = os.path.dirname(os.path.abspath(__file__))
app = Flask(__name__)


@app.get("/")
def index():
    """グラフ画面（static/index.html）を返す。"""
    return send_from_directory(os.path.join(HERE, "static"), "index.html")


@app.get("/api/readings")
def api_readings():
    """直近 minutes 分のセンサー値を JSON で返す。例: /api/readings?minutes=60"""
    minutes = request.args.get("minutes", default=60, type=float)
    minutes = max(1, min(minutes, 7 * 24 * 60))  # 1分〜7日の範囲に制限
    rows = db.fetch_since(time.time() - minutes * 60)

    # 点が多すぎるとブラウザが重くなるので、MAX_POINTS 個くらいに間引く（異常の点は必ず残す）
    MAX_POINTS = 2000
    if len(rows) > MAX_POINTS:
        step = len(rows) // MAX_POINTS + 1
        rows = [r for i, r in enumerate(rows) if i % step == 0 or r["is_anomaly"]]
    return jsonify(rows)


@app.get("/api/images")
def api_images():
    """保存済み画像のファイル名一覧（新しい順）を返す。"""
    return jsonify(camera.list_images())


@app.get("/images/<path:name>")
def image_file(name):
    """保存済み画像そのものを返す。"""
    return send_from_directory(config.IMAGE_DIR, name)


@app.post("/upload")
def upload():
    """ESP32 から JPEG を受け取る。本文（body）が JPEG のバイナリそのもの。"""
    data = request.get_data()
    # JPEG は必ず FF D8 で始まる。違うものは受け付けない
    if len(data) < 4 or data[:2] != b"\xff\xd8":
        return "not a jpeg", 400

    name = camera.save_image(data)
    path = os.path.join(config.IMAGE_DIR, name)

    # 撮影待ちの異常があれば、その内容を本文にしてメールを送る
    p = detection.take_pending()
    if p:
        subject = "【異常検知】センサー値の異常（写真付き）"
        body = detection.describe(p)
    else:
        subject = "カメラ画像"
        body = "異常検知とは関係なく撮影された画像です。"
    # メール送信は時間がかかるので、別スレッドで送る（ESP32 をすぐ返事で解放するため）
    threading.Thread(target=notify.send_email, args=(subject, body, path), daemon=True).start()

    return "ok"


def main():
    db.init()

    # MQTT に接続し、裏のスレッドで受信を開始（loop_start は自動再接続もしてくれる）
    client = mqtt.connect_mqtt(
        config.MQTT_HOST,
        config.MQTT_PORT,
        [config.TOPIC_SENSOR],
        detection.on_message,
        config.MQTT_USER,
        config.MQTT_PASSWORD,
    )
    client.loop_start()

    # Web サーバを起動。host="0.0.0.0" にすると同じネットワークの ESP32 からも届く
    # （debug=True にすると自動リロードで MQTT が二重に動くので使わない）
    app.run(host="0.0.0.0", port=config.WEB_PORT, threaded=True)


if __name__ == "__main__":
    main()
