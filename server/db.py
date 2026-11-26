# ============================================================
# センサー値の保存（SQLite）
# Python 標準の sqlite3 を使うので、追加インストールは不要です。
# データは config.DB_PATH のファイル（data.db）に保存されます。
# ============================================================
import sqlite3

import config


def _connect():
    # MQTT のスレッドと Web のスレッドの両方から使うので、毎回新しく接続する
    return sqlite3.connect(config.DB_PATH)


def init():
    """テーブルがなければ作成する（起動時に1回呼ぶ）。"""
    with _connect() as conn:
        conn.execute(
            """CREATE TABLE IF NOT EXISTS readings (
                   ts         REAL,     -- 受信時刻（UNIX 秒）
                   value      REAL,     -- センサー値
                   z          REAL,     -- z-score（計算できないときは NULL）
                   is_anomaly INTEGER   -- 1 = 異常, 0 = 正常
               )"""
        )
        conn.execute("CREATE INDEX IF NOT EXISTS idx_readings_ts ON readings(ts)")


def insert(ts: float, value: float, z, is_anomaly: bool):
    """センサー値を1件保存する。"""
    with _connect() as conn:
        conn.execute(
            "INSERT INTO readings (ts, value, z, is_anomaly) VALUES (?, ?, ?, ?)",
            (ts, value, z, int(is_anomaly)),
        )


def fetch_since(since_ts: float) -> list:
    """since_ts 以降のデータを古い順に返す（UI のグラフ用）。"""
    with _connect() as conn:
        rows = conn.execute(
            "SELECT ts, value, z, is_anomaly FROM readings WHERE ts >= ? ORDER BY ts",
            (since_ts,),
        ).fetchall()
    return [{"ts": r[0], "value": r[1], "z": r[2], "is_anomaly": bool(r[3])} for r in rows]
