#pragma once

// Home Wi-Fi networks on the board: the glue around the pure headers (wifi_list.h, wifi_seal.h,
// wifi_join.h). Contract: console docs/device-api.md and usb-protocol.md, § Home Wi-Fi networks;
// design TIN-1526.
//
// - NVS namespace `wifi` (firmware-owned): `sk` (X25519 private key), `nrev`, `last` (the `u` id
//   counter), one blob `n_<id>` per credential, `jn` (since 0.9.1: the ids joined at least once,
//   wifi_list.h). The Wi-Fi driver keeps no copy of its own: WiFi.persistent(false) before the
//   first WiFi.mode() (wifiBegin), so every join is RAM only.
// - Migration: a network still in the driver's NVS (namespace nvs.net80211, written by firmware
//   < 0.9.0) becomes the current primary with a new `u` id, only when the list has no current
//   primary (since 0.9.1; with one, only the driver's copy is erased again). The driver's copy is
//   erased at once, except on the first boot of an OTA image (PENDING_VERIFY): then after
//   otaConfirm(), so a rollback still finds its network. The 60-minute chip restart waits for that
//   confirmation too. If the NVS write fails and no primary is stored, the driver's network is
//   kept in RAM as a fallback candidate (gWifiFallback, kWifiFallbackId) so the switch still
//   joins it; the driver's copy stays, so the next boot migrates again. While the fallback is in
//   use the switch registers no key or list and ignores the console's lists.
// - A gesture's request without an answer from the Bridge (hue.h) goes to the join machine, which
//   may look for a better access point at once. While the machine moves, gWifiMoving makes the Hue
//   worker wait for the link instead of skipping a press.
// - The join machine holds back roam and backup scans while one of the switch's own TLS requests
//   may be open (gConsoleNetActive, the Hue worker, a Bridge search): read-only checks, no claim.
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
#include <esp_timer.h>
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
#include "wifi_report.h"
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
// Complete 2xx polls since boot, counted after their list was applied (console task): a dropped
// kept-credential erase is decided again after the next one (gWifiEraseRearm).
inline volatile uint32_t gWifiPollSeq = 0;

// The migration's fallback (gWifiMux): the driver's network when it could not be written to NVS
// and the list has no current primary. RAM only; ends on a successful Improv store or HUECLR.
struct WifiFallback {
  bool active;
  uint8_t ssidLen;
  uint8_t ssid[33];
  uint8_t passLen;
  char pass[65];
};
inline WifiFallback gWifiFallback;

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
// A decided erase was dropped (list changed, NVS failed): decide again after the next poll.
inline bool gWifiEraseRearm = false;
inline uint32_t gWifiRearmSeq = 0;
// The credential just joined, to mark in `jn` (wifiMarkJoined) once the lock is free.
inline char gWifiMarkId[9] = "";
// The attempt in progress: a join counts only with an IP obtained after it started (never the
// old link), and a begin() that failed at once is a failed attempt.
inline volatile uint32_t gWifiGotIpCount = 0;
inline uint32_t gWifiGotIpBase = 0;
inline bool gWifiBeginFailed = false;
RTC_NOINIT_ATTR static uint32_t gWifiOutageRestart;

// Time on each access point (wifi_report.h). Written by the Wi-Fi event task (joins and drops, at
// once) and the loop (one reading a second), read by the console task, all under gWifiApMux.
inline portMUX_TYPE gWifiApMux = portMUX_INITIALIZER_UNLOCKED;
inline WifiApTimes gWifiAp;          // zero: no Wi-Fi since the start
inline uint32_t gWifiApEvents = 0;   // events so far: a loop reading older than the last one is dropped
inline uint32_t gWifiApReadAt = 0;   // loop task only
inline uint8_t gWifiApLogged[3];     // loop task only: last access point in the debug log

inline uint64_t wifiUpUs() { return static_cast<uint64_t>(esp_timer_get_time()); }

inline void wifiLock() { xSemaphoreTake(gWifiMux, portMAX_DELAY); }
inline void wifiUnlock() { xSemaphoreGive(gWifiMux); }

// Declared in hue_discover.h for huePairPoll (loop task, like gWifiScanActive).
inline bool wifiScanRunning() { return gWifiScanActive; }

inline void wifiFallbackWipe() { wifiWipe(&gWifiFallback, sizeof(gWifiFallback)); }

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
  // `jn`: raw NVS, so a board without it (before 0.9.1, or nothing joined yet) logs no error.
  nvs_handle_t h;
  if (nvs_open(kWifiNs, NVS_READONLY, &h) == ESP_OK) {
    char jn[kWifiJoinedMax];
    size_t len = sizeof(jn);
    if (nvs_get_str(h, "jn", jn, &len) == ESP_OK) {
      wifiJoinedParse(jn, gWifiList);
    }
    nvs_close(h);
  }
  gWifiGen++;
}

// Marks gWifiMarkId as joined once in `jn` (loop task, after a join or an Improv store). Waits
// for a free lock (next pass). Rewrites `jn` from the held joined ids, so stale ids go too. A
// failed write reverts the RAM mark (it is only a rank). No gWifiGen bump: the candidates do not
// carry it, and 0.9.0 ignores `jn`, so it need not wait for an update's confirmation.
inline void wifiMarkJoined() {
  if (!gWifiMarkId[0]) {
    return;
  }
  if (wifiIsFallbackId(gWifiMarkId)) {
    gWifiMarkId[0] = 0;
    return;
  }
  if (xSemaphoreTake(gWifiMux, 0) != pdTRUE) {
    return;
  }
  const int i = wifiListFind(gWifiList, gWifiMarkId);
  if (i >= 0 && !gWifiList.c[i].joined) {
    gWifiList.c[i].joined = true;
    static char jn[kWifiJoinedMax];
    wifiJoinedFormat(gWifiList, jn, sizeof(jn));
    Preferences p;
    bool ok = p.begin(kWifiNs, false);
    if (ok) {
      ok = p.putString("jn", jn) == strlen(jn);
      p.end();
    }
    if (!ok) {
      gWifiList.c[i].joined = false;
      LOG("wifi: joined mark for %s not saved\n", gWifiMarkId);
    }
  }
  gWifiMarkId[0] = 0;
  wifiUnlock();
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

inline WifiNvsRes wifiNvsRes(esp_err_t e) {
  return e == ESP_OK ? WIFI_NVS_OK : e == ESP_ERR_NVS_NOT_FOUND ? WIFI_NVS_NOT_FOUND : WIFI_NVS_ERROR;
}

// The key pair: loaded from NVS, or created only when NVS says it is not there (first boot with
// this feature, HUEPUB, HUENET, also right after HUECLR). Any other read error is a fault
// (wifiKeyDecide): nothing written, false returned (HUEPUB and HUENET answer HUEERR key, the
// register sends no key), not cached, so the next call reads again. Raw NVS, because Preferences
// reports every error as "no key". Under gWifiMux.
inline bool wifiKeyEnsureLocked() {
  if (gWifiKeyOk) {
    return true;
  }
  nvs_handle_t h;
  const esp_err_t openErr = nvs_open(kWifiNs, NVS_READONLY, &h);
  esp_err_t findErr = ESP_FAIL;
  esp_err_t getErr = ESP_FAIL;
  bool isBlob = false;
  size_t len = 0;
  if (openErr == ESP_OK) {
    nvs_type_t type = NVS_TYPE_ANY;
    findErr = nvs_find_key(h, "sk", &type);
    if (findErr == ESP_OK && type == NVS_TYPE_BLOB) {
      isBlob = true;
      len = 32;
      getErr = nvs_get_blob(h, "sk", gWifiSk, &len);
    }
    nvs_close(h);
  }
  const WifiKeyDecision d =
      wifiKeyDecide(wifiNvsRes(openErr), wifiNvsRes(findErr), isBlob, wifiNvsRes(getErr), len);
  if (d == WIFI_KEY_FAULT) {
    wifiWipe(gWifiSk, 32);
    LOG("wifi: key unreadable (open %d, find %d, get %d, %u bytes): not replaced\n", static_cast<int>(openErr),
        static_cast<int>(findErr), static_cast<int>(getErr), static_cast<unsigned>(len));
    return false;
  }
  if (d == WIFI_KEY_CREATE) {
    Preferences p;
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
    // A stored primary: the migration fallback (if any) has served its turn.
    wifiLock();
    if (gWifiFallback.active) {
      wifiFallbackWipe();
      gWifiGen++;
    }
    wifiUnlock();
    gWifiDriverErasePending = false;
    wifiEraseDriverCopy();
    wifiSetOnId(id);
    gWifiJoin.noteExternalJoined(id, millis());
    snprintf(gWifiMarkId, sizeof(gWifiMarkId), "%s", id);  // joined: mark it in `jn`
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
  wifiFallbackWipe();
  gWifiGen++;
  wifiUnlock();
  gWifiEraseRearm = false;
  gWifiMarkId[0] = 0;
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
  // After leaving, so no reading of the old link comes in again: the next home gets none of its
  // access points or times.
  const uint32_t boot = esp_random();
  portENTER_CRITICAL(&gWifiApMux);
  gWifiApEvents++;
  wifiApReset(gWifiAp, boot, wifiUpUs());
  portEXIT_CRITICAL(&gWifiApMux);
  return cleared && driver;
}

// --- boot ---

inline void wifiOnDisconnected(arduino_event_id_t, arduino_event_info_t info) {
  const bool ownLeave = info.wifi_sta_disconnected.reason == WIFI_REASON_ASSOC_LEAVE;
  wifiReportOnDisconnected(info.wifi_sta_disconnected.reason, ownLeave);
  portENTER_CRITICAL(&gWifiApMux);
  gWifiApEvents++;
  wifiApLeave(gWifiAp, wifiUpUs());
  portEXIT_CRITICAL(&gWifiApMux);
  if (ownLeave) {
    return;  // our own leave
  }
  gWifiDiscAt = millis();
  gWifiDiscCount = gWifiDiscCount + 1;
}

inline void wifiOnGotIp(arduino_event_id_t, arduino_event_info_t) {
  gWifiGotIpCount = gWifiGotIpCount + 1;
  wifiReportOnGotIp();
  wifi_ap_record_t r;
  if (esp_wifi_sta_get_ap_info(&r) != ESP_OK) {
    return;  // gone again already, or the loop's next reading has it
  }
  portENTER_CRITICAL(&gWifiApMux);
  gWifiApEvents++;
  wifiApJoined(gWifiAp, wifiUpUs(), r.bssid, r.rssi);
  portEXIT_CRITICAL(&gWifiApMux);
}

inline uint32_t wifiApEventCount() {
  portENTER_CRITICAL(&gWifiApMux);
  const uint32_t n = gWifiApEvents;
  portEXIT_CRITICAL(&gWifiApMux);
  return n;
}

// Loop task: once a second, what the driver says now (it also catches an access point the driver
// changed by itself, and a link that ended without an event). `events` is wifiApEventCount() from
// before the reading: an event since then knows better.
inline void wifiApRead(uint32_t now, uint32_t events, bool joined, const wifi_ap_record_t &r) {
  if (now - gWifiApReadAt < 1000) {
    return;
  }
  gWifiApReadAt = now;
  portENTER_CRITICAL(&gWifiApMux);
  if (events == gWifiApEvents) {
    if (joined) {
      wifiApJoined(gWifiAp, wifiUpUs(), r.bssid, r.rssi);
    } else {
      wifiApLeave(gWifiAp, wifiUpUs());
    }
  }
  portEXIT_CRITICAL(&gWifiApMux);
  if (joined && memcmp(gWifiApLogged, r.bssid + 3, 3) != 0) {
    memcpy(gWifiApLogged, r.bssid + 3, 3);
    LOG("wifi: access point %02x%02x%02x rssi %d\n", r.bssid[3], r.bssid[4], r.bssid[5], r.rssi);
  }
}

// Console task: the totals up to now, copied in one piece.
inline WifiApTimes wifiApSnapshot() {
  portENTER_CRITICAL(&gWifiApMux);
  wifiApTick(gWifiAp, wifiUpUs());
  const WifiApTimes a = gWifiAp;
  portEXIT_CRITICAL(&gWifiApMux);
  return a;
}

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
  gWifiAp.boot = esp_random();  // the radio is on: true random
  WiFi.onEvent(wifiOnDisconnected, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.onEvent(wifiOnGotIp, ARDUINO_EVENT_WIFI_STA_GOT_IP);

  esp_ota_img_states_t state;
  gWifiBootPending = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
                     state == ESP_OTA_IMG_PENDING_VERIFY;

  wifiLock();
  wifiLoadList();
  wifiUnlock();

  // Migration: the driver still holds a network (esp_wifi_init read it from NVS before the
  // storage was set to RAM) and the list has no current primary. With one (an earlier migration
  // whose driver erase failed, or a list written since), only the driver's copy is erased again:
  // migrating again would replace that primary with the old network.
  wifi_config_t cfg;
  memset(&cfg, 0, sizeof(cfg));
  if (esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK && cfg.sta.ssid[0]) {
    const size_t ssidLen = strnlen(reinterpret_cast<const char *>(cfg.sta.ssid), 32);
    const size_t passLen = strnlen(reinterpret_cast<const char *>(cfg.sta.password), 64);
    wifiLock();
    const bool havePrimary = wifiListCurrentPrimary(gWifiList) != nullptr;
    wifiUnlock();
    bool ok = havePrimary;
    if (!havePrimary) {
      char pass[65];
      memcpy(pass, cfg.sta.password, passLen);
      pass[passLen] = 0;
      char id[9] = "";
      ok = wifiUsbStore(WIFI_ROLE_PRIMARY, cfg.sta.ssid, ssidLen, pass, passLen, false, id);
      wifiWipe(pass, sizeof(pass));
      LOG("wifi: migrated the driver's network %.*s as %s%s\n", static_cast<int>(ssidLen),
          reinterpret_cast<const char *>(cfg.sta.ssid), ok ? id : "(failed)",
          gWifiBootPending ? ", driver's copy kept until the update confirms" : "");
      if (!ok) {
        // Nothing to join if no primary made it to NVS: keep the driver's network in RAM, as a
        // candidate (wifiRefreshCands). Its NVS copy stays, so the next boot migrates again.
        wifiLock();
        if (wifiListCurrentPrimary(gWifiList) == nullptr) {
          wifiFallbackWipe();
          gWifiFallback.active = true;
          gWifiFallback.ssidLen = static_cast<uint8_t>(ssidLen);
          memcpy(gWifiFallback.ssid, cfg.sta.ssid, ssidLen);
          gWifiFallback.passLen = static_cast<uint8_t>(passLen);
          memcpy(gWifiFallback.pass, cfg.sta.password, passLen);
          gWifiGen++;
          LOGLN("wifi: migration not saved: the driver's network is used from RAM until it is");
        }
        wifiUnlock();
      }
    } else {
      LOGLN("wifi: the driver still holds a network, the list has a primary: driver's copy erased again");
    }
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
  // The migration fallback: a kept primary (after every listed home credential, never a roam
  // target, never erased).
  if (gWifiFallback.active && n < kWifiSlots) {
    WifiJoinCand &d = gWifiCands[n++];
    memset(&d, 0, sizeof(d));
    snprintf(d.id, sizeof(d.id), "%s", kWifiFallbackId);
    d.role = WIFI_ROLE_PRIMARY;
    d.kept = true;
    d.ssidLen = gWifiFallback.ssidLen;
    memcpy(d.ssid, gWifiFallback.ssid, gWifiFallback.ssidLen);
  }
  gWifiCandN = n;
  gWifiCandGen = gWifiGen;
  wifiUnlock();
  gWifiJoin.setCandidates(gWifiCands, n, now, gWifiCandGen);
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
    LOG("wifi: seen %s access point %02x%02x%02x channel %u rssi %d\n", reinterpret_cast<const char *>(a.ssid),
        a.bssid[3], a.bssid[4], a.bssid[5], a.channel, a.rssi);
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

// Decide a dropped erase again after the next complete poll (wifiLoop), while connected.
inline void wifiEraseRearmSet() {
  gWifiEraseRearm = true;
  gWifiRearmSeq = gWifiPollSeq;
}

// The erase the join machine decided after a join, carried out once the lock is free. It carries
// the list generation it was decided on (WifiAct::gen), checked here under the same lock hold
// as the erase: a list changed meanwhile drops it, and so does an NVS failure; either way it is
// decided again after the next poll (wifiEraseRearmSet). The generation moves only when
// something was erased or the list reloaded, so a no-op erase does not reset the join backoffs.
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
    wifiEraseRearmSet();
    LOGLN("wifi: list changed, kept-credential erase dropped (again after the next poll)");
    return;
  }
  WifiNvsStore st;
  bool ok = st.begin();
  bool removed = false;
  if (ok && gWifiEraseRole) {
    ok = wifiEraseKept(gWifiList, gWifiEraseRole, st, &removed);
  }
  if (ok && gWifiEraseDropped) {
    ok = wifiEraseDroppedNoSameRole(gWifiList, gWifiEraseExcept, st, &removed);
  }
  st.end();
  if (!ok) {
    wifiLoadList();  // RAM follows NVS (bumps gWifiGen)
  } else if (removed) {
    gWifiGen++;
  }
  wifiUnlock();
  if (!ok) {
    wifiEraseRearmSet();
  }
  if (!ok || removed) {
    LOG("wifi: kept credentials erased (%s)\n", ok ? "ok" : "failed, again after the next poll");
  }
}

// The access point of an action for the debug log: its last three bytes, or "any".
struct WifiApText {
  char s[7];
};
inline WifiApText wifiActAp(const WifiAct &a) {
  WifiApText t = {"any"};
  if (a.haveAp) {
    snprintf(t.s, sizeof(t.s), "%02x%02x%02x", a.bssid[3], a.bssid[4], a.bssid[5]);
  }
  return t;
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
  } else if (wifiIsFallbackId(a.id) && gWifiFallback.active) {
    memcpy(ssid, gWifiFallback.ssid, gWifiFallback.ssidLen);
    ssid[gWifiFallback.ssidLen] = 0;
    memcpy(pass, gWifiFallback.pass, gWifiFallback.passLen);
    pass[gWifiFallback.passLen] = 0;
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
  LOG("wifi: %s %s (%s) %s access point %s rssi %d: %s\n", gWifiMoving ? "move to" : "join",
      reinterpret_cast<const char *>(ssid), wifiRoleName(a.role), a.id, wifiActAp(a).s, a.haveAp ? a.rssi : 0,
      a.why ? a.why : "");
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
  wifiMarkJoined();
  // A dropped erase: decided again once a poll has completed since, while connected.
  if (gWifiEraseRearm && gWifiPollSeq != gWifiRearmSeq && gWifiJoin.state() == WifiJoin::ST_CONNECTED) {
    gWifiEraseRearm = false;
    gWifiJoin.rearmAfterJoin();
  }

  WifiJoinIn in;
  memset(&in, 0, sizeof(in));
  in.now = now;
  const uint32_t apEvents = wifiApEventCount();
  wifi_ap_record_t rec = {};
  const bool up = WiFi.status() == WL_CONNECTED;
  const bool haveRec = up && esp_wifi_sta_get_ap_info(&rec) == ESP_OK;
  if (!up || haveRec) {
    wifiApRead(now, apEvents, up, rec);
  }
  in.connected = up;
  if (gWifiJoin.state() == WifiJoin::ST_ATTEMPT && gWifiGotIpCount == gWifiGotIpBase) {
    in.connected = false;  // up, but not from this attempt's own IP yet
  }
  if (in.connected && haveRec) {
    in.rssi = rec.rssi;
    memcpy(in.bssid, rec.bssid, 6);
    in.channel = rec.primary;
  }
  // Taken every pass, whatever the state: never an old one later.
  in.hueNoAnswer = gHueNoAnswer.exchange(false);
  in.hueAnswered = gHueAnswered.exchange(false);
  in.inputBusy = gInputsBusy;
  in.otaPending = wifiOtaPending();
  in.usbBusy = usbBusy;
  // The switch's own TLS traffic (read-only; each read on its own, no lock held): a console sync,
  // a Hue call, a Bridge search or re-pair. Worst case left: the console sets its flag just after
  // this read, and one request fails and is retried at the next poll.
  in.netBusy = gConsoleNetActive || !hueWorkerIdle() || huePairBusy();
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
  // Before the action leaves the network: from here a new gesture waits for the move. A job posted
  // earlier made netBusy true, so the move was not decided.
  gWifiMoving = gWifiJoin.moving();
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
      LOG("wifi: scan (%s) on %02x%02x%02x rssi %d, smoothed %d\n", a.why, in.bssid[3], in.bssid[4], in.bssid[5],
          in.rssi, gWifiJoin.signal());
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
      LOG("wifi: join %s access point %s failed: %s\n", a.id, wifiActAp(a).s, a.why);
      WiFi.disconnect(false, false);  // stop the attempt: a late success would not be ours
      break;
    case WJA_JOINED:
      wifiSetOnId(wifiIsFallbackId(a.id) ? "" : a.id);  // the fallback has no id the console knows
      snprintf(gWifiMarkId, sizeof(gWifiMarkId), "%s", a.id);
      gWifiOutageRestart = 0;
      LOG("wifi: on %s (%s) access point %s rssi %d\n", a.id, wifiRoleName(a.role), wifiActAp(a).s, a.rssi);
      break;
    case WJA_ERASE_KEPT:
      gWifiErasePending = true;
      gWifiEraseGen = a.gen;  // the list the machine decided on, stamped when it decided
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
  // While the migration fallback is in use, no key and no list: the console would take the empty
  // list as the switch's networks.
  if (!gWifiFallback.active && (gWifiKeyOk || wifiKeyEnsureLocked())) {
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
  uint8_t sk[32];  // copies of the key pair, taken under the lock (HUECLR wipes the globals)
  uint8_t pk[32];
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
  if (gWifiFallback.active) {
    wifiUnlock();
    LOGLN("wifi: list ignored while the migration fallback is in use");
    return;  // a local state, not the list's fault: no net_error
  }
  if (nl.revOk && nl.rev == gWifiList.nrev && !nl.malformed) {
    wifiUnlock();
    return;
  }
  gWifiScratch = gWifiList;
  const bool keyOk = gWifiKeyOk || wifiKeyEnsureLocked();
  if (keyOk) {
    memcpy(sk, gWifiSk, 32);
    memcpy(pk, gWifiPk, 32);
  }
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
      if (!wifiSealOpen(kWifiCrypto, it.sealed, it.sealedLen, mac, it.role, it.ssid, it.ssidLen, sk, pk,
                        gWifiOpened.pass[k], &pl)) {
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
  wifiWipe(sk, sizeof(sk));
  wifiWipe(pk, sizeof(pk));
  bool locked = false;
  if (r.err == WIFI_APPLY_OK) {
    locked = true;
    // Apply under the lock, checked again against the live list (a USB write may have come).
    wifiLock();
    if (gNvsEpoch != epoch) {
      wifiUnlock();
      gWifiOpened.wipe();
      return;  // HUECLR meanwhile
    }
    // D7: a USB write between the check above and this lock. gWifiUsbWrites moves only in
    // wifiUsbStore under this lock, and gWifiRegisteredWrites only in this task, so the check
    // holds until the unlock. Ignore the list as above (no net_error).
    if (gWifiUsbWrites != gWifiRegisteredWrites || gWifiFallback.active) {
      wifiUnlock();
      gWifiOpened.wipe();
      LOGLN("wifi: list ignored: a USB write came in meanwhile");
      return;
    }
    // The credential the switch is on, read now (the erase rule needs the current one).
    char on[9];
    wifiGetOnId(on);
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
