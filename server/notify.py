# ============================================================
# メール通知（SMTP）
# 設定は config.py の SMTP_～ / MAIL_～ を書き換えてください。
# SMTP_HOST が空のときは送信せず、内容を画面に表示するだけです（動作確認用）。
# ============================================================
import smtplib
from email.message import EmailMessage

import config


def send_email(subject: str, body: str, jpeg_path: str = None):
    """メールを送る。jpeg_path を指定するとその画像を添付する。"""
    if not config.SMTP_HOST:
        print(f"[notify] SMTP 未設定のため送信しません: {subject}\n{body}")
        return

    msg = EmailMessage()
    msg["Subject"] = subject
    msg["From"] = config.MAIL_FROM
    msg["To"] = config.MAIL_TO
    msg.set_content(body)

    # 画像を添付
    if jpeg_path:
        with open(jpeg_path, "rb") as f:
            msg.add_attachment(f.read(), maintype="image", subtype="jpeg", filename="photo.jpg")

    try:
        with smtplib.SMTP(config.SMTP_HOST, config.SMTP_PORT, timeout=20) as smtp:
            if config.SMTP_USE_TLS:
                smtp.starttls()  # 通信を暗号化（Gmail では必須）
            if config.SMTP_USER:
                smtp.login(config.SMTP_USER, config.SMTP_PASSWORD)
            smtp.send_message(msg)
        print(f"[notify] メールを送信しました: {subject}")
    except Exception as e:
        # メールが送れなくてもサーバ全体は止めない
        print(f"[notify] メール送信に失敗しました: {e}")
