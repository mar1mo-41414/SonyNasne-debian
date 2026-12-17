#!/usr/bin/env python3
"""ローダーのデバッグモニタ(dbgmon.c)へコマンドを送る。

ARP解決を避けるため、ブロードキャストでUDP:7777へ1コマンド1パケットで送るだけ。
応答は専用の返信ではなく、既存のnetconsole(UDP 6666)にそのまま出る点に注意。
別ターミナルで `python3 scripts/newkernel/netlog.py` を動かしながら使うこと。

使い方:
  単発:     dbgcmd.py r d044
             dbgcmd.py ar 128
             dbgcmd.py go
  対話的:    dbgcmd.py            (1行1コマンド、Ctrl-Dで終了)

コマンド一覧は scripts/chainloader/dbgmon.c の冒頭コメント参照。
"""
import socket
import sys

PORT = 7777
BCAST = "255.255.255.255"


def send(sock, cmd: str) -> None:
    sock.sendto(cmd.encode("ascii", "ignore"), (BCAST, PORT))


def main() -> int:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)

    if len(sys.argv) > 1:
        send(s, " ".join(sys.argv[1:]))
        print(f"sent: {' '.join(sys.argv[1:])}")
        return 0

    print(f"dbgmon client: ブロードキャスト {BCAST}:{PORT} へ送信。"
          f"netlog.py 側に応答が出ます。Ctrl-Dで終了。")
    try:
        while True:
            line = input("dbgmon> ").strip()
            if not line:
                continue
            send(s, line)
    except (EOFError, KeyboardInterrupt):
        print()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
