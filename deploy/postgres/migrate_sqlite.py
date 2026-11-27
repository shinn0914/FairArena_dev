#!/usr/bin/env python3
"""B2-0：SQLite のランクサーバーの DB の中身を、PostgreSQL（fairarena）へ写す。1回だけ。cutover.sh が呼ぶ。

    python3 migrate_sqlite.py ~/RankServer/data/rank.db

・ランクサーバーを止めてから動かす。PostgreSQL の表は版5で、全部空でなければ何もしない
・SQLite は読み取り専用で開く。全部を1つのトランザクションで入れる（途中で失敗したら何も残らない）
・最後に、表ごとの件数を SQLite と突き合わせる。1つでも違えば失敗にする
・psql は fairrank から fairarena_owner（表の持ち主）でつなぐ。--psql="…" で変えられる（手元の試験用）
"""
import shlex
import sqlite3
import subprocess
import sys

# 外部キーの順（指される表を先に）。schema_version は写さない（PostgreSQL 側はもう版5）
TABLES = [
    "admins", "admin_devices", "admin_sessions", "admin_tokens", "admin_logins", "admin_login_failures",
    "metrics", "events", "lobby_waits",
    "matches", "match_players", "match_atd_pairs", "conn_events",
    "detections", "match_traffic",
]
# 番号（id）を PostgreSQL が振る表。写した後に、次に振る番号を一番大きい番号の次へ進める
IDENTITY = ["admins", "admin_devices", "admin_tokens", "admin_logins", "events", "matches", "conn_events", "detections"]
PSQL = ["sudo", "-u", "fairrank", "psql", "dbname=fairarena user=fairarena_owner"]


def field(v):
    """CSV の1つの欄。NULL は空（引用符なし）、文字とバイト列はいつも引用符で囲む"""
    if v is None:
        return ""
    if isinstance(v, bool):
        return "1" if v else "0"
    if isinstance(v, int):
        return str(v)
    if isinstance(v, float):
        return repr(v)                          # 元の double に戻る一番短い書き方（inf・nan も PostgreSQL が読める）
    if isinstance(v, bytes):
        return '"\\x' + v.hex() + '"'           # bytea の16進の書き方
    return '"' + str(v).replace('"', '""') + '"'


def scalar(psql, sql):
    r = subprocess.run(psql + ["-X", "-At", "-v", "ON_ERROR_STOP=1", "-c", sql],
                       capture_output=True, encoding="utf-8", errors="replace")
    if r.returncode != 0:
        sys.exit("psql が失敗しました: " + r.stderr.strip())
    return r.stdout.strip()


def main():
    args = sys.argv[1:]
    psql = PSQL
    for a in list(args):
        if a.startswith("--psql="):
            psql = shlex.split(a[len("--psql="):])
            args.remove(a)
    if len(args) != 1:
        sys.exit("使い方: migrate_sqlite.py [--psql=\"psql …\"] <rank.db>")

    src = sqlite3.connect("file:" + args[0] + "?mode=ro", uri=True)
    # PostgreSQL は UTF-8 として壊れた文字を入れられないので、読むときに置き換える（ランクサーバーと同じ）
    src.text_factory = lambda b: b.decode("utf-8", "replace")
    print("  SQLite の表の版:", src.execute("SELECT version FROM schema_version").fetchone()[0])

    if scalar(psql, "SELECT version FROM schema_version") != "5":
        sys.exit("PostgreSQL の表が版5ではありません（先に rank-admin --list で表を作る）。何もしていません")
    for t in TABLES:
        if scalar(psql, "SELECT count(*) FROM " + t) != "0":
            sys.exit("PostgreSQL の " + t + " が空ではありません。何もしていません")

    # 1つの psql に、COPY と中身を流し込む（全部で1つのトランザクション。メモリに溜めずに1行ずつ送る）。
    # バイトのまま UTF-8 で送る（文字のまま送ると、Windows では改行が書き換わる）
    p = subprocess.Popen(psql + ["-X", "-q", "-v", "ON_ERROR_STOP=1", "--single-transaction"],
                         stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    def send(s):
        p.stdin.write(s.encode("utf-8"))
    counts = {}
    try:
        for t in TABLES:
            cols = [r[1] for r in src.execute("PRAGMA table_info(" + t + ")")]
            send("COPY " + t + " (" + ", ".join(cols) + ") FROM STDIN WITH (FORMAT csv);\n")
            n = 0
            for row in src.execute("SELECT " + ", ".join(cols) + " FROM " + t):
                send(",".join(field(v) for v in row) + "\n")
                n += 1
            send("\\.\n")
            counts[t] = n
        for t in IDENTITY:
            send("SELECT setval(pg_get_serial_sequence('" + t + "', 'id'), coalesce(max(id), 0) + 1, false) FROM " + t + ";\n")
        p.stdin.close()
    except BrokenPipeError:
        pass   # psql が先に失敗して止まった。下で文言を出す
    err = p.stderr.read().decode("utf-8", "replace")
    if p.wait() != 0:
        sys.exit("写せませんでした（PostgreSQL には何も残っていません）:\n" + err.strip())

    bad = 0
    for t in TABLES:
        n = int(scalar(psql, "SELECT count(*) FROM " + t))
        ok = n == counts[t]
        bad += 0 if ok else 1
        print("  {:<22} SQLite {:>8}  PostgreSQL {:>8}  {}".format(t, counts[t], n, "ok" if ok else "NG"))
    if bad:
        sys.exit("件数の合わない表があります")
    print("  全部の表の件数が合いました")


if __name__ == "__main__":
    main()
    