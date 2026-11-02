#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>

/**
 * @file Stun.h
 * @brief STUN（RFC 5389）の Binding の問い合わせを作り、返事から見えた住所を読む（N1）。
 *        クライアントの接続診断と、RelayServer の起動時の自己確認で使う。受け口は libjuice（RelayServer）。
 *        libjuice の公開のヘッダーには ICE の部品しか無く（1回ずつの問い合わせの結果が取れない）、
 *        中の stun.h は C++ から読めない（引数の名前が class）ので、Binding の分だけここで書く。
 *        返事は外から届くデータなので、長さを1つずつ確かめてから読む。FINGERPRINT があれば合うかも確かめる。
 *        IPv4 だけ（サーバーの住所が IPv4 なので）。
 */
namespace Stun
{
    static constexpr size_t   HEADER_SIZE = 20;               ///< 頭（種類 2B・長さ 2B・magic cookie 4B・番号 12B）
    static constexpr size_t   TXID_SIZE = 12;                 ///< 問い合わせと返事を組み合わせる番号
    static constexpr size_t   MAX_SIZE = 548;                 ///< 読む返事の大きさの上限
    static constexpr uint32_t MAGIC_COOKIE = 0x2112A442;
    static constexpr uint16_t BINDING_REQUEST = 0x0001;
    static constexpr uint16_t BINDING_SUCCESS = 0x0101;
    static constexpr uint16_t ATTR_MAPPED_ADDRESS = 0x0001;
    static constexpr uint16_t ATTR_XOR_MAPPED_ADDRESS = 0x0020;
    static constexpr uint16_t ATTR_FINGERPRINT = 0x8028;
    static constexpr uint32_t FINGERPRINT_XOR = 0x5354554e;   ///< RFC 5389 15.5

    inline uint16_t Get16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
    inline uint32_t Get32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

    /// @brief CRC-32（FINGERPRINT が使う、ISO HDLC と同じもの）
    inline uint32_t Crc32(const uint8_t* p, size_t n)
    {
        uint32_t c = 0xFFFFFFFFu;
        for (size_t i = 0; i < n; ++i)
        {
            c ^= p[i];
            for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
        return ~c;
    }

    /// @brief Binding の問い合わせ（属性なしの 20B。RFC 5389 の 6節）を out に書く
    inline void WriteBindingRequest(uint8_t(&out)[HEADER_SIZE], const uint8_t(&txid)[TXID_SIZE])
    {
        out[0] = (uint8_t)(BINDING_REQUEST >> 8);
        out[1] = (uint8_t)BINDING_REQUEST;
        out[2] = out[3] = 0;   // 属性の長さ
        for (int i = 0; i < 4; ++i) out[4 + i] = (uint8_t)(MAGIC_COOKIE >> (24 - 8 * i));
        std::memcpy(out + 8, txid, TXID_SIZE);
    }

    /// @brief txid の問い合わせへの成功の返事なら、見えた住所（IP は通信の並び、ポートはふつうの数）を返す
    inline bool ReadBindingResponse(const uint8_t* d, size_t n, const uint8_t(&txid)[TXID_SIZE],
        uint32_t& host, uint16_t& port)
    {
        if (n < HEADER_SIZE || n > MAX_SIZE) return false;
        if (Get16(d) != BINDING_SUCCESS || Get32(d + 4) != MAGIC_COOKIE) return false;
        const size_t length = Get16(d + 2);
        if (length % 4 != 0 || HEADER_SIZE + length != n) return false;
        if (std::memcmp(d + 8, txid, TXID_SIZE) != 0) return false;

        bool found = false, foundXor = false;
        uint8_t addr[4] = {};
        uint16_t mappedPort = 0;
        size_t pos = HEADER_SIZE;
        while (pos + 4 <= n)
        {
            const uint16_t type = Get16(d + pos);
            const size_t valueSize = Get16(d + pos + 2);
            const uint8_t* v = d + pos + 4;
            if (pos + 4 + valueSize > n) return false;   // 属性が途中で切れている

            const bool isXor = (type == ATTR_XOR_MAPPED_ADDRESS);
            if ((isXor || type == ATTR_MAPPED_ADDRESS) && valueSize >= 8 && v[1] == 0x01 && (isXor || !foundXor))
            {
                // v[1] = 1 は IPv4。XOR-MAPPED-ADDRESS は magic cookie と XOR してある（MAPPED-ADDRESS より優先）
                mappedPort = Get16(v + 2);
                std::memcpy(addr, v + 4, 4);
                if (isXor)
                {
                    mappedPort ^= (uint16_t)(MAGIC_COOKIE >> 16);
                    for (int i = 0; i < 4; ++i) addr[i] ^= (uint8_t)(MAGIC_COOKIE >> (24 - 8 * i));
                }
                found = true;
                foundXor = foundXor || isXor;
            }
            else if (type == ATTR_FINGERPRINT)
            {
                // 最後の属性で、それより前のすべての CRC-32 と合うこと
                if (valueSize != 4 || pos + 8 != n) return false;
                if (Get32(v) != (Crc32(d, pos) ^ FINGERPRINT_XOR)) return false;
            }
            pos += 4 + ((valueSize + 3) & ~(size_t)3);   // 属性は 4B ごとにそろえてある
        }
        if (!found) return false;
        std::memcpy(&host, addr, 4);
        port = mappedPort;
        return true;
    }
}