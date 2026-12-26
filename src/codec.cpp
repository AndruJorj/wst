// waste (wst) - encoding and checksum library (v0.0.8).
//
// What is in here, in plain words:
//   * base64_encode / base64_decode           standard base64 (RFC 4648), with '=' padding
//   * base64url_encode / base64url_decode     the URL- and filename-safe variant, no padding
//   * url_encode / url_decode                 percent-encoding for putting text in a URL
//   * crc32 / crc32_file                      the common 32-bit checksum (the one zip, gzip, png use)
//   * sha256 / sha256_file                    a SHA-256 hash, as 64 lower-case hex characters
//
// The SHA-256 code below is a small, self-contained implementation (no external library), written
// directly from the published algorithm (FIPS 180-4). It is for checking that a file has not
// changed or been corrupted, not for keeping a secret.
#include "interpreter.hpp"

#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>

namespace wst {

namespace {

[[noreturn]] void err(const std::string& msg, int line) { throw WasteError(msg, line); }

const std::string& needText(const Value& v, const char* fn, int line) {
    if (v.type != VT::String)
        err(std::string("'") + fn + "' needs text, but got a " + v.typeName() + ".", line);
    return v.str();
}

std::string readWholeFile(const std::string& path, const char* fn, int line) {
    std::ifstream in(path, std::ios::binary);
    if (!in) err(std::string("'") + fn + "' could not read the file \"" + path + "\". Does it exist?", line);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// ---------------------------------------------------------------- base64 (RFC 4648)

const char* const B64_STD = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
const char* const B64_URL = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

std::string base64EncodeImpl(const std::string& data, const char* alphabet, bool pad) {
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    size_t i = 0, n = data.size();
    for (; i + 3 <= n; i += 3) {
        unsigned v = (static_cast<unsigned char>(data[i]) << 16) | (static_cast<unsigned char>(data[i + 1]) << 8) |
                     static_cast<unsigned char>(data[i + 2]);
        out += alphabet[(v >> 18) & 0x3F];
        out += alphabet[(v >> 12) & 0x3F];
        out += alphabet[(v >> 6) & 0x3F];
        out += alphabet[v & 0x3F];
    }
    size_t rem = n - i;
    if (rem == 1) {
        unsigned v = static_cast<unsigned char>(data[i]) << 16;
        out += alphabet[(v >> 18) & 0x3F];
        out += alphabet[(v >> 12) & 0x3F];
        if (pad) out += "==";
    } else if (rem == 2) {
        unsigned v = (static_cast<unsigned char>(data[i]) << 16) | (static_cast<unsigned char>(data[i + 1]) << 8);
        out += alphabet[(v >> 18) & 0x3F];
        out += alphabet[(v >> 12) & 0x3F];
        out += alphabet[(v >> 6) & 0x3F];
        if (pad) out += "=";
    }
    return out;
}

int base64Value(unsigned char c, bool url) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == (url ? '-' : '+')) return 62;
    if (c == (url ? '_' : '/')) return 63;
    return -1;
}

std::string base64DecodeImpl(const std::string& text, bool url, const char* fn, int line) {
    std::string out;
    int val = 0, bits = 0;
    for (unsigned char c : text) {
        if (c == '=' || std::isspace(c)) continue;
        int v = base64Value(c, url);
        if (v < 0) err(std::string("'") + fn + "' found a character that is not valid base64: '" + std::string(1, static_cast<char>(c)) + "'.", line);
        val = (val << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += static_cast<char>((val >> bits) & 0xFF);
        }
    }
    return out;
}

// ---------------------------------------------------------------- URL (percent) encoding

std::string urlEncodeImpl(const std::string& s) {
    static const char* hexDigits = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hexDigits[c >> 4];
            out += hexDigits[c & 0xF];
        }
    }
    return out;
}

std::string urlDecodeImpl(const std::string& s, const char* fn, int line) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '%') {
            bool ok = i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
                      std::isxdigit(static_cast<unsigned char>(s[i + 2]));
            if (!ok) err(std::string("'") + fn + "' found a '%' that is not followed by two hexadecimal digits.", line);
            auto hexVal = [](char d) { return std::isdigit(static_cast<unsigned char>(d)) ? d - '0' : std::tolower(d) - 'a' + 10; };
            out += static_cast<char>((hexVal(s[i + 1]) << 4) | hexVal(s[i + 2]));
            i += 2;
        } else if (c == '+') {
            out += ' ';   // the common web-form convention: a '+' in a query string is a space
        } else {
            out += static_cast<char>(c);
        }
    }
    return out;
}

// ---------------------------------------------------------------- CRC-32 (the zip / gzip / png one)

uint32_t crc32Of(const std::string& data) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char ch : data) c = table[(c ^ ch) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// ---------------------------------------------------------------- SHA-256 (FIPS 180-4)

class Sha256 {
public:
    Sha256() { reset(); }

    void update(const unsigned char* data, size_t n) {
        total_ += n;
        buf_.insert(buf_.end(), data, data + n);
        size_t i = 0;
        while (buf_.size() - i >= 64) { processBlock(&buf_[i]); i += 64; }
        buf_.erase(buf_.begin(), buf_.begin() + static_cast<long>(i));
    }

    std::array<unsigned char, 32> finish() {
        uint64_t bitLen = total_ * 8;
        buf_.push_back(0x80);
        while (buf_.size() % 64 != 56) buf_.push_back(0);
        for (int i = 7; i >= 0; --i) buf_.push_back(static_cast<unsigned char>(bitLen >> (i * 8)));
        for (size_t i = 0; i < buf_.size(); i += 64) processBlock(&buf_[i]);

        std::array<unsigned char, 32> out{};
        for (int j = 0; j < 8; ++j) {
            out[j * 4 + 0] = static_cast<unsigned char>(h_[j] >> 24);
            out[j * 4 + 1] = static_cast<unsigned char>(h_[j] >> 16);
            out[j * 4 + 2] = static_cast<unsigned char>(h_[j] >> 8);
            out[j * 4 + 3] = static_cast<unsigned char>(h_[j]);
        }
        return out;
    }

private:
    uint32_t h_[8];
    uint64_t total_ = 0;
    std::vector<unsigned char> buf_;

    void reset() {
        static const uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                          0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        std::memcpy(h_, init, sizeof h_);
        total_ = 0;
        buf_.clear();
    }

    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    void processBlock(const unsigned char* p) {
        static const uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(p[i * 4]) << 24) | (uint32_t(p[i * 4 + 1]) << 16) | (uint32_t(p[i * 4 + 2]) << 8) | uint32_t(p[i * 4 + 3]);
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], hh = h_[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t temp1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t temp2 = S0 + maj;
            hh = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        h_[0] += a; h_[1] += b; h_[2] += c; h_[3] += d; h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += hh;
    }
};

std::string sha256Hex(const std::string& data) {
    Sha256 s;
    s.update(reinterpret_cast<const unsigned char*>(data.data()), data.size());
    auto digest = s.finish();
    static const char* hexDigits = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (unsigned char b : digest) { out += hexDigits[b >> 4]; out += hexDigits[b & 0xF]; }
    return out;
}

} // namespace

void Interpreter::registerCodecBuiltins() {
    auto def = [this](const char* name, int mn, int mx, BuiltinFn fn) { builtins[name] = Builtin{mn, mx, std::move(fn)}; };
    using Args = std::vector<Value>;

    // ------------------------------------------------ base64
    def("base64_encode", 1, 1, [](Interpreter&, Args& a, int) { return Value::Str(base64EncodeImpl(a[0].toString(), B64_STD, true)); });
    def("base64_decode", 1, 1, [](Interpreter&, Args& a, int ln) { return Value::Str(base64DecodeImpl(needText(a[0], "base64_decode", ln), false, "base64_decode", ln)); });
    // base64url is the filename/URL-safe variant: '-' and '_' instead of '+' and '/', and no '=' padding.
    def("base64url_encode", 1, 1, [](Interpreter&, Args& a, int) { return Value::Str(base64EncodeImpl(a[0].toString(), B64_URL, false)); });
    def("base64url_decode", 1, 1, [](Interpreter&, Args& a, int ln) { return Value::Str(base64DecodeImpl(needText(a[0], "base64url_decode", ln), true, "base64url_decode", ln)); });

    // ------------------------------------------------ URL encoding
    def("url_encode", 1, 1, [](Interpreter&, Args& a, int) { return Value::Str(urlEncodeImpl(a[0].toString())); });
    def("url_decode", 1, 1, [](Interpreter&, Args& a, int ln) { return Value::Str(urlDecodeImpl(needText(a[0], "url_decode", ln), "url_decode", ln)); });

    // ------------------------------------------------ checksums
    def("crc32", 1, 1, [](Interpreter&, Args& a, int) { return Value::Num(static_cast<double>(crc32Of(a[0].toString()))); });
    def("crc32_file", 1, 1, [](Interpreter&, Args& a, int ln) {
        return Value::Num(static_cast<double>(crc32Of(readWholeFile(a[0].toString(), "crc32_file", ln))));
    });
    def("sha256", 1, 1, [](Interpreter&, Args& a, int) { return Value::Str(sha256Hex(a[0].toString())); });
    def("sha256_file", 1, 1, [](Interpreter&, Args& a, int ln) {
        return Value::Str(sha256Hex(readWholeFile(a[0].toString(), "sha256_file", ln)));
    });
}

} // namespace wst
