// Host tests for home Wi-Fi networks (TIN-1529): wifi_util.h, wifi_seal.h, wifi_list.h,
// wifi_join.h and usb_line.h. Plain C++ against test/host/stubs; the sealed-blob tests open
// vectors made with Node WebCrypto (wifi_vectors.h) using OpenSSL's libcrypto for the three
// primitives (the board uses mbedTLS for them, home_wifi.h). Run with test/host/run.sh.

#include <Arduino.h>

#include "wifi_cfg.h"
#include "wifi_util.h"
#include "wifi_seal.h"
#include "wifi_list.h"
#include "wifi_join.h"
#include "usb_line.h"
#include "wifi_vectors.h"

#include <openssl/evp.h>
#include <openssl/kdf.h>

#include <algorithm>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

static int gChecks = 0;
static int gFailures = 0;

#define CHECK(cond)                                                             \
  do {                                                                          \
    gChecks++;                                                                  \
    if (!(cond)) {                                                              \
      gFailures++;                                                              \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
    }                                                                           \
  } while (0)

#define CHECK_STR(actual, expected)                                                          \
  do {                                                                                       \
    gChecks++;                                                                               \
    const std::string a_(actual);                                                            \
    const std::string e_(expected);                                                          \
    if (a_ != e_) {                                                                          \
      gFailures++;                                                                           \
      fprintf(stderr, "%s:%d: %s is \"%s\", expected \"%s\"\n", __FILE__, __LINE__, #actual, \
              a_.c_str(), e_.c_str());                                                       \
    }                                                                                        \
  } while (0)

static std::vector<uint8_t> unhex(const char *h) {
  std::vector<uint8_t> out;
  for (size_t i = 0; h[i] && h[i + 1]; i += 2) {
    out.push_back(static_cast<uint8_t>((wifiHexVal(h[i]) << 4) | wifiHexVal(h[i + 1])));
  }
  return out;
}

static std::string bytes(const uint8_t *b, size_t n) { return std::string(reinterpret_cast<const char *>(b), n); }

// ---------------------------------------------------------------------------------------------
// OpenSSL primitives for wifiSealOpen

static bool osslX25519(const uint8_t sk[32], const uint8_t pub[32], uint8_t out[32]) {
  EVP_PKEY *priv = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, sk, 32);
  EVP_PKEY *peer = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, pub, 32);
  EVP_PKEY_CTX *ctx = priv ? EVP_PKEY_CTX_new(priv, nullptr) : nullptr;
  size_t len = 32;
  const bool ok = priv && peer && ctx && EVP_PKEY_derive_init(ctx) == 1 && EVP_PKEY_derive_set_peer(ctx, peer) == 1 &&
                  EVP_PKEY_derive(ctx, out, &len) == 1 && len == 32;
  EVP_PKEY_CTX_free(ctx);
  EVP_PKEY_free(peer);
  EVP_PKEY_free(priv);
  return ok;
}

static bool osslHkdf(const uint8_t *salt, size_t saltLen, const uint8_t *ikm, size_t ikmLen, const uint8_t *info,
                     size_t infoLen, uint8_t out[32]) {
  EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, nullptr);
  size_t len = 32;
  const bool ok = ctx && EVP_PKEY_derive_init(ctx) == 1 && EVP_PKEY_CTX_set_hkdf_md(ctx, EVP_sha256()) == 1 &&
                  EVP_PKEY_CTX_set1_hkdf_salt(ctx, salt, static_cast<int>(saltLen)) == 1 &&
                  EVP_PKEY_CTX_set1_hkdf_key(ctx, ikm, static_cast<int>(ikmLen)) == 1 &&
                  EVP_PKEY_CTX_add1_hkdf_info(ctx, info, static_cast<int>(infoLen)) == 1 &&
                  EVP_PKEY_derive(ctx, out, &len) == 1 && len == 32;
  EVP_PKEY_CTX_free(ctx);
  return ok;
}

static bool osslGcmOpen(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadLen,
                        const uint8_t *ct, size_t ctLen, const uint8_t tag[16], uint8_t *out) {
  EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
  int len = 0;
  int fin = 0;
  bool ok = ctx && EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
            EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) == 1 &&
            EVP_DecryptInit_ex(ctx, nullptr, nullptr, key, nonce) == 1 &&
            EVP_DecryptUpdate(ctx, nullptr, &len, aad, static_cast<int>(aadLen)) == 1 &&
            EVP_DecryptUpdate(ctx, out, &len, ct, static_cast<int>(ctLen)) == 1 &&
            EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, const_cast<uint8_t *>(tag)) == 1;
  ok = ok && EVP_DecryptFinal_ex(ctx, out + len, &fin) == 1;
  EVP_CIPHER_CTX_free(ctx);
  return ok;
}

static const WifiSealCrypto kOssl = {osslX25519, osslHkdf, osslGcmOpen};

static bool openVec(const SealVec &v, const char *mac, const char *role, const char *ssid, std::string *pw) {
  const std::vector<uint8_t> sk = unhex(kVecSkHex);
  const std::vector<uint8_t> pk = unhex(kVecPkHex);
  char pass[65];
  size_t n = 0;
  const bool ok = wifiSealOpen(kOssl, v.sealed, strlen(v.sealed), mac, wifiRoleFromName(role, strlen(role)),
                               reinterpret_cast<const uint8_t *>(ssid), strlen(ssid), sk.data(), pk.data(), pass, &n);
  if (ok && pw) {
    *pw = std::string(pass, n);
  }
  return ok;
}

// ---------------------------------------------------------------------------------------------
// wifi_util.h

static void testBase64Url() {
  uint8_t out[64];
  const uint8_t raw[] = {0xfb, 0xff, 0x00, 0x10};
  char enc[16];
  wifiB64UrlEncode(raw, sizeof(raw), enc);
  CHECK_STR(enc, "-_8AEA");
  CHECK(wifiB64UrlDecode("-_8AEA", 6, out, sizeof(out)) == 4);
  CHECK(memcmp(out, raw, 4) == 0);
  CHECK(wifiB64UrlDecode("-_8AEA==", 8, out, sizeof(out)) < 0);  // padding is not base64url here
  CHECK(wifiB64UrlDecode("+/8AEA", 6, out, sizeof(out)) < 0);    // standard alphabet refused
  CHECK(wifiB64UrlDecode("-_8AEB", 6, out, sizeof(out)) < 0);    // leftover bits set
  CHECK(wifiB64UrlDecode("A", 1, out, sizeof(out)) < 0);
  // The public key round-trips (43 characters for 32 bytes).
  const std::vector<uint8_t> pk = unhex(kVecPkHex);
  char pkb[48];
  CHECK(wifiB64UrlEncode(pk.data(), 32, pkb) == 43);
  CHECK_STR(pkb, kVecPkB64u);
}

static void testPctDecode() {
  uint8_t out[40];
  size_t n = 0;
  const char *s = "Tomas%E2%80%99s%20iPhone";
  CHECK(wifiPctDecode(s, strlen(s), out, 32, &n) == WIFI_PCT_OK);
  CHECK_STR(bytes(out, n), "Tomas\xe2\x80\x99s iPhone");
  s = "a%e2%80%99b";  // lowercase hex
  CHECK(wifiPctDecode(s, strlen(s), out, 32, &n) == WIFI_PCT_OK);
  CHECK_STR(bytes(out, n), "a\xe2\x80\x99" "b");
  CHECK(wifiPctDecode("%2", 2, out, 32, &n) == WIFI_PCT_ENCODING);
  CHECK(wifiPctDecode("%zz", 3, out, 32, &n) == WIFI_PCT_ENCODING);
  CHECK(wifiPctDecode("%00", 3, out, 32, &n) == WIFI_PCT_ENCODING);
  CHECK(wifiPctDecode("a\x01", 2, out, 32, &n) == WIFI_PCT_ENCODING);
  CHECK(wifiPctDecode("a\xc3\xa9", 3, out, 32, &n) == WIFI_PCT_ENCODING);  // raw non-ASCII byte
  CHECK(wifiPctDecode("", 0, out, 32, &n) == WIFI_PCT_OK && n == 0);
  const std::string l33(33, 'x');
  CHECK(wifiPctDecode(l33.c_str(), 33, out, 32, &n) == WIFI_PCT_TOO_LONG);
  CHECK(wifiPctDecode(l33.c_str(), 32, out, 32, &n) == WIFI_PCT_OK && n == 32);
}

static void testJsonString() {
  uint8_t out[40];
  size_t n = 0;
  const char *p = "\"Tomas\\u2019s iPhone\",";
  CHECK(wifiJsonString(&p, out, 32, &n));
  CHECK_STR(bytes(out, n), "Tomas\xe2\x80\x99s iPhone");
  CHECK(*p == ',');
  p = "\"Tomas\xe2\x80\x99s iPhone\"";  // raw UTF-8, as the console sends
  CHECK(wifiJsonString(&p, out, 32, &n));
  CHECK_STR(bytes(out, n), "Tomas\xe2\x80\x99s iPhone");
  p = "\"\\ud83d\\ude00 \\\"q\\\\ \\/\"";  // surrogate pair (U+1F600), escapes
  CHECK(wifiJsonString(&p, out, 32, &n));
  CHECK_STR(bytes(out, n), "\xf0\x9f\x98\x80 \"q\\ /");
  p = "\"\\ud83d\"";  // lone high surrogate
  CHECK(!wifiJsonString(&p, out, 32, &n));
  p = "\"\\ude00\"";  // lone low surrogate
  CHECK(!wifiJsonString(&p, out, 32, &n));
  p = "\"a\\u0000b\"";
  CHECK(!wifiJsonString(&p, out, 32, &n));
  p = "\"a\nb\"";  // raw control character
  CHECK(!wifiJsonString(&p, out, 32, &n));
  p = "\"abc";
  CHECK(!wifiJsonString(&p, out, 32, &n));
  const std::string l33 = "\"" + std::string(33, 'x') + "\"";
  p = l33.c_str();
  CHECK(!wifiJsonString(&p, out, 32, &n));
  const std::string l32 = "\"" + std::string(32, 'x') + "\"";
  p = l32.c_str();
  CHECK(wifiJsonString(&p, out, 32, &n) && n == 32);
}

static void testJsonComplete() {
  CHECK(wifiJsonComplete("{\"a\":1}"));
  CHECK(wifiJsonComplete(" \n{\"a\":{\"b\":\"}\"}} \r\n"));
  CHECK(!wifiJsonComplete("{\"a\":{\"b\":1}"));
  CHECK(!wifiJsonComplete("{\"a\":\"x"));
  CHECK(!wifiJsonComplete("{\"a\":1}x"));
  CHECK(!wifiJsonComplete(""));
  CHECK(!wifiJsonComplete(nullptr));
}

static void testJsonMember() {
  const char *j = "{\"a\":{\"networks\":1},\"s\":\"\\\"networks\\\":\",\"networks\":{\"rev\":3}}";
  const char *v = wifiJsonMember(j, "networks");
  CHECK(v && strncmp(v, "{\"rev\":3}", 9) == 0);
  CHECK(wifiJsonMember(j, "rev") == nullptr);  // only top-level members
  CHECK(wifiJsonMember("[1]", "a") == nullptr);
}

static void testIds() {
  CHECK(wifiIdValid("u1"));
  CHECK(wifiIdValid("c4"));
  CHECK(wifiIdValid("u9999999"));
  CHECK(!wifiIdValid(""));
  CHECK(!wifiIdValid("abcdefghi"));
  CHECK(!wifiIdValid("U1"));
  CHECK(!wifiIdValid("u-1"));
}

// ---------------------------------------------------------------------------------------------
// wifi_seal.h

static void testSealVectors() {
  std::string pw;
  for (const SealVec &v : kVecs) {
    const bool ok = openVec(v, kVecMac, v.role, v.ssid, &pw);
    if (v.password) {
      CHECK(ok);
      CHECK_STR(pw, v.password);
    } else {
      CHECK(!ok);  // bad length byte or padding
    }
  }
  const SealVec &casa = kVecs[0];
  const SealVec &iphone = kVecs[1];
  // The AAD binds the blob to the switch, the role and the SSID.
  CHECK(!openVec(casa, "aabbccddeef0", "primary", "Casa", nullptr));
  CHECK(!openVec(casa, "AABBCCDDEEFF", "primary", "Casa", nullptr));
  CHECK(!openVec(casa, kVecMac, "secondary", "Casa", nullptr));
  CHECK(!openVec(casa, kVecMac, "primary", "casa", nullptr));
  CHECK(!openVec(iphone, kVecMac, "backup", "Tomas's iPhone", nullptr));  // straight apostrophe
  CHECK(openVec(iphone, kVecMac, "backup", "Tomas\xe2\x80\x99s iPhone", nullptr));
  // Version byte, length, alphabet.
  uint8_t blob[126];
  CHECK(wifiB64UrlDecode(casa.sealed, 168, blob, sizeof(blob)) == 126);
  blob[0] = 0x02;
  char re[200];
  wifiB64UrlEncode(blob, 126, re);
  SealVec v2 = casa;
  v2.sealed = re;
  CHECK(!openVec(v2, kVecMac, "primary", "Casa", nullptr));
  blob[0] = 0x01;
  blob[60] ^= 0x01;  // ciphertext bit
  wifiB64UrlEncode(blob, 126, re);
  CHECK(!openVec(v2, kVecMac, "primary", "Casa", nullptr));
  blob[60] ^= 0x01;
  wifiB64UrlEncode(blob, 126, re);
  CHECK(openVec(v2, kVecMac, "primary", "Casa", nullptr));  // the re-encoding itself is fine
  std::string shortS(casa.sealed, 164);
  v2.sealed = shortS.c_str();
  CHECK(!openVec(v2, kVecMac, "primary", "Casa", nullptr));
  std::string badChar(casa.sealed);
  badChar[10] = '+';
  v2.sealed = badChar.c_str();
  CHECK(!openVec(v2, kVecMac, "primary", "Casa", nullptr));
  // A low-order ephemeral key (all zero): X25519 gives all zero and the blob is refused.
  memset(blob + 1, 0, 32);
  wifiB64UrlEncode(blob, 126, re);
  v2.sealed = re;
  CHECK(!openVec(v2, kVecMac, "primary", "Casa", nullptr));
}

// The console docs' fixed vector: the same bytes the browser and the other firmware test.
static void testSealDocVector() {
  const std::vector<uint8_t> sk = unhex(kDocSkHex);
  uint8_t pk[32];
  CHECK(wifiB64UrlDecode(kDocPkB64u, strlen(kDocPkB64u), pk, sizeof(pk)) == 32);
  uint8_t derived[32];
  const uint8_t base[32] = {9};
  CHECK(osslX25519(sk.data(), base, derived) && memcmp(derived, pk, 32) == 0);
  char pass[65];
  size_t n = 0;
  const uint8_t role = wifiRoleFromName(kDocRole, strlen(kDocRole));
  CHECK(wifiSealOpen(kOssl, kDocSealed, strlen(kDocSealed), kDocMac, role,
                     reinterpret_cast<const uint8_t *>(kDocSsid), strlen(kDocSsid), sk.data(), pk, pass, &n));
  CHECK_STR(std::string(pass, n), kDocPassword);
  CHECK(!wifiSealOpen(kOssl, kDocSealed, strlen(kDocSealed), kDocMac, WIFI_ROLE_PRIMARY,
                      reinterpret_cast<const uint8_t *>(kDocSsid), strlen(kDocSsid), sk.data(), pk, pass, &n));
}

// Fake primitives: record what wifiSealOpen hands them, and decide the outcome.
static uint8_t gFakeShared[32];
static std::string gFakeSalt, gFakeInfo, gFakeAad;
static uint8_t gFakePlain[65];
static bool fakeX25519(const uint8_t *, const uint8_t *, uint8_t out[32]) {
  memcpy(out, gFakeShared, 32);
  return true;
}
static bool fakeHkdf(const uint8_t *salt, size_t saltLen, const uint8_t *, size_t, const uint8_t *info, size_t infoLen,
                     uint8_t out[32]) {
  gFakeSalt = bytes(salt, saltLen);
  gFakeInfo = bytes(info, infoLen);
  memset(out, 7, 32);
  return true;
}
static bool fakeGcm(const uint8_t *, const uint8_t *, const uint8_t *aad, size_t aadLen, const uint8_t *, size_t ctLen,
                    const uint8_t *, uint8_t *out) {
  gFakeAad = bytes(aad, aadLen);
  memcpy(out, gFakePlain, ctLen);
  return true;
}

static void testSealRules() {
  const WifiSealCrypto fake = {fakeX25519, fakeHkdf, fakeGcm};
  const std::vector<uint8_t> sk = unhex(kVecSkHex);
  const std::vector<uint8_t> pk = unhex(kVecPkHex);
  uint8_t blob[126];
  wifiB64UrlDecode(kVecs[0].sealed, 168, blob, sizeof(blob));
  char pass[65];
  size_t n = 0;
  const uint8_t ssid[] = "Tomas\xe2\x80\x99s iPhone";
  const size_t ssidLen = sizeof(ssid) - 1;
  memset(gFakePlain, 0, sizeof(gFakePlain));
  memcpy(gFakePlain, "pw", 2);
  gFakePlain[64] = 2;
  memset(gFakeShared, 0x5a, 32);
  CHECK(wifiSealOpen(fake, kVecs[0].sealed, 168, "aabbccddeeff", WIFI_ROLE_BACKUP, ssid, ssidLen, sk.data(), pk.data(),
                     pass, &n));
  CHECK_STR(std::string(pass, n), "pw");
  // Salt = epk || wifi_pk, info = "hue-wifi-v1" || mac, AAD = mac || 0 || role || 0 || ssid.
  CHECK_STR(gFakeSalt, bytes(blob + 1, 32) + bytes(pk.data(), 32));
  CHECK_STR(gFakeInfo, "hue-wifi-v1aabbccddeeff");
  CHECK_STR(gFakeAad, std::string("aabbccddeeff") + '\0' + "backup" + '\0' + "Tomas\xe2\x80\x99s iPhone");
  // An all-zero shared secret is refused even when the rest would open.
  memset(gFakeShared, 0, 32);
  CHECK(!wifiSealOpen(fake, kVecs[0].sealed, 168, "aabbccddeeff", WIFI_ROLE_BACKUP, ssid, ssidLen, sk.data(),
                      pk.data(), pass, &n));
  memset(gFakeShared, 0x5a, 32);
  // Padding: length byte over 64, a non-zero pad byte, a NUL inside the password.
  gFakePlain[64] = 65;
  CHECK(!wifiSealOpen(fake, kVecs[0].sealed, 168, "aabbccddeeff", WIFI_ROLE_BACKUP, ssid, ssidLen, sk.data(),
                      pk.data(), pass, &n));
  gFakePlain[64] = 2;
  gFakePlain[63] = 1;
  CHECK(!wifiSealOpen(fake, kVecs[0].sealed, 168, "aabbccddeeff", WIFI_ROLE_BACKUP, ssid, ssidLen, sk.data(),
                      pk.data(), pass, &n));
  gFakePlain[63] = 0;
  gFakePlain[1] = 0;
  CHECK(!wifiSealOpen(fake, kVecs[0].sealed, 168, "aabbccddeeff", WIFI_ROLE_BACKUP, ssid, ssidLen, sk.data(),
                      pk.data(), pass, &n));
  gFakePlain[1] = 'w';
  gFakePlain[64] = 64;
  memset(gFakePlain, 'x', 64);
  CHECK(wifiSealOpen(fake, kVecs[0].sealed, 168, "aabbccddeeff", WIFI_ROLE_BACKUP, ssid, ssidLen, sk.data(), pk.data(),
                     pass, &n) &&
        n == 64);
}

// ---------------------------------------------------------------------------------------------
// wifi_list.h

// NVS as a map, with a power cut after a given number of writes.
struct SimStore : WifiStore {
  std::map<std::string, std::vector<uint8_t>> blobs;
  uint32_t nrev = 0;
  uint32_t last = 0;
  std::vector<std::string> ops;
  int failAfter = -1;

  bool step(const std::string &op) {
    if (failAfter >= 0 && static_cast<int>(ops.size()) >= failAfter) {
      return false;
    }
    ops.push_back(op);
    return true;
  }
  bool putCred(const WifiCred &c) override {
    if (!step(std::string("put ") + c.id + (c.kept ? " kept" : "") + (c.next ? " next" : ""))) return false;
    uint8_t b[kWifiBlobMax];
    const size_t n = wifiCredEncode(c, b);
    blobs[c.id] = std::vector<uint8_t>(b, b + n);
    return true;
  }
  bool eraseCred(const char *id) override {
    if (!step(std::string("erase ") + id)) return false;
    blobs.erase(id);
    return true;
  }
  bool putNrev(uint32_t v) override {
    if (!step("nrev " + std::to_string(v))) return false;
    nrev = v;
    return true;
  }
  bool putLast(uint32_t v) override {
    if (!step("last " + std::to_string(v))) return false;
    last = v;
    return true;
  }
  void load(WifiList &l) const {
    wifiListClear(l);
    for (const auto &kv : blobs) {
      if (l.n < kWifiSlots && wifiCredDecode(kv.first.c_str(), kv.second.data(), kv.second.size(), l.c[l.n])) {
        l.n++;
      }
    }
    l.nrev = nrev;
    l.last = last;
  }
};

static WifiCred cred(const char *id, uint8_t role, bool next, const char *ssid, const char *pass, bool kept = false) {
  WifiCred c;
  memset(&c, 0, sizeof(c));
  snprintf(c.id, sizeof(c.id), "%s", id);
  c.role = role;
  c.next = next;
  c.kept = kept;
  c.ssidLen = static_cast<uint8_t>(strlen(ssid));
  memcpy(c.ssid, ssid, c.ssidLen);
  c.passLen = static_cast<uint8_t>(strlen(pass));
  memcpy(c.pass, pass, c.passLen);
  return c;
}

static void seed(SimStore &st, WifiList &l, std::vector<WifiCred> cs, uint32_t nrev, uint32_t last) {
  st.blobs.clear();  // a fresh NVS for each scenario
  for (const WifiCred &c : cs) {
    uint8_t b[kWifiBlobMax];
    const size_t n = wifiCredEncode(c, b);
    st.blobs[c.id] = std::vector<uint8_t>(b, b + n);
  }
  st.nrev = nrev;
  st.last = last;
  st.ops.clear();
  st.load(l);
}

// Opens items whose `sealed` text is "pw:<password>"; anything else fails.
struct FakeOpener : WifiOpener {
  int calls = 0;
  bool open(const WifiNetItem &it, char pass[65], size_t *n) override {
    calls++;
    if (strncmp(it.sealed, "pw:", 3) != 0) return false;
    snprintf(pass, 65, "%s", it.sealed + 3);
    *n = strlen(pass);
    return true;
  }
};

static void parse(const std::string &body, WifiNetList &nl) { wifiParseNetworks(body.c_str(), nl); }

static void testBlobCodec() {
  WifiCred c = cred("u12", WIFI_ROLE_BACKUP, false, "Tomas\xe2\x80\x99s iPhone", "s3cret!pw", true);
  uint8_t b[kWifiBlobMax];
  const size_t n = wifiCredEncode(c, b);
  WifiCred d;
  CHECK(wifiCredDecode("u12", b, n, d));
  CHECK(d.role == WIFI_ROLE_BACKUP && !d.next && d.kept);
  CHECK_STR(bytes(d.ssid, d.ssidLen), "Tomas\xe2\x80\x99s iPhone");
  CHECK_STR(std::string(d.pass, d.passLen), "s3cret!pw");
  CHECK(!wifiCredDecode("u12", b, n - 1, d));
  CHECK(!wifiCredDecode("U12", b, n, d));
  b[0] = 2;
  CHECK(!wifiCredDecode("u12", b, n, d));
  b[0] = 1;
  b[2] = 1;  // backup marked next
  CHECK(!wifiCredDecode("u12", b, n, d));
  WifiCred big = cred("c1", WIFI_ROLE_PRIMARY, true, std::string(32, 's').c_str(), std::string(64, 'p').c_str());
  CHECK(wifiCredEncode(big, b) == kWifiBlobMax);
  CHECK(wifiCredDecode("c1", b, kWifiBlobMax, d) && d.passLen == 64 && d.ssidLen == 32 && d.next);
}

static void testParseNetworks() {
  WifiNetList nl;
  parse("{\"rev\":12,\"networks\":{\"rev\":7,\"items\":["
        "{\"id\":\"u1\",\"role\":\"primary\",\"next\":false,\"ssid\":\"Casa\"},"
        "{\"id\":\"c4\",\"role\":\"primary\",\"next\":true,\"ssid\":\"Casa\",\"sealed\":\"AQ\"},"
        "{\"id\":\"u2\",\"role\":\"backup\",\"next\":false,\"ssid\":\"Tomas\\u2019s iPhone\"}]},\"pollSec\":30}",
        nl);
  CHECK(nl.present && !nl.malformed && nl.rev == 7 && nl.n == 3);
  CHECK_STR(nl.items[1].id, "c4");
  CHECK(nl.items[1].next && nl.items[1].hasSealed && nl.items[1].sealedLen == 2);
  CHECK(nl.items[2].role == WIFI_ROLE_BACKUP);
  CHECK_STR(bytes(nl.items[2].ssid, nl.items[2].ssidLen), "Tomas\xe2\x80\x99s iPhone");
  parse("{\"rev\":12}", nl);
  CHECK(!nl.present);
  parse("{\"x\":{\"networks\":{\"rev\":1,\"items\":[]}}}", nl);
  CHECK(!nl.present);  // not a top-level member
  const char *bad[] = {
      "{\"networks\":[]}",
      "{\"networks\":{\"items\":[]}}",
      "{\"networks\":{\"rev\":0,\"items\":[]}}",
      "{\"networks\":{\"rev\":\"7\",\"items\":[]}}",
      "{\"networks\":{\"rev\":7,\"items\":[{\"id\":\"U1\",\"role\":\"primary\",\"next\":false,\"ssid\":\"a\"}]}}",
      "{\"networks\":{\"rev\":7,\"items\":[{\"id\":\"u1\",\"role\":\"main\",\"next\":false,\"ssid\":\"a\"}]}}",
      "{\"networks\":{\"rev\":7,\"items\":[{\"id\":\"u1\",\"role\":\"primary\",\"ssid\":\"a\"}]}}",
      "{\"networks\":{\"rev\":7,\"items\":[{\"id\":\"u1\",\"role\":\"primary\",\"next\":0,\"ssid\":\"a\"}]}}",
      "{\"networks\":{\"rev\":7,\"items\":[{\"id\":\"u1\",\"role\":\"primary\",\"next\":false,\"ssid\":\"\"}]}}",
      "{\"networks\":{\"rev\":7,\"items\":[{\"id\":\"u1\",\"role\":\"primary\",\"next\":false,\"ssid\":"
      "\"123456789012345678901234567890123\"}]}}",
      "{\"networks\":{\"rev\":7,\"items\":[{\"id\":\"u1\",\"role\":\"primary\",\"next\":false,\"ssid\":\"a\","
      "\"sealed\":5}]}}",
  };
  for (const char *b : bad) {
    parse(b, nl);
    CHECK(nl.present && nl.malformed);
  }
  std::string many = "{\"networks\":{\"rev\":7,\"items\":[";
  for (int i = 0; i < 9; i++) {
    many += std::string(i ? "," : "") + "{\"id\":\"c" + std::to_string(i) +
            "\",\"role\":\"primary\",\"next\":false,\"ssid\":\"a\"}";
  }
  parse(many + "]}}", nl);
  CHECK(nl.malformed);
}

static WifiApplyResult apply(WifiList &held, const std::string &body, const char *onId, SimStore &st,
                             FakeOpener *op = nullptr) {
  static WifiList scratch;
  WifiNetList nl;
  parse(body, nl);
  FakeOpener local;
  return wifiApplyNetworks(held, nl, onId, op ? *op : local, st, scratch);
}

static std::string item(const char *id, const char *role, bool next, const char *ssid, const char *sealed = nullptr) {
  std::string s = std::string("{\"id\":\"") + id + "\",\"role\":\"" + role + "\",\"next\":" + (next ? "true" : "false") +
                  ",\"ssid\":\"" + ssid + "\"";
  if (sealed) {
    s += std::string(",\"sealed\":\"") + sealed + "\"";
  }
  return s + "}";
}

static std::string nets(uint32_t rev, const std::vector<std::string> &items) {
  std::string s = "{\"networks\":{\"rev\":" + std::to_string(rev) + ",\"items\":[";
  for (size_t i = 0; i < items.size(); i++) {
    s += (i ? "," : "") + items[i];
  }
  return s + "]}}";
}

static std::string errText(const WifiApplyResult &r) {
  char b[20];
  wifiNetErrorText(r, b, sizeof(b));
  return b;
}

// A poll body cut short (a timeout mid-body) is no body: no list, and so no net_error=list.
static void testTruncatedBody() {
  const std::string full = std::string("{\"rev\":12,\"networks\":{\"rev\":7,\"items\":[") +
                           "{\"id\":\"u1\",\"role\":\"primary\",\"next\":false,\"ssid\":\"Casa\"}]},\"pollSec\":30}";
  WifiNetList nl;
  wifiParseNetworks(full.c_str(), nl);
  CHECK(nl.present && !nl.malformed);
  bool anyReported = false;
  for (size_t cut = 1; cut < full.size(); cut++) {
    const std::string part = full.substr(0, cut);
    wifiParseNetworks(part.c_str(), nl);
    CHECK(!nl.present);
    SimStore st;
    WifiList l;
    seed(st, l, {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a")}, 3, 1);
    static WifiList scratch;
    FakeOpener op;
    const WifiApplyResult r = wifiApplyNetworks(l, nl, "u1", op, st, scratch);
    anyReported = anyReported || r.err != WIFI_APPLY_OK || !st.ops.empty();
  }
  CHECK(!anyReported);
}

static void testNetErrors() {
  SimStore st;
  WifiList l;
  seed(st, l, {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "old")}, 3, 1);
  const std::string u1 = item("u1", "primary", false, "Casa");
  struct Case {
    std::string body;
    std::string err;
  } cases[] = {
      {nets(4, {u1, item("u1", "backup", false, "B", "pw:x")}), "list"},                      // ids repeat
      {nets(4, {u1, item("c2", "primary", false, "Casa", "pw:x")}), "list"},                  // two current
      {nets(4, {u1, item("c2", "primary", true, "N", "pw:x"), item("c3", "primary", true, "M", "pw:y")}), "list"},
      {nets(4, {u1, item("c2", "backup", true, "B", "pw:x")}), "list"},                       // backup next
      {nets(4, {item("c2", "secondary", false, "S", "pw:x")}), "list"},                       // no current primary
      {nets(4, {}), "list"},
      {nets(4, {item("u1", "secondary", false, "Casa")}), "list"},  // held id, other role
      {nets(4, {item("u1", "primary", false, "Casa2")}), "list"},   // held id, other SSID
      {"{\"networks\":{\"rev\":4,\"items\":{}}}", "list"},
      {nets(4, {u1, item("c2", "primary", true, "Casa")}), "missing:c2"},
      {nets(4, {u1, item("u9", "backup", false, "B")}), "list"},  // a `u` id this board does not hold
      {nets(4, {u1, item("u9", "backup", false, "B", "pw:x")}), "list"},  // ...even with `sealed`
      // A `u` id with `sealed` is refused, held or not (TIN-1536 item 3): the console never seals one.
      {nets(4, {item("u1", "primary", false, "Casa", "pw:zzz")}), "list"},
      {nets(4, {u1, item("u7", "primary", true, "Casa", "pw:x")}), "list"},
      {nets(4, {u1, item("c2", "primary", true, "Casa", "bad")}), "open:c2"},
      {nets(4, {u1, item("c2", "primary", true, "Casa", "pw:a"), item("c3", "backup", false, "B", "bad")}),
       "open:c3"},
  };
  for (const Case &c : cases) {
    WifiList before = l;
    const WifiApplyResult r = apply(l, c.body, "u1", st);
    CHECK_STR(errText(r), c.err);
    // A rejected list changes nothing: no NVS write, same list and nrev.
    CHECK(st.ops.empty());
    CHECK(l.n == before.n && l.nrev == 3);
  }
  // Missing is checked before anything is opened.
  FakeOpener op;
  apply(l, nets(4, {u1, item("c2", "primary", true, "Casa", "pw:a"), item("c3", "backup", false, "B")}), "u1", st,
        &op);
  CHECK(op.calls == 0);
  // A held console id accepts a change of `next`, and ignores a `sealed` it is sent.
  seed(st, l, {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "old"), cred("c2", WIFI_ROLE_PRIMARY, true, "Casa", "nw")},
       3, 1);
  WifiApplyResult r = apply(l, nets(5, {item("c2", "primary", false, "Casa", "pw:zzz")}), "c2", st);
  CHECK(r.err == WIFI_APPLY_OK && l.nrev == 5 && l.n == 1);
  CHECK_STR(std::string(l.c[0].pass, l.c[0].passLen), "nw");
}

static void testApplyOrder() {
  SimStore st;
  WifiList l;
  // Promotion while the switch is still on the old password: c4 (next) becomes current, u1 dropped.
  seed(st, l,
       {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "old"), cred("c4", WIFI_ROLE_PRIMARY, true, "Casa", "new"),
        cred("u2", WIFI_ROLE_BACKUP, false, "Phone", "hot"), cred("c5", WIFI_ROLE_SECONDARY, false, "Piso", "p")},
       6, 2);
  // New list: c4 current, a new secondary next c7, backup kept, secondary c5 kept as current; u1 dropped.
  const WifiApplyResult r = apply(
      l, nets(7, {item("c4", "primary", false, "Casa"), item("u2", "backup", false, "Phone"),
                  item("c5", "secondary", false, "Piso"), item("c7", "secondary", true, "Piso2", "pw:s2")}),
      "u1", st);
  CHECK(r.err == WIFI_APPLY_OK);
  // Order: new ids, kept marks, `next` updates, erases, nrev last.
  const std::vector<std::string> want = {"put c7 next", "put u1 kept", "put c4", "nrev 7"};
  CHECK(st.ops == want);
  CHECK(l.nrev == 7 && l.n == 5);
  // u1 is kept (the switch is on it and has not joined c4) and left out of wifi_list.
  const int u1 = wifiListFind(l, "u1");
  CHECK(u1 >= 0 && l.c[u1].kept);
  String js;
  wifiListAppendJson(js, l);
  CHECK(strstr(js.c_str(), "\"u1\"") == nullptr);
  CHECK(strstr(js.c_str(), "{\"id\":\"c4\",\"role\":\"primary\",\"next\":false,\"ssid\":\"Casa\"}") != nullptr);

  // Power cut after each step: NVS keeps the old nrev unless every step ran, and holds a usable
  // primary in every case (the join logic accepts a role that only has a `next`).
  for (int cut = 0; cut <= static_cast<int>(want.size()); cut++) {
    SimStore s2;
    WifiList l2;
    seed(s2, l2,
         {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "old"), cred("c4", WIFI_ROLE_PRIMARY, true, "Casa", "new"),
          cred("u2", WIFI_ROLE_BACKUP, false, "Phone", "hot"), cred("c5", WIFI_ROLE_SECONDARY, false, "Piso", "p")},
         6, 2);
    s2.failAfter = cut;
    const WifiApplyResult r2 = apply(
        l2, nets(7, {item("c4", "primary", false, "Casa"), item("u2", "backup", false, "Phone"),
                     item("c5", "secondary", false, "Piso"), item("c7", "secondary", true, "Piso2", "pw:s2")}),
        "u1", s2);
    WifiList after;
    s2.load(after);
    if (cut < static_cast<int>(want.size())) {
      CHECK(r2.err == WIFI_APPLY_NVS);
      CHECK(after.nrev == 6);
    } else {
      CHECK(r2.err == WIFI_APPLY_OK && after.nrev == 7);
    }
    // A *listed* primary (current or next, not a kept one) survives every cut.
    bool primary = false;
    for (uint8_t i = 0; i < after.n; i++) {
      primary = primary || (after.c[i].role == WIFI_ROLE_PRIMARY && !after.c[i].kept);
    }
    CHECK(primary);
    // Applying the same list again from the cut state converges.
    s2.failAfter = -1;
    WifiList l3;
    s2.load(l3);
    CHECK(apply(l3, nets(7, {item("c4", "primary", false, "Casa"), item("u2", "backup", false, "Phone"),
                             item("c5", "secondary", false, "Piso"),
                             item("c7", "secondary", true, "Piso2", "pw:s2")}),
                "u1", s2)
              .err == WIFI_APPLY_OK);
    WifiList fin;
    s2.load(fin);
    CHECK(fin.nrev == 7 && fin.n == 5 && wifiListFind(fin, "c7") >= 0);
  }
}

static int keptCount(const WifiList &l) {
  int k = 0;
  for (uint8_t i = 0; i < l.n; i++) k += l.c[i].kept;
  return k;
}

static bool isKept(const WifiList &l, const char *id) {
  const int i = wifiListFind(l, id);
  return i >= 0 && l.c[i].kept;
}

static void testEraseRules() {
  SimStore st;
  WifiList l;
  // The switch is on c4 (listed, same role): the dropped u1 is erased at once.
  seed(st, l, {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "old"), cred("c4", WIFI_ROLE_PRIMARY, true, "Casa", "new")},
       6, 1);
  CHECK(apply(l, nets(7, {item("c4", "primary", false, "Casa")}), "c4", st).err == WIFI_APPLY_OK);
  CHECK(wifiListFind(l, "u1") < 0 && l.n == 1);
  CHECK(st.ops.back() == "nrev 7" && st.ops[st.ops.size() - 2] == "erase u1");

  // New ids are written before anything is erased, nrev last.
  seed(st, l, {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "old"), cred("c4", WIFI_ROLE_PRIMARY, true, "Casa", "new")},
       6, 1);
  CHECK(apply(l, nets(7, {item("c4", "primary", false, "Casa"), item("c9", "backup", false, "Phone", "pw:h")}), "c4", st)
            .err == WIFI_APPLY_OK);
  CHECK((st.ops == std::vector<std::string>{"put c9", "put c4", "erase u1", "nrev 7"}));

  // On the backup: joining backup never counts, the dropped primary is kept (both values).
  seed(st, l,
       {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "old"), cred("c4", WIFI_ROLE_PRIMARY, true, "Casa", "new"),
        cred("u2", WIFI_ROLE_BACKUP, false, "Phone", "hot")},
       6, 2);
  CHECK(apply(l, nets(7, {item("c4", "primary", false, "Casa"), item("u2", "backup", false, "Phone")}), "u2", st)
            .err == WIFI_APPLY_OK);
  CHECK(isKept(l, "u1"));
  // ...and the dropped-without-same-role erase never takes it: its role is still listed.
  CHECK(wifiEraseDroppedNoSameRole(l, "u2", st));
  CHECK(isKept(l, "u1"));
  // Joining c4 later erases it (wifiEraseKept, run by the join glue after the join).
  CHECK(wifiEraseKept(l, WIFI_ROLE_PRIMARY, st));
  CHECK(wifiListFind(l, "u1") < 0 && st.blobs.count("u1") == 0);

  // A replaced backup the switch is not on: erased at once (true) or kept (false).
  seed(st, l, {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a"), cred("u2", WIFI_ROLE_BACKUP, false, "Phone", "hot")},
       6, 2);
  CHECK(apply(l, nets(7, {item("u1", "primary", false, "Casa"), item("c9", "backup", false, "Phone2", "pw:h2")}), "u1",
              st)
            .err == WIFI_APPLY_OK);
  if (kEraseDroppedWithoutSameRole) {
    CHECK(wifiListFind(l, "u2") < 0 && st.blobs.count("u2") == 0);
  } else {
    CHECK(isKept(l, "u2"));
  }
  // A replaced backup the switch is on: kept either way (never erased under it).
  seed(st, l, {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a"), cred("u2", WIFI_ROLE_BACKUP, false, "Phone", "hot")},
       6, 2);
  CHECK(apply(l, nets(7, {item("u1", "primary", false, "Casa"), item("c9", "backup", false, "Phone2", "pw:h2")}), "u2",
              st)
            .err == WIFI_APPLY_OK);
  CHECK(isKept(l, "u2"));
  // After the next join elsewhere it may go (the join glue calls this only with the value true).
  CHECK(wifiEraseDroppedNoSameRole(l, "u1", st));
  CHECK(wifiListFind(l, "u2") < 0);

  // A removed role (secondary gone from the list).
  seed(st, l,
       {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a"), cred("u3", WIFI_ROLE_SECONDARY, false, "S", "s"),
        cred("c8", WIFI_ROLE_SECONDARY, true, "S2", "s2")},
       6, 3);
  CHECK(apply(l, nets(7, {item("u1", "primary", false, "Casa")}), "u1", st).err == WIFI_APPLY_OK);
  if (kEraseDroppedWithoutSameRole) {
    CHECK(wifiListFind(l, "u3") < 0 && wifiListFind(l, "c8") < 0 && l.n == 1);
  } else {
    CHECK(isKept(l, "u3"));  // one per role: the current one wins over a never-joined next
    CHECK(wifiListFind(l, "c8") < 0);
  }

  // The one the switch is on wins over an older kept one.
  seed(st, l,
       {cred("c1", WIFI_ROLE_PRIMARY, false, "Casa", "b"), cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a", true)},
       6, 1);
  CHECK(apply(l, nets(7, {item("c2", "primary", false, "Casa", "pw:c")}), "u1", st).err == WIFI_APPLY_OK);
  CHECK(wifiListFind(l, "u1") >= 0 && wifiListFind(l, "c1") < 0);
  // Not on either (offline): the older kept one stays, the just-dropped current goes.
  seed(st, l,
       {cred("c1", WIFI_ROLE_PRIMARY, false, "Casa", "b"), cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a", true)},
       6, 1);
  CHECK(apply(l, nets(7, {item("c2", "primary", false, "Casa", "pw:c")}), "", st).err == WIFI_APPLY_OK);
  CHECK(isKept(l, "u1") && wifiListFind(l, "c1") < 0);

  // At most two kept in all (7 credentials): a third one goes, the backup first.
  seed(st, l,
       {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a"), cred("u2", WIFI_ROLE_SECONDARY, false, "Piso", "b"),
        cred("u3", WIFI_ROLE_BACKUP, false, "Phone", "c")},
       6, 3);
  CHECK(apply(l, nets(7, {item("c1", "primary", false, "Casa2", "pw:x"), item("c2", "secondary", false, "Piso2", "pw:y"),
                          item("c3", "backup", false, "Phone2", "pw:z")}),
              "", st)
            .err == WIFI_APPLY_OK);
  CHECK(keptCount(l) == 2 && l.n == 5);
  CHECK(wifiListFind(l, "u3") < 0 && st.blobs.count("u3") == 0);
  CHECK(isKept(l, "u1") && isKept(l, "u2"));
  // ...unless the switch is on the backup: then it stays, and a home one goes.
  seed(st, l,
       {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a"), cred("u2", WIFI_ROLE_SECONDARY, true, "Piso", "b"),
        cred("u3", WIFI_ROLE_BACKUP, false, "Phone", "c")},
       6, 3);
  CHECK(apply(l, nets(7, {item("c1", "primary", false, "Casa2", "pw:x"), item("c2", "secondary", false, "Piso2", "pw:y"),
                          item("c3", "backup", false, "Phone2", "pw:z")}),
              "u3", st)
            .err == WIFI_APPLY_OK);
  CHECK(isKept(l, "u3") && isKept(l, "u1") && wifiListFind(l, "u2") < 0);
  // A kept id the console lists again becomes listed (unmarked).
  CHECK(apply(l, nets(8, {item("u1", "primary", false, "Casa")}), "u1", st).err == WIFI_APPLY_OK);
  CHECK(wifiListFind(l, "u1") >= 0 && !l.c[wifiListFind(l, "u1")].kept);

  // The erases report whether they removed anything (the glue bumps the generation only then).
  seed(st, l,
       {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a"), cred("u2", WIFI_ROLE_PRIMARY, false, "Casa", "b", true),
        cred("u3", WIFI_ROLE_BACKUP, false, "Phone", "c", true)},
       6, 3);
  bool removed = false;
  CHECK(wifiEraseKept(l, WIFI_ROLE_SECONDARY, st, &removed) && !removed);
  CHECK(wifiEraseKept(l, WIFI_ROLE_PRIMARY, st, &removed) && removed && wifiListFind(l, "u2") < 0);
  removed = false;
  CHECK(wifiEraseDroppedNoSameRole(l, "u3", st, &removed) && !removed);  // the one the switch is on
  CHECK(wifiEraseDroppedNoSameRole(l, "u1", st, &removed) && removed && wifiListFind(l, "u3") < 0);
  removed = false;
  CHECK(wifiEraseDroppedNoSameRole(l, "u1", st, &removed) && !removed);
}

// TIN-1536 item 8: "joined once" lives in `jn`, outside the blob (0.9.0 reads every blob 0.9.1
// writes), and ranks a kept credential like one that was already kept.
static void testJoinedMark() {
  // The blob is the same with or without the mark; a decoded credential starts unmarked.
  WifiCred c = cred("u3", WIFI_ROLE_PRIMARY, false, "Casa", "pw");
  uint8_t a[kWifiBlobMax];
  uint8_t b[kWifiBlobMax];
  const size_t na = wifiCredEncode(c, a);
  c.joined = true;
  const size_t nb = wifiCredEncode(c, b);
  CHECK(na == nb && memcmp(a, b, na) == 0);
  WifiCred d;
  CHECK(wifiCredDecode("u3", b, nb, d) && !d.joined);

  // Format and parse.
  WifiList l;
  wifiListClear(l);
  l.c[l.n++] = cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a");
  l.c[l.n++] = cred("c2", WIFI_ROLE_PRIMARY, true, "Casa", "b");
  l.c[l.n++] = cred("u9999999", WIFI_ROLE_BACKUP, false, "Phone", "c");
  char jn[kWifiJoinedMax];
  wifiJoinedFormat(l, jn, sizeof(jn));
  CHECK_STR(jn, "");
  l.c[0].joined = true;
  l.c[2].joined = true;
  wifiJoinedFormat(l, jn, sizeof(jn));
  CHECK_STR(jn, "u1,u9999999");
  WifiList m = l;
  for (uint8_t i = 0; i < m.n; i++) m.c[i].joined = false;
  // Stale ids (erased since), malformed ones and empty items are ignored.
  wifiJoinedParse("u1,,gone,U2,toolongid9,c2", m);
  CHECK(m.c[0].joined && m.c[1].joined && !m.c[2].joined);
  for (uint8_t i = 0; i < m.n; i++) m.c[i].joined = false;
  wifiJoinedParse(jn, m);
  CHECK(m.c[0].joined && !m.c[1].joined && m.c[2].joined);
  wifiJoinedParse("", m);
  wifiJoinedParse(nullptr, m);
  // Every slot joined, with the longest ids: fits.
  WifiList full;
  wifiListClear(full);
  for (uint8_t i = 0; i < kWifiSlots; i++) {
    char id[9];
    snprintf(id, sizeof(id), "u%07u", 1000000u + i);
    full.c[full.n] = cred(id, WIFI_ROLE_PRIMARY, false, "S", "p");
    full.c[full.n++].joined = true;
  }
  wifiJoinedFormat(full, jn, sizeof(jn));
  CHECK(strlen(jn) == static_cast<size_t>(kWifiSlots) * 9 - 1);
  // A format that prunes: an erased credential's id is not written back.
  full.n = 1;
  wifiJoinedFormat(full, jn, sizeof(jn));
  CHECK_STR(jn, "u1000000");

  // Rank: on it 3; joined or already kept 2; current 1; next 0.
  WifiCred cur = cred("c1", WIFI_ROLE_PRIMARY, false, "Casa", "a");
  WifiCred nxt = cred("c2", WIFI_ROLE_PRIMARY, true, "Casa", "b");
  CHECK(wifiKeptRank(cur, false, "c1") == 3);
  CHECK(wifiKeptRank(cur, false, "") == 1);
  CHECK(wifiKeptRank(nxt, false, "") == 0);
  CHECK(wifiKeptRank(nxt, true, "") == 2);
  nxt.joined = true;
  CHECK(wifiKeptRank(nxt, false, "") == 2);
  CHECK(wifiKeptRank(nxt, false, "c2") == 3);

  // In an apply: two dropped primaries, offline. The `next` that was joined (e.g. before a reboot
  // the console rolled back) is kept over the current one that never was.
  SimStore st;
  WifiList h;
  seed(st, h, {cred("c1", WIFI_ROLE_PRIMARY, false, "Casa", "a"), cred("c2", WIFI_ROLE_PRIMARY, true, "Casa", "b")}, 6,
       0);
  h.c[wifiListFind(h, "c2")].joined = true;
  CHECK(apply(h, nets(7, {item("c3", "primary", false, "Casa", "pw:c")}), "", st).err == WIFI_APPLY_OK);
  CHECK(isKept(h, "c2") && wifiListFind(h, "c1") < 0);
  CHECK(h.c[wifiListFind(h, "c2")].joined);  // the mark survives the apply (RAM)
  // Without the mark the current one wins, as before.
  seed(st, h, {cred("c1", WIFI_ROLE_PRIMARY, false, "Casa", "a"), cred("c2", WIFI_ROLE_PRIMARY, true, "Casa", "b")}, 6,
       0);
  CHECK(apply(h, nets(7, {item("c3", "primary", false, "Casa", "pw:c")}), "", st).err == WIFI_APPLY_OK);
  CHECK(isKept(h, "c1") && wifiListFind(h, "c2") < 0);
}

// TIN-1536 item 4: a new key only when NVS says it is not there; any other result is a fault.
static void testKeyDecide() {
  const WifiNvsRes OK = WIFI_NVS_OK, NF = WIFI_NVS_NOT_FOUND, ER = WIFI_NVS_ERROR;
  CHECK(wifiKeyDecide(NF, ER, false, ER, 0) == WIFI_KEY_CREATE);  // namespace never written
  CHECK(wifiKeyDecide(ER, ER, false, ER, 0) == WIFI_KEY_FAULT);   // open failed otherwise
  CHECK(wifiKeyDecide(OK, NF, false, ER, 0) == WIFI_KEY_CREATE);  // no `sk` (also after HUECLR)
  CHECK(wifiKeyDecide(OK, ER, false, ER, 0) == WIFI_KEY_FAULT);   // lookup failed
  CHECK(wifiKeyDecide(OK, OK, false, ER, 0) == WIFI_KEY_FAULT);   // `sk` of another type
  CHECK(wifiKeyDecide(OK, OK, true, OK, 32) == WIFI_KEY_USE);
  CHECK(wifiKeyDecide(OK, OK, true, OK, 31) == WIFI_KEY_FAULT);   // short blob
  CHECK(wifiKeyDecide(OK, OK, true, ER, 32) == WIFI_KEY_FAULT);   // read failed (too long, corrupt)
  CHECK(wifiKeyDecide(OK, OK, true, NF, 0) == WIFI_KEY_FAULT);    // vanished between find and read
}

static size_t opIndex(const SimStore &st, const std::string &op) {
  for (size_t i = 0; i < st.ops.size(); i++) {
    if (st.ops[i].rfind(op, 0) == 0) return i;
  }
  return st.ops.size();
}

static void testUsbWrites() {
  SimStore st;
  WifiList l;
  seed(st, l, {}, 0, 0);
  char id[9];
  const uint8_t casa[] = "Casa";
  CHECK(wifiUsbWrite(l, WIFI_ROLE_PRIMARY, casa, 4, "pw", 2, true, st, id) == WIFI_USB_OK);
  CHECK_STR(id, "u1");
  // Counter first, then the credential, then nrev = 0.
  CHECK((st.ops == std::vector<std::string>{"last 1", "put u1", "nrev 0"}));
  const uint8_t phone[] = "Phone";
  CHECK(wifiUsbWrite(l, WIFI_ROLE_BACKUP, phone, 5, "h", 1, false, st, id) == WIFI_USB_OK);
  CHECK_STR(id, "u2");
  // A console list sets nrev; the next USB write sets it back to 0 and replaces current and next.
  CHECK(apply(l, nets(9, {item("u1", "primary", false, "Casa"), item("c3", "primary", true, "Casa", "pw:n"),
                          item("u2", "backup", false, "Phone")}),
              "u1", st)
            .err == WIFI_APPLY_OK);
  CHECK(l.nrev == 9);
  st.ops.clear();
  CHECK(wifiUsbWrite(l, WIFI_ROLE_PRIMARY, casa, 4, "pw2", 3, true, st, id) == WIFI_USB_OK);
  CHECK_STR(id, "u3");
  CHECK(l.nrev == 0 && st.nrev == 0);
  CHECK(wifiListFind(l, "u1") < 0 && wifiListFind(l, "c3") < 0 && wifiListFind(l, "u2") >= 0);
  // Every write that can fail comes before the first erase.
  CHECK(opIndex(st, "nrev 0") < opIndex(st, "erase") && opIndex(st, "put u3") < opIndex(st, "erase"));
  CHECK(opIndex(st, "erase") < st.ops.size());
  // Removing a role takes no id; a later write never reuses one.
  CHECK(wifiUsbWrite(l, WIFI_ROLE_BACKUP, nullptr, 0, "", 0, false, st, id) == WIFI_USB_OK);
  CHECK(id[0] == 0 && wifiListFind(l, "u2") < 0 && l.last == 3);
  CHECK(wifiUsbWrite(l, WIFI_ROLE_BACKUP, phone, 5, "h", 1, false, st, id) == WIFI_USB_OK);
  CHECK_STR(id, "u4");
  // The counter stops at u9999999.
  l.last = kWifiMaxCounter - 1;
  CHECK(wifiUsbWrite(l, WIFI_ROLE_SECONDARY, phone, 5, "h", 1, false, st, id) == WIFI_USB_OK);
  CHECK_STR(id, "u9999999");
  CHECK(wifiUsbWrite(l, WIFI_ROLE_SECONDARY, phone, 5, "h", 1, false, st, id) == WIFI_USB_NVS);
  // A failed write (here nrev) keeps the previous credentials: nothing was erased.
  for (int cut = 0; cut < 3; cut++) {
    seed(st, l, {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a"), cred("c2", WIFI_ROLE_PRIMARY, true, "Casa", "b")}, 4,
         1);
    st.failAfter = cut;
    CHECK(wifiUsbWrite(l, WIFI_ROLE_PRIMARY, casa, 4, "n", 1, true, st, id) == WIFI_USB_NVS);
    st.failAfter = -1;
    CHECK(st.blobs.count("u1") == 1 && st.blobs.count("c2") == 1);
  }
  // A HUENET write keeps the role's kept credential (it was not joined); Improv's erases it.
  seed(st, l,
       {cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a"), cred("u5", WIFI_ROLE_SECONDARY, false, "S", "s", true)}, 4,
       5);
  CHECK(wifiUsbWrite(l, WIFI_ROLE_SECONDARY, phone, 5, "h", 1, false, st, id) == WIFI_USB_OK);
  CHECK(wifiListFind(l, "u5") >= 0);
  CHECK(wifiUsbWrite(l, WIFI_ROLE_PRIMARY, casa, 4, "b", 1, true, st, id) == WIFI_USB_OK);
  CHECK(wifiListFind(l, "u1") < 0 && wifiListCurrentPrimary(l) && strcmp(wifiListCurrentPrimary(l)->id, id) == 0);
}

static void testWifiListJson() {
  WifiList l;
  wifiListClear(l);
  l.c[l.n++] = cred("u1", WIFI_ROLE_PRIMARY, false, "Casa", "a");
  l.c[l.n++] = cred("u2", WIFI_ROLE_BACKUP, false, "Tomas\xe2\x80\x99s \"i\"\x01", "b");
  l.c[l.n++] = cred("u0", WIFI_ROLE_PRIMARY, false, "Old", "c", true);
  String js;
  wifiListAppendJson(js, l);
  CHECK_STR(js.c_str(),
            "[{\"id\":\"u1\",\"role\":\"primary\",\"next\":false,\"ssid\":\"Casa\"},"
            "{\"id\":\"u2\",\"role\":\"backup\",\"next\":false,\"ssid\":\"Tomas\xe2\x80\x99s \\\"i\\\"\\u0001\"}]");
  // No password in it.
  CHECK(strstr(js.c_str(), "\"b\"") == nullptr);
  // What the board sends, the parser reads back byte for byte.
  WifiNetList nl;
  const std::string body = std::string("{\"networks\":{\"rev\":1,\"items\":") + js.c_str() + "}}";
  wifiParseNetworks(body.c_str(), nl);
  CHECK(!nl.malformed && nl.n == 2);
  CHECK(wifiSsidEq(l.c[1], nl.items[1].ssid, nl.items[1].ssidLen));
}

// ---------------------------------------------------------------------------------------------
// usb_line.h

static UsbLineEvent feedLine(UsbLineReader &r, const std::string &s) {
  UsbLineEvent e = USB_LINE_NONE;
  for (char c : s) {
    e = r.feed(static_cast<uint8_t>(c));
  }
  return e;
}

static void testUsbLine() {
  UsbLineReader r;
  r.reset();
  const std::string l320 = "HUE" + std::string(317, 'x');
  CHECK(feedLine(r, l320 + "\n") == USB_LINE_READY && strlen(r.buf) == 320);
  r.reset();
  CHECK(feedLine(r, l320 + "\r\n") == USB_LINE_READY && strlen(r.buf) == 320);
  r.reset();
  CHECK(feedLine(r, l320 + "y\n") == USB_LINE_LONG);
  r.reset();
  CHECK(feedLine(r, l320 + "\ry\n") == USB_LINE_LONG);
  // A long line is discarded up to its `\n`; nothing in it starts a command, and the next line is clean.
  r.reset();
  CHECK(feedLine(r, std::string(400, 'a') + "HUEGET") == USB_LINE_NONE);
  CHECK(r.feed('\n') == USB_LINE_LONG);
  r.reset();
  CHECK(feedLine(r, "HUEGET\n") == USB_LINE_READY);
  CHECK_STR(r.buf, "HUEGET");
}

static void testHuenet() {
  HuenetArgs a;
  CHECK(huenetParse("HUENET backup Tomas%E2%80%99s%20iPhone s3cret%21pw", a) == HUENET_OK);
  CHECK(a.role == WIFI_ROLE_BACKUP);
  CHECK_STR(bytes(a.ssid, a.ssidLen), "Tomas\xe2\x80\x99s iPhone");
  CHECK_STR(bytes(a.pass, a.passLen), "s3cret!pw");
  CHECK(huenetParse("HUENET secondary Casa%c3%a9", a) == HUENET_OK && a.passLen == 0);
  CHECK_STR(bytes(a.ssid, a.ssidLen), "Casa\xc3\xa9");
  CHECK(huenetParse("HUENET backup", a) == HUENET_OK && a.ssidLen == 0);  // removes the role
  CHECK(huenetParse("HUENET", a) == HUENET_ROLE);
  CHECK(huenetParse("HUENET primary Casa pw", a) == HUENET_ROLE);
  CHECK(huenetParse("HUENET guest Casa pw", a) == HUENET_ROLE);
  CHECK(huenetParse("HUENET backup Ca%2 pw", a) == HUENET_ENCODING);
  CHECK(huenetParse("HUENET backup Casa p%zz", a) == HUENET_ENCODING);
  CHECK(huenetParse("HUENET backup Casa pw extra", a) == HUENET_ENCODING);
  CHECK(huenetParse("HUENET backup Ca\x7fsa pw", a) == HUENET_ENCODING);
  CHECK(huenetParse("HUENET backup Ca%01sa pw", a) == HUENET_ENCODING);  // a control byte in the name
  CHECK(huenetParse("HUENET backup Ca%7Fsa pw", a) == HUENET_ENCODING);
  CHECK(huenetParse("HUENET backup Casa p%01w", a) == HUENET_OK);  // the password may hold any byte
  CHECK(huenetParse(("HUENET backup " + std::string(33, 's') + " pw").c_str(), a) == HUENET_SSID);
  CHECK(huenetParse(("HUENET backup Casa " + std::string(65, 'p')).c_str(), a) == HUENET_PASSWORD);
  CHECK(huenetParse("HUENET backup  pw", a) == HUENET_PASSWORD);  // a password with an empty SSID
  // The longest valid line (secondary, 32-byte SSID, 64-byte password, all %HH) fits the reader.
  std::string ssid, pass;
  for (int i = 0; i < 32; i++) ssid += "%E2";
  for (int i = 0; i < 64; i++) pass += "%21";
  const std::string longest = "HUENET secondary " + ssid + " " + pass;
  CHECK(longest.size() == 306);
  UsbLineReader r;
  r.reset();
  CHECK(feedLine(r, longest + "\n") == USB_LINE_READY);
  CHECK(huenetParse(r.buf, a) == HUENET_OK && a.ssidLen == 32 && a.passLen == 64);
}

// ---------------------------------------------------------------------------------------------
// wifi_join.h, with a stub clock

static WifiJoinCand cand(const char *id, uint8_t role, bool next, const char *ssid, bool kept = false) {
  WifiJoinCand c;
  memset(&c, 0, sizeof(c));
  snprintf(c.id, sizeof(c.id), "%s", id);
  c.role = role;
  c.next = next;
  c.kept = kept;
  c.ssidLen = static_cast<uint8_t>(strlen(ssid));
  memcpy(c.ssid, ssid, c.ssidLen);
  return c;
}

static WifiScanAp ap(const char *ssid, int8_t rssi, uint8_t b = 1) {
  WifiScanAp a;
  memset(&a, 0, sizeof(a));
  a.ssidLen = static_cast<uint8_t>(strlen(ssid));
  memcpy(a.ssid, ssid, a.ssidLen);
  a.rssi = rssi;
  a.bssid[5] = b;
  a.channel = 6;
  return a;
}

struct JoinSim {
  WifiJoin j;
  uint32_t now = 1000;
  std::vector<WifiJoinCand> cands;
  std::vector<WifiScanAp> aps;   // what a scan sees
  std::set<std::string> works;   // ids whose join succeeds
  bool connected = false;
  std::string on;
  int8_t rssi = -60;
  uint8_t bssid[6] = {0, 0, 0, 0, 0, 0};
  bool inputBusy = false;
  bool otaPending = false;
  bool usbBusy = false;
  bool netBusy = false;
  bool hueNoAnswer = false;  // one step
  bool hueAnswered = false;  // one step
  std::set<uint8_t> refuse;  // access points (last byte) that refuse every join
  bool hang = false;         // a refused join times out instead of failing at once
  std::function<int(uint8_t)> level;  // the signal of an access point now, for the link and scans
  std::vector<int> joinAps;  // last byte of each JOIN's access point, -1 for none
  uint32_t gen = 0;  // the candidates' list generation (setCandidates)
  bool joinFailed = false;
  bool holdScan = false;          // keep a scan running until finishScan()
  bool scanRunning = false;
  std::vector<WifiAct> acts;      // every action but NONE
  std::vector<std::string> joins;  // ids of JOIN actions, in order
  int reboots = 0;

  void start(uint32_t t = 1000, bool chipUsed = false) {
    now = t;
    j.begin(now, chipUsed);
    j.setCandidates(cands.data(), static_cast<uint8_t>(cands.size()), now, gen);
  }
  void setCands(std::vector<WifiJoinCand> c) {
    cands = c;
    j.setCandidates(cands.data(), static_cast<uint8_t>(cands.size()), now, gen);
  }
  void finishScan() {
    scanRunning = false;
    if (level) {
      for (WifiScanAp &a : aps) a.rssi = static_cast<int8_t>(level(a.bssid[5]));
    }
    j.onScanDone(aps.data(), static_cast<uint8_t>(aps.size()), true, now);
  }
  WifiAct tick(uint32_t dt = 100) {
    now += dt;
    WifiJoinIn in;
    memset(&in, 0, sizeof(in));
    in.now = now;
    in.connected = connected;
    if (level && connected) {
      rssi = static_cast<int8_t>(level(bssid[5]));
    }
    in.hueNoAnswer = hueNoAnswer;
    in.hueAnswered = hueAnswered;
    hueNoAnswer = hueAnswered = false;
    in.rssi = rssi;
    memcpy(in.bssid, bssid, 6);
    in.inputBusy = inputBusy;
    in.otaPending = otaPending;
    in.usbBusy = usbBusy;
    in.netBusy = netBusy;
    in.joinFailed = joinFailed;
    joinFailed = false;
    const WifiAct a = j.step(in);
    if (a.kind != WJA_NONE) {
      acts.push_back(a);
    }
    switch (a.kind) {
      case WJA_SCAN:
        scanRunning = true;
        if (!holdScan) {
          finishScan();
        }
        break;
      case WJA_SCAN_STOP:
        scanRunning = false;
        break;
      case WJA_JOIN: {
        joins.push_back(a.id);
        joinAps.push_back(a.haveAp ? a.bssid[5] : -1);
        connected = false;
        on.clear();
        if (works.count(a.id) && !(a.haveAp && refuse.count(a.bssid[5]))) {
          connected = true;
          on = a.id;
          rssi = a.haveAp ? a.rssi : -60;
          memcpy(bssid, a.bssid, 6);
        } else {
          joinFailed = !hang;
        }
        break;
      }
      case WJA_CHIP_RESTART:
        reboots++;
        connected = false;
        start(now, true);
        break;
      default:
        break;
    }
    return a;
  }
  // Runs until pred() or maxMs of stub time.
  template <typename F>
  bool runUntil(F pred, uint32_t maxMs, uint32_t dt = 100) {
    const uint32_t end = now + maxMs;
    while (static_cast<int32_t>(end - now) > 0) {
      tick(dt);
      if (pred()) {
        return true;
      }
    }
    return false;
  }
  int count(WifiActKind k) const {
    int n = 0;
    for (const WifiAct &a : acts) n += a.kind == k;
    return n;
  }
};

static void testJoinRanking() {
  // Secondary 10 dB stronger: tried first. Ties within 5 dB: primary first, current before next.
  JoinSim s;
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa"), cand("pn", WIFI_ROLE_PRIMARY, true, "Casa"),
             cand("s", WIFI_ROLE_SECONDARY, false, "Piso"), cand("h", WIFI_ROLE_SECONDARY, true, "Hidden"),
             cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  s.aps = {ap("Casa", -70), ap("Piso", -60), ap("Phone", -30)};
  s.start();
  s.runUntil([&] { return s.joins.size() >= 4; }, 60000);
  CHECK((s.joins == std::vector<std::string>{"s", "p", "pn", "h"}));  // backup not yet: home down < 3 min
  JoinSim t;
  t.cands = s.cands;
  t.aps = {ap("Casa", -62), ap("Piso", -58)};
  t.start();
  t.runUntil([&] { return t.joins.size() >= 3; }, 60000);
  CHECK((t.joins == std::vector<std::string>{"p", "pn", "s"}));
  // A next with its own SSID is a network of its own: ranked by signal.
  JoinSim u;
  u.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Old"), cand("pn", WIFI_ROLE_PRIMARY, true, "New")};
  u.aps = {ap("Old", -80), ap("New", -50)};
  u.start();
  u.runUntil([&] { return u.joins.size() >= 2; }, 60000);
  CHECK((u.joins == std::vector<std::string>{"pn", "p"}));
  // Within one SSID, the strongest access point.
  JoinSim m;
  m.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Mesh")};
  m.aps = {ap("Mesh", -80, 1), ap("Mesh", -55, 2), ap("Mesh", -70, 3)};
  m.works = {"p"};
  m.start();
  m.runUntil([&] { return m.connected; }, 10000);
  CHECK(m.bssid[5] == 2 && m.rssi == -55);
  // A list that holds only a `next` (power cut mid-apply) is still joined.
  JoinSim n;
  n.cands = {cand("c4", WIFI_ROLE_PRIMARY, true, "Casa")};
  n.works = {"c4"};
  n.start();
  CHECK(n.runUntil([&] { return n.connected; }, 10000));
  // Kept credentials come after every listed home credential.
  JoinSim k;
  k.cands = {cand("old", WIFI_ROLE_PRIMARY, false, "Casa", true), cand("c4", WIFI_ROLE_PRIMARY, false, "Casa"),
             cand("s", WIFI_ROLE_SECONDARY, false, "Piso")};
  k.aps = {ap("Casa", -40), ap("Piso", -80)};
  k.start();
  k.runUntil([&] { return k.joins.size() >= 3; }, 60000);
  CHECK((k.joins == std::vector<std::string>{"c4", "s", "old"}));
}

static void testJoinBackupDelay() {
  JoinSim s;
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa"), cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  s.aps = {ap("Phone", -40)};
  s.works = {"b"};
  s.start();
  // A router restart (under 3 minutes): the backup is never tried.
  s.runUntil([&] { return false; }, kWifiBackupAfterMs - 5000, 500);
  CHECK(std::find(s.joins.begin(), s.joins.end(), "b") == s.joins.end());
  CHECK(s.count(WJA_JOIN) > 5);  // the home network was tried again and again
  // After 3 minutes of every home network failing: the backup.
  CHECK(s.runUntil([&] { return s.connected; }, 60000, 500));
  CHECK(s.on == "b");
  // No home credential at all: the backup at once.
  JoinSim o;
  o.cands = {cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  o.works = {"b"};
  o.start();
  CHECK(o.runUntil([&] { return o.connected; }, 5000));
  // The home network comes back before 3 minutes: no backup.
  JoinSim h;
  h.cands = s.cands;
  h.aps = {ap("Phone", -40)};
  h.works = {"b"};
  h.start();
  h.runUntil([&] { return false; }, 120000, 500);
  h.works.insert("p");
  h.aps.push_back(ap("Casa", -60));
  CHECK(h.runUntil([&] { return h.connected; }, 30000, 500));
  CHECK(h.on == "p");
}

static void testJoinLeaveBackup() {
  JoinSim s;
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa"), cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  s.aps = {ap("Phone", -40)};
  s.works = {"b"};
  s.start();
  CHECK(s.runUntil([&] { return s.connected; }, kWifiBackupAfterMs + 60000, 500));
  CHECK(s.on == "b");
  // The home network shows up but its join fails (e.g. wrong password): back to the backup at once,
  // then retries 10, 20, 40, 60, 60 minutes apart.
  s.aps.push_back(ap("Casa", -50));
  const uint8_t casa[] = "Casa";
  std::vector<uint32_t> tryTimes;
  size_t seen = s.joins.size();
  s.runUntil([&] {
    if (s.joins.size() > seen) {
      for (size_t i = seen; i < s.joins.size(); i++) {
        if (s.joins[i] == "p") tryTimes.push_back(s.now);
      }
      seen = s.joins.size();
    }
    return tryTimes.size() >= 6;
  }, 5u * 3600u * 1000u, 1000);
  CHECK(tryTimes.size() >= 6);
  // Back on the backup at once after each failed try.
  CHECK(s.runUntil([&] { return s.j.state() == WifiJoin::ST_CONNECTED; }, 5000, 500));
  CHECK(s.on == "b" && s.connected);
  if (tryTimes.size() >= 6) {
    const uint32_t step[] = {10, 20, 40, 60, 60};
    for (int i = 0; i < 5; i++) {
      const uint32_t gap = tryTimes[i + 1] - tryTimes[i];
      // The try waits for the next 60 s scan after the backoff runs out.
      CHECK(gap >= step[i] * 60000u && gap <= step[i] * 60000u + kWifiBackupScanMs + 5000u);
    }
  }
  CHECK(s.j.backoffDelay(casa, 4) == kWifiBackoffMaxMs);
  // The list changes: the backoff resets and the next scan tries at once.
  s.setCands(s.cands);
  CHECK(s.j.backoffDelay(casa, 4) == 0);
  seen = s.joins.size();
  CHECK(s.runUntil([&] { return s.joins.size() > seen && s.joins.back() == "p"; }, kWifiBackupScanMs + 5000, 1000));
  // Now it works: the switch leaves the backup.
  s.works.insert("p");
  CHECK(s.runUntil([&] { return s.on == "p"; }, 12 * 60000, 1000));
}

static void testJoinHiddenFromBackup() {
  JoinSim s;
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Hidden"), cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  s.aps = {ap("Phone", -40)};  // the home network never shows in a scan
  s.works = {"b"};
  s.start();
  CHECK(s.runUntil([&] { return s.on == "b"; }, kWifiBackupAfterMs + 60000, 500));
  const uint32_t onBackup = s.now;
  s.works.insert("p");
  // Tried directly (scan only ranks), on the backoff schedule: first after 10 minutes.
  CHECK(s.runUntil([&] { return s.on == "p"; }, kWifiBackoffFirstMs + kWifiBackupScanMs + 5000, 1000));
  CHECK(s.now - onBackup >= kWifiBackoffFirstMs);
}

static void testJoinScanIdle() {
  JoinSim s;
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa"), cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  s.aps = {ap("Phone", -40)};
  s.works = {"b"};
  s.start();
  CHECK(s.runUntil([&] { return s.on == "b"; }, kWifiBackupAfterMs + 60000, 500));
  // Input keeps coming: no scan while connected.
  s.holdScan = true;
  const int scans = s.count(WJA_SCAN);
  for (int i = 0; i < 200; i++) {
    s.inputBusy = (i % 20) < 2;
    s.tick(1000);
  }
  CHECK(s.count(WJA_SCAN) == scans);
  // 30 s idle: the scan starts; an input edge stops it at once.
  s.inputBusy = false;
  CHECK(s.runUntil([&] { return s.count(WJA_SCAN) > scans; }, kWifiIdleBeforeScanMs + kWifiBackupScanMs, 500));
  CHECK(s.scanRunning);
  s.inputBusy = true;
  const WifiAct a = s.tick(100);
  CHECK(a.kind == WJA_SCAN_STOP);
  CHECK(!s.scanRunning);
  // The home network shows up, but input keeps coming: no move while busy.
  s.aps.push_back(ap("Casa", -50));
  s.works.insert("p");
  s.holdScan = false;
  for (int i = 0; i < 100; i++) {
    s.inputBusy = (i % 10) == 0;
    s.tick(1000);
  }
  CHECK(s.on == "b");
  s.inputBusy = false;
  CHECK(s.runUntil([&] { return s.on == "p"; }, kWifiIdleBeforeScanMs + kWifiBackupScanMs + 5000, 500));
}

static void testJoinRoam() {
  JoinSim s;
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa"), cand("s", WIFI_ROLE_SECONDARY, false, "Piso")};
  s.aps = {ap("Casa", -80, 1)};
  s.works = {"p", "s"};
  s.start();
  CHECK(s.runUntil([&] { return s.on == "p"; }, 10000));
  const int scans = s.count(WJA_SCAN);
  // Poor signal: the first scan after 3 minutes, not before.
  s.aps = {ap("Casa", -80, 1), ap("Piso", -75, 2)};  // only 5 dB better: stay
  s.runUntil([&] { return false; }, kWifiRoamScanMs - 2000, 1000);
  CHECK(s.count(WJA_SCAN) == scans);
  CHECK(s.runUntil([&] { return s.count(WJA_SCAN) > scans; }, 5000, 1000));
  s.tick(1000);
  CHECK(s.on == "p");
  // 10 dB stronger: move, once a second scan a minute later agrees.
  s.aps = {ap("Casa", -80, 1), ap("Piso", -70, 2)};
  CHECK(s.runUntil([&] { return s.on == "s"; }, 2 * kWifiRoamScanMs + kWifiRoamConfirmMs + 5000, 1000));
  // A good signal: no scans at all.
  JoinSim g;
  g.cands = s.cands;
  g.aps = {ap("Casa", -50)};
  g.works = {"p"};
  g.start();
  g.runUntil([&] { return g.on == "p"; }, 10000);
  const int gs = g.count(WJA_SCAN);
  g.runUntil([&] { return false; }, 2 * kWifiRoamScanMs, 1000);
  CHECK(g.count(WJA_SCAN) == gs);
}

static void testJoinRestarts() {
  // Clock near the wrap of a 32-bit millis().
  JoinSim s;
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa")};
  s.start(0xFFFFFFFFu - 10u * 60u * 1000u);
  const uint32_t t0 = s.now;
  CHECK(s.runUntil([&] { return s.count(WJA_DRIVER_RESTART) == 1; }, kWifiDriverRestartMs + 5000, 1000));
  CHECK(s.now - t0 >= kWifiDriverRestartMs);
  CHECK(s.count(WJA_CHIP_RESTART) == 0);
  CHECK(s.runUntil([&] { return s.reboots == 1; }, kWifiDriverRestartMs + 5000, 1000));
  CHECK(s.now - t0 >= kWifiChipRestartMs);
  // Once per outage: after the restart, driver restarts only, for hours, and joins never stop.
  const size_t joins = s.joins.size();
  s.runUntil([&] { return false; }, 5u * 3600u * 1000u, 2000);
  CHECK(s.reboots == 1);
  CHECK(s.count(WJA_DRIVER_RESTART) >= 1 + 9);
  CHECK(s.joins.size() > joins + 100);  // never gives up
  // A hotspot turned on hours later is joined within about a minute.
  s.cands.push_back(cand("b", WIFI_ROLE_BACKUP, false, "Phone"));
  s.setCands(s.cands);
  s.works.insert("b");
  CHECK(s.runUntil([&] { return s.on == "b"; }, 60000, 500));

  // Not while an update waits for its confirmation: driver restarts only.
  JoinSim o;
  o.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa")};
  o.otaPending = true;
  o.start();
  o.runUntil([&] { return false; }, 2 * kWifiChipRestartMs, 2000);
  CHECK(o.reboots == 0);
  CHECK(o.count(WJA_DRIVER_RESTART) >= 3);
  // Confirmed later: the chip restart comes then.
  o.otaPending = false;
  CHECK(o.runUntil([&] { return o.reboots == 1; }, 5000, 1000));
  // A network in between starts a new outage.
  JoinSim c;
  c.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa")};
  c.start(1000, true);
  c.works = {"p"};
  CHECK(c.runUntil([&] { return c.j.state() == WifiJoin::ST_CONNECTED; }, 5000));
  CHECK(!c.j.chipRestartUsed());
}

static const WifiAct *lastOf(const JoinSim &s, WifiActKind k) {
  const WifiAct *found = nullptr;
  for (const WifiAct &a : s.acts) {
    if (a.kind == k) found = &a;
  }
  return found;
}

static void testJoinErasesKept() {
  // Joined a listed credential of a home role: its kept ones may go (both values).
  JoinSim s;
  s.cands = {cand("c4", WIFI_ROLE_PRIMARY, false, "Casa"), cand("u1", WIFI_ROLE_PRIMARY, false, "Casa", true)};
  s.aps = {ap("Casa", -50)};
  s.works = {"c4"};
  s.start();
  CHECK(s.runUntil([&] { return s.count(WJA_ERASE_KEPT) == 1; }, 10000));
  CHECK(s.on == "c4");
  const WifiAct *e = lastOf(s, WJA_ERASE_KEPT);
  CHECK(e && e->role == WIFI_ROLE_PRIMARY && !e->dropped);
  // Joining the kept one itself erases nothing; nor does joining the backup, and the
  // dropped-without-same-role rule never takes a kept home credential whose role is listed.
  JoinSim k;
  k.cands = {cand("c4", WIFI_ROLE_PRIMARY, false, "Casa"), cand("u1", WIFI_ROLE_PRIMARY, false, "Casa", true),
             cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  k.aps = {ap("Casa", -50)};
  k.works = {"u1", "b"};
  k.start();
  CHECK(k.runUntil([&] { return k.on == "u1"; }, 20000));
  k.runUntil([&] { return false; }, 5000);
  CHECK(k.count(WJA_ERASE_KEPT) == 0);
  JoinSim b;
  b.cands = {cand("c4", WIFI_ROLE_PRIMARY, false, "Casa"), cand("u1", WIFI_ROLE_PRIMARY, false, "Casa", true),
             cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  b.aps = {ap("Phone", -40)};
  b.works = {"b"};
  b.start();
  CHECK(b.runUntil([&] { return b.on == "b"; }, kWifiBackupAfterMs + 60000, 500));
  b.runUntil([&] { return false; }, 5000);
  CHECK(b.count(WJA_ERASE_KEPT) == 0);
}

// kEraseDroppedWithoutSameRole: a kept backup, or a kept credential of a removed role, is erased
// after the next successful join elsewhere; never on leaving it.
static void testJoinErasesDropped() {
  const int want = kEraseDroppedWithoutSameRole ? 1 : 0;
  // A kept backup from before a reboot (the machine starts fresh): erased after the first join.
  JoinSim s;
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa"), cand("ob", WIFI_ROLE_BACKUP, false, "Old", true),
             cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  s.aps = {ap("Casa", -50)};
  s.works = {"p"};
  s.start();
  CHECK(s.runUntil([&] { return s.j.state() == WifiJoin::ST_CONNECTED; }, 10000));
  s.runUntil([&] { return false; }, 2000);
  CHECK(s.count(WJA_ERASE_KEPT) == want);
  const WifiAct *e = lastOf(s, WJA_ERASE_KEPT);
  if (want) {
    CHECK(e && e->dropped && e->role == 0 && strcmp(e->id, "p") == 0);
  }
  // A kept credential of a removed role (no listed secondary).
  JoinSim r;
  r.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa"), cand("os", WIFI_ROLE_SECONDARY, false, "Gone", true)};
  r.aps = {ap("Casa", -50)};
  r.works = {"p"};
  r.start();
  CHECK(r.runUntil([&] { return r.j.state() == WifiJoin::ST_CONNECTED; }, 10000));
  r.runUntil([&] { return false; }, 2000);
  CHECK(r.count(WJA_ERASE_KEPT) == want);
  // On the kept backup itself: nothing while on it, nothing on leaving it, then erased after the
  // switch joins a home network.
  JoinSim o;
  o.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa"), cand("ob", WIFI_ROLE_BACKUP, false, "Old", true)};
  o.aps = {ap("Old", -40)};
  o.works = {"ob"};
  o.start();
  CHECK(o.runUntil([&] { return o.on == "ob"; }, kWifiBackupAfterMs + 60000, 500));
  o.runUntil([&] { return false; }, 5000);
  CHECK(o.count(WJA_ERASE_KEPT) == 0);
  o.works.clear();
  o.connected = false;  // the hotspot goes away: leaving it
  o.runUntil([&] { return false; }, 30000, 500);
  CHECK(o.count(WJA_ERASE_KEPT) == 0);
  o.works = {"p"};
  CHECK(o.runUntil([&] { return o.j.state() == WifiJoin::ST_CONNECTED && o.on == "p"; }, 60000, 500));
  o.runUntil([&] { return false; }, 2000);
  CHECK(o.count(WJA_ERASE_KEPT) == want);
}

// TIN-1536 item 2: no roam or backup scan, and no move, while the switch's own TLS may be open.
static void testJoinNetBusy() {
  JoinSim s;
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa"), cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  s.aps = {ap("Phone", -40)};
  s.works = {"b"};
  s.start();
  CHECK(s.runUntil([&] { return s.on == "b"; }, kWifiBackupAfterMs + 60000, 500));
  // Busy the whole time: no scan starts, however long.
  const int scans = s.count(WJA_SCAN);
  s.netBusy = true;
  s.runUntil([&] { return false; }, 5 * kWifiBackupScanMs, 1000);
  CHECK(s.count(WJA_SCAN) == scans);
  // Quiet: the scan starts at once (it was due), and stops as soon as a request starts.
  s.netBusy = false;
  s.holdScan = true;
  const WifiAct a = s.tick(100);
  CHECK(a.kind == WJA_SCAN && s.scanRunning);
  s.netBusy = true;
  const WifiAct st = s.tick(100);
  CHECK(st.kind == WJA_SCAN_STOP && !s.scanRunning);
  // Results that arrive while busy are dropped: the home network is there, but no move.
  s.aps.push_back(ap("Casa", -50));
  s.works.insert("p");
  s.holdScan = false;
  s.netBusy = false;
  s.holdScan = true;
  CHECK(s.tick(100).kind == WJA_SCAN);  // due again at once after the stop
  s.netBusy = true;
  s.finishScan();  // completes in the same pass the request starts
  s.tick(100);
  CHECK(s.on == "b");
  const size_t joins = s.joins.size();
  s.runUntil([&] { return false; }, 3000, 100);
  CHECK(s.joins.size() == joins);
  // Quiet again: the scan runs at once and the switch moves.
  s.holdScan = false;
  s.netBusy = false;
  CHECK(s.runUntil([&] { return s.on == "p"; }, 5000, 100));

  // Without a network nothing waits for it: outage scans and joins go on while busy.
  JoinSim o;
  o.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa")};
  o.aps = {ap("Casa", -50)};
  o.works = {"p"};
  o.netBusy = true;
  o.start();
  CHECK(o.runUntil([&] { return o.on == "p"; }, 10000));
  CHECK(o.count(WJA_SCAN) >= 1);
}

// TIN-1536 item 1: the migration fallback, a kept primary that is not in the list.
static void testJoinFallback() {
  // Only the fallback: joined, and nothing is erased for its role.
  JoinSim s;
  s.cands = {cand(kWifiFallbackId, WIFI_ROLE_PRIMARY, false, "Casa", true)};
  s.aps = {ap("Casa", -50)};
  s.works = {kWifiFallbackId};
  s.start();
  CHECK(s.runUntil([&] { return s.on == kWifiFallbackId; }, 10000));
  s.runUntil([&] { return false; }, 5000);
  CHECK(s.count(WJA_ERASE_KEPT) == 0);
  // With a listed secondary: tried after it, never a roam target, even 30 dB stronger.
  JoinSim r;
  r.cands = {cand("s", WIFI_ROLE_SECONDARY, false, "Piso"), cand(kWifiFallbackId, WIFI_ROLE_PRIMARY, false, "Casa", true)};
  r.aps = {ap("Piso", -85, 1), ap("Casa", -40, 2)};
  r.works = {"s", kWifiFallbackId};
  r.start();
  CHECK(r.runUntil([&] { return r.on == "s"; }, 10000));
  CHECK(r.joins.front() == "s");
  r.runUntil([&] { return false; }, 3 * kWifiRoamScanMs, 1000);
  CHECK(r.on == "s");
  CHECK(r.count(WJA_SCAN) >= 2);  // it did look
  // The secondary goes away: the fallback is joined (last resort), still without an erase.
  r.works.erase("s");
  r.connected = false;
  CHECK(r.runUntil([&] { return r.on == kWifiFallbackId; }, 60000, 500));
  r.runUntil([&] { return false; }, 5000);
  CHECK(r.count(WJA_ERASE_KEPT) == 0);
  // The dropped-without-same-role rule (both values): no listed primary, so the fallback looks
  // like a kept primary of a removed role, yet joining the backup erases nothing for it.
  JoinSim b;
  b.cands = {cand(kWifiFallbackId, WIFI_ROLE_PRIMARY, false, "Casa", true), cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  b.aps = {ap("Phone", -40)};
  b.works = {"b"};
  b.start();
  CHECK(b.runUntil([&] { return b.on == "b"; }, kWifiBackupAfterMs + 60000, 500));
  b.runUntil([&] { return false; }, 5000);
  CHECK(b.count(WJA_ERASE_KEPT) == 0);
  // ...while a real kept credential beside it still goes (kEraseDroppedWithoutSameRole only).
  JoinSim k;
  k.cands = {cand(kWifiFallbackId, WIFI_ROLE_PRIMARY, false, "Casa", true), cand("b", WIFI_ROLE_BACKUP, false, "Phone"),
             cand("ob", WIFI_ROLE_BACKUP, false, "Old", true)};
  k.aps = {ap("Phone", -40)};
  k.works = {"b"};
  k.start();
  CHECK(k.runUntil([&] { return k.on == "b"; }, kWifiBackupAfterMs + 60000, 500));
  k.runUntil([&] { return false; }, 5000);
  CHECK(k.count(WJA_ERASE_KEPT) == (kEraseDroppedWithoutSameRole ? 1 : 0));
  CHECK(!wifiIdValid(kWifiFallbackId));
}

// TIN-1536 items 5 and 6: an erase carries the generation it was decided on, and a dropped one is
// decided again (rearmAfterJoin, or after USB) on the current candidates, only while connected.
static void testJoinEraseRearm() {
  JoinSim s;
  s.gen = 1;
  s.cands = {cand("c4", WIFI_ROLE_PRIMARY, false, "Casa"), cand("u1", WIFI_ROLE_PRIMARY, false, "Casa", true)};
  s.aps = {ap("Casa", -50)};
  s.works = {"c4"};
  s.start();
  CHECK(s.runUntil([&] { return s.count(WJA_JOINED) == 1; }, 10000));
  // The list changes (generation 2) between the decision and its action: the action carries 1.
  s.gen = 2;
  s.setCands(s.cands);
  WifiAct e = s.tick(100);
  CHECK(e.kind == WJA_ERASE_KEPT && e.gen == 1 && e.role == WIFI_ROLE_PRIMARY);
  // The glue dropped it (generation moved): re-armed while connected, decided on generation 2.
  s.j.rearmAfterJoin();
  e = s.tick(100);
  CHECK(e.kind == WJA_ERASE_KEPT && e.gen == 2);
  // Nothing more without a re-arm.
  const int erases = s.count(WJA_ERASE_KEPT);
  s.runUntil([&] { return false; }, 5000);
  CHECK(s.count(WJA_ERASE_KEPT) == erases);
  // Re-armed, but the link drops in the same step: nothing; and nothing once disconnected.
  s.j.rearmAfterJoin();
  s.connected = false;
  s.works.clear();
  e = s.tick(100);
  CHECK(e.kind != WJA_ERASE_KEPT);
  s.runUntil([&] { return false; }, 5000);
  CHECK(s.count(WJA_ERASE_KEPT) == erases);
  // Back on a network with u1 still kept, and the re-arm from before the disconnect still set:
  // exactly one erase, decided on the current candidates (never two).
  s.gen = 3;
  s.setCands(s.cands);
  s.works = {"c4"};
  CHECK(s.runUntil([&] { return s.j.state() == WifiJoin::ST_CONNECTED; }, 30000, 500));
  s.runUntil([&] { return false; }, 5000);
  CHECK(s.count(WJA_ERASE_KEPT) == erases + 1);

  // Improv takes the radio right after a join: the queued erase is dropped there, and decided
  // again once the switch is connected after USB.
  JoinSim u;
  u.cands = {cand("c4", WIFI_ROLE_PRIMARY, false, "Casa"), cand("u1", WIFI_ROLE_PRIMARY, false, "Casa", true)};
  u.aps = {ap("Casa", -50)};
  u.works = {"c4"};
  u.start();
  CHECK(u.runUntil([&] { return u.count(WJA_JOINED) == 1; }, 10000));
  u.usbBusy = true;
  u.tick(100);
  u.tick(100);
  CHECK(u.count(WJA_ERASE_KEPT) == 0);
  u.usbBusy = false;
  CHECK(u.runUntil([&] { return u.count(WJA_ERASE_KEPT) == 1; }, 2000));
  const WifiAct *ue = lastOf(u, WJA_ERASE_KEPT);
  CHECK(ue && ue->role == WIFI_ROLE_PRIMARY);
}

// --- access points: smoothed signal, schedule, margins, refusals, presses without an answer ---

// One network with two access points, on number 1.
static void meshOn1(JoinSim &s, int first, int second) {
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Mesh")};
  s.aps = {ap("Mesh", static_cast<int8_t>(first), 1)};
  s.works = {"p"};
  s.start();
  CHECK(s.runUntil([&] { return s.j.state() == WifiJoin::ST_CONNECTED; }, 10000));
  s.aps.push_back(ap("Mesh", static_cast<int8_t>(second), 2));
}

static std::vector<uint32_t> scanTimes(JoinSim &s, uint32_t ms) {
  std::vector<uint32_t> at;
  int n = s.count(WJA_SCAN);
  const uint32_t t0 = s.now;
  s.runUntil([&] {
    if (s.count(WJA_SCAN) > n) {
      n = s.count(WJA_SCAN);
      at.push_back((s.now - t0) / 1000);
    }
    return false;
  }, ms, 1000);
  return at;
}

static bool near(uint32_t a, uint32_t b) { return a + 3 >= b && a <= b + 3; }

static void testApSchedule() {
  // -72 dBm (not looked at before 0.11.0): 3, 6, 12, 15, 15 minutes apart, and no move for 5 dB.
  JoinSim s;
  meshOn1(s, -72, -67);
  const std::vector<uint32_t> at = scanTimes(s, 55u * 60000u);
  CHECK(at.size() == 5);
  if (at.size() == 5) {
    CHECK(near(at[0], 180) && near(at[1], 540) && near(at[2], 1260) && near(at[3], 2160) && near(at[4], 3060));
  }
  CHECK(s.bssid[5] == 1 && s.joins.size() == 1);
  // -70 itself is not below -70.
  JoinSim g;
  meshOn1(g, -70, -40);
  CHECK(scanTimes(g, 40u * 60000u).empty());
  // 10 dB: moves after two looks a minute apart, to that access point, and the schedule starts again.
  JoinSim m;
  meshOn1(m, -72, -62);
  CHECK(!m.runUntil([&] { return m.bssid[5] == 2; }, kWifiRoamScanMs + kWifiRoamConfirmMs - 5000, 1000));
  CHECK(m.count(WJA_SCAN) == 2);
  CHECK(m.runUntil([&] { return m.bssid[5] == 2; }, 10000, 1000));
  m.tick(100);
  CHECK(m.j.state() == WifiJoin::ST_CONNECTED && m.j.roamGap() == kWifiRoamScanMs);
  const WifiAct *joined = lastOf(m, WJA_JOINED);
  CHECK(joined && joined->haveAp && joined->bssid[5] == 2);
  // A scan that input stops does not count: it runs again once idle, and the gap stays.
  JoinSim i;
  meshOn1(i, -72, -65);
  i.holdScan = true;
  CHECK(i.runUntil([&] { return i.scanRunning; }, kWifiRoamScanMs + 5000, 1000));
  i.inputBusy = true;
  CHECK(i.tick(100).kind == WJA_SCAN_STOP);
  i.inputBusy = false;
  CHECK(!i.runUntil([&] { return i.scanRunning; }, kWifiIdleBeforeScanMs - 2000, 1000));
  CHECK(i.runUntil([&] { return i.scanRunning; }, 5000, 1000));
  CHECK(i.j.roamGap() == kWifiRoamScanMs);
}

static void testApMargin() {
  // 6 dB is enough from -71 down, seen in three scans a minute apart.
  JoinSim s;
  meshOn1(s, -71, -65);
  CHECK(s.runUntil([&] { return s.count(WJA_SCAN) == 2; }, kWifiRoamScanMs + 5000, 1000));
  s.tick(1000);
  CHECK(!s.runUntil([&] { return s.bssid[5] == 2; }, kWifiRoamConfirmMs + 5000, 1000));
  CHECK(s.count(WJA_SCAN) == 3);
  CHECK(s.runUntil([&] { return s.bssid[5] == 2; }, kWifiRoamConfirmMs, 1000));
  // 5 dB is not enough.
  JoinSim f;
  meshOn1(f, -78, -73);
  f.runUntil([&] { return false; }, 2u * 3600u * 1000u, 1000);
  CHECK(f.joins.size() == 1);
  // Seen once and not again: no move, and the next look is not later than before.
  JoinSim o;
  meshOn1(o, -78, -72);
  CHECK(o.runUntil([&] { return o.count(WJA_SCAN) == 2; }, kWifiRoamScanMs + 5000, 1000));
  o.aps[1].rssi = -76;
  o.runUntil([&] { return false; }, kWifiRoamConfirmMs + 5000, 1000);
  CHECK(o.count(WJA_SCAN) == 3 && o.joins.size() == 1);
  CHECK(o.j.roamGap() == kWifiRoamScanMs);
  // The next look is about the same access point: another one at 6 dB does not confirm it.
  o.aps[1].rssi = -72;
  CHECK(o.runUntil([&] { return o.count(WJA_SCAN) == 4; }, kWifiRoamScanMs + 5000, 1000));
  o.aps[1] = ap("Mesh", -72, 3);
  o.runUntil([&] { return false; }, kWifiRoamConfirmMs + 5000, 1000);
  CHECK(o.count(WJA_SCAN) == 5 && o.joins.size() == 1);
  // A look that finds no candidate at all does widen it.
  o.aps[1].rssi = -76;
  CHECK(o.runUntil([&] { return o.count(WJA_SCAN) == 6; }, kWifiRoamScanMs + 5000, 1000));
  o.tick(1000);
  CHECK(o.j.roamGap() == 2 * kWifiRoamScanMs);
  // The signal got usable (-70) between looks: no move, whatever the scan says.
  JoinSim n;
  meshOn1(n, -72, -45);
  n.holdScan = true;
  CHECK(n.runUntil([&] { return n.scanRunning; }, kWifiRoamScanMs + 5000, 1000));
  n.finishScan();
  CHECK(n.runUntil([&] { return n.scanRunning; }, kWifiRoamConfirmMs + 5000, 1000));
  n.rssi = -60;
  n.runUntil([&] { return false; }, 5000, 1000);
  n.finishScan();
  n.tick(1000);
  CHECK(n.joins.size() == 1);
  // The smoothed signal decides: one bad second (-85) in a -72 link moves nothing.
  JoinSim b;
  meshOn1(b, -72, -66);
  b.runUntil([&] { return false; }, kWifiRoamScanMs - 3000, 1000);
  b.rssi = -85;
  b.runUntil([&] { return b.count(WJA_SCAN) == 2; }, 1000, 1000);
  b.tick(1000);
  b.rssi = -72;
  b.runUntil([&] { return false; }, kWifiRoamConfirmMs + 60000, 1000);
  CHECK(b.joins.size() == 1);
  CHECK(b.j.signal() <= -71 && b.j.signal() >= -73);
}

struct NoisyDays {
  int moves = 0;      // voluntary moves in all days
  int maxPerDay = 0;
  double better = 0;  // share of the time on the better access point, 0 to 1
};

// `days` separate days on access point 1 at `mean`, with 2 `diff` dB stronger, and normal noise
// of `sigma` dB on every reading (link and scans).
static NoisyDays noisyDays(double mean, double diff, double sigma, int days) {
  NoisyDays r;
  uint32_t on2 = 0;
  for (int day = 1; day <= days; day++) {
    std::mt19937 rng(static_cast<unsigned>(day));
    std::normal_distribution<double> noise(0, sigma);
    JoinSim s;
    s.level = [&](uint8_t b) { return static_cast<int>(mean + (b == 2 ? diff : 0) + noise(rng) - 0.5); };
    meshOn1(s, static_cast<int>(mean), static_cast<int>(mean));
    s.runUntil([&] {
      on2 += s.bssid[5] == 2;
      return false;
    }, 24u * 3600u * 1000u, 1000);
    const int m = static_cast<int>(s.joins.size()) - 1;
    r.moves += m;
    r.maxPerDay = m > r.maxPerDay ? m : r.maxPerDay;
  }
  r.better = on2 / (days * 86400.0);
  return r;
}

static void testApNoBackAndForth() {
  // Moves a day (and the most in one day), and time on the better access point.
  const int days = 5;
  for (const int mean : {-72, -78}) {
    for (const int diff : {0, 3, 6, 8, 10}) {
      printf("  %d dBm, other +%2d dB:", mean, diff);
      for (const int sigma : {3, 4, 5, 6}) {
        const NoisyDays r = noisyDays(mean, diff, sigma, days);
        printf("  noise %d: %.2f (%d) %3.0f%%", sigma, r.moves / static_cast<double>(days), r.maxPerDay, r.better * 100);
        CHECK(r.maxPerDay <= (sigma <= 4 ? 2 : 6));     // no back-and-forth, whatever the difference
        CHECK(diff < 6 || (r.better > 0.85 && r.moves <= 2 * days));  // and the better one is found
      }
      printf("\n");
    }
  }
  // What noise does not explain: each access point always looks 12 dB better from the other one.
  // The stay after a move bounds it: 15, 30, 60, then 120 minutes.
  JoinSim s;
  uint8_t cur = 1;
  s.level = [&](uint8_t b) { return b == cur ? -78 : -66; };
  meshOn1(s, -78, -66);
  std::vector<uint32_t> at;
  size_t seen = s.joins.size();
  s.runUntil([&] {
    if (s.joins.size() > seen) {
      seen = s.joins.size();
      cur = s.bssid[5];
      at.push_back(s.now / 60000);
    }
    return false;
  }, 24u * 3600u * 1000u, 1000);
  CHECK(at.size() >= 5 && at.size() <= 15);
  if (at.size() >= 5) {
    CHECK(at[1] - at[0] >= 15 && at[2] - at[1] >= 30 && at[3] - at[2] >= 60 && at[4] - at[3] >= 120);
  }
  // Six quiet hours: the stay starts again at 15 minutes.
  s.level = [](uint8_t) { return -60; };
  s.runUntil([&] { return false; }, kWifiMoveCalmMs + 5000, 1000);
  CHECK(s.j.moveHold() == 0);
}

static void testApRefusedJoin() {
  // The strongest refuses: the next try is another access point of the same network, at once.
  JoinSim s;
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Mesh"), cand("s", WIFI_ROLE_SECONDARY, false, "Piso")};
  s.aps = {ap("Mesh", -50, 1), ap("Mesh", -70, 2), ap("Mesh", -72, 3), ap("Piso", -85, 9)};
  s.works = {"p"};
  s.refuse = {1};
  s.start();
  CHECK(s.runUntil([&] { return s.j.state() == WifiJoin::ST_CONNECTED; }, 10000));
  CHECK((s.joinAps == std::vector<int>{1, 2}));
  CHECK(s.count(WJA_SCAN) == 1);
  uint8_t b1[6] = {0, 0, 0, 0, 0, 1};
  CHECK(s.j.apJoinFails("p", b1) == 1);
  const WifiAct *f = lastOf(s, WJA_JOIN_FAILED);
  CHECK(f && f->haveAp && f->bssid[5] == 1);
  // It is remembered for some minutes: after a drop the switch starts with the one that worked…
  s.connected = false;
  s.joinAps.clear();
  CHECK(s.runUntil([&] { return s.connected; }, 10000));
  CHECK((s.joinAps == std::vector<int>{2}));
  // …and after that with the strongest again.
  s.runUntil([&] { return false; }, kWifiJoinFailKeepMs, 1000);
  CHECK(s.j.apJoinFails("p", b1) == 0);
  s.refuse = {};
  s.connected = false;
  s.joinAps.clear();
  CHECK(s.runUntil([&] { return s.connected; }, 10000));
  CHECK((s.joinAps == std::vector<int>{1}));
  // All refuse: two per pass and credential, the other networks still get their turn, and every
  // access point is reached.
  JoinSim a;
  a.cands = s.cands;
  a.aps = s.aps;
  a.start();
  a.runUntil([&] { return a.joins.size() >= 6; }, 60000);
  CHECK(a.joins.size() >= 6);
  a.joinAps.resize(6);
  CHECK((a.joinAps == std::vector<int>{1, 2, 9, 3, 9, 1}));
  JoinSim d;
  d.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Mesh")};
  d.aps = {ap("Mesh", -50, 1), ap("Mesh", -60, 2)};
  d.works = {"p"};
  d.refuse = {1};
  d.start();
  // A record goes with its credential.
  JoinSim c;
  c.cands = d.cands;
  c.aps = d.aps;
  c.works = {"p"};
  c.refuse = {1};
  c.start();
  CHECK(c.runUntil([&] { return c.connected; }, 10000));
  c.setCands({cand("c9", WIFI_ROLE_PRIMARY, false, "Mesh")});
  CHECK(c.j.apJoinFails("p", b1) == 0);
  // More access points than records: the oldest failure makes room, nothing breaks.
  JoinSim m;
  m.cands = d.cands;
  for (uint8_t i = 1; i <= 12; i++) m.aps.push_back(ap("Mesh", static_cast<int8_t>(-40 - i), i));
  m.start();
  m.runUntil([&] { return false; }, 120000, 100);
  CHECK(std::set<int>(m.joinAps.begin(), m.joinAps.end()).size() >= 8);
}

// On the backup, with the `refusing` strongest access points of the home network refusing every
// join: how long until the switch is on the weaker one that works. 0: never, in 7 days.
static uint32_t homeFromBackup(int refusing) {
  JoinSim s;
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Mesh"), cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  s.aps = {ap("Phone", -40, 99)};
  s.works = {"b"};
  s.start();
  CHECK(s.runUntil([&] { return s.connected; }, kWifiBackupAfterMs + 60000, 500));
  CHECK(s.on == "b");
  for (int i = 1; i <= refusing; i++) {
    s.aps.push_back(ap("Mesh", static_cast<int8_t>(-45 - i), static_cast<uint8_t>(i)));
    s.refuse.insert(static_cast<uint8_t>(i));
  }
  s.aps.push_back(ap("Mesh", -66, 50));
  s.works.insert("p");
  const uint32_t t0 = s.now;
  return s.runUntil([&] { return s.on == "p"; }, 7u * 86400u * 1000u, 1000) ? s.now - t0 : 0;
}

static void testApRefusedFromBackup() {
  for (int refusing = 0; refusing <= 4; refusing++) {
    const uint32_t ms = homeFromBackup(refusing);
    printf("  backup, %d stronger access points refuse: home after %u min\n", refusing, ms / 60000);
    CHECK(ms && ms <= 60u * 60u * 1000u);
  }
}

// The router was down for long (only it in sight, many refusals) and the switch is on the backup.
// It works again, and a newcomer of the same network refuses: the newcomer must not go first for
// hours just because it failed less often.
static void testApBackAfterLongOutage() {
  for (const bool hang : {false, true}) {
    JoinSim s;
    s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Mesh"), cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
    s.aps = {ap("Mesh", -50, 1), ap("Phone", -40, 99)};
    s.works = {"p", "b"};
    s.refuse = {1};
    s.hang = hang;
    s.start();
    CHECK(s.runUntil([&] { return s.on == "b"; }, kWifiBackupAfterMs + 120000, 500));
    s.runUntil([] { return false; }, 2u * 3600u * 1000u, 1000);  // more refusals from the backup
    CHECK(s.on == "b");
    s.refuse = {2};
    s.aps.push_back(ap("Mesh", -45, 2));
    const uint32_t t0 = s.now;
    CHECK(s.runUntil([&] { return s.on == "p"; }, 125u * 60u * 1000u, 1000));
    printf("  router back after a long outage%s: home after %u min\n", hang ? ", timeouts" : "", (s.now - t0) / 60000);
  }
}

// Two passwords for one network (a change under way) and five access points that refuse: every
// failure is remembered, so the weaker one that works is reached.
static void testApRefusedTwoCredentials() {
  JoinSim s;
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Mesh"), cand("pn", WIFI_ROLE_PRIMARY, true, "Mesh"),
             cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  s.aps = {ap("Phone", -40, 99)};
  s.works = {"b"};
  s.start();
  CHECK(s.runUntil([&] { return s.on == "b"; }, kWifiBackupAfterMs + 120000, 500));
  for (int i = 1; i <= 5; i++) {
    s.aps.push_back(ap("Mesh", static_cast<int8_t>(-45 - i), static_cast<uint8_t>(i)));
    s.refuse.insert(static_cast<uint8_t>(i));
  }
  s.aps.push_back(ap("Mesh", -66, 50));
  s.works.insert("p");
  CHECK(s.runUntil([&] { return s.on == "p"; }, 4u * 3600u * 1000u, 1000));
}

struct FlakyDay {
  double onA = 0;     // share of the day on A
  int offline = 0;    // seconds without a network
  int drops = 0;
};

// A day next to A (1, -60 dBm), which refuses for the first `refuseS` seconds, and B (2), whose
// link drops every 60 to 240 s (or never). hang: a refusal is a timeout, not an answer.
static FlakyDay flakyDay(int levelB, uint32_t refuseS, bool hang, bool drops = true) {
  std::mt19937 rng(7);
  std::uniform_int_distribution<uint32_t> life(60, 240);
  FlakyDay r;
  JoinSim s;
  s.level = [&](uint8_t b) { return b == 1 ? -60 : levelB; };
  s.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Mesh")};
  s.aps = {ap("Mesh", -60, 1), ap("Mesh", static_cast<int8_t>(levelB), 2)};
  s.works = {"p"};
  s.refuse = {1};
  s.hang = hang;
  s.start();
  uint32_t dropAt = 0;
  int onA = 0;
  for (uint32_t t = 0; t < 86400; t++) {
    if (t == refuseS) s.refuse = {};
    const bool onB = s.connected && s.bssid[5] == 2;
    if (!onB) {
      dropAt = 0;
    } else if (!dropAt) {
      dropAt = t + life(rng);
    } else if (drops && t >= dropAt) {
      s.connected = false;
      dropAt = 0;
      r.drops++;
    }
    s.tick(1000);
    r.offline += !s.connected;
    onA += s.connected && s.bssid[5] == 1;
  }
  r.onA = onA / 86400.0;
  return r;
}

static void testApBriefRefusal() {
  // A was only starting: at the first outage some minutes later the switch is back on it, with B
  // very weak and with B good enough that no roam scan ever runs.
  for (const int b : {-86, -65}) {
    for (const bool hang : {false, true}) {
      const FlakyDay r = flakyDay(b, 20, hang);
      printf("  A refuses 20 s, B at %d%s: %.1f%% on A, %d drops, %d s offline\n", b, hang ? ", timeouts" : "",
             r.onA * 100, r.drops, r.offline);
      CHECK(r.onA > 0.98 && r.drops <= 8 && r.offline < 120);
    }
  }
  // A refuses every join, for ever: B carries the switch. A costs one try in kWifiJoinFailKeepMs at
  // most, and only at an outage or a move.
  for (const int b : {-86, -65}) {
    for (const bool hang : {false, true}) {
      const FlakyDay r = flakyDay(b, 1000000, hang);
      printf("  A always refuses, B at %d%s: %d drops, %d s offline\n", b, hang ? ", timeouts" : "", r.drops,
             r.offline);
      CHECK(r.onA == 0);
      CHECK(r.offline - r.drops * 3 <= 86400 / static_cast<int>(kWifiJoinFailKeepMs / 1000) * (hang ? 16 : 2));
    }
    // With a steady B only the moves cost time: 15 minutes apart, then up to two hours.
    const FlakyDay q = flakyDay(b, 1000000, true, false);
    printf("  A always refuses, steady B at %d, timeouts: %d s offline\n", b, q.offline);
    CHECK(q.onA == 0 && q.offline <= 180);
  }
}

static void testApFailedMove() {
  JoinSim s;
  meshOn1(s, -78, -60);
  s.refuse = {2};
  s.joinAps.clear();
  CHECK(s.runUntil([&] { return !s.joinAps.empty(); }, kWifiRoamScanMs + 2 * kWifiRoamConfirmMs, 1000));
  CHECK(s.j.moving());
  const int scans = s.count(WJA_SCAN);
  CHECK(s.runUntil([&] { return s.j.state() == WifiJoin::ST_CONNECTED; }, 3000));
  // Straight back to the access point it left, without a scan.
  CHECK((s.joinAps == std::vector<int>{2, 1}));
  CHECK(s.count(WJA_SCAN) == scans);
  CHECK(s.bssid[5] == 1 && !s.j.moving());
  CHECK(s.j.moveHold() == 0);  // it did not move
  uint8_t b2[6] = {0, 0, 0, 0, 0, 2};
  CHECK(s.j.apRoamFails("p", b2) == 1 && s.j.apJoinFails("p", b2) == 1);
  // Tried again only after 15, 30, 60, 120, 120 minutes (plus the wait for the next scan).
  std::vector<uint32_t> at = {s.now};
  size_t seen = s.joinAps.size();
  s.runUntil([&] {
    for (; seen < s.joinAps.size(); seen++) {
      if (s.joinAps[seen] == 2) at.push_back(s.now);
    }
    return at.size() == 6;
  }, 8u * 3600u * 1000u, 1000);
  CHECK(at.size() == 6);
  const uint32_t want[] = {15, 30, 60, 120, 120};
  for (size_t i = 1; i < at.size(); i++) {
    const uint32_t gap = at[i] - at[i - 1];
    CHECK(gap >= want[i - 1] * 60000u - 5000u && gap <= want[i - 1] * 60000u + kWifiRoamScanMaxMs + 2 * kWifiRoamConfirmMs);
  }
  // A day without another failed move: the doubling starts over.
  JoinSim y;
  meshOn1(y, -78, -60);
  y.refuse = {2};
  CHECK(y.runUntil([&] { return y.j.apRoamFails("p", b2) == 1; }, kWifiRoamScanMs + 2 * kWifiRoamConfirmMs, 1000));
  y.aps.pop_back();
  y.runUntil([&] { return false; }, kWifiApFailForgetMs - 60000, 1000);
  CHECK(y.j.apRoamFails("p", b2) == 1);
  y.runUntil([&] { return false; }, 120000, 1000);
  CHECK(y.j.apRoamFails("p", b2) == 0);
  // A healthy third one is still a target meanwhile.
  s.aps.push_back(ap("Mesh", -62, 3));
  CHECK(s.runUntil([&] { return s.bssid[5] == 3; }, kWifiRoamScanMaxMs + 2 * kWifiRoamConfirmMs, 1000));
  // A move that hangs is given up after 7 s (a press waits for it).
  JoinSim h;
  meshOn1(h, -78, -60);
  h.refuse = {2};
  h.hang = true;
  CHECK(h.runUntil([&] { return h.j.moving(); }, kWifiRoamScanMs + 2 * kWifiRoamConfirmMs, 1000));
  const uint32_t t0 = h.now;
  CHECK(h.runUntil([&] { return !h.j.moving(); }, 20000));
  CHECK(h.bssid[5] == 1 && h.now - t0 <= kWifiMoveAttemptMs + 500);
  // The way back fails too: an outage pass, which starts with the old one, not the refusing target.
  JoinSim o;
  meshOn1(o, -78, -60);
  o.refuse = {1, 2};
  o.joinAps.clear();
  CHECK(o.runUntil([&] { return o.joinAps.size() >= 2; }, kWifiRoamScanMs + 2 * kWifiRoamConfirmMs));
  o.refuse = {2};
  CHECK(o.runUntil([&] { return o.j.state() == WifiJoin::ST_CONNECTED; }, 10000));
  CHECK((o.joinAps == std::vector<int>{2, 1, 1}));
}

static void testApUrgent() {
  // A press without an answer at a poor signal: a scan at once, no 30 s wait, and the move.
  JoinSim s;
  meshOn1(s, -78, -70);
  s.inputBusy = true;
  s.tick(100);
  s.inputBusy = false;
  s.netBusy = true;
  s.hueNoAnswer = true;
  const int scans = s.count(WJA_SCAN);
  s.tick(100);
  s.runUntil([&] { return false; }, 3000);
  CHECK(s.count(WJA_SCAN) == scans);  // another job is queued or running: not yet
  s.netBusy = false;
  CHECK(s.tick(100).kind == WJA_SCAN);
  CHECK(s.runUntil([&] { return s.bssid[5] == 2; }, 1000));  // 8 dB, one scan
  // Never at a good signal, and never for an answer (an HTTP error is one).
  JoinSim g;
  meshOn1(g, -65, -40);
  g.hueNoAnswer = true;
  g.runUntil([&] { return false; }, 60000);
  CHECK(g.count(WJA_SCAN) == 1);
  JoinSim e;
  meshOn1(e, -78, -60);
  e.hueAnswered = true;
  e.runUntil([&] { return false; }, 60000);
  CHECK(e.count(WJA_SCAN) == 1);
  // An update that waits for its confirmation: no scan for a press, nor a normal one, and not
  // later for that press; after 10 minutes the switch looks again even if it never confirms.
  JoinSim o;
  meshOn1(o, -78, -60);
  o.otaPending = true;
  o.hueNoAnswer = true;
  o.runUntil([&] { return false; }, kWifiOtaHoldMs - 5000, 1000);
  CHECK(o.count(WJA_SCAN) == 1);
  CHECK(o.runUntil([&] { return o.bssid[5] == 2; }, kWifiRoamConfirmMs + 10000, 1000));
  // The download itself: never, however long it takes.
  JoinSim dl;
  meshOn1(dl, -78, -60);
  dl.otaPending = dl.netBusy = true;
  dl.hueNoAnswer = true;
  dl.runUntil([&] { return false; }, 3 * kWifiOtaHoldMs, 1000);
  CHECK(dl.count(WJA_SCAN) == 1 && dl.joins.size() == 1);
  // A press during the scan stops it in the same step; the look comes again after its 20 s.
  JoinSim i;
  meshOn1(i, -78, -70);
  i.holdScan = true;
  i.hueNoAnswer = true;
  CHECK(i.tick(100).kind == WJA_SCAN);
  const uint32_t t0 = i.now;
  i.inputBusy = true;
  CHECK(i.tick(100).kind == WJA_SCAN_STOP);
  i.inputBusy = false;
  CHECK(i.runUntil([&] { return i.scanRunning; }, 60000));
  CHECK(i.now - t0 >= kWifiUrgentGapMs);
  // Stopped ones do not count for the back-off: again 20 s later, not 40 or 80.
  for (int n = 0; n < 4; n++) {
    const uint32_t t1 = i.now;
    i.inputBusy = true;
    CHECK(i.tick(100).kind == WJA_SCAN_STOP);
    i.inputBusy = false;
    i.hueNoAnswer = true;
    CHECK(i.runUntil([&] { return i.scanRunning; }, kWifiUrgentGapMs + 1000));
    CHECK(i.now - t1 >= kWifiUrgentGapMs);
  }
  // Results that arrive while a press is under way: no move.
  i.inputBusy = true;
  i.finishScan();
  i.tick(100);
  CHECK(i.bssid[5] == 1);
  // A press that got its answer meanwhile ends it.
  JoinSim a;
  meshOn1(a, -78, -70);
  a.netBusy = true;
  a.hueNoAnswer = true;
  a.tick(100);
  a.hueAnswered = true;
  a.tick(100);
  a.netBusy = false;
  a.runUntil([&] { return false; }, 20000);
  CHECK(a.count(WJA_SCAN) == 1);
  // It keeps for a minute only.
  JoinSim k;
  meshOn1(k, -78, -70);
  k.netBusy = true;
  k.hueNoAnswer = true;
  k.runUntil([&] { return false; }, kWifiUrgentKeepMs + 1000);
  k.netBusy = false;
  k.runUntil([&] { return false; }, 5000);
  CHECK(k.count(WJA_SCAN) == 1);
}

static void testApBridgeDown() {
  // The Bridge is off and someone presses every 5 s for two hours, between two access points that
  // each look 8 dB better from the other one.
  JoinSim s;
  uint8_t cur = 1;
  s.level = [&](uint8_t b) { return b == cur ? -78 : -70; };
  meshOn1(s, -78, -70);
  const int scans = s.count(WJA_SCAN);
  const size_t joins = s.joins.size();
  for (int t = 0; t < 7200; t++) {
    if (t % 5 == 0) s.hueNoAnswer = true;
    s.inputBusy = t % 5 == 4;
    s.tick(1000);
    cur = s.bssid[5];
  }
  CHECK(s.count(WJA_SCAN) - scans <= 14);  // 20 s doubling to 15 minutes, not 360
  CHECK(s.joins.size() - joins <= 4);      // one move, then only after each stay
  CHECK(s.j.urgentGap() == kWifiUrgentGapMaxMs);
  // The Bridge answers: the next press without an answer is looked at within 20 s again.
  s.inputBusy = false;
  s.hueAnswered = true;
  s.tick(1000);
  CHECK(s.j.urgentGap() == kWifiUrgentGapMs);
  // Without an answer since the move there is no second one; with one there is.
  JoinSim m;
  uint8_t c2 = 1;
  m.level = [&](uint8_t b) { return b == c2 ? -78 : -70; };
  meshOn1(m, -78, -70);
  m.hueNoAnswer = true;
  CHECK(m.runUntil([&] { return m.bssid[5] == 2; }, 2000));
  c2 = 2;
  m.runUntil([&] { return false; }, 30000, 1000);
  m.hueNoAnswer = true;
  m.runUntil([&] { return false; }, 30000, 1000);
  CHECK(m.bssid[5] == 2 && m.count(WJA_SCAN) == 3);
  m.hueAnswered = true;
  m.runUntil([&] { return false; }, 30000, 1000);
  m.hueNoAnswer = true;
  CHECK(m.runUntil([&] { return m.bssid[5] == 1; }, 30000, 1000));
}

static void testApUpdateAndDriver() {
  // On the backup an unconfirmed update holds the scans, but not for ever: a hotspot without
  // internet would keep the switch from home.
  JoinSim b;
  b.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Casa"), cand("b", WIFI_ROLE_BACKUP, false, "Phone")};
  b.aps = {ap("Phone", -40, 7)};
  b.works = {"p", "b"};
  b.refuse = {};
  b.works.erase("p");
  b.otaPending = true;
  b.start();
  CHECK(b.runUntil([&] { return b.on == "b"; }, kWifiBackupAfterMs + 60000, 500));
  b.works.insert("p");
  b.aps.push_back(ap("Casa", -50, 1));
  b.runUntil([&] { return false; }, kWifiOtaHoldMs - 5000, 1000);
  CHECK(b.on == "b");
  CHECK(b.runUntil([&] { return b.on == "p"; }, 60000, 1000));
  // The driver changes access point by itself: the smoothed signal starts again there.
  JoinSim d;
  meshOn1(d, -80, -80);
  d.runUntil([&] { return false; }, 60000, 1000);
  CHECK(d.j.signal() == -80);
  d.bssid[5] = 2;
  d.rssi = -72;
  d.tick(1000);
  CHECK(d.j.signal() == -72);
  // Improv cuts a move and joins: not counted as a move.
  JoinSim u;
  meshOn1(u, -78, -60);
  u.refuse = {2};
  u.hang = true;
  CHECK(u.runUntil([&] { return u.j.moving(); }, kWifiRoamScanMs + 2 * kWifiRoamConfirmMs, 1000));
  u.usbBusy = true;
  u.tick(100);
  CHECK(!u.j.moving());
  u.connected = true;
  u.j.noteExternalJoined("p", u.now);
  u.usbBusy = false;
  u.tick(100);
  CHECK(u.j.state() == WifiJoin::ST_CONNECTED && u.j.moveHold() == 0);
  // Across the 49-day wrap of millis(): the schedule and a failed move's window hold.
  JoinSim w;
  w.cands = {cand("p", WIFI_ROLE_PRIMARY, false, "Mesh")};
  w.aps = {ap("Mesh", -78, 1)};
  w.works = {"p"};
  w.start(0xFFFFFFFFu - 4u * 60u * 1000u);
  CHECK(w.runUntil([&] { return w.connected; }, 10000));
  w.aps.push_back(ap("Mesh", -60, 2));
  w.refuse = {2};
  w.joinAps.clear();
  w.runUntil([&] { return false; }, 14u * 60u * 1000u, 1000);
  CHECK((w.joinAps == std::vector<int>{2, 1}));
}

int main() {
  testBase64Url();
  testPctDecode();
  testJsonString();
  testJsonMember();
  testJsonComplete();
  testIds();
  testSealVectors();
  testSealDocVector();
  testSealRules();
  testBlobCodec();
  testParseNetworks();
  testTruncatedBody();
  testNetErrors();
  testJoinedMark();
  testKeyDecide();
  testApplyOrder();
  testEraseRules();
  testUsbWrites();
  testWifiListJson();
  testUsbLine();
  testHuenet();
  testJoinRanking();
  testJoinBackupDelay();
  testJoinLeaveBackup();
  testJoinHiddenFromBackup();
  testJoinScanIdle();
  testJoinRoam();
  testJoinRestarts();
  testJoinErasesKept();
  testJoinErasesDropped();
  testJoinNetBusy();
  testJoinFallback();
  testJoinEraseRearm();
  testApSchedule();
  testApMargin();
  testApNoBackAndForth();
  testApRefusedJoin();
  testApBriefRefusal();
  testApRefusedFromBackup();
  testApBackAfterLongOutage();
  testApRefusedTwoCredentials();
  testApFailedMove();
  testApUrgent();
  testApBridgeDown();
  testApUpdateAndDriver();
  printf("test_wifi (kEraseDroppedWithoutSameRole=%d): %d checks, %d failures\n",
         kEraseDroppedWithoutSameRole ? 1 : 0, gChecks, gFailures);
  return gFailures ? 1 : 0;
}
