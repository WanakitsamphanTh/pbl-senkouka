# ============================================================
# カメラ関連
#   trigger()    : ESP32 に「撮影して」と MQTT で命令する
#   save_image() : ESP32 から届いた JPEG をファイルに保存する
# ============================================================
import os
import time

import config


def trigger(client):
    """撮影命令を送る。ESP32 は TOPIC_CAMERA を購読していて、受け取ると撮影する。"""
    client.publish(config.TOPIC_CAMERA, "1")
    print("[camera] 撮影命令を送信しました")


def save_image(data: bytes) -> str:
    """JPEG を images/ フォルダに保存し、ファイル名を返す。"""
    os.makedirs(config.IMAGE_DIR, exist_ok=True)
    # ファイル名は撮影時刻（例: 20261126_153012.jpg）。同じ秒に2枚来たら番号を付ける
    base = time.strftime("%Y%m%d_%H%M%S")
    name = base + ".jpg"
    n = 1
    while os.path.exists(os.path.join(config.IMAGE_DIR, name)):
        name = f"{base}_{n}.jpg"
        n += 1
    with open(os.path.join(config.IMAGE_DIR, name), "wb") as f:
        f.write(data)
    print(f"[camera] 画像を保存しました: {name} ({len(data)} bytes)")
    return name


def list_images(limit: int = 10) -> list:
    """保存済み画像のファイル名を新しい順に返す。"""
    if not os.path.isdir(config.IMAGE_DIR):
        return []
    names = sorted((n for n in os.listdir(config.IMAGE_DIR) if n.endswith(".jpg")), reverse=True)
    return names[:limit]
