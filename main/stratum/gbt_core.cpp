#include "gbt_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

namespace gbt {

// ---------------------------------------------------------------- memory

void *alloc(size_t n)
{
#ifdef ESP_PLATFORM
    return heap_caps_malloc(n ? n : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return malloc(n ? n : 1);
#endif
}

void *realloc_(void *p, size_t n)
{
#ifdef ESP_PLATFORM
    return heap_caps_realloc(p, n ? n : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return realloc(p, n ? n : 1);
#endif
}

void free_(void *p)
{
#ifdef ESP_PLATFORM
    heap_caps_free(p);
#else
    free(p);
#endif
}

// ---------------------------------------------------------------- SHA-256

namespace {
const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void block(uint32_t h[8], const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t) p[4 * i] << 24 | (uint32_t) p[4 * i + 1] << 16 | (uint32_t) p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = hh + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}
} // namespace

void sha256(const uint8_t *data, size_t len, uint8_t out[32])
{
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    size_t i = 0;
    for (; i + 64 <= len; i += 64) block(h, data + i);
    uint8_t tail[128] = {0};
    size_t r = len - i;
    memcpy(tail, data + i, r);
    tail[r] = 0x80;
    size_t tl = (r + 9 <= 64) ? 64 : 128;
    uint64_t bitlen = (uint64_t) len * 8;
    for (int k = 0; k < 8; k++) tail[tl - 1 - k] = (uint8_t) (bitlen >> (8 * k));
    block(h, tail);
    if (tl == 128) block(h, tail + 64);
    for (int k = 0; k < 8; k++) {
        out[4 * k] = h[k] >> 24; out[4 * k + 1] = h[k] >> 16; out[4 * k + 2] = h[k] >> 8; out[4 * k + 3] = h[k];
    }
}

void sha256d(const uint8_t *data, size_t len, uint8_t out[32])
{
    uint8_t t[32];
    sha256(data, len, t);
    sha256(t, 32, out);
}

// ---------------------------------------------------------------- hex, base64

static int hexDigit(uint8_t c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string toHex(const uint8_t *b, size_t n)
{
    static const char H[] = "0123456789abcdef";
    std::string s;
    s.resize(2 * n);
    for (size_t i = 0; i < n; i++) {
        s[2 * i] = H[b[i] >> 4];
        s[2 * i + 1] = H[b[i] & 15];
    }
    return s;
}

bool fromHex(const char *s, size_t n, std::vector<uint8_t> &out)
{
    if (n % 2) return false;
    out.clear();
    out.reserve(n / 2);
    for (size_t i = 0; i < n; i += 2) {
        int h = hexDigit(s[i]), l = hexDigit(s[i + 1]);
        if (h < 0 || l < 0) return false;
        out.push_back((uint8_t) (h << 4 | l));
    }
    return true;
}

bool hashInternal(const char *s, size_t n, Hash &out)
{
    if (n != 64) return false;
    for (size_t i = 0; i < 32; i++) {
        int h = hexDigit(s[2 * i]), l = hexDigit(s[2 * i + 1]);
        if (h < 0 || l < 0) return false;
        out[31 - i] = (uint8_t) (h << 4 | l);
    }
    return true;
}

std::string basicAuth(const std::string &c)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out = "Basic ";
    for (size_t i = 0; i < c.size(); i += 3) {
        size_t m = c.size() - i < 3 ? c.size() - i : 3;
        uint32_t n = (uint8_t) c[i] << 16 | (m > 1 ? (uint8_t) c[i + 1] : 0) << 8 | (m > 2 ? (uint8_t) c[i + 2] : 0);
        for (size_t k = 0; k < 4; k++) out += k <= m ? T[(n >> (18 - 6 * k)) & 63] : '=';
    }
    return out;
}

// ---------------------------------------------------------------- addresses

namespace {
const char *CHARSET = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";

uint32_t polymod(const std::vector<uint8_t> &v)
{
    static const uint32_t G[5] = {0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3};
    uint32_t chk = 1;
    for (uint8_t x : v) {
        uint8_t top = chk >> 25;
        chk = (chk & 0x1ffffff) << 5 ^ x;
        for (int i = 0; i < 5; i++) if ((top >> i) & 1) chk ^= G[i];
    }
    return chk;
}

// segwit address -> (version, program); false if not valid for bc / tb / bcrt
bool segwitDecode(const std::string &addr, int &version, std::vector<uint8_t> &program)
{
    if (addr.size() < 8 || addr.size() > 90) return false;
    bool lower = false, upper = false;
    std::string a;
    for (char c : addr) {
        if (c < 33 || c > 126) return false;
        if (c >= 'a' && c <= 'z') lower = true;
        if (c >= 'A' && c <= 'Z') { upper = true; c = c - 'A' + 'a'; }
        a += c;
    }
    if (lower && upper) return false;
    size_t sep = a.rfind('1');
    if (sep == std::string::npos || sep < 1 || sep + 7 > a.size()) return false;
    std::string hrp = a.substr(0, sep);
    if (hrp != "bc" && hrp != "tb" && hrp != "bcrt") return false;
    std::vector<uint8_t> data;
    for (size_t i = sep + 1; i < a.size(); i++) {
        const char *p = strchr(CHARSET, a[i]);
        if (!p) return false;
        data.push_back((uint8_t) (p - CHARSET));
    }
    std::vector<uint8_t> v;
    for (char c : hrp) v.push_back(c >> 5);
    v.push_back(0);
    for (char c : hrp) v.push_back(c & 31);
    v.insert(v.end(), data.begin(), data.end());
    uint32_t pm = polymod(v);
    if (data.empty()) return false;
    version = data[0];
    if (version > 16) return false;
    // BIP 350: v0 uses bech32, v1+ bech32m
    if (pm != (version == 0 ? 1u : 0x2bc830a3u)) return false;
    // 5-bit groups (after the version, before the 6 checksum chars) to bytes
    program.clear();
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 1; i + 6 < data.size(); i++) {
        acc = acc << 5 | data[i];
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            program.push_back((uint8_t) (acc >> bits));
        }
    }
    if (bits >= 5 || (acc & ((1u << bits) - 1))) return false; // padding must be zero and short
    if (program.size() < 2 || program.size() > 40) return false;
    if (version == 0 && program.size() != 20 && program.size() != 32) return false;
    return true;
}

bool base58Decode(const std::string &s, std::vector<uint8_t> &out)
{
    static const char *A = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
    std::vector<uint8_t> b(s.size() * 733 / 1000 + 1, 0);
    size_t zeros = 0;
    while (zeros < s.size() && s[zeros] == '1') zeros++;
    for (char c : s) {
        const char *p = strchr(A, c);
        if (!p || !c) return false;
        int carry = (int) (p - A);
        for (auto it = b.rbegin(); it != b.rend(); ++it) {
            carry += 58 * *it;
            *it = carry & 0xff;
            carry >>= 8;
        }
        if (carry) return false;
    }
    size_t i = 0;
    while (i < b.size() && b[i] == 0) i++;
    out.assign(zeros, 0);
    out.insert(out.end(), b.begin() + i, b.end());
    return true;
}
} // namespace

std::vector<uint8_t> payoutScript(const std::string &addr)
{
    int version = 0;
    std::vector<uint8_t> prog;
    if (segwitDecode(addr, version, prog)) {
        std::vector<uint8_t> s;
        s.push_back(version == 0 ? 0x00 : (uint8_t) (0x50 + version));
        s.push_back((uint8_t) prog.size());
        s.insert(s.end(), prog.begin(), prog.end());
        return s;
    }
    std::vector<uint8_t> raw;
    if (!base58Decode(addr, raw) || raw.size() != 25) return {};
    uint8_t chk[32];
    sha256d(raw.data(), 21, chk);
    if (memcmp(chk, raw.data() + 21, 4) != 0) return {};
    std::vector<uint8_t> s;
    if (raw[0] == 0x00 || raw[0] == 0x6f) { // P2PKH
        s = {0x76, 0xa9, 0x14};
        s.insert(s.end(), raw.begin() + 1, raw.begin() + 21);
        s.push_back(0x88);
        s.push_back(0xac);
    } else if (raw[0] == 0x05 || raw[0] == 0xc4) { // P2SH
        s = {0xa9, 0x14};
        s.insert(s.end(), raw.begin() + 1, raw.begin() + 21);
        s.push_back(0x87);
    }
    return s;
}

std::string payoutAddress(const std::string &user)
{
    size_t dot = user.find('.');
    return dot == std::string::npos ? user : user.substr(0, dot);
}

// ---------------------------------------------------------------- template

Template::~Template()
{
    free_(m_recs);
    free_(m_data);
}

uint64_t Template::fees() const
{
    uint64_t s = subsidy(height);
    return coinbaseValue > s ? coinbaseValue - s : 0;
}

bool Template::reserveData(size_t n)
{
    if (n <= m_dataCap) return true;
    uint8_t *p = (uint8_t *) realloc_(m_data, n);
    if (!p) return false;
    m_data = p;
    m_dataCap = n;
    return true;
}

bool Template::pushByte(uint8_t b)
{
    if (m_dataLen == m_dataCap) {
        // the reader reserves the answer's size up front; this is the fallback
        size_t want = m_dataCap ? m_dataCap + m_dataCap / 4 + 4096 : 64 * 1024;
        if (!reserveData(want)) return false;
    }
    m_data[m_dataLen++] = b;
    return true;
}

bool Template::beginTx()
{
    if (m_n == m_cap) {
        size_t cap = m_cap ? m_cap * 2 : 256;
        TxRec *r = (TxRec *) realloc_(m_recs, cap * sizeof(TxRec));
        if (!r) return false;
        m_recs = r;
        m_cap = cap;
    }
    m_recs[m_n] = TxRec{Hash{}, (uint32_t) m_dataLen, 0};
    m_open = true;
    return true;
}

void Template::setTxid(const Hash &h)
{
    if (m_open) m_recs[m_n].txid = h;
}

void Template::endTx()
{
    if (!m_open) return;
    m_recs[m_n].len = (uint32_t) (m_dataLen - m_recs[m_n].off);
    m_n++;
    m_open = false;
}

bool Template::addTx(const Hash &txid, const uint8_t *bytes, size_t n)
{
    if (!beginTx()) return false;
    setTxid(txid);
    for (size_t i = 0; i < n; i++) {
        if (!pushByte(bytes[i])) return false;
    }
    endTx();
    return true;
}

uint64_t subsidy(uint32_t height, uint32_t halvingInterval)
{
    uint32_t halvings = height / halvingInterval;
    return halvings >= 64 ? 0 : (5000000000ULL >> halvings);
}

std::vector<uint8_t> heightPush(uint32_t height)
{
    if (height == 0) return {0x00};
    if (height <= 16) return {(uint8_t) (0x50 + height)};
    std::vector<uint8_t> n;
    for (uint32_t h = height; h; h >>= 8) n.push_back((uint8_t) h);
    if (n.back() & 0x80) n.push_back(0);
    std::vector<uint8_t> out{(uint8_t) n.size()};
    out.insert(out.end(), n.begin(), n.end());
    return out;
}

void varint(uint64_t n, std::vector<uint8_t> &out)
{
    auto le = [&](uint64_t v, int bytes) {
        for (int i = 0; i < bytes; i++) out.push_back((uint8_t) (v >> (8 * i)));
    };
    if (n <= 0xfc) out.push_back((uint8_t) n);
    else if (n <= 0xffff) { out.push_back(0xfd); le(n, 2); }
    else if (n <= 0xffffffffULL) { out.push_back(0xfe); le(n, 4); }
    else { out.push_back(0xff); le(n, 8); }
}

// ---------------------------------------------------------------- coinbase

bool Coinbase::build(const Template &t, const std::vector<uint8_t> &payout, const uint8_t *tag, size_t tagLen,
                     size_t enLen)
{
    std::vector<uint8_t> scriptSig = heightPush(t.height);
    if (tagLen) {
        if (tagLen > 75) return false;
        // a push, so the tag stays data in any client's view
        scriptSig.push_back((uint8_t) tagLen);
        scriptSig.insert(scriptSig.end(), tag, tag + tagLen);
    }
    size_t scriptSigLen = scriptSig.size() + enLen;
    if (scriptSigLen > 100) return false;

    prefix.clear();
    for (int i = 0; i < 4; i++) prefix.push_back(i == 0 ? 1 : 0); // version 1
    prefix.push_back(1);                                           // one input: the null prevout
    prefix.insert(prefix.end(), 32, 0);
    prefix.insert(prefix.end(), 4, 0xff);
    varint(scriptSigLen, prefix);
    prefix.insert(prefix.end(), scriptSig.begin(), scriptSig.end());

    suffix.clear();
    suffix.insert(suffix.end(), 4, 0xff); // sequence
    varint(1 + (t.hasCommitment ? 1 : 0), suffix);
    for (int i = 0; i < 8; i++) suffix.push_back((uint8_t) (t.coinbaseValue >> (8 * i)));
    varint(payout.size(), suffix);
    suffix.insert(suffix.end(), payout.begin(), payout.end());
    if (t.hasCommitment) {
        suffix.insert(suffix.end(), 8, 0);
        varint(t.commitment.size(), suffix);
        suffix.insert(suffix.end(), t.commitment.begin(), t.commitment.end());
    }
    suffix.insert(suffix.end(), 4, 0); // locktime
    extranonceLen = enLen;
    return true;
}

std::vector<uint8_t> Coinbase::tx(const uint8_t *en) const
{
    std::vector<uint8_t> out(prefix);
    out.insert(out.end(), en, en + extranonceLen);
    out.insert(out.end(), suffix.begin(), suffix.end());
    return out;
}

std::vector<uint8_t> Coinbase::txWithWitness(const uint8_t *en) const
{
    std::vector<uint8_t> t = tx(en);
    std::vector<uint8_t> out(t.begin(), t.begin() + 4);
    out.push_back(0x00); // marker
    out.push_back(0x01); // flag
    out.insert(out.end(), t.begin() + 4, t.end() - 4);
    out.push_back(0x01); // one witness item
    out.push_back(0x20); // of 32 bytes: the witness reserved value
    out.insert(out.end(), 32, 0);
    out.insert(out.end(), t.end() - 4, t.end()); // locktime
    return out;
}

// ---------------------------------------------------------------- merkle, header

bool merkleBranches(const Template &t, std::vector<Hash> &out)
{
    out.clear();
    size_t n = t.txCount();
    if (!n) return true;
    // the working level in PSRAM: 32 bytes per transaction (~200 KB on mainnet)
    Hash *level = (Hash *) alloc(n * sizeof(Hash));
    if (!level) return false;
    for (size_t i = 0; i < n; i++) level[i] = t.tx(i).txid;
    uint8_t pair[64];
    while (n) {
        out.push_back(level[0]);
        // pair the rest after the sibling; an odd count repeats the last
        size_t rest = n - 1, m = 0;
        for (size_t i = 0; i < rest; i += 2) {
            const Hash &a = level[1 + i];
            const Hash &b = (i + 1 < rest) ? level[2 + i] : level[1 + i];
            memcpy(pair, a.data(), 32);
            memcpy(pair + 32, b.data(), 32);
            sha256d(pair, 64, level[m].data());
            m++;
        }
        n = m;
    }
    free_(level);
    return true;
}

Hash merkleRoot(const std::vector<uint8_t> &coinbaseTx, const std::vector<Hash> &branches)
{
    Hash r;
    sha256d(coinbaseTx.data(), coinbaseTx.size(), r.data());
    uint8_t pair[64];
    for (const Hash &b : branches) {
        memcpy(pair, r.data(), 32);
        memcpy(pair + 32, b.data(), 32);
        sha256d(pair, 64, r.data());
    }
    return r;
}

static void le32(uint8_t *p, uint32_t v)
{
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

void header(const Template &t, const Hash &root, uint32_t version, uint32_t ntime, uint32_t nonce, uint8_t h[80])
{
    le32(h, version);
    memcpy(h + 4, t.prevHash.data(), 32);
    memcpy(h + 36, root.data(), 32);
    le32(h + 68, ntime);
    le32(h + 72, t.bits);
    le32(h + 76, nonce);
}

Hash target(uint32_t bits)
{
    Hash t{};
    uint32_t exp = bits >> 24, mant = bits & 0x007fffff;
    for (uint32_t i = 0; i < 3; i++) {
        if (exp + i >= 3) {
            uint32_t pos = exp + i - 3;
            if (pos < 32) t[pos] = (uint8_t) (mant >> (8 * i));
        }
    }
    return t;
}

bool meetsTarget(const Hash &hash, const Hash &target)
{
    for (int i = 31; i >= 0; i--) {
        if (hash[i] != target[i]) return hash[i] < target[i];
    }
    return true;
}

double networkDifficulty(uint32_t bits)
{
    // difficulty 1 target (0x1d00ffff) over this target
    uint32_t exp = bits >> 24, mant = bits & 0x007fffff;
    if (!mant) return 0;
    double d = (double) 0x00ffff / (double) mant;
    int shift = 8 * (0x1d - (int) exp);
    while (shift > 0) { d *= 256.0; shift -= 8; }
    while (shift < 0) { d /= 256.0; shift += 8; }
    return d;
}

// ---------------------------------------------------------------- work

bool Work::init(std::unique_ptr<Template> t, const std::vector<uint8_t> &payout, const uint8_t *tag, size_t tagLen,
                const std::vector<uint8_t> &en1, size_t en2Len)
{
    if (!coinbase.build(*t, payout, tag, tagLen, en1.size() + en2Len)) return false;
    if (!merkleBranches(*t, branches)) return false;
    extranonce1 = en1;
    tpl = std::move(t);
    return true;
}

bool Work::solve(const char *en2Hex, uint32_t ntime, uint32_t nonce, uint32_t version, Hash &hash, bool &isBlock,
                 std::vector<uint8_t> &head) const
{
    std::vector<uint8_t> en2;
    if (!en2Hex || !fromHex(en2Hex, strlen(en2Hex), en2)) return false;
    std::vector<uint8_t> en(extranonce1);
    en.insert(en.end(), en2.begin(), en2.end());
    if (en.size() != coinbase.extranonceLen) return false;
    Hash root = merkleRoot(coinbase.tx(en.data()), branches);
    uint8_t h[80];
    header(*tpl, root, version, ntime, nonce, h);
    sha256d(h, 80, hash.data());
    isBlock = meetsTarget(hash, target(tpl->bits));
    head.clear();
    if (isBlock) {
        head.assign(h, h + 80);
        varint(1 + tpl->txCount(), head);
        std::vector<uint8_t> cb = tpl->hasCommitment ? coinbase.txWithWitness(en.data()) : coinbase.tx(en.data());
        head.insert(head.end(), cb.begin(), cb.end());
    }
    return true;
}

std::string Work::coinb1Hex() const { return toHex(coinbase.prefix.data(), coinbase.prefix.size()); }
std::string Work::coinb2Hex() const { return toHex(coinbase.suffix.data(), coinbase.suffix.size()); }

void Work::prevHashStratum(uint8_t out[32]) const
{
    // Stratum's prevhash is the internal-order hash with each 32-bit word byte-swapped;
    // the V1 parser keeps exactly those bytes (hex2bin of the notify field)
    for (int w = 0; w < 8; w++) {
        for (int b = 0; b < 4; b++) out[4 * w + b] = tpl->prevHash[4 * w + 3 - b];
    }
}

std::unique_ptr<Template> emptyTemplate(uint32_t version, uint32_t curtime, const Hash &tip, uint32_t height,
                                        uint32_t bits, uint32_t halvingInterval)
{
    std::unique_ptr<Template> t(new Template());
    t->version = version;
    t->prevHash = tip;
    t->bits = bits;
    t->curtime = curtime;
    t->height = height;
    t->coinbaseValue = subsidy(height, halvingInterval);
    t->hasCommitment = false;
    return t;
}

// ---------------------------------------------------------------- streaming parser

static const uint8_t HAVE_VERSION = 1, HAVE_PREV = 2, HAVE_BITS = 4, HAVE_TIME = 8, HAVE_HEIGHT = 16, HAVE_VALUE = 32,
                     HAVE_ALL = 63;
static const size_t MAX_SHORT = 256; // a short string or number longer than this is not one we keep

bool Parser::fail(Err e, const char *what)
{
    if (m_err == Err::None) {
        m_err = e;
        m_msg = what;
    }
    return false;
}

Parser::Field Parser::member(const std::string &k) const
{
    switch (place()) {
    case Place::Root:
        if (k == "result") return Field::ResultSlot;
        if (k == "error") return Field::ErrorSlot;
        break;
    case Place::Result:
        if (k == "version") return Field::Version;
        if (k == "previousblockhash") return Field::PrevHash;
        if (k == "bits") return Field::Bits;
        if (k == "curtime") return Field::Curtime;
        if (k == "height") return Field::Height;
        if (k == "coinbasevalue") return Field::CoinbaseValue;
        if (k == "default_witness_commitment") return Field::Commitment;
        if (k == "transactions") return Field::TxsSlot;
        break;
    case Place::Tx:
        if (k == "txid") return Field::Txid;
        if (k == "data") return Field::Data;
        break;
    case Place::ErrorObj:
        if (k == "message") return Field::ErrorMessage;
        break;
    default:
        break;
    }
    return Field::None;
}

bool Parser::open(bool object)
{
    Place p;
    if (m_stack.empty()) {
        if (!object) return fail(Err::Syntax, "not an object");
        p = Place::Root;
    } else if (m_field == Field::ResultSlot && object) {
        p = Place::Result;
    } else if (m_field == Field::ErrorSlot && object) {
        p = Place::ErrorObj;
    } else if (m_field == Field::TxsSlot && !object) {
        p = Place::Txs;
    } else if (object && place() == Place::Txs) {
        p = Place::Tx; // the elements of `transactions`
    } else {
        p = Place::Other;
    }
    if (p == Place::ErrorObj) m_rpcError = true;
    if (p == Place::Tx) {
        if (!m_tpl.beginTx()) return fail(Err::Memory, "out of memory (transactions)");
        m_txHave = 0;
    }
    m_stack.push_back(Frame{p, object});
    m_state = object ? State::Key : State::Value;
    m_field = Field::None;
    return true;
}

bool Parser::close(bool object)
{
    if (m_stack.empty()) return fail(Err::Syntax, "unbalanced");
    Frame f = m_stack.back();
    m_stack.pop_back();
    if (f.object != object) return fail(Err::Syntax, "mismatched bracket");
    if (f.place == Place::Tx) {
        if (m_txHave != 3) return fail(Err::Field, "transaction");
        m_tpl.endTx();
    }
    m_state = m_stack.empty() ? State::Done : State::After;
    return true;
}

bool Parser::stringDone()
{
    std::string s;
    s.swap(m_buf);
    switch (m_field) {
    case Field::PrevHash:
        if (!hashInternal(s.data(), s.size(), m_tpl.prevHash)) return fail(Err::Field, "previousblockhash");
        m_have |= HAVE_PREV;
        break;
    case Field::Bits: {
        char *end = nullptr;
        unsigned long b = strtoul(s.c_str(), &end, 16);
        if (s.empty() || !end || *end) return fail(Err::Field, "bits");
        m_tpl.bits = (uint32_t) b;
        m_have |= HAVE_BITS;
        break;
    }
    case Field::Commitment:
        if (!fromHex(s.data(), s.size(), m_tpl.commitment)) return fail(Err::Field, "default_witness_commitment");
        m_tpl.hasCommitment = true;
        break;
    case Field::Txid: {
        Hash h;
        if (!hashInternal(s.data(), s.size(), h)) return fail(Err::Field, "txid");
        m_tpl.setTxid(h);
        m_txHave |= 1;
        break;
    }
    case Field::Data:
        if (m_nibble >= 0) return fail(Err::Field, "data");
        m_txHave |= 2;
        break;
    case Field::ErrorMessage:
        m_errorMessage = s;
        break;
    case Field::ErrorSlot: // `error` as a string
        m_rpcError = true;
        m_errorMessage = s;
        break;
    default:
        break;
    }
    m_state = State::After;
    return true;
}

bool Parser::scalarDone()
{
    std::string s;
    s.swap(m_buf);
    auto num = [&](uint64_t &v) {
        if (s.empty()) return false;
        char *end = nullptr;
        v = strtoull(s.c_str(), &end, 10);
        return end && !*end && s[0] != '-';
    };
    uint64_t v = 0;
    switch (m_field) {
    case Field::Version:
        if (!num(v)) return fail(Err::Field, "version");
        m_tpl.version = (uint32_t) v;
        m_have |= HAVE_VERSION;
        break;
    case Field::Curtime:
        if (!num(v)) return fail(Err::Field, "curtime");
        m_tpl.curtime = (uint32_t) v;
        m_have |= HAVE_TIME;
        break;
    case Field::Height:
        if (!num(v)) return fail(Err::Field, "height");
        m_tpl.height = (uint32_t) v;
        m_have |= HAVE_HEIGHT;
        break;
    case Field::CoinbaseValue:
        if (!num(v)) return fail(Err::Field, "coinbasevalue");
        m_tpl.coinbaseValue = v;
        m_have |= HAVE_VALUE;
        break;
    case Field::ErrorSlot: // `error` as a literal: only null is no error
        if (s != "null") m_rpcError = true;
        break;
    default:
        break;
    }
    m_state = State::After;
    return true;
}

bool Parser::pushShort(uint8_t c)
{
    if (m_buf.size() >= MAX_SHORT) return fail(Err::Syntax, "value too long");
    m_buf.push_back((char) c);
    return true;
}

bool Parser::pushStr(uint8_t c)
{
    if (m_field == Field::Data) {
        int d = hexDigit(c);
        if (d < 0) return fail(Err::Field, "data");
        if (m_nibble >= 0) {
            if (!m_tpl.pushByte((uint8_t) (m_nibble << 4 | d))) return fail(Err::Memory, "out of memory (data)");
            m_nibble = -1;
        } else {
            m_nibble = d;
        }
        return true;
    }
    if (m_field == Field::None) return true; // a string nobody needs: not kept
    return pushShort(c);
}

bool Parser::strRun(const uint8_t *run, size_t n)
{
    if (m_field == Field::Data) {
        size_t i = 0;
        if (m_nibble >= 0) {
            if (!pushStr(run[0])) return false;
            i = 1;
        }
        for (; i + 1 < n; i += 2) {
            int h = hexDigit(run[i]), l = hexDigit(run[i + 1]);
            if (h < 0 || l < 0) return fail(Err::Field, "data");
            if (!m_tpl.pushByte((uint8_t) (h << 4 | l))) return fail(Err::Memory, "out of memory (data)");
        }
        if (i < n) {
            int d = hexDigit(run[i]);
            if (d < 0) return fail(Err::Field, "data");
            m_nibble = d;
        }
        return true;
    }
    if (m_field == Field::None) return true;
    for (size_t i = 0; i < n; i++) {
        if (!pushShort(run[i])) return false;
    }
    return true;
}

bool Parser::byte(uint8_t c)
{
    switch (m_state) {
    case State::StrEsc:
        m_state = State::Str;
        return pushStr(c); // hex and the fields we keep never need an escape
    case State::Str:
        if (c == '\\') { m_state = State::StrEsc; return true; }
        if (c == '"') return stringDone();
        return pushStr(c);
    case State::KeyStrEsc:
        m_state = State::KeyStr;
        return pushShort(c);
    case State::KeyStr:
        if (c == '\\') { m_state = State::KeyStrEsc; return true; }
        if (c == '"') {
            m_field = member(m_buf);
            m_buf.clear();
            m_state = State::Colon;
            return true;
        }
        return pushShort(c);
    case State::Scalar:
        if (c == ',' || c == '}' || c == ']' || c == ' ' || c == '\n' || c == '\r' || c == '\t') {
            if (!scalarDone()) return false;
            return byte(c);
        }
        return pushShort(c);
    default:
        break;
    }
    if (c == ' ' || c == '\n' || c == '\r' || c == '\t') return true;
    switch (m_state) {
    case State::Value:
        if (c == '{') return open(true);
        if (c == '[') return open(false);
        if (c == ']' && !m_stack.empty() && !m_stack.back().object) return close(false);
        if (c == '"') { m_buf.clear(); m_state = State::Str; return true; }
        if (c == '-' || (c >= '0' && c <= '9') || c == 't' || c == 'f' || c == 'n') {
            m_buf.assign(1, (char) c);
            m_state = State::Scalar;
            return true;
        }
        return fail(Err::Syntax, "value expected");
    case State::Key:
        if (c == '"') { m_buf.clear(); m_state = State::KeyStr; return true; }
        if (c == '}') return close(true);
        return fail(Err::Syntax, "key expected");
    case State::Colon:
        if (c == ':') { m_state = State::Value; return true; }
        return fail(Err::Syntax, "':' expected");
    case State::After:
        if (c == ',') {
            bool object = !m_stack.empty() && m_stack.back().object;
            m_field = Field::None;
            m_state = object ? State::Key : State::Value;
            return true;
        }
        if (c == '}') return close(true);
        if (c == ']') return close(false);
        return fail(Err::Syntax, "',' expected");
    case State::Done:
        return fail(Err::Syntax, "data after the answer");
    default:
        return fail(Err::Syntax, "parser state");
    }
}

bool Parser::feed(const uint8_t *chunk, size_t n)
{
    if (m_err != Err::None) return false;
    size_t i = 0;
    while (i < n) {
        // inside a string: up to the next quote or escape at once (the transaction hex is
        // nearly all of the answer)
        if (m_state == State::Str) {
            size_t j = i;
            while (j < n && chunk[j] != '"' && chunk[j] != '\\') j++;
            if (j > i) {
                if (!strRun(chunk + i, j - i)) return false;
                i = j;
                continue;
            }
        }
        if (!byte(chunk[i])) return false;
        i++;
    }
    return true;
}

bool Parser::finish()
{
    if (m_err != Err::None) return false;
    if (m_state == State::Scalar && m_stack.empty()) {
        if (!scalarDone()) return false;
    }
    if (m_state != State::Done) return fail(Err::Syntax, "incomplete answer");
    if (m_rpcError) {
        m_err = Err::Rpc;
        m_msg = m_errorMessage.empty() ? "error" : m_errorMessage;
        return false;
    }
    if (m_have != HAVE_ALL) return fail(Err::Field, "template");
    return true;
}

} // namespace gbt
