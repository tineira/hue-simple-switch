#pragma once

// Sealed format v1 (console docs/device-api.md, § Home Wi-Fi networks, "Sealed format v1"):
// the blob checks, the HKDF salt and info, the AAD and the padding, with no device includes.
// The three primitives come from the caller (mbedTLS on the board, home_wifi.h; OpenSSL in test/host).
//
//   shared = X25519(sk, epk)                      all-zero: rejected
//   key    = HKDF-SHA256(ikm shared, salt epk || wifi_pk, info "hue-wifi-v1" || mac), 32 bytes
//   plain  = AES-256-GCM-open(key, nonce, AAD = mac || 0x00 || role || 0x00 || ssid)
//   blob   = 0x01 || epk (32) || nonce (12) || ciphertext (65) || tag (16) = 126 bytes
//   plain  = password || 0x00 * (64 - len) || len
//
// No password, blob or key is logged here or by the caller.

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "wifi_util.h"

static const uint8_t kWifiSealVersion = 0x01;
static const size_t kWifiSealBlobLen = 126;
static const size_t kWifiSealB64Len = 168;
static const size_t kWifiSealPlainLen = 65;
static const size_t kWifiSealPassMax = 64;
static const char kWifiSealInfo[] = "hue-wifi-v1";  // 11 ASCII bytes, no NUL

struct WifiSealCrypto {
  // out = X25519(sk, pub), little-endian u-coordinates as in RFC 7748. false: failure.
  bool (*x25519)(const uint8_t sk[32], const uint8_t pub[32], uint8_t out[32]);
  // 32-byte HKDF-SHA256 output.
  bool (*hkdf)(const uint8_t *salt, size_t saltLen, const uint8_t *ikm, size_t ikmLen, const uint8_t *info,
               size_t infoLen, uint8_t out[32]);
  // AES-256-GCM decrypt and verify the tag. false: tag mismatch or failure (out is then garbage).
  bool (*gcmOpen)(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadLen,
                  const uint8_t *ct, size_t ctLen, const uint8_t tag[16], uint8_t *out);
};

enum WifiRole : uint8_t { WIFI_ROLE_NONE = 0, WIFI_ROLE_PRIMARY = 1, WIFI_ROLE_SECONDARY = 2, WIFI_ROLE_BACKUP = 3 };

inline const char *wifiRoleName(uint8_t role) {
  switch (role) {
    case WIFI_ROLE_PRIMARY: return "primary";
    case WIFI_ROLE_SECONDARY: return "secondary";
    case WIFI_ROLE_BACKUP: return "backup";
    default: return "";
  }
}

inline uint8_t wifiRoleFromName(const char *s, size_t n) {
  if (n == 7 && memcmp(s, "primary", 7) == 0) return WIFI_ROLE_PRIMARY;
  if (n == 9 && memcmp(s, "secondary", 9) == 0) return WIFI_ROLE_SECONDARY;
  if (n == 6 && memcmp(s, "backup", 6) == 0) return WIFI_ROLE_BACKUP;
  return WIFI_ROLE_NONE;
}

// mac (12 lowercase hex) || 0x00 || role || 0x00 || ssid. aad must hold 12 + 1 + 9 + 1 + 32 bytes.
inline size_t wifiSealAad(const char *macHex, uint8_t role, const uint8_t *ssid, size_t ssidLen, uint8_t *aad) {
  size_t n = 0;
  memcpy(aad + n, macHex, 12);
  n += 12;
  aad[n++] = 0;
  const char *r = wifiRoleName(role);
  const size_t rl = strlen(r);
  memcpy(aad + n, r, rl);
  n += rl;
  aad[n++] = 0;
  memcpy(aad + n, ssid, ssidLen);
  n += ssidLen;
  return n;
}

// "hue-wifi-v1" || mac: 23 bytes.
inline size_t wifiSealInfoBytes(const char *macHex, uint8_t *info) {
  memcpy(info, kWifiSealInfo, 11);
  memcpy(info + 11, macHex, 12);
  return 23;
}

// Checks the 65-byte plaintext: length byte at offset 64 is 0–64 and every pad byte is 0x00.
// Returns the password length, or -1.
inline int wifiSealUnpad(const uint8_t plain[65]) {
  const uint8_t len = plain[64];
  if (len > kWifiSealPassMax) {
    return -1;
  }
  for (size_t i = len; i < 64; i++) {
    if (plain[i] != 0) {
      return -1;
    }
  }
  // A password with a NUL byte cannot be handed to the Wi-Fi driver.
  for (size_t i = 0; i < len; i++) {
    if (plain[i] == 0) {
      return -1;
    }
  }
  return len;
}

inline bool wifiAllZero(const uint8_t *b, size_t n) {
  uint8_t acc = 0;
  for (size_t i = 0; i < n; i++) {
    acc |= b[i];
  }
  return acc == 0;
}

inline void wifiWipe(void *p, size_t n) {
  volatile uint8_t *v = static_cast<volatile uint8_t *>(p);
  while (n--) {
    *v++ = 0;
  }
}

// Opens one `sealed` value for this switch. pass gets the password (0–64 bytes) and a NUL.
// false on any failure: bad base64url, wrong length or version byte, all-zero X25519 result,
// GCM tag (wrong key, MAC, role or SSID), length byte or padding.
inline bool wifiSealOpen(const WifiSealCrypto &cr, const char *sealedB64, size_t b64Len, const char *macHex,
                         uint8_t role, const uint8_t *ssid, size_t ssidLen, const uint8_t sk[32],
                         const uint8_t pk[32], char pass[65], size_t *passLen) {
  if (!cr.x25519 || !cr.hkdf || !cr.gcmOpen || b64Len != kWifiSealB64Len || ssidLen < 1 || ssidLen > 32 ||
      role == WIFI_ROLE_NONE || strlen(macHex) != 12) {
    return false;
  }
  uint8_t blob[kWifiSealBlobLen];
  if (wifiB64UrlDecode(sealedB64, b64Len, blob, sizeof(blob)) != static_cast<int>(kWifiSealBlobLen) ||
      blob[0] != kWifiSealVersion) {
    return false;
  }
  const uint8_t *epk = blob + 1;
  const uint8_t *nonce = blob + 33;
  const uint8_t *ct = blob + 45;
  const uint8_t *tag = blob + 45 + kWifiSealPlainLen;

  bool ok = false;
  uint8_t shared[32];
  uint8_t key[32];
  uint8_t plain[kWifiSealPlainLen];
  uint8_t salt[64];
  uint8_t info[23];
  uint8_t aad[12 + 1 + 9 + 1 + 32];
  do {
    if (!cr.x25519(sk, epk, shared) || wifiAllZero(shared, sizeof(shared))) {
      break;
    }
    memcpy(salt, epk, 32);
    memcpy(salt + 32, pk, 32);
    const size_t infoLen = wifiSealInfoBytes(macHex, info);
    if (!cr.hkdf(salt, sizeof(salt), shared, sizeof(shared), info, infoLen, key)) {
      break;
    }
    const size_t aadLen = wifiSealAad(macHex, role, ssid, ssidLen, aad);
    if (!cr.gcmOpen(key, nonce, aad, aadLen, ct, kWifiSealPlainLen, tag, plain)) {
      break;
    }
    const int len = wifiSealUnpad(plain);
    if (len < 0) {
      break;
    }
    memcpy(pass, plain, static_cast<size_t>(len));
    pass[len] = 0;
    *passLen = static_cast<size_t>(len);
    ok = true;
  } while (false);
  wifiWipe(shared, sizeof(shared));
  wifiWipe(key, sizeof(key));
  wifiWipe(plain, sizeof(plain));
  return ok;
}
