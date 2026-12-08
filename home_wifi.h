#pragma once

// Home Wi-Fi networks on the board: the glue around the pure headers (wifi_list.h, wifi_seal.h,
// wifi_join.h). Contract: console docs/device-api.md and usb-protocol.md, § Home Wi-Fi networks;
// design TIN-1526.
//
// - NVS namespace `wifi` (firmware-owned): `sk` (X25519 private key), `nrev`, `last` (the `u` id
//   counter), one blob `n_<id>` per credential. The Wi-Fi driver keeps no copy of its own:
//   WiFi.persistent(false) before the first WiFi.mode() (wifiBegin), so every join is RAM only.
// - Migration: a network still in the driver's NVS (namespace nvs.net80211, written by firmware
//   < 0.9.0) becomes the current primary with a new `u` id. The driver's copy is erased at once,
//   except on the first boot of an OTA image (PENDING_VERIFY): then after otaConfirm(), so a
//   rollback still finds its network. The 60-minute chip restart waits for that confirmation too.
// - Tasks: the loop runs the join machine, USB writes and kept-credential erases; the console
//   task registers, polls and applies `networks`. gWifiMux guards the RAM list and every NVS
//   write of the namespace. An apply opens its blobs before it takes the lock, then checks the
//   list again under the lock (a USB write in between changes the check), and stops if HUECLR
//   ran meanwhile (gNvsEpoch).
// - Never logged: a password, a `sealed` value, a HUENET line, the private key. SSIDs may be.

#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <esp_wifi.h>
#include <esp_random.h>
#include <esp_system.h>
#include <esp_attr.h>
#include <esp_ota_ops.h>
#include <nvs.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <mbedtls/ecp.h>
#include <mbedtls/gcm.h>
#include <mbedtls/hkdf.h>
#include <mbedtls/md.h>
#include "log.h"
#include "recipes.h"
#include "wifi_cfg.h"
#include "wifi_util.h"
#include "wifi_seal.h"
#include "wifi_list.h"
#include "wifi_join.h"

static const char kWifiNs[] = "wifi";
static const char kWifiDriverNs[] = "nvs.net80211";
static const uint32_t kWifiOutageMagic = 0x57694F75;  // "WiOu": the chip restarted for this outage

// --- shared state (gWifiMux) ---
inline SemaphoreHandle_t gWifiMux = nullptr;
inline WifiList gWifiList;
inline volatile uint32_t gWifiGen = 0;  // bumped on every change of gWifiList
inline uint8_t gWifiSk[32];
inline uint8_t gWifiPk[32];
inline char gWifiPkB64[48] = "";
inline bool gWifiKeyOk = false;
// The credential the switch is on now, for the poll's `wifi` and an apply's erase rule.
inline portMUX_TYPE gWifiOnMux = portMUX_INITIALIZER_UNLOCKED;
inline char gWifiOnId[9] = "";
// net_error to send once on the next poll (console task only).
inline char gWifiNetError[20] = "";
inline uint32_t gWifiRejectedRev = 0;
// USB writes since boot, and the count the last successful register carried (register again
// before the next poll after any USB write).
inline volatile uint32_t gWifiUsbWrites = 0;
inline uint32_t gWifiRegisteredWrites = 0;
// Driver's copy kept until otaConfirm().
inline volatile bool gWifiDriverErasePending = false;
inline bool gWifiBootPending = false;
inline volatile bool gWifiOtaConfirmed = false;
// Console task scratch (never on its stack).
inline WifiList gWifiScratch;
inline WifiNetList gWifiNet;
inline bool gWifiNetPending = false;

// --- loop task state ---
inline WifiJoin gWifiJoin;
inline uint32_t gWifiCandGen = 0xFFFFFFFFu;
inline WifiJoinCand gWifiCands[kWifiSlots];
inline uint8_t gWifiCandN = 0;
inline bool gWifiScanActive = false;
inline volatile uint32_t gWifiDiscCount = 0;
inline volatile uint32_t gWifiDiscAt = 0;
inline uint32_t gWifiDiscSeen = 0;
inline uint32_t gWifiAttemptAt = 0;
inline bool gWifiErasePending = false;
inline uint32_t gWifiEraseGen = 0;
inline uint8_t gWifiEraseRole = 0;
inline bool gWifiEraseDropped = false;
inline char gWifiEraseExcept[9] = "";
// The attempt in progress: a join counts only with an IP obtained after it started (never the
// old link), and a begin() that failed at once is a failed attempt.
inline volatile uint32_t gWifiGotIpCount = 0;
inline uint32_t gWifiGotIpBase = 0;
inline bool gWifiBeginFailed = false;
RTC_NOINIT_ATTR static uint32_t gWifiOutageRestart;

inline void wifiLock() { xSemaphoreTake(gWifiMux, portMAX_DELAY); }
inline void wifiUnlock() { xSemaphoreGive(gWifiMux); }

inline void wifiSetOnId(const char *id) {
  portENTER_CRITICAL(&gWifiOnMux);
  snprintf(gWifiOnId, sizeof(gWifiOnId), "%s", id ? id : "");
  portEXIT_CRITICAL(&gWifiOnMux);
}

inline void wifiGetOnId(char out[9]) {
  portENTER_CRITICAL(&gWifiOnMux);
  memcpy(out, gWifiOnId, 9);
  portEXIT_CRITICAL(&gWifiOnMux);
}

// --- NVS ---

// Writes through Preferences on namespace `wifi`, opened once per batch (under gWifiMux).
struct WifiNvsStore : WifiStore {
  Preferences p;
  bool open = false;
  bool begin() {
    open = p.begin(kWifiNs, false);
    return open;
  }
  void end() {
    if (open) {
      p.end();
      open = false;
    }
  }
  bool putCred(const WifiCred &c) override {
    char key[16];
    uint8_t b[kWifiBlobMax];
    wifiCredKey(c.id, key, sizeof(key));
    const size_t n = wifiCredEncode(c, b);
    const bool ok = open && p.putBytes(key, b, n) == n;
    wifiWipe(b, sizeof(b));
    return ok;
  }
  bool eraseCred(const char *id) override {
    char key[16];
    wifiCredKey(id, key, sizeof(key));
    return open && (!p.isKey(key) || p.remove(key));
  }
  bool putNrev(uint32_t v) override { return open && p.putUInt("nrev", v) == sizeof(uint32_t); }
  bool putLast(uint32_t v) override { return open && p.putUInt("last", v) == sizeof(uint32_t); }
};

// Reads the list from NVS into gWifiList (under gWifiMux).
inline void wifiLoadList() {
  wifiListClear(gWifiList);
  char keys[kWifiSlots][NVS_KEY_NAME_MAX_SIZE];
  uint8_t nk = 0;
  nvs_iterator_t it = nullptr;
  esp_err_t err = nvs_entry_find(NVS_DEFAULT_PART_NAME, kWifiNs, NVS_TYPE_BLOB, &it);
  while (err == ESP_OK) {
    nvs_entry_info_t info;
    nvs_entry_info(it, &info);
    if (strncmp(info.key, "n_", 2) == 0 && nk < kWifiSlots) {
      snprintf(keys[nk++], NVS_KEY_NAME_MAX_SIZE, "%s", info.key);
    }
    err = nvs_entry_next(&it);
  }
  nvs_release_iterator(it);
  Preferences p;
  if (!p.begin(kWifiNs, true)) {
    gWifiGen++;
    return;  // namespace never written
  }
  gWifiList.nrev = p.getUInt("nrev", 0);
  gWifiList.last = p.getUInt("last", 0);
  uint8_t b[kWifiBlobMax];
  for (uint8_t i = 0; i < nk; i++) {
    const size_t len = p.getBytesLength(keys[i]);
    if (len == 0 || len > sizeof(b) || p.getBytes(keys[i], b, len) != len) {
      continue;
    }
    if (wifiCredDecode(keys[i] + 2, b, len, gWifiList.c[gWifiList.n])) {
      gWifiList.n++;
    } else {
      LOG("wifi: %s unreadable, ignored\n", keys[i]);
    }
  }
  wifiWipe(b, sizeof(b));
  p.end();
  gWifiGen++;
}

// Debug builds: NVS use around list changes, with the `wifi` namespace's own count.
inline void wifiLogNvsStats(const char *when) {
#if SERIAL_DEBUG
  recipesLogNvsStats(when);
  nvs_handle_t h;
  size_t n = 0;
  if (nvs_open(kWifiNs, NVS_READONLY, &h) == ESP_OK) {
    nvs_get_used_entry_count(h, &n);
    nvs_close(h);
  }
  LOG("NVS %s: wifi ns %u, credentials %u\n", when, static_cast<unsigned>(n), static_cast<unsigned>(gWifiList.n));
#else
  (void)when;
#endif
}

// --- the driver's copy ---

// true: nothing left in the driver's namespace.
inline bool wifiEraseDriverCopy() {
  nvs_handle_t h;
  if (nvs_open(kWifiDriverNs, NVS_READONLY, &h) != ESP_OK) {
    return true;  // nothing stored
  }
  size_t used = 0;
  nvs_get_used_entry_count(h, &used);
  nvs_close(h);
  if (used == 0) {
    return true;
  }
  if (nvs_open(kWifiDriverNs, NVS_READWRITE, &h) != ESP_OK) {
    return false;
  }
  esp_err_t e = nvs_erase_all(h);
  if (e == ESP_OK) {
    e = nvs_commit(h);
  }
  nvs_close(h);
  LOG("wifi: driver's copy erased (%u entries, %d)\n", static_cast<unsigned>(used), static_cast<int>(e));
  return e == ESP_OK;
}

// After the first 200/204 poll of a new image (ota.h, console task).
inline void wifiOnOtaConfirmed() {
  gWifiOtaConfirmed = true;
  if (gWifiDriverErasePending) {
    gWifiDriverErasePending = false;
    wifiEraseDriverCopy();
  }
}

inline bool wifiOtaPending() { return gWifiBootPending && !gWifiOtaConfirmed; }

// --- crypto (mbedTLS from the core) ---

inline int wifiRng(void *, unsigned char *out, size_t n) {
  esp_fill_random(out, n);
  return 0;
}

// RFC 7748 X25519 with mbedTLS's Curve25519 (little-endian u-coordinates). The scalar is clamped
// here; mbedtls_ecp_mul refuses an unclamped one.
inline bool wifiX25519(const uint8_t sk[32], const uint8_t pub[32], uint8_t out[32]) {
  uint8_t k[32];
  memcpy(k, sk, 32);
  k[0] &= 248;
  k[31] &= 127;
  k[31] |= 64;
  mbedtls_ecp_group grp;
  mbedtls_mpi d;
  mbedtls_ecp_point P, R;
  mbedtls_ecp_group_init(&grp);
  mbedtls_mpi_init(&d);
  mbedtls_ecp_point_init(&P);
  mbedtls_ecp_point_init(&R);
  size_t olen = 0;
  const bool ok = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_CURVE25519) == 0 &&
                  mbedtls_mpi_read_binary_le(&d, k, 32) == 0 && mbedtls_ecp_point_read_binary(&grp, &P, pub, 32) == 0 &&
                  mbedtls_ecp_mul(&grp, &R, &d, &P, wifiRng, nullptr) == 0 &&
                  mbedtls_ecp_point_write_binary(&grp, &R, MBEDTLS_ECP_PF_UNCOMPRESSED, &olen, out, 32) == 0 &&
                  olen == 32;
  mbedtls_ecp_point_free(&R);
  mbedtls_ecp_point_free(&P);
  mbedtls_mpi_free(&d);
  mbedtls_ecp_group_free(&grp);
  wifiWipe(k, sizeof(k));
  return ok;
}

inline bool wifiHkdf(const uint8_t *salt, size_t saltLen, const uint8_t *ikm, size_t ikmLen, const uint8_t *info,
                     size_t infoLen, uint8_t out[32]) {
  const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  return md && mbedtls_hkdf(md, salt, saltLen, ikm, ikmLen, info, infoLen, out, 32) == 0;
}

inline bool wifiGcmOpen(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadLen,
                        const uint8_t *ct, size_t ctLen, const uint8_t tag[16], uint8_t *out) {
  mbedtls_gcm_context ctx;
  mbedtls_gcm_init(&ctx);
  const bool ok = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
                  mbedtls_gcm_auth_decrypt(&ctx, ctLen, nonce, 12, aad, aadLen, tag, 16, ct, out) == 0;
  mbedtls_gcm_free(&ctx);
  return ok;
}

static const WifiSealCrypto kWifiCrypto = {wifiX25519, wifiHkdf, wifiGcmOpen};

inline void wifiMacHex(char out[13]) {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(out, 13, "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

// The key pair: loaded from NVS, or created on demand (first boot with this feature, HUEPUB,
// HUENET, also right after HUECLR). Under gWifiMux.
inline bool wifiKeyEnsureLocked() {
  if (gWifiKeyOk) {
    return true;
  }
  Preferences p;
  bool have = false;
  if (p.begin(kWifiNs, true)) {
    have = p.getBytesLength("sk") == 32 && p.getBytes("sk", gWifiSk, 32) == 32;
    p.end();
  }
  if (!have) {
    esp_fill_random(gWifiSk, 32);
    gWifiSk[0] &= 248;
    gWifiSk[31] &= 127;
    gWifiSk[31] |= 64;
    if (!p.begin(kWifiNs, false)) {
      wifiWipe(gWifiSk, 32);
      return false;
    }
    const bool wrote = p.putBytes("sk", gWifiSk, 32) == 32;
    uint8_t back[32];
    const bool same = wrote && p.getBytes("sk", back, 32) == 32 && memcmp(back, gWifiSk, 32) == 0;
    wifiWipe(back, sizeof(back));
    p.end();
    if (!same) {
      wifiWipe(gWifiSk, 32);
      return false;
    }
    LOGLN("wifi: new key pair");
  }
  uint8_t base[32] = {9};
  if (!wifiX25519(gWifiSk, base, gWifiPk)) {
    wifiWipe(gWifiSk, 32);
    return false;
  }
  wifiB64UrlEncode(gWifiPk, 32, gWifiPkB64);
  gWifiKeyOk = true;
  return true;
}

inline bool wifiKeyEnsure() {
  wifiLock();
  const bool ok = wifiKeyEnsureLocked();
  wifiUnlock();
  return ok;
}

// HUEPUB: copies the public key (43 characters); false if it cannot be created.
inline bool wifiPublicKey(char out[48]) {
  wifiLock();
  const bool ok = wifiKeyEnsureLocked();
  if (ok) {
    memcpy(out, gWifiPkB64, 48);
  }
  wifiUnlock();
  return ok;
}

// --- USB writes (loop task) ---

// Improv (primary, joined), HUENET (secondary, backup) and the migration (primary). false: NVS.
inline bool wifiUsbStore(uint8_t role, const uint8_t *ssid, size_t ssidLen, const char *pass, size_t passLen,
                         bool joined, char newId[9]) {
  wifiLock();
  wifiLogNvsStats("before USB Wi-Fi write");
  WifiNvsStore st;
  bool ok = st.begin();
  if (ok) {
    ok = wifiUsbWrite(gWifiList, role, ssid, ssidLen, pass, passLen, joined, st, newId) == WIFI_USB_OK;
  }
  st.end();
  if (!ok) {
    wifiLoadList();  // NVS may hold part of it: RAM follows NVS
  }
  gWifiGen++;
  gWifiUsbWrites++;
  wifiLogNvsStats(ok ? "after USB Wi-Fi write" : "after FAILED USB Wi-Fi write");
  wifiUnlock();
  LOG("wifi: USB write %s: %s\n", wifiRoleName(role), ok ? (ssidLen ? newId : "removed") : "failed");
  return ok;
}

// Improv joined this network: it becomes the current primary, and the driver's copy goes.
inline bool wifiImprovStored(const uint8_t *ssid, size_t ssidLen, const char *pass, size_t passLen) {
  char id[9];
  const bool ok = wifiUsbStore(WIFI_ROLE_PRIMARY, ssid, ssidLen, pass, passLen, true, id);
  if (ok) {
    gWifiDriverErasePending = false;
    wifiEraseDriverCopy();
    wifiSetOnId(id);
    gWifiJoin.noteExternalJoined(id, millis());
  }
  return ok;
}

// HUESTA `ssid`: the current primary's SSID (empty when none).
inline void wifiPrimarySsid(char out[33]) {
  out[0] = 0;
  wifiLock();
  const WifiCred *c = wifiListCurrentPrimary(gWifiList);
  if (c) {
    memcpy(out, c->ssid, c->ssidLen);
    out[c->ssidLen] = 0;
  }
  wifiUnlock();
}

inline bool wifiClearNs() {
  Preferences p;
  if (!p.begin(kWifiNs, false)) {
    return false;
  }
  const bool ok = p.clear();
  p.end();
  return ok;
}

// HUECLR: every credential, nrev, the counter and the key; the driver's copy; the connection.
// false: an NVS erase failed twice (HUEERR nvs); RAM is cleared either way.
inline bool wifiForgetAll() {
  wifiLock();
  const bool cleared = wifiClearNs() || wifiClearNs();
  wifiListClear(gWifiList);
  wifiWipe(gWifiSk, sizeof(gWifiSk));
  memset(gWifiPk, 0, sizeof(gWifiPk));
  gWifiPkB64[0] = 0;
  gWifiKeyOk = false;
  gWifiDriverErasePending = false;
  gWifiGen++;
  wifiUnlock();
  const bool driver = wifiEraseDriverCopy() || wifiEraseDriverCopy();
  gWifiNetError[0] = 0;
  gWifiRejectedRev = 0;
  wifiSetOnId("");
  if (gWifiScanActive) {
    esp_wifi_scan_stop();
    WiFi.scanDelete();
    gWifiScanActive = false;
  }
  // eraseap: blank the driver's RAM config too (storage is RAM: nothing reaches flash).
  WiFi.disconnect(false, true);
  return cleared && driver;
}

// --- boot ---

inline void wifiOnDisconnected(arduino_event_id_t, arduino_event_info_t info) {
  if (info.wifi_sta_disconnected.reason == WIFI_REASON_ASSOC_LEAVE) {
    return;  // our own leave
  }
  gWifiDiscAt = millis();
  gWifiDiscCount = gWifiDiscCount + 1;
}

inline void wifiOnGotIp(arduino_event_id_t, arduino_event_info_t) { gWifiGotIpCount = gWifiGotIpCount + 1; }

// Setup, before the first usbPoll: nothing may touch the driver's config before the migration.
inline void wifiBegin() {
  gWifiMux = xSemaphoreCreateMutex();
  // Core 3.3.12 applies persistence only at low-level init (the first WiFi.mode()).
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(false);
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  WiFi.onEvent(wifiOnDisconnected, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.onEvent(wifiOnGotIp, ARDUINO_EVENT_WIFI_STA_GOT_IP);

  esp_ota_img_states_t state;
  gWifiBootPending = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
                     state == ESP_OTA_IMG_PENDING_VERIFY;

  wifiLock();
  wifiLoadList();
  wifiUnlock();

  // Migration: whenever the driver still holds a network (esp_wifi_init read it from NVS before
  // the storage was set to RAM).
  wifi_config_t cfg;
  memset(&cfg, 0, sizeof(cfg));
  if (esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK && cfg.sta.ssid[0]) {
    const size_t ssidLen = strnlen(reinterpret_cast<const char *>(cfg.sta.ssid), 32);
    const size_t passLen = strnlen(reinterpret_cast<const char *>(cfg.sta.password), 64);
    char pass[65];
    memcpy(pass, cfg.sta.password, passLen);
    pass[passLen] = 0;
    char id[9] = "";
    const bool ok = wifiUsbStore(WIFI_ROLE_PRIMARY, cfg.sta.ssid, ssidLen, pass, passLen, false, id);
    wifiWipe(pass, sizeof(pass));
    LOG("wifi: migrated the driver's network %.*s as %s%s\n", static_cast<int>(ssidLen),
        reinterpret_cast<const char *>(cfg.sta.ssid), ok ? id : "(failed)",
        gWifiBootPending ? ", driver's copy kept until the update confirms" : "");
    if (ok) {
      if (gWifiBootPending) {
        gWifiDriverErasePending = true;
      } else {
        wifiEraseDriverCopy();
      }
    }
  }
  wifiWipe(&cfg, sizeof(cfg));
  // The register-before-list rule is for Improv and HUENET. A board just updated has no key at
  // the console yet (it gets no list), and its boot sync registers anyway.
  gWifiRegisteredWrites = gWifiUsbWrites;
  // Blank the driver's RAM config: every join sets its own.
  memset(&cfg, 0, sizeof(cfg));
  esp_wifi_set_config(WIFI_IF_STA, &cfg);

  if (!wifiKeyEnsure()) {
    LOGLN("wifi: key pair failed");
  }
  const bool chipUsed = gWifiOutageRestart == kWifiOutageMagic && esp_reset_reason() == ESP_RST_SW;
  gWifiOutageRestart = 0;
  gWifiJoin.begin(millis(), chipUsed);
  if (chipUsed) {
    gWifiOutageRestart = kWifiOutageMagic;  // still the same outage until a network is joined
  }
  LOG("wifi: %u credentials, nrev %u%s\n", static_cast<unsigned>(gWifiList.n), static_cast<unsigned>(gWifiList.nrev),
      chipUsed ? ", restarted for this outage" : "");
}

// --- the join machine (loop task) ---

inline void wifiRefreshCands(uint32_t now) {
  uint8_t n = 0;
  wifiLock();
  for (uint8_t i = 0; i < gWifiList.n && n < kWifiSlots; i++) {
    const WifiCred &c = gWifiList.c[i];
    WifiJoinCand &d = gWifiCands[n++];
    memset(&d, 0, sizeof(d));
    memcpy(d.id, c.id, sizeof(d.id));
    d.role = c.role;
    d.next = c.next;
    d.kept = c.kept;
    d.ssidLen = c.ssidLen;
    memcpy(d.ssid, c.ssid, c.ssidLen);
  }
  gWifiCandN = n;
  gWifiCandGen = gWifiGen;
  wifiUnlock();
  gWifiJoin.setCandidates(gWifiCands, n, now);
}

inline bool wifiCandSsid(const uint8_t *ssid, size_t len) {
  for (uint8_t i = 0; i < gWifiCandN; i++) {
    if (gWifiCands[i].ssidLen == len && memcmp(gWifiCands[i].ssid, ssid, len) == 0) {
      return true;
    }
  }
  return false;
}

inline void wifiCollectScan(uint32_t now) {
  const int16_t n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) {
    return;
  }
  gWifiScanActive = false;
  if (n < 0) {
    WiFi.scanDelete();
    gWifiJoin.onScanDone(nullptr, 0, false, now);
    return;
  }
  static WifiScanAp aps[WifiJoin::kMaxAps];
  uint8_t na = 0;
  for (int16_t i = 0; i < n; i++) {
    const wifi_ap_record_t *r = static_cast<const wifi_ap_record_t *>(WiFi.getScanInfoByIndex(i));
    if (!r) {
      continue;
    }
    const size_t len = strnlen(reinterpret_cast<const char *>(r->ssid), 32);
    if (len == 0 || !wifiCandSsid(r->ssid, len)) {
      continue;
    }
    WifiScanAp a;
    memset(&a, 0, sizeof(a));
    a.ssidLen = static_cast<uint8_t>(len);
    memcpy(a.ssid, r->ssid, len);
    a.rssi = r->rssi;
    memcpy(a.bssid, r->bssid, 6);
    a.channel = r->primary;
    if (na < WifiJoin::kMaxAps) {
      aps[na++] = a;
    } else {
      // Full: replace the weakest if this one is stronger.
      uint8_t weak = 0;
      for (uint8_t k = 1; k < na; k++) {
        if (aps[k].rssi < aps[weak].rssi) {
          weak = k;
        }
      }
      if (a.rssi > aps[weak].rssi) {
        aps[weak] = a;
      }
    }
  }
  WiFi.scanDelete();
  LOG("wifi: scan %d networks, %u of ours\n", n, static_cast<unsigned>(na));
  gWifiJoin.onScanDone(aps, na, true, now);
}

// The erase the join machine decided after a join, carried out once the lock is free. It carries
// the list generation it was decided under: a list changed meanwhile drops it (the next join
// decides again).
inline void wifiTryEraseKept() {
  if (!gWifiErasePending) {
    return;
  }
  if (xSemaphoreTake(gWifiMux, 0) != pdTRUE) {
    return;  // an apply or a USB write is writing: next pass
  }
  gWifiErasePending = false;
  if (gWifiGen != gWifiEraseGen) {
    wifiUnlock();
    LOGLN("wifi: list changed, kept-credential erase dropped");
    return;
  }
  WifiNvsStore st;
  bool ok = st.begin();
  if (ok && gWifiEraseRole) {
    ok = wifiEraseKept(gWifiList, gWifiEraseRole, st);
  }
  if (ok && gWifiEraseDropped) {
    ok = wifiEraseDroppedNoSameRole(gWifiList, gWifiEraseExcept, st);
  }
  st.end();
  if (!ok) {
    wifiLoadList();
  }
  gWifiGen++;
  wifiUnlock();
  LOG("wifi: kept credentials erased (%s)\n", ok ? "ok" : "failed");
}

inline void wifiDoJoin(const WifiAct &a) {
  static uint8_t ssid[33];
  static char pass[65];
  bool found = false;
  wifiLock();
  const int i = wifiListFind(gWifiList, a.id);
  if (i >= 0) {
    const WifiCred &c = gWifiList.c[i];
    memcpy(ssid, c.ssid, c.ssidLen);
    ssid[c.ssidLen] = 0;
    memcpy(pass, c.pass, c.passLen);
    pass[c.passLen] = 0;
    found = true;
  }
  wifiUnlock();
  gWifiGotIpBase = gWifiGotIpCount;
  gWifiDiscSeen = gWifiDiscCount;
  gWifiAttemptAt = millis();
  wifiSetOnId("");
  if (!found) {
    gWifiBeginFailed = true;  // gone meanwhile: the machine moves on
    return;
  }
  LOG("wifi: join %s (%s) %s rssi %d: %s\n", reinterpret_cast<const char *>(ssid), wifiRoleName(a.role), a.id,
      a.haveAp ? a.rssi : 0, a.why ? a.why : "");
  // Leave the old network first; if it is still up, this attempt fails (never credited to it).
  if (WiFi.status() == WL_CONNECTED && (!WiFi.disconnect(false, false) || WiFi.status() == WL_CONNECTED)) {
    wifiWipe(pass, sizeof(pass));
    gWifiBeginFailed = true;
    return;
  }
  wl_status_t st;
  if (a.haveAp) {
    st = WiFi.begin(reinterpret_cast<const char *>(ssid), pass, a.channel, a.bssid, true);
  } else {
    st = WiFi.begin(reinterpret_cast<const char *>(ssid), pass);
  }
  wifiWipe(pass, sizeof(pass));
  if (st == WL_CONNECT_FAILED) {
    gWifiBeginFailed = true;
  }
}

inline void wifiRestartDriver() {
  if (gWifiScanActive) {
    WiFi.scanDelete();
    gWifiScanActive = false;
  }
  WiFi.mode(WIFI_OFF);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(false);
}

// Each loop pass. usbBusy: Improv is joining or scanning.
inline void wifiLoop(unsigned long nowMs, bool usbBusy) {
  const uint32_t now = static_cast<uint32_t>(nowMs);
  if (gWifiCandGen != gWifiGen) {
    wifiRefreshCands(now);
  }
  if (gWifiScanActive) {
    wifiCollectScan(now);
  }
  wifiTryEraseKept();

  WifiJoinIn in;
  memset(&in, 0, sizeof(in));
  in.now = now;
  in.connected = WiFi.status() == WL_CONNECTED;
  if (gWifiJoin.state() == WifiJoin::ST_ATTEMPT && gWifiGotIpCount == gWifiGotIpBase) {
    in.connected = false;  // up, but not from this attempt's own IP yet
  }
  if (in.connected) {
    const int32_t rssi = WiFi.RSSI();
    in.rssi = static_cast<int8_t>(rssi < -127 ? -127 : rssi > 0 ? 0 : rssi);
    const uint8_t *b = WiFi.BSSID();
    if (b) {
      memcpy(in.bssid, b, 6);
    }
  }
  in.inputBusy = gInputsBusy;
  in.otaPending = wifiOtaPending();
  in.usbBusy = usbBusy;
  // A driver disconnect at least 500 ms after the join started: that join failed.
  const uint32_t disc = gWifiDiscCount;
  if (disc != gWifiDiscSeen) {
    gWifiDiscSeen = disc;
    in.joinFailed = static_cast<int32_t>(gWifiDiscAt - gWifiAttemptAt) >= 500;
  }
  if (gWifiBeginFailed) {
    gWifiBeginFailed = false;
    in.joinFailed = true;
  }
  const WifiAct a = gWifiJoin.step(in);
  switch (a.kind) {
    case WJA_NONE:
      break;
    case WJA_SCAN:
      WiFi.scanDelete();
      if (WiFi.scanNetworks(true, true, false, kWifiScanMsPerChannel) == WIFI_SCAN_FAILED) {
        gWifiJoin.onScanDone(nullptr, 0, false, now);
      } else {
        gWifiScanActive = true;
      }
      LOG("wifi: scan (%s)\n", a.why);
      break;
    case WJA_SCAN_STOP:
      if (gWifiScanActive) {
        esp_wifi_scan_stop();
        WiFi.scanDelete();
        gWifiScanActive = false;
      }
      LOG("wifi: scan stopped (%s)\n", a.why);
      break;
    case WJA_JOIN:
      wifiDoJoin(a);
      break;
    case WJA_JOIN_FAILED:
      LOG("wifi: join %s failed: %s\n", a.id, a.why);
      WiFi.disconnect(false, false);  // stop the attempt: a late success would not be ours
      break;
    case WJA_JOINED:
      wifiSetOnId(a.id);
      gWifiOutageRestart = 0;
      LOG("wifi: on %s (%s) rssi %d\n", a.id, wifiRoleName(a.role), a.rssi);
      break;
    case WJA_ERASE_KEPT:
      gWifiErasePending = true;
      gWifiEraseGen = gWifiCandGen;  // the list the machine decided on
      gWifiEraseRole = a.role;
      gWifiEraseDropped = a.dropped;
      snprintf(gWifiEraseExcept, sizeof(gWifiEraseExcept), "%s", a.id);
      break;
    case WJA_DRIVER_RESTART:
      LOG("wifi: restart the Wi-Fi driver (%s)\n", a.why);
      wifiRestartDriver();
      break;
    case WJA_CHIP_RESTART:
      LOG("wifi: restart the chip (%s)\n", a.why);
      gWifiOutageRestart = kWifiOutageMagic;
      delay(100);
      ESP.restart();
      break;
  }
  if (!in.connected && gWifiJoin.state() != WifiJoin::ST_CONNECTED) {
    char on[9];
    wifiGetOnId(on);
    if (on[0]) {
      wifiSetOnId("");
    }
  }
}

// --- console task: register, poll, apply ---

// Register: `,"wifi_pk":"…","wifi_list":[…]` (nothing without a key).
inline void wifiAppendRegister(String &out) {
  wifiLock();
  if (gWifiKeyOk || wifiKeyEnsureLocked()) {
    out += ",\"wifi_pk\":\"";
    out += gWifiPkB64;
    out += "\",\"wifi_list\":";
    wifiListAppendJson(out, gWifiList);
  }
  wifiUnlock();
}

// Poll query: net always, wifi when on a network, net_error once.
inline void wifiAppendQuery(String &path, char sentError[20]) {
  wifiLock();
  const uint32_t nrev = gWifiList.nrev;
  wifiUnlock();
  path += "&net=";
  path += String(static_cast<unsigned long>(nrev));
  char on[9];
  wifiGetOnId(on);
  if (on[0]) {
    path += "&wifi=";
    path += on;
  }
  memcpy(sentError, gWifiNetError, 20);
  if (gWifiNetError[0]) {
    path += "&net_error=";
    path += gWifiNetError;
  }
}

// The poll got a 2xx: the error it carried has been delivered.
inline void wifiPollAccepted(const char sentError[20]) {
  if (sentError[0] && strcmp(sentError, gWifiNetError) == 0) {
    gWifiNetError[0] = 0;
  }
}

// From a 200 body (console task): read `networks`; applied after the body is freed.
inline void wifiParsePoll(const char *body) {
  wifiParseNetworks(body, gWifiNet);
  gWifiNetPending = gWifiNet.present;
}

// Opens items before the lock; hands the cached passwords to the apply under the lock.
struct WifiCachedOpener : WifiOpener {
  char ids[kWifiMaxItems][9];
  char pass[kWifiMaxItems][65];
  uint8_t len[kWifiMaxItems];
  uint8_t n = 0;
  bool open(const WifiNetItem &it, char out[65], size_t *outLen) override {
    for (uint8_t i = 0; i < n; i++) {
      if (strcmp(ids[i], it.id) == 0) {
        memcpy(out, pass[i], len[i]);
        out[len[i]] = 0;
        *outLen = len[i];
        return true;
      }
    }
    return false;
  }
  void wipe() {
    wifiWipe(ids, sizeof(ids));
    wifiWipe(pass, sizeof(pass));
    wifiWipe(len, sizeof(len));
    n = 0;
  }
};

inline WifiCachedOpener gWifiOpened;

inline void wifiApplyPending(uint32_t epoch) {
  if (!gWifiNetPending) {
    return;
  }
  gWifiNetPending = false;
  WifiNetList &nl = gWifiNet;
  // A USB write the console has not registered yet: a list now could be built without the new
  // `u` id. Ignore it (no net_error); polls go on, and the list comes again after the register.
  if (gWifiUsbWrites != gWifiRegisteredWrites) {
    LOGLN("wifi: list ignored until the USB write is registered");
    return;
  }
  if (nl.revOk && nl.rev == gWifiRejectedRev) {
    return;  // rejected before: wait for a list with another rev
  }
  // Check and open against a copy of the list, outside the lock.
  wifiLock();
  if (nl.revOk && nl.rev == gWifiList.nrev && !nl.malformed) {
    wifiUnlock();
    return;
  }
  gWifiScratch = gWifiList;
  const bool keyOk = gWifiKeyOk || wifiKeyEnsureLocked();
  wifiUnlock();
  if (!keyOk) {
    wifiListClear(gWifiScratch);
    LOGLN("wifi: no key, list retried at the next poll");
    return;  // a local fault, not the list's: no net_error
  }
  WifiApplyResult r = wifiCheckNetworks(gWifiScratch, nl);
  gWifiOpened.wipe();
  if (r.err == WIFI_APPLY_OK) {
    char mac[13];
    wifiMacHex(mac);
    for (uint8_t i = 0; i < nl.n && r.err == WIFI_APPLY_OK; i++) {
      const WifiNetItem &it = nl.items[i];
      if (wifiListFind(gWifiScratch, it.id) >= 0) {
        continue;
      }
      const uint8_t k = gWifiOpened.n;
      size_t pl = 0;
      if (!wifiSealOpen(kWifiCrypto, it.sealed, it.sealedLen, mac, it.role, it.ssid, it.ssidLen, gWifiSk,
                                  gWifiPk, gWifiOpened.pass[k], &pl)) {
        r.err = WIFI_APPLY_OPEN;
        snprintf(r.errId, sizeof(r.errId), "%s", it.id);
        break;
      }
      memcpy(gWifiOpened.ids[k], it.id, sizeof(gWifiOpened.ids[k]));
      gWifiOpened.len[k] = static_cast<uint8_t>(pl);
      gWifiOpened.n++;
    }
  }
  wifiListClear(gWifiScratch);
  bool locked = false;
  if (r.err == WIFI_APPLY_OK) {
    locked = true;
    // Apply under the lock, checked again against the live list (a USB write may have come).
    char on[9];
    wifiGetOnId(on);
    wifiLock();
    if (gNvsEpoch != epoch) {
      wifiUnlock();
      gWifiOpened.wipe();
      return;  // HUECLR meanwhile
    }
    wifiLogNvsStats("before Wi-Fi list apply");
    WifiNvsStore st;
    if (!st.begin()) {
      r.err = WIFI_APPLY_NVS;
    } else {
      r = wifiApplyNetworks(gWifiList, nl, on, gWifiOpened, st, gWifiScratch);
    }
    st.end();
    if (r.err == WIFI_APPLY_NVS) {
      wifiLoadList();
    }
    gWifiGen++;
    wifiLogNvsStats(r.err == WIFI_APPLY_OK ? "after Wi-Fi list apply" : "after FAILED Wi-Fi list apply");
    wifiUnlock();
  }
  gWifiOpened.wipe();
  if (r.err == WIFI_APPLY_OK) {
    LOG("wifi: list rev %u applied\n", static_cast<unsigned>(nl.rev));
    return;
  }
  if (r.err == WIFI_APPLY_NVS) {
    LOGLN("wifi: list apply: NVS write failed, next poll retries");
    return;
  }
  if (locked) {
    // The list passed the check and opened against the copy, and fails only against the live
    // list: a USB write came in between. A local race, not the list's fault: retry, no net_error.
    LOGLN("wifi: list changed under the apply, next poll retries");
    return;
  }
  if (gNvsEpoch != epoch) {
    return;  // HUECLR meanwhile: nothing to report
  }
  wifiNetErrorText(r, gWifiNetError, sizeof(gWifiNetError));
  gWifiRejectedRev = nl.revOk ? nl.rev : 0;
  LOG("wifi: list rev %u rejected: %s\n", static_cast<unsigned>(nl.rev), gWifiNetError);
}

// A USB write since the last register: register again at the next sync (the poll goes on, its
// `networks` is ignored until then).
inline bool wifiNeedsRegister() { return gWifiUsbWrites != gWifiRegisteredWrites; }

#if SERIAL_DEBUG
#include "wifi_selftest.h"
#endif
