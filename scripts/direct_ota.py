"""Sends firmware to the board, see ADirectOTA.h. The password comes from the environment variable EC_OTA_PASSWORD."""
import hashlib
import hmac
import os
import socket
import sys


def read_line(sock):
    line = b""
    while not line.endswith(b"\n"):
        byte = sock.recv(1)
        if not byte:
            raise RuntimeError("the board closed the connection")
        line += byte
        if len(line) > 200:
            raise RuntimeError("unexpected answer")
    text = line.decode("ascii", "replace").strip()
    if text.startswith("ERR"):
        raise RuntimeError("the board answered: " + text[4:])
    return text


def upload(ip, port, path):
    with open(path, "rb") as file:
        firmware = file.read()
    md5 = hashlib.md5(firmware).hexdigest()
    password = os.environ.get("EC_OTA_PASSWORD", "").encode()
    print(f"Connecting to {ip}:{port}")
    with socket.create_connection((ip, port), timeout=10) as sock:
        sock.settimeout(30)
        greeting = read_line(sock).split()
        if len(greeting) != 2 or greeting[0] != "ECOTA1":
            raise RuntimeError("this is not the direct OTA port")
        message = f"{greeting[1]} {len(firmware)} {md5}"
        code = hmac.new(password, message.encode(), hashlib.sha256).hexdigest()
        sock.sendall(f"{len(firmware)} {md5} {code}\n".encode())
        if read_line(sock) != "OK":
            raise RuntimeError("unexpected answer")
        print("Password accepted")
        shown = -1
        try:
            for start in range(0, len(firmware), 4096):
                sock.sendall(firmware[start:start + 4096])
                percent = min(start + 4096, len(firmware)) * 100 // len(firmware)
                if percent // 10 != shown:
                    shown = percent // 10
                    print(f"Uploading {percent}%", flush=True)
        except OSError:
            read_line(sock)  # raises with the reason if the board sent one
            raise
        if read_line(sock) != "DONE":
            raise RuntimeError("unexpected answer")
    print("Done, the board is restarting")


if __name__ == "__main__":
    try:
        upload(sys.argv[1], int(sys.argv[2]), sys.argv[3])
    except (OSError, RuntimeError) as error:
        print(f"OTA failed: {error}", file=sys.stderr)
        sys.exit(1)
