# ============================================================
# MQTT 接続の共通処理
# ブローカに接続し、接続できたら指定のトピックを購読（サブスクライブ）します。
# ============================================================
import paho.mqtt.client as mqtt


def connect_mqtt(host: str, port: int, topics: list, on_message, user: str = "", password: str = ""):
    """ブローカに接続した MQTT クライアントを返す。

    topics     : 購読するトピックのリスト
    on_message : メッセージを受け取ったときに呼ばれる関数 (client, userdata, msg)
    """
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)

    def on_connect(client, userdata, flags, reason_code, properties):
        if reason_code == 0:
            print("connected")
            # 接続（再接続）のたびに購読し直す。ここで購読しておくと、
            # ブローカが再起動しても自動で復帰できる。
            for topic in topics:
                client.subscribe(topic)
        else:
            print("connection error: " + str(reason_code))

    # コールバック関数を登録
    client.on_connect = on_connect
    client.on_message = on_message

    if user:
        client.username_pw_set(user, password)

    # ブローカーに接続（60 は keepalive 秒数）
    client.connect(host, port, 60)
    return client
