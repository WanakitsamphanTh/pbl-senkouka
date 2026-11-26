# ============================================================
# ESP32 の代わりになるテスト用プログラム（実機がなくても動作確認できる）
#     python fake_sensor.py
#
# - 0.5 秒ごとに「500 前後のランダムな値」を MQTT で送る
# - ときどき大きな値（スパイク）を混ぜて、異常検知が動くか確認する
# - サーバから撮影命令が来たら、test.jpg を /upload に送る（カメラの代わり）
# ※ 先に Mosquitto と app.py を起動しておくこと
# ============================================================
import json
import os
import random
import time
import urllib.request

import paho.mqtt.client as mqtt

import config

SEND_INTERVAL = 0.5       # 送信間隔（秒）
SPIKE_EVERY = 60          # 何回に1回スパイクを入れるか
UPLOAD_URL = f"http://localhost:{config.WEB_PORT}/upload"
TEST_JPEG = os.path.join(os.path.dirname(os.path.abspath(__file__)), "test.jpg")


def upload_test_image():
    """カメラの代わりに test.jpg をサーバへ送る。"""
    with open(TEST_JPEG, "rb") as f:
        data = f.read()
    req = urllib.request.Request(UPLOAD_URL, data=data, headers={"Content-Type": "image/jpeg"})
    with urllib.request.urlopen(req, timeout=10) as res:
        print(f"[fake] 画像をアップロードしました: {res.status}")


def on_message(client, userdata, msg):
    # 撮影命令を受け取った
    print("[fake] 撮影命令を受信")
    try:
        upload_test_image()
    except Exception as e:
        print(f"[fake] アップロード失敗: {e}")


def on_connect(client, userdata, flags, reason_code, properties):
    print("[fake] connected")
    client.subscribe(config.TOPIC_CAMERA)


client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
client.on_connect = on_connect
client.on_message = on_message
if config.MQTT_USER:
    client.username_pw_set(config.MQTT_USER, config.MQTT_PASSWORD)
client.connect(config.MQTT_HOST, config.MQTT_PORT, 60)
client.loop_start()

count = 0
while True:
    count += 1
    value = round(random.gauss(500, 10), 1)  # 平均 500, 標準偏差 10 のランダム値
    if count % SPIKE_EVERY == 0:
        value += 150  # スパイク（異常値）
        print(f"[fake] スパイク送信: {value}")
    client.publish(config.TOPIC_SENSOR, json.dumps({"value": value}))
    time.sleep(SEND_INTERVAL)
