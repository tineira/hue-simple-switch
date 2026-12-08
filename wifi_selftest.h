#pragma once

// Debug builds only (home_wifi.h includes this under SERIAL_DEBUG): at boot, open one sealed vector made
// with Node WebCrypto (as the console's browser seals) with the board's own mbedTLS primitives, so
// a board test checks the X25519/HKDF/GCM glue that the host tests (OpenSSL) cannot reach. Test key
// and password, not real ones. Written by a script from the same JSON as test/host/wifi_vectors.h.

static const char kWifiSelfTestSkHex[] = "11181f262d343b424950575e656c737a81888f969da4abb2b9c0c7ced5dce3ea";
static const char kWifiSelfTestPkHex[] = "e52b940ad182cfed595624daaaa892f68f14d52c49ae9016b6ab870e080e8300";
static const char kWifiSelfTestMac[] = "aabbccddeeff";
static const char kWifiSelfTestSsid[] = "Casa";
static const char kWifiSelfTestPassword[] = "hunter22";
static const char kWifiSelfTestSealed[] =
    "Aeeg7RrUiKX_iEwnPCoXs9LO4xlfIjCDJvOEX3CoW1orkJeepayzusHIz9bdaySwQiSBjQvNZXjlJjrYA2-bNayqnZK8ynceQ4mnIBKX6zdITKYzvrJq1ohZJuBPVPTKqId9bzHuDMaFjQT7phDXMmVncaJ1yGpjQC19CQlM";

inline void wifiSelfTestHex(const char *h, uint8_t *out, size_t n) {
  for (size_t i = 0; i < n; i++) {
    out[i] = static_cast<uint8_t>((wifiHexVal(h[2 * i]) << 4) | wifiHexVal(h[2 * i + 1]));
  }
}

inline void wifiSelfTest() {
  uint8_t sk[32], pk[32], pub[32];
  const uint8_t base[32] = {9};
  wifiSelfTestHex(kWifiSelfTestSkHex, sk, 32);
  wifiSelfTestHex(kWifiSelfTestPkHex, pk, 32);
  const bool keyOk = wifiX25519(sk, base, pub) && memcmp(pub, pk, 32) == 0;
  char pass[65];
  size_t n = 0;
  const unsigned long t0 = millis();
  const bool opened = wifiSealOpen(kWifiCrypto, kWifiSelfTestSealed, strlen(kWifiSelfTestSealed), kWifiSelfTestMac,
                                   WIFI_ROLE_PRIMARY, reinterpret_cast<const uint8_t *>(kWifiSelfTestSsid),
                                   strlen(kWifiSelfTestSsid), sk, pk, pass, &n);
  const unsigned long ms = millis() - t0;
  const bool match = opened && n == strlen(kWifiSelfTestPassword) && memcmp(pass, kWifiSelfTestPassword, n) == 0;
  const bool wrongMac = !wifiSealOpen(kWifiCrypto, kWifiSelfTestSealed, strlen(kWifiSelfTestSealed), "aabbccddeef0",
                                      WIFI_ROLE_PRIMARY, reinterpret_cast<const uint8_t *>(kWifiSelfTestSsid),
                                      strlen(kWifiSelfTestSsid), sk, pk, pass, &n);
  wifiWipe(pass, sizeof(pass));
  LOG("wifi self-test: public key %s, open %s (%lu ms), wrong MAC refused %s\n", keyOk ? "ok" : "FAILED",
      match ? "ok" : "FAILED", ms, wrongMac ? "ok" : "FAILED");
}
