import paho.mqtt.client as mqtt 

host = "mqtt"  # ブローカのホスト
port = 1883  # ブローカのポート


def on_connect(client, userdata, flags, reason_code, properties):
    if reason_code == 0:
        print("connected")
    else:
        print("connection error: " + str(reason_code))
        raise ConnectionAbortedError

def on_message(client, userdata, msg):
    # サブスクライブ時のコールバック関数
    print(msg.topic + ":" + str(msg.payload))


def connect_mqtt(host: str, port: int):
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)

    # コールバック関数を登録
    client.on_connect = on_connect
    client.on_message = on_message

    # ブローカーに接続
    client.connect(host, port, 60)
    return client

# サブスクライブするTopic
topic = 'data/'  # ワイルドカードを使って複数のトピックをサブスクライブ

def run():
    client = connect_mqtt(host, port)
    client.subscribe(topic)
    client.loop_forever()

if __name__ == "__main__":
    run()