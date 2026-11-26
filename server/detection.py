# ============================================================
# 異常検知（z-score）
#
# z-score とは「今の値が、最近の平均から標準偏差いくつ分ずれているか」です。
#     z = (今の値 - 直近 WINDOW 個の平均) / 直近 WINDOW 個の標準偏差
# |z| が THRESHOLD（例: 3.0）を超えたら異常とみなし、
#   1. カメラに撮影命令を送る
#   2. 画像が届いたら（app.py の /upload）写真付きでメールを送る
#   3. CAMERA_TIMEOUT_SEC 秒たっても画像が来なければ、画像なしでメールを送る
# ============================================================
import json
import statistics
import threading
import time
from collections import deque

import camera
import config
import db
import notify


class ZScoreDetector:
    """直近の値を覚えておき、新しい値の z-score を計算するクラス。"""

    def __init__(self, window: int, threshold: float, min_samples: int, cooldown_sec: float):
        self.values = deque(maxlen=window)  # 直近 window 個だけ保持（古いものは自動で消える）
        self.threshold = threshold
        self.min_samples = min_samples
        self.cooldown_sec = cooldown_sec
        self.last_alert = -1e18  # 最後に通知した時刻

    def update(self, value: float, now: float):
        """新しい値を1つ入れて (z, 異常か, 通知すべきか) を返す。

        - z          : z-score。データ不足や標準偏差 0 のときは None
        - is_anomaly : |z| > threshold なら True（グラフで赤く表示する）
        - alert      : is_anomaly かつクールダウン時間が過ぎていれば True（撮影・通知する）
        """
        z = None
        is_anomaly = False
        alert = False

        # 平均と標準偏差は「今の値を入れる前」のデータで計算する
        if len(self.values) >= self.min_samples:
            mean = statistics.fmean(self.values)
            std = statistics.pstdev(self.values)
            if std > 0:  # 全部同じ値だと標準偏差が 0 になり割り算できないのでスキップ
                z = (value - mean) / std
                is_anomaly = abs(z) > self.threshold
                if is_anomaly and now - self.last_alert >= self.cooldown_sec:
                    alert = True
                    self.last_alert = now

        self.values.append(value)
        return z, is_anomaly, alert


detector = ZScoreDetector(config.WINDOW, config.THRESHOLD, config.MIN_SAMPLES, config.COOLDOWN_SEC)

# ---------- 撮影待ちの異常 ----------
# 撮影命令を出してから画像が届くまでの間、異常の情報をここに置いておく。
# MQTT のスレッドと Web のスレッドの両方から触るので、ロックで守る。
_pending = None
_lock = threading.Lock()


def take_pending():
    """撮影待ちの異常情報を取り出す（取り出したら空にする）。なければ None。"""
    global _pending
    with _lock:
        p, _pending = _pending, None
    return p


def describe(p) -> str:
    """メール本文用の文章を作る。"""
    t = time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(p["ts"]))
    return f"時刻: {t}\nセンサー値: {p['value']}\nz-score: {p['z']:.2f}（しきい値 ±{config.THRESHOLD}）"


def _camera_timeout(ts: float):
    """一定時間たっても画像が来なかったときに呼ばれる。画像なしでメールを送る。"""
    global _pending
    with _lock:
        if _pending is None or _pending["ts"] != ts:
            return  # すでに画像が届いて通知済み
        p, _pending = _pending, None
    notify.send_email("【異常検知】センサー値の異常（画像なし）", describe(p) + "\n\n※カメラ画像を取得できませんでした。")


def on_message(client, userdata, msg):
    """MQTT でセンサー値を受け取るたびに呼ばれる関数。"""
    global _pending
    # ESP32 からは {"value": 512} のような JSON が届く。ただの数字 "512" でも受け付ける
    try:
        text = msg.payload.decode()
        data = json.loads(text)
        value = float(data["value"] if isinstance(data, dict) else data)
    except (ValueError, KeyError, TypeError):
        print(f"[detection] 読めないデータを無視しました: {msg.payload!r}")
        return

    now = time.time()
    z, is_anomaly, alert = detector.update(value, now)
    db.insert(now, value, z, is_anomaly)

    z_text = "-" if z is None else f"{z:.2f}"
    print(f"[detection] value={value} z={z_text}" + ("  ← 異常!" if is_anomaly else ""))

    if alert:
        with _lock:
            _pending = {"ts": now, "value": value, "z": z}
        camera.trigger(client)
        # 画像が来なかったときのための予備タイマー
        threading.Timer(config.CAMERA_TIMEOUT_SEC, _camera_timeout, args=(now,)).start()
