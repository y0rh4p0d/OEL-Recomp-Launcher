#pragma once
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <security.h>
#include <schannel.h>
#include <wincrypt.h>
#include <bcrypt.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "util.hpp"

namespace oel::rpcn {

constexpr uint32_t PROTOCOL_VERSION = 34;
constexpr size_t HEADER_SIZE = 15;
constexpr size_t BODY_MAX = 1024 * 1024 + 4096;
constexpr ULONGLONG IO_TIMEOUT_MS = 8000;
constexpr const char* DEFAULT_AVATAR_URL = "https://rpcs3.net/cdn/netplay/DefaultAvatar.png";

enum PacketType : uint8_t {
    PKT_REQUEST      = 0,
    PKT_REPLY        = 1,
    PKT_NOTIFICATION = 2,
    PKT_SERVER_INFO  = 3,
};

enum CommandType : uint16_t {
    CMD_LOGIN            = 0,
    CMD_TERMINATE        = 1,
    CMD_CREATE           = 2,
    CMD_DELETE           = 3,
    CMD_SEND_TOKEN       = 4,
    CMD_SEND_RESET_TOKEN = 5,
    CMD_RESET_PASSWORD   = 6,
};

enum ErrorType : uint8_t {
    ERR_NO_ERROR                      = 0,
    ERR_MALFORMED                     = 1,
    ERR_INVALID                       = 2,
    ERR_INVALID_INPUT                 = 3,
    ERR_TOO_SOON                      = 4,
    ERR_LOGIN_ERROR                   = 5,
    ERR_LOGIN_ALREADY_LOGGED_IN       = 6,
    ERR_LOGIN_INVALID_USERNAME        = 7,
    ERR_LOGIN_INVALID_PASSWORD        = 8,
    ERR_LOGIN_INVALID_TOKEN           = 9,
    ERR_CREATION_ERROR                = 10,
    ERR_CREATION_EXISTING_USERNAME    = 11,
    ERR_CREATION_BANNED_EMAIL         = 12,
    ERR_CREATION_EXISTING_EMAIL       = 13,
    ERR_UNAUTHORIZED                  = 23,
    ERR_DB_FAIL                       = 24,
    ERR_EMAIL_FAIL                    = 25,
    ERR_NOT_FOUND                     = 26,
    ERR_UNSUPPORTED                   = 33,
};

struct ServerConfig {
    std::string host;
    std::string port = "31313";
    std::string cert_sha256; // optional 64-hex pin
    fs::path trust_dir;      // <game_dir>\rpcn-trust
};

struct OpResult {
    bool ok = false;
    uint8_t rpcn_err = 0;
    std::wstring message;
    std::string online_name; // filled on login check success
    int64_t user_id = 0;
};

namespace detail {

// ==================== PBKDF2-HMAC-SHA3-256 (matching ACI-CN-Recomp/gen/rpcn_password.c) ====================
constexpr unsigned SHA3_RATE = 136;
constexpr unsigned SHA3_SIZE = 32;
constexpr unsigned KECCAK_LANES = 25;

inline uint64_t rotl64(uint64_t lane, unsigned count) {
    return (lane << count) | (lane >> (64 - count));
}

inline void keccak_f1600(uint64_t state[KECCAK_LANES]) {
    static constexpr uint64_t rc[24] = {
        0x0000000000000001ull, 0x0000000000008082ull, 0x800000000000808aull, 0x8000000080008000ull,
        0x000000000000808bull, 0x0000000080000001ull, 0x8000000080008081ull, 0x8000000000008009ull,
        0x000000000000008aull, 0x0000000000000088ull, 0x0000000080008009ull, 0x000000008000000aull,
        0x000000008000808bull, 0x800000000000008bull, 0x8000000000008089ull, 0x8000000000008003ull,
        0x8000000000008002ull, 0x8000000000000080ull, 0x000000000000800aull, 0x800000008000000aull,
        0x8000000080008081ull, 0x8000000000008080ull, 0x0000000080000001ull, 0x8000000080008008ull
    };
    static constexpr unsigned rot[24] = {
         1,  3,  6, 10, 15, 21, 28, 36, 45, 55,  2, 14,
        27, 41, 56,  8, 25, 43, 62, 18, 39, 61, 20, 44
    };
    static constexpr unsigned dst[24] = {
        10,  7, 11, 17, 18,  3,  5, 16,  8, 21, 24,  4,
        15, 23, 19, 13, 12,  2, 20, 14, 22,  9,  6,  1
    };
    for (unsigned round = 0; round < 24; round++) {
        uint64_t cols[5];
        for (unsigned x = 0; x < 5; x++)
            cols[x] = state[x] ^ state[x + 5] ^ state[x + 10] ^ state[x + 15] ^ state[x + 20];
        for (unsigned x = 0; x < 5; x++) {
            uint64_t delta = cols[(x + 4) % 5] ^ rotl64(cols[(x + 1) % 5], 1);
            for (unsigned y = 0; y < KECCAK_LANES; y += 5) state[y + x] ^= delta;
        }
        uint64_t lane = state[1];
        for (unsigned i = 0; i < 24; i++) {
            unsigned at = dst[i];
            uint64_t saved = state[at];
            state[at] = rotl64(lane, rot[i]);
            lane = saved;
        }
        for (unsigned y = 0; y < KECCAK_LANES; y += 5) {
            memcpy(cols, state + y, sizeof(cols));
            for (unsigned x = 0; x < 5; x++)
                state[y + x] ^= ~cols[(x + 1) % 5] & cols[(x + 2) % 5];
        }
        state[0] ^= rc[round];
    }
}

inline void sha3_absorb(uint64_t state[KECCAK_LANES], const unsigned char block[SHA3_RATE]) {
    for (unsigned i = 0; i < SHA3_RATE / 8; i++) {
        uint64_t lane;
        memcpy(&lane, block + i * 8, 8);
        state[i] ^= lane;
    }
    keccak_f1600(state);
}

inline void sha3_finish(uint64_t state[KECCAK_LANES], const unsigned char* data, size_t size,
                        unsigned char digest[SHA3_SIZE]) {
    while (size >= SHA3_RATE) {
        sha3_absorb(state, data);
        data += SHA3_RATE;
        size -= SHA3_RATE;
    }
    unsigned char* bytes = reinterpret_cast<unsigned char*>(state);
    for (size_t i = 0; i < size; i++) bytes[i] ^= data[i];
    bytes[size] ^= 0x06;
    bytes[SHA3_RATE - 1] ^= 0x80;
    keccak_f1600(state);
    memcpy(digest, state, SHA3_SIZE);
}

inline void hmac_sha3(const uint64_t inner[KECCAK_LANES], const uint64_t outer[KECCAK_LANES],
                      const unsigned char* data, size_t size, unsigned char digest[SHA3_SIZE]) {
    uint64_t state[KECCAK_LANES];
    memcpy(state, inner, sizeof(state));
    sha3_finish(state, data, size, digest);
    memcpy(state, outer, sizeof(state));
    sha3_finish(state, digest, SHA3_SIZE, digest);
    SecureZeroMemory(state, sizeof(state));
}

inline std::string derive_password(const std::string& password) {
    static constexpr unsigned char salt_block[] = "No matter where you go, everybody's connected.\0\0\0\1";
    static constexpr char hex[] = "0123456789ABCDEF";
    uint64_t inner[KECCAK_LANES] = {0}, outer[KECCAK_LANES] = {0};
    unsigned char key[SHA3_RATE] = {0};
    if (password.size() > sizeof(key)) {
        uint64_t state[KECCAK_LANES] = {0};
        sha3_finish(state, reinterpret_cast<const unsigned char*>(password.data()), password.size(), key);
        SecureZeroMemory(state, sizeof(state));
    } else {
        memcpy(key, password.data(), password.size());
    }
    for (unsigned i = 0; i < sizeof(key); i++) key[i] ^= 0x36;
    sha3_absorb(inner, key);
    for (unsigned i = 0; i < sizeof(key); i++) key[i] ^= (0x36 ^ 0x5c);
    sha3_absorb(outer, key);
    SecureZeroMemory(key, sizeof(key));

    unsigned char next[SHA3_SIZE], digest[SHA3_SIZE];
    hmac_sha3(inner, outer, salt_block, sizeof(salt_block) - 1, next);
    memcpy(digest, next, sizeof(digest));
    for (unsigned iter = 1; iter < 200000; iter++) {
        hmac_sha3(inner, outer, next, sizeof(next), next);
        for (unsigned i = 0; i < SHA3_SIZE; i++) digest[i] ^= next[i];
    }
    std::string out(64, '0');
    for (unsigned i = 0; i < SHA3_SIZE; i++) {
        out[i * 2] = hex[digest[i] >> 4];
        out[i * 2 + 1] = hex[digest[i] & 15];
    }
    SecureZeroMemory(next, sizeof(next));
    SecureZeroMemory(digest, sizeof(digest));
    SecureZeroMemory(inner, sizeof(inner));
    SecureZeroMemory(outer, sizeof(outer));
    return out;
}

inline uint64_t get_le(const unsigned char* bytes, unsigned size) {
    uint64_t v = 0;
    for (unsigned i = 0; i < size; i++) v |= (uint64_t)bytes[i] << (8 * i);
    return v;
}

inline void put_le(unsigned char* bytes, uint64_t v, unsigned size) {
    for (unsigned i = 0; i < size; i++) bytes[i] = (unsigned char)(v >> (8 * i));
}

inline int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

inline bool sha256_bytes(const void* data, DWORD length, unsigned char hash[32]) {
    DWORD size = 32;
    return CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr,
                                 reinterpret_cast<const BYTE*>(data), length, hash, &size) && size == 32;
}

// ==================== Native Schannel TLS 1.2 Session (matching ACI-CN-Recomp/gen/rpcn.c) ====================
struct TlsSession {
    SOCKET sock = INVALID_SOCKET;
    CredHandle creds{};
    CtxtHandle ctx{};
    bool have_creds = false;
    bool have_ctx = false;
    bool wsa_ok = false;
    ULONG header_size = 0, trailer_size = 0, message_size = 0;
    unsigned char cipher[32768]{};
    unsigned char plain[16384]{};
    size_t cipher_size = 0, plain_pos = 0, plain_size = 0;
    uint64_t req_id = 0;

    ~TlsSession() { close(); }

    void close() {
        if (have_ctx) { DeleteSecurityContext(&ctx); have_ctx = false; }
        if (have_creds) { FreeCredentialsHandle(&creds); have_creds = false; }
        if (sock != INVALID_SOCKET) { closesocket(sock); sock = INVALID_SOCKET; }
        if (wsa_ok) { WSACleanup(); wsa_ok = false; }
    }

    bool socket_send(const void* bytes, size_t size, ULONGLONG deadline) {
        const char* data = static_cast<const char*>(bytes);
        while (size) {
            ULONGLONG now = GetTickCount64();
            if (now >= deadline) return false;
            DWORD timeout = (DWORD)(deadline - now);
            if (setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout)))
                return false;
            int w = send(sock, data, (int)size, 0);
            if (w <= 0) return false;
            data += w;
            size -= (size_t)w;
        }
        return true;
    }

    bool tls_receive(ULONGLONG deadline) {
        if (cipher_size == sizeof(cipher)) return false;
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        DWORD timeout = (DWORD)(deadline - now);
        if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout)))
            return false;
        int n = recv(sock, reinterpret_cast<char*>(cipher + cipher_size), (int)(sizeof(cipher) - cipher_size), 0);
        if (n <= 0) return false;
        cipher_size += (size_t)n;
        return true;
    }

    void keep_extra(const SecBuffer* buffers, unsigned count) {
        size_t extra = 0;
        for (unsigned i = 0; i < count; i++) {
            if (buffers[i].BufferType == SECBUFFER_EXTRA) extra = buffers[i].cbBuffer;
        }
        if (extra && extra <= cipher_size)
            memmove(cipher, cipher + cipher_size - extra, extra);
        cipher_size = extra;
    }

    bool verify_cert(const ServerConfig& cfg, std::wstring& err) {
        PCCERT_CONTEXT cert = nullptr;
        if (QueryContextAttributesA(&ctx, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &cert) != SEC_E_OK || !cert) {
            err = L"无法获取服务器 TLS 证书";
            return false;
        }
        struct CertGuard {
            PCCERT_CONTEXT c;
            ~CertGuard() { if (c) CertFreeCertificateContext(c); }
        } guard{cert};

        unsigned char hash[32]{};
        if (CertVerifyTimeValidity(nullptr, cert->pCertInfo) != 0) {
            err = L"服务器 TLS 证书已过期或尚未生效";
            return false;
        }
        if (!sha256_bytes(cert->pbCertEncoded, cert->cbCertEncoded, hash)) {
            err = L"无法计算服务器证书 SHA-256 指纹";
            return false;
        }

        // Check legacy/manual CertSha256 pin if provided
        if (!cfg.cert_sha256.empty()) {
            if (cfg.cert_sha256.size() != 64) {
                err = L"config.ini 中的 CertSha256 格式无效（需 64 位十六进制）";
                return false;
            }
            unsigned char pin[32]{};
            for (int i = 0; i < 32; i++) {
                int hi = hex_val(cfg.cert_sha256[(size_t)i * 2]);
                int lo = hex_val(cfg.cert_sha256[(size_t)i * 2 + 1]);
                if (hi < 0 || lo < 0) { err = L"CertSha256 包含非法字符"; return false; }
                pin[i] = (unsigned char)((hi << 4) | lo);
            }
            if (memcmp(pin, hash, 32) != 0) {
                err = L"服务器证书指纹与 config.ini 中的 CertSha256 不匹配";
                return false;
            }
            return true;
        }

        // Check TOFU trust store (<game_dir>\rpcn-trust\<sha256(host:port)>.sha256)
        fs::path trust_file;
        {
            std::string ep = util::to_lower(cfg.host + ":" + cfg.port);
            unsigned char ep_hash[32]{};
            if (sha256_bytes(ep.data(), (DWORD)ep.size(), ep_hash) && !cfg.trust_dir.empty()) {
                static constexpr wchar_t hex[] = L"0123456789abcdef";
                std::wstring key(64, L'0');
                for (int i = 0; i < 32; i++) {
                    key[(size_t)i * 2] = hex[ep_hash[i] >> 4];
                    key[(size_t)i * 2 + 1] = hex[ep_hash[i] & 15];
                }
                trust_file = cfg.trust_dir / (key + L".sha256");
                if (util::safe_is_file(trust_file)) {
                    bool r_ok = false;
                    auto stored = util::read_file_bytes(trust_file, &r_ok);
                    if (r_ok && stored.size() == 32 && memcmp(stored.data(), hash, 32) == 0) {
                        return true;
                    }
                    err = L"服务器证书指纹与已保存的信任记录不匹配（rpcn-trust）";
                    return false;
                }
            }
        }

        // Standard SSL chain validation + self-signed TOFU fallback (matching rpcn.c)
        {
            std::wstring whost = util::to_wide(cfg.host);
            LPSTR usage = const_cast<LPSTR>(szOID_PKIX_KP_SERVER_AUTH);
            CERT_CHAIN_PARA params{};
            params.cbSize = sizeof(params);
            params.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
            params.RequestedUsage.Usage.cUsageIdentifier = 1;
            params.RequestedUsage.Usage.rgpszUsageIdentifier = &usage;
            PCCERT_CHAIN_CONTEXT chain = nullptr;
            bool chain_ok = false, self_signed = false;
            if (CertGetCertificateChain(nullptr, cert, nullptr, cert->hCertStore, &params,
                                        CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL, nullptr, &chain) && chain) {
                SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl{};
                ssl.cbSize = sizeof(ssl);
                ssl.dwAuthType = AUTHTYPE_SERVER;
                ssl.pwszServerName = const_cast<LPWSTR>(whost.c_str());
                CERT_CHAIN_POLICY_PARA policy{};
                policy.cbSize = sizeof(policy);
                policy.pvExtraPolicyPara = &ssl;
                CERT_CHAIN_POLICY_STATUS status{};
                status.cbSize = sizeof(status);
                chain_ok = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain, &policy, &status) &&
                           status.dwError == 0;
                self_signed = chain->cChain == 1 && chain->rgpChain[0]->cElement == 1 &&
                    chain->TrustStatus.dwErrorStatus == CERT_TRUST_IS_UNTRUSTED_ROOT &&
                    (chain->rgpChain[0]->rgpElement[0]->TrustStatus.dwInfoStatus & CERT_TRUST_IS_SELF_SIGNED) &&
                    CryptVerifyCertificateSignatureEx(0, cert->dwCertEncodingType, CRYPT_VERIFY_CERT_SIGN_SUBJECT_CERT,
                        (void*)cert, CRYPT_VERIFY_CERT_SIGN_ISSUER_CERT, (void*)cert, 0, nullptr);
                CertFreeCertificateChain(chain);
            }
            if (chain_ok) return true;
            if (self_signed) {
                if (!trust_file.empty()) util::write_file_atomic(trust_file, hash, 32);
                return true;
            }
            err = L"服务器 TLS 证书校验失败（非受信任 CA 且非自签名证书）";
            return false;
        }
    }

    bool connect_and_handshake(const ServerConfig& cfg, std::wstring& err) {
        if (cfg.host.empty()) { err = L"请先在 [RPCN 设置] 中配置 RPCN Host"; return false; }
        std::string port_s = cfg.port.empty() ? "31313" : cfg.port;

        WSADATA wsa{};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { err = L"Winsock 初始化失败"; return false; }
        wsa_ok = true;

        ULONGLONG deadline = GetTickCount64() + IO_TIMEOUT_MS;

        // Resolve IPv4 TCP endpoint
        ADDRINFOA hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        ADDRINFOA* addrs = nullptr;
        if (getaddrinfo(cfg.host.c_str(), port_s.c_str(), &hints, &addrs) != 0 || !addrs) {
            err = L"无法解析 RPCN 服务器域名：" + util::to_wide(cfg.host);
            return false;
        }

        for (ADDRINFOA* a = addrs; a && GetTickCount64() < deadline; a = a->ai_next) {
            SOCKET s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (s == INVALID_SOCKET) continue;
            u_long nb = 1;
            ioctlsocket(s, FIONBIO, &nb);
            int rc = ::connect(s, a->ai_addr, (int)a->ai_addrlen);
            if (rc != 0 && WSAGetLastError() == WSAEWOULDBLOCK) {
                fd_set wfds, efds;
                FD_ZERO(&wfds); FD_SET(s, &wfds);
                efds = wfds;
                ULONGLONG now = GetTickCount64();
                ULONGLONG left = now < deadline ? (deadline - now) : 0;
                timeval tv{(long)(left / 1000), (long)(left % 1000) * 1000};
                if (select(0, nullptr, &wfds, &efds, &tv) > 0 && FD_ISSET(s, &wfds)) {
                    int so_err = 0, sl = sizeof(so_err);
                    if (!getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_err), &sl) && so_err == 0)
                        rc = 0;
                }
            }
            nb = 0;
            if (rc == 0 && ioctlsocket(s, FIONBIO, &nb) == 0) {
                sock = s;
                break;
            }
            closesocket(s);
        }
        freeaddrinfo(addrs);

        if (sock == INVALID_SOCKET) {
            err = L"无法连接 RPCN 服务器 " + util::to_wide(cfg.host + ":" + port_s) + L"（超时或拒绝连接）";
            return false;
        }

        // Schannel TLS 1.2 handshake
        SCHANNEL_CRED sc{};
        sc.dwVersion = SCHANNEL_CRED_VERSION;
        sc.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
        sc.dwFlags = SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO | SCH_CRED_MANUAL_CRED_VALIDATION;
        TimeStamp exp{};
        if (AcquireCredentialsHandleA(nullptr, const_cast<LPSTR>(UNISP_NAME_A), SECPKG_CRED_OUTBOUND,
                                      nullptr, &sc, nullptr, nullptr, &creds, &exp) != SEC_E_OK) {
            err = L"Schannel TLS 凭据初始化失败";
            return false;
        }
        have_creds = true;

        ULONG attrs = 0;
        const ULONG flags = ISC_REQ_STREAM | ISC_REQ_CONFIDENTIALITY | ISC_REQ_INTEGRITY | ISC_REQ_ALLOCATE_MEMORY;
        while (GetTickCount64() < deadline) {
            SecBuffer in[2] = {{(ULONG)cipher_size, SECBUFFER_TOKEN, cipher}, {0, SECBUFFER_EMPTY, nullptr}};
            SecBuffer out = {0, SECBUFFER_TOKEN, nullptr};
            SecBufferDesc in_desc = {SECBUFFER_VERSION, 2, in};
            SecBufferDesc out_desc = {SECBUFFER_VERSION, 1, &out};
            SECURITY_STATUS st = InitializeSecurityContextA(
                &creds, have_ctx ? &ctx : nullptr, const_cast<char*>(cfg.host.c_str()),
                flags, 0, SECURITY_NATIVE_DREP, have_ctx ? &in_desc : nullptr, 0,
                &ctx, &out_desc, &attrs, &exp);
            if (st == SEC_E_OK || st == SEC_I_CONTINUE_NEEDED) have_ctx = true;
            bool sent = !out.cbBuffer || socket_send(out.pvBuffer, out.cbBuffer, deadline);
            if (out.pvBuffer) FreeContextBuffer(out.pvBuffer);
            if (!sent) { err = L"TLS 握手发送数据失败"; return false; }

            if (st == SEC_E_INCOMPLETE_MESSAGE) {
                if (!tls_receive(deadline)) { err = L"TLS 握手接收中断"; return false; }
                continue;
            }
            if (st != SEC_E_OK && st != SEC_I_CONTINUE_NEEDED) {
                err = L"TLS 握手失败（服务器可能不支持 TLS 1.2）";
                return false;
            }
            keep_extra(in, 2);
            if (st == SEC_E_OK) {
                if (!verify_cert(cfg, err)) return false;
                SecPkgContext_StreamSizes sizes{};
                if (QueryContextAttributesA(&ctx, SECPKG_ATTR_STREAM_SIZES, &sizes) != SEC_E_OK ||
                    !sizes.cbMaximumMessage || sizes.cbMaximumMessage > sizeof(plain) ||
                    (uint64_t)sizes.cbHeader + sizes.cbTrailer + sizes.cbMaximumMessage > sizeof(cipher)) {
                    err = L"获取 TLS 流参数失败";
                    return false;
                }
                header_size = sizes.cbHeader;
                trailer_size = sizes.cbTrailer;
                message_size = sizes.cbMaximumMessage;

                // Read ServerInfo packet (protocol version check)
                unsigned char hdr[HEADER_SIZE], ver[4];
                if (!read_header(hdr, deadline) || hdr[0] != PKT_SERVER_INFO ||
                    get_le(hdr + 1, 2) != 0 || get_le(hdr + 7, 8) != 0 ||
                    get_le(hdr + 3, 4) != HEADER_SIZE + sizeof(ver) ||
                    !tls_read(ver, sizeof(ver), deadline)) {
                    err = L"服务器未返回有效的 RPCN 握手协议信息";
                    return false;
                }
                uint32_t actual = (uint32_t)get_le(ver, 4);
                if (actual != PROTOCOL_VERSION) {
                    err = L"RPCN 协议版本不匹配（服务器为 v" + std::to_wstring(actual) +
                          L"，客户端需要 v" + std::to_wstring(PROTOCOL_VERSION) + L"）";
                    return false;
                }
                return true;
            }
            if (!cipher_size && !tls_receive(deadline)) { err = L"TLS 握手超时"; return false; }
        }
        err = L"TLS 握手超时";
        return false;
    }

    bool tls_send(const void* bytes, size_t size, ULONGLONG deadline) {
        const unsigned char* data = static_cast<const unsigned char*>(bytes);
        unsigned char record[32768];
        while (size) {
            ULONG amt = size < message_size ? (ULONG)size : message_size;
            memcpy(record + header_size, data, amt);
            SecBuffer bufs[4] = {
                {header_size, SECBUFFER_STREAM_HEADER, record},
                {amt, SECBUFFER_DATA, record + header_size},
                {trailer_size, SECBUFFER_STREAM_TRAILER, record + header_size + amt},
                {0, SECBUFFER_EMPTY, nullptr}
            };
            SecBufferDesc desc = {SECBUFFER_VERSION, 4, bufs};
            if (EncryptMessage(&ctx, 0, &desc, 0) != SEC_E_OK ||
                !socket_send(record, bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer, deadline))
                return false;
            data += amt;
            size -= amt;
        }
        return true;
    }

    bool tls_read(void* bytes, size_t size, ULONGLONG deadline) {
        unsigned char* data = static_cast<unsigned char*>(bytes);
        while (size && GetTickCount64() < deadline) {
            if (plain_pos < plain_size) {
                size_t n = std::min(size, plain_size - plain_pos);
                memcpy(data, plain + plain_pos, n);
                plain_pos += n;
                data += n;
                size -= n;
                continue;
            }
            if (!cipher_size && !tls_receive(deadline)) return false;
            SecBuffer bufs[4] = {{(ULONG)cipher_size, SECBUFFER_DATA, cipher},
                                 {0, SECBUFFER_EMPTY, nullptr}, {0, SECBUFFER_EMPTY, nullptr}, {0, SECBUFFER_EMPTY, nullptr}};
            SecBufferDesc desc = {SECBUFFER_VERSION, 4, bufs};
            SECURITY_STATUS st = DecryptMessage(&ctx, &desc, 0, nullptr);
            if (st == SEC_E_INCOMPLETE_MESSAGE) {
                if (!tls_receive(deadline)) return false;
                continue;
            }
            if (st != SEC_E_OK) return false;
            plain_size = plain_pos = 0;
            for (unsigned i = 0; i < 4; i++) {
                if (bufs[i].BufferType == SECBUFFER_DATA && bufs[i].cbBuffer) {
                    plain_size = bufs[i].cbBuffer;
                    if (plain_size > sizeof(plain)) return false;
                    memcpy(plain, bufs[i].pvBuffer, plain_size);
                    break;
                }
            }
            keep_extra(bufs, 4);
        }
        return size == 0;
    }

    bool read_header(unsigned char hdr[HEADER_SIZE], ULONGLONG deadline) {
        if (!tls_read(hdr, HEADER_SIZE, deadline)) return false;
        uint64_t len = get_le(hdr + 3, 4);
        return len >= HEADER_SIZE && len <= HEADER_SIZE + BODY_MAX;
    }

    bool discard(size_t len, ULONGLONG deadline) {
        unsigned char tmp[4096];
        while (len) {
            size_t n = std::min(len, sizeof(tmp));
            if (!tls_read(tmp, n, deadline)) return false;
            len -= n;
        }
        return true;
    }

    bool request(uint16_t cmd, const std::vector<uint8_t>& body, std::vector<uint8_t>& reply, std::wstring& err) {
        unsigned char pkt[HEADER_SIZE];
        uint64_t id = ++req_id;
        pkt[0] = PKT_REQUEST;
        put_le(pkt + 1, cmd, 2);
        put_le(pkt + 3, HEADER_SIZE + body.size(), 4);
        put_le(pkt + 7, id, 8);
        ULONGLONG deadline = GetTickCount64() + IO_TIMEOUT_MS;
        if (!tls_send(pkt, sizeof(pkt), deadline) || (!body.empty() && !tls_send(body.data(), body.size(), deadline))) {
            err = L"发送 RPCN 请求失败";
            return false;
        }
        while (read_header(pkt, deadline)) {
            size_t n = (size_t)get_le(pkt + 3, 4) - HEADER_SIZE;
            if (pkt[0] == PKT_NOTIFICATION) {
                if (!discard(n, deadline)) { err = L"读取通知数据时连接中断"; return false; }
                continue;
            }
            if (pkt[0] != PKT_REPLY || get_le(pkt + 1, 2) != cmd || get_le(pkt + 7, 8) != id || n == 0) {
                err = L"收到非预期的 RPCN 响应数据包";
                return false;
            }
            reply.resize(n);
            if (!tls_read(reply.data(), n, deadline)) {
                err = L"接收 RPCN 响应超时或中断";
                return false;
            }
            return true;
        }
        err = L"等待 RPCN 服务器响应超时";
        return false;
    }
};

inline void append_cstr(std::vector<uint8_t>& buf, const std::string& s) {
    buf.insert(buf.end(), s.begin(), s.end());
    buf.push_back(0);
}

inline bool read_cstr(const std::vector<uint8_t>& buf, size_t& pos, std::string& out) {
    if (pos >= buf.size()) return false;
    const void* z = memchr(buf.data() + pos, 0, buf.size() - pos);
    if (!z) return false;
    size_t len = (size_t)(static_cast<const uint8_t*>(z) - (buf.data() + pos));
    out.assign(reinterpret_cast<const char*>(buf.data() + pos), len);
    pos += len + 1;
    return true;
}

} // namespace detail

// ==================== Input Validation (matching RPCS3 & RPCN server rules) ====================
inline bool validate_username(const std::string& u, std::wstring& err) {
    if (u.size() < 3 || u.size() > 16) {
        err = L"用户名长度须为 3–16 个字符";
        return false;
    }
    for (char c : u) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) {
            err = L"用户名仅允许字母 (a-z, A-Z)、数字 (0-9)、连字符 (-) 与下划线 (_)";
            return false;
        }
    }
    return true;
}

inline bool validate_email(const std::string& e, std::wstring& err) {
    if (e.empty() || e.find(' ') != std::string::npos || e.find('\t') != std::string::npos) {
        err = L"请输入有效的电子邮箱地址（不能包含空格）";
        return false;
    }
    size_t at = e.find('@');
    size_t dot = (at != std::string::npos) ? e.find('.', at + 1) : std::string::npos;
    if (at == std::string::npos || at == 0 || dot == std::string::npos || dot <= at + 1 || dot + 1 >= e.size()) {
        err = L"电子邮箱格式无效（示例：name@example.com）";
        return false;
    }
    return true;
}

inline std::wstring error_to_text(uint8_t code, CommandType cmd) {
    switch (code) {
    case ERR_NO_ERROR: return L"成功";
    case ERR_MALFORMED: return L"请求格式异常 (Malformed)";
    case ERR_INVALID:
        if (cmd == CMD_SEND_TOKEN) return L"该服务器未开启邮箱验证，无需验证 Token";
        if (cmd == CMD_SEND_RESET_TOKEN || cmd == CMD_RESET_PASSWORD) return L"该服务器未开启邮箱验证，不支持在线找回/重置密码";
        return L"当前状态不允许该操作 (Invalid)";
    case ERR_INVALID_INPUT: return L"输入参数不符合服务器规则 (InvalidInput)";
    case ERR_TOO_SOON: return L"操作过于频繁：同一账号每 24 小时仅可请求一次邮件令牌";
    case ERR_LOGIN_ERROR:
        if (cmd == CMD_SEND_TOKEN) return L"用户名或密码不正确";
        if (cmd == CMD_SEND_RESET_TOKEN) return L"用户名与注册邮箱不匹配";
        if (cmd == CMD_RESET_PASSWORD) return L"用户名或重置令牌 (Reset Token) 无效";
        return L"登录失败：请检查用户名、密码与 Token";
    case ERR_LOGIN_ALREADY_LOGGED_IN: return L"该账号当前已在线（请先关闭游戏或其他客户端后再试）";
    case ERR_LOGIN_INVALID_USERNAME: return L"用户名不存在或格式无效";
    case ERR_LOGIN_INVALID_PASSWORD: return L"密码错误";
    case ERR_LOGIN_INVALID_TOKEN: return L"邮箱验证 Token 无效（请检查邮件或重发 Token）";
    case ERR_CREATION_ERROR: return L"服务器注册失败 (CreationError)";
    case ERR_CREATION_EXISTING_USERNAME: return L"该用户名已被注册，请更换其他用户名";
    case ERR_CREATION_BANNED_EMAIL: return L"该邮箱服务商已被服务器禁止注册，请更换邮箱";
    case ERR_CREATION_EXISTING_EMAIL: return L"该邮箱已绑定其他 RPCN 账号";
    case ERR_DB_FAIL: return L"RPCN 服务器数据库错误 (DbFail)";
    case ERR_EMAIL_FAIL: return L"服务器发送验证邮件失败 (EmailFail)";
    case ERR_NOT_FOUND: return L"目标账号不存在 (NotFound)";
    case ERR_UNSUPPORTED: return L"服务器不支持此功能 (Unsupported)";
    default: return L"服务器返回错误码 " + std::to_wstring(code);
    }
}

// ==================== High-level Synchronous Operations (call from worker thread) ====================

// 1. Login check: connects via TLS 1.2, sends Login (cmd=0), then sends Terminate (cmd=1) to release session cleanly.
inline OpResult test_login(const ServerConfig& cfg, const std::string& npid,
                           const std::string& plaintext_password, const std::string& token) {
    OpResult res;
    if (npid.empty()) { res.message = L"请先填写 RPCN 账号 (NpId)"; return res; }
    if (plaintext_password.empty()) { res.message = L"请先填写 RPCN 密码 (Password)"; return res; }

    std::string derived = detail::derive_password(plaintext_password);
    detail::TlsSession s;
    std::wstring err;
    if (!s.connect_and_handshake(cfg, err)) {
        res.message = err;
        return res;
    }

    std::vector<uint8_t> body;
    detail::append_cstr(body, npid);
    detail::append_cstr(body, derived);
    detail::append_cstr(body, token);

    std::vector<uint8_t> reply;
    if (!s.request(CMD_LOGIN, body, reply, err)) {
        SecureZeroMemory(body.data(), body.size());
        res.message = err;
        return res;
    }
    SecureZeroMemory(body.data(), body.size());

    res.rpcn_err = reply[0];
    if (res.rpcn_err != ERR_NO_ERROR) {
        res.message = L"登录检查失败：" + error_to_text(res.rpcn_err, CMD_LOGIN);
        return res;
    }

    size_t pos = 1;
    std::string online_name, avatar;
    if (detail::read_cstr(reply, pos, online_name) && detail::read_cstr(reply, pos, avatar) && reply.size() - pos >= 8) {
        res.online_name = online_name;
        res.user_id = (int64_t)detail::get_le(reply.data() + pos, 8);
    }

    // Release session immediately so launching game.exe right away won't hit LoginAlreadyLoggedIn
    std::vector<uint8_t> empty_body, term_reply;
    std::wstring term_err;
    s.request(CMD_TERMINATE, empty_body, term_reply, term_err);

    res.ok = true;
    res.message = L"登录验证通过！账号 " + util::to_wide(npid) +
                  (res.online_name.empty() ? L"" : (L"（在线名：" + util::to_wide(res.online_name) + L"）")) +
                  L" 可正常联机。";
    return res;
}

// 2. Account registration (Create, cmd=2)
inline OpResult create_account(const ServerConfig& cfg, const std::string& npid,
                               const std::string& plaintext_password, const std::string& email) {
    OpResult res;
    std::wstring err;
    if (!validate_username(npid, err)) { res.message = err; return res; }
    if (plaintext_password.empty()) { res.message = L"密码不能为空"; return res; }
    if (!validate_email(email, err)) { res.message = err; return res; }

    std::string derived = detail::derive_password(plaintext_password);
    detail::TlsSession s;
    if (!s.connect_and_handshake(cfg, err)) {
        res.message = err;
        return res;
    }

    std::vector<uint8_t> body;
    detail::append_cstr(body, npid);
    detail::append_cstr(body, derived);
    detail::append_cstr(body, npid); // online_name = username (matches RPCS3)
    detail::append_cstr(body, DEFAULT_AVATAR_URL);
    detail::append_cstr(body, email);

    std::vector<uint8_t> reply;
    if (!s.request(CMD_CREATE, body, reply, err)) {
        SecureZeroMemory(body.data(), body.size());
        res.message = err;
        return res;
    }
    SecureZeroMemory(body.data(), body.size());

    res.rpcn_err = reply[0];
    if (res.rpcn_err != ERR_NO_ERROR) {
        res.message = L"注册失败：" + error_to_text(res.rpcn_err, CMD_CREATE);
        return res;
    }

    res.ok = true;
    res.message = L"账号注册成功！已自动将账号与密码写入 config.ini；请查收邮箱中的验证 Token 并填入 [RPCN 设置 → RPCN Token]（若服务器无需邮箱验证可直接登录）。";
    return res;
}

// 3. Resend verification token (SendToken, cmd=4)
inline OpResult resend_token(const ServerConfig& cfg, const std::string& npid,
                             const std::string& plaintext_password) {
    OpResult res;
    if (npid.empty() || plaintext_password.empty()) {
        res.message = L"请先在 [RPCN 设置] 中填写账号 (NpId) 和密码 (Password)";
        return res;
    }
    std::string derived = detail::derive_password(plaintext_password);
    detail::TlsSession s;
    std::wstring err;
    if (!s.connect_and_handshake(cfg, err)) {
        res.message = err;
        return res;
    }

    std::vector<uint8_t> body;
    detail::append_cstr(body, npid);
    detail::append_cstr(body, derived);

    std::vector<uint8_t> reply;
    if (!s.request(CMD_SEND_TOKEN, body, reply, err)) {
        SecureZeroMemory(body.data(), body.size());
        res.message = err;
        return res;
    }
    SecureZeroMemory(body.data(), body.size());

    res.rpcn_err = reply[0];
    if (res.rpcn_err != ERR_NO_ERROR) {
        res.message = L"重发 Token 失败：" + error_to_text(res.rpcn_err, CMD_SEND_TOKEN);
        return res;
    }
    res.ok = true;
    res.message = L"验证 Token 已重新发送至该账号绑定的邮箱，请注意查收（含垃圾邮件箱）。";
    return res;
}

// 4. Password recovery step 1: request reset token via email (SendResetToken, cmd=5)
inline OpResult send_reset_token(const ServerConfig& cfg, const std::string& npid, const std::string& email) {
    OpResult res;
    std::wstring err;
    if (npid.empty()) { res.message = L"请填写需要找回密码的用户名 (NpId)"; return res; }
    if (!validate_email(email, err)) { res.message = err; return res; }

    detail::TlsSession s;
    if (!s.connect_and_handshake(cfg, err)) {
        res.message = err;
        return res;
    }

    std::vector<uint8_t> body;
    detail::append_cstr(body, npid);
    detail::append_cstr(body, email);

    std::vector<uint8_t> reply;
    if (!s.request(CMD_SEND_RESET_TOKEN, body, reply, err)) {
        res.message = err;
        return res;
    }
    res.rpcn_err = reply[0];
    if (res.rpcn_err != ERR_NO_ERROR) {
        res.message = L"发送重置令牌失败：" + error_to_text(res.rpcn_err, CMD_SEND_RESET_TOKEN);
        return res;
    }
    res.ok = true;
    res.message = L"密码重置令牌已发送至邮箱！请将邮件中的重置令牌填入下方 [重置令牌] 并设置新密码。";
    return res;
}

// 5. Password recovery step 2: apply new password with reset token (ResetPassword, cmd=6)
inline OpResult reset_password(const ServerConfig& cfg, const std::string& npid,
                               const std::string& reset_token, const std::string& new_plaintext_password) {
    OpResult res;
    std::wstring err;
    if (npid.empty()) { res.message = L"请填写用户名 (NpId)"; return res; }
    if (reset_token.empty()) { res.message = L"请填写邮件收到的重置令牌 (Reset Token)"; return res; }
    if (new_plaintext_password.empty()) { res.message = L"请填写新密码"; return res; }

    std::string derived = detail::derive_password(new_plaintext_password);
    detail::TlsSession s;
    if (!s.connect_and_handshake(cfg, err)) {
        res.message = err;
        return res;
    }

    std::vector<uint8_t> body;
    detail::append_cstr(body, npid);
    detail::append_cstr(body, reset_token);
    detail::append_cstr(body, derived);

    std::vector<uint8_t> reply;
    if (!s.request(CMD_RESET_PASSWORD, body, reply, err)) {
        SecureZeroMemory(body.data(), body.size());
        res.message = err;
        return res;
    }
    SecureZeroMemory(body.data(), body.size());

    res.rpcn_err = reply[0];
    if (res.rpcn_err != ERR_NO_ERROR) {
        res.message = L"重置密码失败：" + error_to_text(res.rpcn_err, CMD_RESET_PASSWORD);
        return res;
    }
    res.ok = true;
    res.message = L"密码重置成功！已自动将新密码同步保存到 config.ini。";
    return res;
}

} // namespace oel::rpcn
