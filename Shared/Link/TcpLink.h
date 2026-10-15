#pragma once
/**
 * @file TcpLink.h
 * @brief サーバー同士の TCP の常時接続。ヘッダーだけにしてある（EC2 の g++ のビルド手順を増やさないため）。
 *
 *        ・区切り：[長さ 2バイト（中身の長さ）][種類 1バイト][中身]。TCP は送った単位を保たないので、
 *          受け取ったバイト列を貯めて、1件分そろったら取り出す
 *        ・待たない読み書き：ソケットをノンブロッキングにし、各サーバーのループの中で毎回
 *          recv / send を呼ぶ（スレッドは足さない）。送り切れなかった分は貯めて、次のループで出す
 *        ・TCP_NODELAY：予約のような小さいメッセージを Nagle の仕組みで遅らせない
 *
 *        Windows では、使う前に WSAStartup が要る。ENet を使うサーバー（ゲームサーバー・ロビー）は
 *        enet_initialize の中で済んでいる。ENet を使わないマッチメイカーは Startup() を呼ぶ
 *        （winmm.lib をリンクする）。
 *        数値は送り手と受け手のどちらも x86-64（リトルエンディアン）である前提で、そのまま送る
 *        （ゲームのパケットと同じ）。
 */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mmsystem.h>   // timeBeginPeriod
#else
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <cerrno>
#endif
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <functional>
#include <thread>
#include <chrono>

namespace TcpLink
{
#ifdef _WIN32
    using Socket = SOCKET;
    static const Socket BAD_SOCKET = INVALID_SOCKET;
    inline int  LastError() { return WSAGetLastError(); }
    inline bool WouldBlock(int e) { return e == WSAEWOULDBLOCK; }
    inline bool InProgress(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
    inline void CloseSocket(Socket s) { closesocket(s); }
    inline bool SetNonBlocking(Socket s) { u_long on = 1; return ioctlsocket(s, FIONBIO, &on) == 0; }
    static const int SEND_FLAGS = 0;
#else
    using Socket = int;
    static const Socket BAD_SOCKET = -1;
    inline int  LastError() { return errno; }
    inline bool WouldBlock(int e) { return e == EWOULDBLOCK || e == EAGAIN; }
    inline bool InProgress(int e) { return e == EINPROGRESS; }
    inline void CloseSocket(Socket s) { ::close(s); }
    inline bool SetNonBlocking(Socket s)
    {
        int f = fcntl(s, F_GETFL, 0);
        return f >= 0 && fcntl(s, F_SETFL, f | O_NONBLOCK) == 0;
    }
    static const int SEND_FLAGS = MSG_NOSIGNAL;   ///< 相手が切れていても SIGPIPE でプロセスを落とさない
#endif

    /// @brief 1件の中身の上限。これを超える長さが来たら、相手か区切りがおかしいので切る
    static const size_t MAX_PAYLOAD = 1024;
    /// @brief 送り切れずに貯まった分の上限。超えたら相手が読んでいないとみなして切る
    static const size_t MAX_SEND_BUFFER = 64 * 1024;
    /// @brief 接続の試みをあきらめるまでの時間
    static const double CONNECT_TIMEOUT_MS = 2000.0;

    /// @brief ソケットを使う前に1回呼ぶ。enet_initialize が Windows でしていることと同じ2つ：
    ///        WSAStartup と、sleep の刻みを 1ms にする timeBeginPeriod(1)。
    ///        後者が無いと sleep_for(1ms) が 15.6ms になり、ループが毎秒64回しか回らない。
    ///        Linux では何もしない
    inline bool Startup()
    {
#ifdef _WIN32
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
        timeBeginPeriod(1);
#endif
        return true;
    }

    /// @brief Startup() と対で、終わるときに呼ぶ
    inline void Cleanup()
    {
#ifdef _WIN32
        timeEndPeriod(1);
        WSACleanup();
#endif
    }

    inline void SetNoDelay(Socket s)
    {
        int on = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&on, sizeof(on));
    }

    /// @brief WaitReadable で眠る最長の時間。マッチメイカーとロビーの予定（生存の知らせ・集計・
    ///        予約の返事待ちなど）はどれも1秒単位なので、50ms 遅れて気づいても困らない
    static const int WAIT_MAX_MS = 50;

    /// @brief 渡したソケットのどれかにデータが届く（接続が来る・切れるも含む）か、timeoutMs が過ぎるまで眠る。
    ///        届いたらすぐ起きるので、反応の速さは変わらず、何もしない間は CPU を使わない。
    ///        BAD_SOCKET は飛ばす。ループの最後で、決まった時間の sleep の代わりに呼ぶ
    inline void WaitReadable(const std::vector<Socket>& socks, int timeoutMs)
    {
        fd_set r;
        FD_ZERO(&r);
        Socket maxSock = 0;
        bool any = false;
        for (Socket s : socks)
        {
            if (s == BAD_SOCKET) continue;
            FD_SET(s, &r);
            if (s > maxSock) maxSock = s;
            any = true;
        }
        if (!any)
        {
            // 待つソケットが1つも無い（Windows の select は空だとすぐ失敗する）
            std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs));
            return;
        }
        timeval tv{};
        tv.tv_sec = timeoutMs / 1000;
        tv.tv_usec = (timeoutMs % 1000) * 1000;
        ::select((int)maxSock + 1, &r, nullptr, nullptr, &tv);   // Windows では最初の引数は使われない
    }

    /**
     * @class Conn
     * @brief 1本の接続。受け取ったバイト列から1件ずつ取り出し、送る分は貯めて少しずつ出す。
     *        Poll の handler の中で、この Conn を持っているもの自体を消してはいけない
     *        （消すのは Poll から戻った後にする）。
     */
    class Conn
    {
    public:
        Conn() = default;
        ~Conn() { Close(); }
        Conn(const Conn&) = delete;
        Conn& operator=(const Conn&) = delete;

        /// @brief 繋がったソケットを預かる。ノンブロッキングと TCP_NODELAY はここで掛ける
        void Attach(Socket s, double nowMs)
        {
            Close();
            sock = s;
            SetNonBlocking(sock);
            SetNoDelay(sock);
            rbuf.clear();
            sbuf.clear();
            lastRecvMs = lastSendMs = nowMs;
        }

        bool IsOpen() const { return sock != BAD_SOCKET; }

        /// @brief 待つための生のソケット（WaitReadable に渡す）。切れていれば BAD_SOCKET
        Socket Handle() const { return sock; }

        /// @brief 切る。受け取り済みで、まだ取り出していない分は残す
        void Close()
        {
            if (sock != BAD_SOCKET) { CloseSocket(sock); sock = BAD_SOCKET; }
            sbuf.clear();
        }

        double LastRecvMs() const { return lastRecvMs; }
        double LastSendMs() const { return lastSendMs; }

        /// @brief 1件を送信待ちに積み、出せるだけ出す。積みすぎなら切る
        bool Send(uint8_t type, const void* payload, size_t size, double nowMs)
        {
            if (!IsOpen() || size > MAX_PAYLOAD) return false;
            if (sbuf.size() + 3 + size > MAX_SEND_BUFFER) { Close(); return false; }
            sbuf.push_back((uint8_t)(size & 0xFF));
            sbuf.push_back((uint8_t)(size >> 8));
            sbuf.push_back(type);
            const uint8_t* p = (const uint8_t*)payload;
            if (size > 0) sbuf.insert(sbuf.end(), p, p + size);
            lastSendMs = nowMs;
            return Flush();
        }

        /// @brief 構造体1つを中身として送る
        template<class T>
        bool SendMsg(uint8_t type, const T& msg, double nowMs) { return Send(type, &msg, sizeof(T), nowMs); }

        /// @brief 送信待ちを出せるだけ出す
        bool Flush()
        {
            while (IsOpen() && !sbuf.empty())
            {
                int n = ::send(sock, (const char*)sbuf.data(), (int)sbuf.size(), SEND_FLAGS);
                if (n > 0) { sbuf.erase(sbuf.begin(), sbuf.begin() + n); continue; }
                if (n < 0 && WouldBlock(LastError())) return true;   // 続きは次のループで
                Close();
                return false;
            }
            return IsOpen();
        }

        /// @brief 届いた分を読み、そろった1件ごとに handler(種類, 中身, 長さ) を呼ぶ。毎ループ呼ぶ。
        ///        相手が閉じる直前に送った分（拒否の知らせなど）も渡してから閉じる。
        ///        handler の中で Close した場合は、残りを渡さずにやめる。
        /// @return まだ繋がっていれば true
        bool Poll(double nowMs, const std::function<void(uint8_t, const uint8_t*, size_t)>& handler)
        {
            if (!IsOpen()) return false;
            Flush();

            uint8_t tmp[4096];
            while (IsOpen())
            {
                int n = ::recv(sock, (char*)tmp, (int)sizeof(tmp), 0);
                if (n > 0) { rbuf.insert(rbuf.end(), tmp, tmp + n); lastRecvMs = nowMs; continue; }
                if (n < 0 && WouldBlock(LastError())) break;   // 今は何も無い
                Close();                                        // 0 は相手が閉じた、負は壊れた
            }

            size_t off = 0;
            while (rbuf.size() - off >= 3)
            {
                size_t len = (size_t)rbuf[off] | ((size_t)rbuf[off + 1] << 8);
                if (len > MAX_PAYLOAD) { Close(); rbuf.clear(); return false; }
                if (rbuf.size() - off < 3 + len) break;   // まだ1件分そろっていない

                bool openBefore = IsOpen();
                handler(rbuf[off + 2], rbuf.data() + off + 3, len);
                off += 3 + len;
                if (openBefore && !IsOpen()) break;        // handler が切った
            }
            if (off > 0) rbuf.erase(rbuf.begin(), rbuf.begin() + off);
            if (!IsOpen()) rbuf.clear();
            return IsOpen();
        }

    private:
        Socket sock = BAD_SOCKET;
        std::vector<uint8_t> rbuf;   ///< 受け取ったが、まだ1件にならない分
        std::vector<uint8_t> sbuf;   ///< 送り切れていない分
        double lastRecvMs = 0.0;
        double lastSendMs = 0.0;
    };

    /**
     * @class Listener
     * @brief 待ち受ける側。127.0.0.1 だけで待ち受けるので、外からは届かない。
     */
    class Listener
    {
    public:
        ~Listener() { Close(); }

        bool Open(uint16_t port)
        {
            sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (sock == BAD_SOCKET) return false;
#ifndef _WIN32
            // 再起動の直後でも同じポートで待ち受けられるようにする（Linux の TIME_WAIT 対策）。
            // Windows の SO_REUSEADDR は「使用中のポートを横取りできる」意味になるので付けない
            int on = 1;
            setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&on, sizeof(on));
#endif
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons(port);
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (::bind(sock, (sockaddr*)&a, sizeof(a)) != 0
                || ::listen(sock, 16) != 0
                || !SetNonBlocking(sock))
            {
                Close();
                return false;
            }
            return true;
        }

        /// @brief 待っている接続を1つ受け取る。無ければ BAD_SOCKET
        Socket Accept()
        {
            if (sock == BAD_SOCKET) return BAD_SOCKET;
            Socket s = ::accept(sock, nullptr, nullptr);
            return s;
        }

        void Close() { if (sock != BAD_SOCKET) { CloseSocket(sock); sock = BAD_SOCKET; } }

        /// @brief 待つための生のソケット（新しい接続が来ると「読める」になる）
        Socket Handle() const { return sock; }

    private:
        Socket sock = BAD_SOCKET;
    };

    /**
     * @class Connector
     * @brief 接続する側。切れたら間隔を広げて繋ぎ直す（1秒 → 2秒 → 4秒 → 5秒で頭打ち）。
     */
    class Connector
    {
    public:
        ~Connector() { if (pending != BAD_SOCKET) CloseSocket(pending); }

        void SetTarget(const std::string& h, uint16_t p) { host = h; port = p; }

        /// @brief 毎ループ呼ぶ。繋がった瞬間だけ true を返す（呼び出し側はここで Hello を送る）
        bool Update(double nowMs)
        {
            if (conn.IsOpen()) { wasOpen = true; return false; }
            if (wasOpen)
            {
                // 繋がっていたものが切れた。少し待ってから繋ぎ直す
                wasOpen = false;
                nextTryMs = nowMs + backoffMs;
            }

            if (pending != BAD_SOCKET) return CheckPending(nowMs);
            if (nowMs < nextTryMs) return false;
            return StartConnect(nowMs);
        }

        Conn& Link() { return conn; }
        const std::string& Host() const { return host; }
        uint16_t Port() const { return port; }

    private:
        bool StartConnect(double nowMs)
        {
            Socket s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s == BAD_SOCKET) { Fail(nowMs); return false; }
            SetNonBlocking(s);

            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons(port);
            if (inet_pton(AF_INET, host.c_str(), &a.sin_addr) != 1) { CloseSocket(s); Fail(nowMs); return false; }

            if (::connect(s, (sockaddr*)&a, sizeof(a)) == 0)
            {
                conn.Attach(s, nowMs);
                backoffMs = 1000.0;
                wasOpen = true;
                return true;
            }
            if (!InProgress(LastError())) { CloseSocket(s); Fail(nowMs); return false; }

            pending = s;
            startedMs = nowMs;
            return false;
        }

        bool CheckPending(double nowMs)
        {
            fd_set w, e;
            FD_ZERO(&w); FD_ZERO(&e);
            FD_SET(pending, &w); FD_SET(pending, &e);
            timeval tv{ 0, 0 };
            int r = ::select((int)pending + 1, nullptr, &w, &e, &tv);
            if (r > 0)
            {
                int err = 0;
                socklen_t len = sizeof(err);
                getsockopt(pending, SOL_SOCKET, SO_ERROR, (char*)&err, &len);
                if (err == 0 && FD_ISSET(pending, &w) && !FD_ISSET(pending, &e))
                {
                    conn.Attach(pending, nowMs);
                    pending = BAD_SOCKET;
                    backoffMs = 1000.0;
                    wasOpen = true;
                    return true;
                }
                CloseSocket(pending);
                pending = BAD_SOCKET;
                Fail(nowMs);
                return false;
            }
            if (r < 0 || nowMs - startedMs > CONNECT_TIMEOUT_MS)
            {
                CloseSocket(pending);
                pending = BAD_SOCKET;
                Fail(nowMs);
            }
            return false;
        }

        void Fail(double nowMs)
        {
            nextTryMs = nowMs + backoffMs;
            backoffMs = (backoffMs * 2.0 > 5000.0) ? 5000.0 : backoffMs * 2.0;
        }

        std::string host = "127.0.0.1";
        uint16_t    port = 0;
        Conn        conn;
        Socket      pending = BAD_SOCKET;   ///< 接続の途中のソケット
        double      startedMs = 0.0;
        double      nextTryMs = 0.0;
        double      backoffMs = 1000.0;
        bool        wasOpen = false;
    };
}
