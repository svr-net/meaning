// The store's chain and signatures (2.0, phase 5): SHA-256, SHA-512, HMAC-SHA256 and Ed25519 (RFC 8032), in plain C++ so the
// native build and the WebAssembly one sign and verify the same bytes. Ed25519's field and group arithmetic follow
// TweetNaCl (sixteen 16-bit limbs in 64-bit words, constant time), with the encoding checks RFC 8032 asks of a verifier
// (S below the group order, the key a point on the curve).
//
// What the store does with them (src/store.cpp): each commit's directory run is a block of a SHA-256 chain that covers every
// shard's segments, signed with the writer's Ed25519 key when one is given; a native image is tagged with a key only this
// machine holds, or signed, before its bytes are ever read.
namespace {
namespace crypto {
// ---- SHA-256 ----
struct Sha256 {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  unsigned char buf[64];
  size_t fill = 0;
  uint64_t total = 0;
  static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
  void block(const unsigned char* p) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
        0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
        0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
        0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
        0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
      const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
      const uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
      const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
  Sha256& add(const void* data, size_t n) {
    const unsigned char* p = (const unsigned char*)data;
    total += n;
    if (fill) {
      const size_t k = std::min(n, 64 - fill);
      memcpy(buf + fill, p, k);
      fill += k; p += k; n -= k;
      if (fill < 64) return *this;
      block(buf);
      fill = 0;
    }
    for (; n >= 64; p += 64, n -= 64) block(p);
    memcpy(buf, p, n);
    fill = n;
    return *this;
  }
  Sha256& add(const std::string& s) { return add(s.data(), s.size()); }
  std::string done() {
    const uint64_t bits = total * 8;
    const unsigned char one = 0x80, zero = 0;
    add(&one, 1);
    while (fill != 56) add(&zero, 1);
    unsigned char len[8];
    for (int i = 0; i < 8; i++) len[i] = (unsigned char)(bits >> (56 - 8 * i));
    add(len, 8);
    std::string out(32, '\0');
    for (int i = 0; i < 8; i++) for (int j = 0; j < 4; j++) out[4 * i + j] = (char)(h[i] >> (24 - 8 * j));
    return out;
  }
};
std::string sha256(const void* p, size_t n) { return Sha256().add(p, n).done(); }
std::string sha256(const std::string& s) { return sha256(s.data(), s.size()); }

// ---- SHA-512 (Ed25519's hash) ----
struct Sha512 {
  uint64_t h[8] = {0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                   0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
  unsigned char buf[128];
  size_t fill = 0;
  uint64_t total = 0;
  static uint64_t rotr(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }
  void block(const unsigned char* p) {
    static const uint64_t k[80] = {
        0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
        0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
        0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
        0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL, 0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
        0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
        0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
        0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL, 0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL,
        0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
        0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL,
        0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
        0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL, 0xca273eceea26619cULL, 0xd186b8c721c0c207ULL,
        0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
        0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL,
        0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};
    uint64_t w[80];
    for (int i = 0; i < 16; i++) { w[i] = 0; for (int j = 0; j < 8; j++) w[i] = w[i] << 8 | p[8 * i + j]; }
    for (int i = 16; i < 80; i++) {
      const uint64_t s0 = rotr(w[i - 15], 1) ^ rotr(w[i - 15], 8) ^ (w[i - 15] >> 7), s1 = rotr(w[i - 2], 19) ^ rotr(w[i - 2], 61) ^ (w[i - 2] >> 6);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 80; i++) {
      const uint64_t t1 = hh + (rotr(e, 14) ^ rotr(e, 18) ^ rotr(e, 41)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
      const uint64_t t2 = (rotr(a, 28) ^ rotr(a, 34) ^ rotr(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
      hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
  Sha512& add(const void* data, size_t n) {
    const unsigned char* p = (const unsigned char*)data;
    total += n;
    if (fill) {
      const size_t k = std::min(n, 128 - fill);
      memcpy(buf + fill, p, k);
      fill += k; p += k; n -= k;
      if (fill < 128) return *this;
      block(buf);
      fill = 0;
    }
    for (; n >= 128; p += 128, n -= 128) block(p);
    memcpy(buf, p, n);
    fill = n;
    return *this;
  }
  std::string done() {
    const uint64_t bits = total * 8;
    const unsigned char one = 0x80, zero = 0;
    add(&one, 1);
    while (fill != 112) add(&zero, 1);
    unsigned char len[16] = {0};
    for (int i = 0; i < 8; i++) len[8 + i] = (unsigned char)(bits >> (56 - 8 * i));
    add(len, 16);
    std::string out(64, '\0');
    for (int i = 0; i < 8; i++) for (int j = 0; j < 8; j++) out[8 * i + j] = (char)(h[i] >> (56 - 8 * j));
    return out;
  }
};
std::string sha512(const std::string& s) { return Sha512().add(s.data(), s.size()).done(); }

// ---- HMAC-SHA256 ----
std::string hmac256(std::string key, const void* p, size_t n) {
  if (key.size() > 64) key = sha256(key);
  key.resize(64, '\0');
  std::string ipad = key, opad = key;
  for (auto& c : ipad) c ^= 0x36;
  for (auto& c : opad) c ^= 0x5c;
  const std::string inner = Sha256().add(ipad).add(p, n).done();
  return Sha256().add(opad).add(inner).done();
}
std::string hmac256(const std::string& key, const std::string& msg) { return hmac256(key, msg.data(), msg.size()); }

// The SHA-256 of a large buffer as a tree: its 1 MiB chunks hashed in parallel, then their digests with the length. An image
// is hundreds of megabytes; one SHA-256 over it would take longer than reading it.
std::string sha256_tree(const char* p, size_t n) {
  const size_t kChunk = (size_t)1 << 20, chunks = (n + kChunk - 1) / kChunk;
  std::string leaves(chunks * 32, '\0');
  actor::parallel_for(chunks, 1, [&](size_t b, size_t e) {
    for (size_t i = b; i < e; i++) {
      const std::string d = sha256(p + i * kChunk, std::min(kChunk, n - i * kChunk));
      memcpy(&leaves[i * 32], d.data(), 32);
    }
  });
  return Sha256().add("meaning tree\n" + std::to_string(n) + "\n").add(leaves).done();
}

// ---- hex and randomness ----
std::string hex(const std::string& b) {
  static const char* d = "0123456789abcdef";
  std::string o;
  for (unsigned char c : b) { o += d[c >> 4]; o += d[c & 15]; }
  return o;
}
// The bytes `h` spells in hex ("" when it is not hex of an even length).
std::string unhex(const std::string& h) {
  auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
  if (h.size() % 2) return "";
  std::string o;
  for (size_t i = 0; i < h.size(); i += 2) {
    const int a = v(h[i]), b = v(h[i + 1]);
    if (a < 0 || b < 0) return "";
    o += (char)(a << 4 | b);
  }
  return o;
}
// n bytes from the system's random source (/dev/urandom; in the browser, the page's crypto.getRandomValues). "" if it fails.
std::string random_bytes(size_t n) {
  std::string o(n, '\0');
  FILE* f = fopen("/dev/urandom", "rb");
  const bool ok = f && fread(&o[0], 1, n, f) == n;
  if (f) fclose(f);
  return ok ? o : std::string();
}

// ---- Ed25519 ----
namespace ed {
using i64 = int64_t;
using gf = i64[16];
const gf gf0 = {0}, gf1 = {1},
         D = {0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070, 0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203},
         D2 = {0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0, 0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406},
         X = {0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c, 0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169},
         Y = {0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666},
         I = {0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43, 0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83};
// The group's order, little-endian.
const i64 Lq[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10};
void set(gf r, const gf a) { for (int i = 0; i < 16; i++) r[i] = a[i]; }
void car(gf o) {
  for (int i = 0; i < 16; i++) {
    o[i] += (i64)1 << 16;
    const i64 c = o[i] >> 16;
    o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
    o[i] -= c * 65536;
  }
}
void sel(gf p, gf q, int b) {
  const i64 c = ~(i64)(b - 1);
  for (int i = 0; i < 16; i++) { const i64 t = c & (p[i] ^ q[i]); p[i] ^= t; q[i] ^= t; }
}
void pack25519(unsigned char* o, const gf n) {
  gf m, t;
  set(t, n);
  car(t); car(t); car(t);
  for (int j = 0; j < 2; j++) {
    m[0] = t[0] - 0xffed;
    for (int i = 1; i < 15; i++) { m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1); m[i - 1] &= 0xffff; }
    m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
    const int b = (int)((m[15] >> 16) & 1);
    m[14] &= 0xffff;
    sel(t, m, 1 - b);
  }
  for (int i = 0; i < 16; i++) { o[2 * i] = (unsigned char)(t[i] & 0xff); o[2 * i + 1] = (unsigned char)(t[i] >> 8); }
}
bool eq32(const unsigned char* a, const unsigned char* b) { unsigned d = 0; for (int i = 0; i < 32; i++) d |= a[i] ^ b[i]; return d == 0; }
bool neq(const gf a, const gf b) { unsigned char c[32], d[32]; pack25519(c, a); pack25519(d, b); return !eq32(c, d); }
int par(const gf a) { unsigned char d[32]; pack25519(d, a); return d[0] & 1; }
void unpack25519(gf o, const unsigned char* n) {
  for (int i = 0; i < 16; i++) o[i] = n[2 * i] + ((i64)n[2 * i + 1] << 8);
  o[15] &= 0x7fff;
}
void A(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
void Z(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }
void M(gf o, const gf a, const gf b) {
  i64 t[31] = {0};
  for (int i = 0; i < 16; i++) for (int j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
  for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
  for (int i = 0; i < 16; i++) o[i] = t[i];
  car(o); car(o);
}
void S(gf o, const gf a) { M(o, a, a); }
void inv(gf o, const gf x) {
  gf c;
  set(c, x);
  for (int a = 253; a >= 0; a--) { S(c, c); if (a != 2 && a != 4) M(c, c, x); }
  set(o, c);
}
void pow2523(gf o, const gf x) {
  gf c;
  set(c, x);
  for (int a = 250; a >= 0; a--) { S(c, c); if (a != 1) M(c, c, x); }
  set(o, c);
}
// Points in extended coordinates (X, Y, Z, T).
void add(gf p[4], gf q[4]) {
  gf a, b, c, d, t, e, f, g, h;
  Z(a, p[1], p[0]); Z(t, q[1], q[0]); M(a, a, t);
  A(b, p[0], p[1]); A(t, q[0], q[1]); M(b, b, t);
  M(c, p[3], q[3]); M(c, c, D2);
  M(d, p[2], q[2]); A(d, d, d);
  Z(e, b, a); Z(f, d, c); A(g, d, c); A(h, b, a);
  M(p[0], e, f); M(p[1], h, g); M(p[2], g, f); M(p[3], e, h);
}
void cswap(gf p[4], gf q[4], int b) { for (int i = 0; i < 4; i++) sel(p[i], q[i], b); }
void pack(unsigned char* r, gf p[4]) {
  gf tx, ty, zi;
  inv(zi, p[2]);
  M(tx, p[0], zi);
  M(ty, p[1], zi);
  pack25519(r, ty);
  r[31] ^= (unsigned char)(par(tx) << 7);
}
void scalarmult(gf p[4], gf q[4], const unsigned char* s) {
  set(p[0], gf0); set(p[1], gf1); set(p[2], gf1); set(p[3], gf0);
  for (int i = 255; i >= 0; --i) {
    const int b = (s[i / 8] >> (i & 7)) & 1;
    cswap(p, q, b);
    add(q, p);
    add(p, p);
    cswap(p, q, b);
  }
}
void scalarbase(gf p[4], const unsigned char* s) {
  gf q[4];
  set(q[0], X); set(q[1], Y); set(q[2], gf1); M(q[3], X, Y);
  scalarmult(p, q, s);
}
void modL(unsigned char* r, i64 x[64]) {
  i64 carry;
  for (int i = 63; i >= 32; --i) {
    carry = 0;
    int j;
    for (j = i - 32; j < i - 12; ++j) {
      x[j] += carry - 16 * x[i] * Lq[j - (i - 32)];
      carry = (x[j] + 128) >> 8;
      x[j] -= carry * 256;
    }
    x[j] += carry;
    x[i] = 0;
  }
  carry = 0;
  for (int j = 0; j < 32; j++) {
    x[j] += carry - (x[31] >> 4) * Lq[j];
    carry = x[j] >> 8;
    x[j] &= 255;
  }
  for (int j = 0; j < 32; j++) x[j] -= carry * Lq[j];
  for (int i = 0; i < 32; i++) {
    x[i + 1] += x[i] >> 8;
    r[i] = (unsigned char)(x[i] & 255);
  }
}
void reduce(unsigned char* r) {
  i64 x[64];
  for (int i = 0; i < 64; i++) x[i] = r[i];
  for (int i = 0; i < 64; i++) r[i] = 0;
  modL(r, x);
}
// -A from A's encoding (false: not a point).
bool unpackneg(gf r[4], const unsigned char p[32]) {
  gf t, chk, num, den, den2, den4, den6;
  set(r[2], gf1);
  unpack25519(r[1], p);
  S(num, r[1]);
  M(den, num, D);
  Z(num, num, r[2]);
  A(den, r[2], den);
  S(den2, den);
  S(den4, den2);
  M(den6, den4, den2);
  M(t, den6, num);
  M(t, t, den);
  pow2523(t, t);
  M(t, t, num);
  M(t, t, den);
  M(t, t, den);
  M(r[0], t, den);
  S(chk, r[0]);
  M(chk, chk, den);
  if (neq(chk, num)) M(r[0], r[0], I);
  S(chk, r[0]);
  M(chk, chk, den);
  if (neq(chk, num)) return false;
  if (par(r[0]) == (p[31] >> 7)) Z(r[0], gf0, r[0]);
  M(r[3], r[0], r[1]);
  return true;
}
// The secret scalar and the nonce prefix a 32-byte seed gives.
void expand(const std::string& seed, unsigned char d[64]) {
  const std::string h = sha512(seed);
  memcpy(d, h.data(), 64);
  d[0] &= 248;
  d[31] &= 127;
  d[31] |= 64;
}
}  // namespace ed
// The public key (32 bytes) of a 32-byte seed.
std::string ed25519_public(const std::string& seed) {
  if (seed.size() != 32) return "";
  unsigned char d[64], pk[32];
  ed::gf p[4];
  ed::expand(seed, d);
  ed::scalarbase(p, d);
  ed::pack(pk, p);
  return std::string((const char*)pk, 32);
}
// The signature (64 bytes) of `m` with the key of `seed`.
std::string ed25519_sign(const std::string& seed, const std::string& m) {
  if (seed.size() != 32) return "";
  unsigned char d[64], r[64], h[64], sig[64];
  ed::gf p[4];
  ed::expand(seed, d);
  const std::string pk = ed25519_public(seed);
  std::string rh = Sha512().add(d + 32, 32).add(m.data(), m.size()).done();
  memcpy(r, rh.data(), 64);
  ed::reduce(r);
  ed::scalarbase(p, r);
  ed::pack(sig, p);
  std::string hh = Sha512().add(sig, 32).add(pk.data(), 32).add(m.data(), m.size()).done();
  memcpy(h, hh.data(), 64);
  ed::reduce(h);
  ed::i64 x[64] = {0};
  for (int i = 0; i < 32; i++) x[i] = r[i];
  for (int i = 0; i < 32; i++) for (int j = 0; j < 32; j++) x[i + j] += (ed::i64)h[i] * d[j];
  ed::modL(sig + 32, x);
  return std::string((const char*)sig, 64);
}
// Whether `sig` is the signature of `m` by public key `pk` (RFC 8032: S below the order, the key a curve point).
bool ed25519_verify(const std::string& pk, const std::string& m, const std::string& sig) {
  if (pk.size() != 32 || sig.size() != 64) return false;
  const unsigned char* s = (const unsigned char*)sig.data() + 32;
  for (int i = 31; i >= 0; i--) {  // S < L
    if (s[i] < ed::Lq[i]) break;
    if (s[i] > ed::Lq[i] || i == 0) return false;
  }
  ed::gf p[4], q[4];
  if (!ed::unpackneg(q, (const unsigned char*)pk.data())) return false;
  unsigned char h[64], t[32];
  const std::string hh = Sha512().add(sig.data(), 32).add(pk.data(), 32).add(m.data(), m.size()).done();
  memcpy(h, hh.data(), 64);
  ed::reduce(h);
  ed::scalarmult(p, q, h);
  ed::scalarbase(q, s);
  ed::add(p, q);
  ed::pack(t, p);
  return ed::eq32((const unsigned char*)sig.data(), t);
}
}  // namespace crypto
}  // namespace
