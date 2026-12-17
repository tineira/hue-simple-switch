#pragma once

#include <string.h>
#include <ESPmDNS.h>
#include <NetworkClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <WiFi.h>
#include "hue.h"
#include "hue_scan.h"
#include "json_util.h"

// Discover the Bridge (mDNS _hue._tcp) and pair the application key.
// IP and key are saved in NVS so a DHCP change does not require a rebuild.
// Re-pair (HUEPAIR, BOOT hold) order: mDNS, cached IP, HUE_BRIDGE_IP, discovery.meethue.com, then
// a scan of the board's own subnet (hue_scan.h).

static const unsigned long kPairTimeoutMs = 90000;
static const unsigned long kLongPressMs = 3000;

inline String gHueBridgeId;
inline void (*gOnHueWait)() = nullptr;

// Defined in led.h. The .ino includes it later; the linker resolves the call.
bool ledPoll(unsigned long now);
// Defined in hue_worker.h, which the .ino includes later.
inline void hueWorkerPublishCreds();
inline bool hueWorkerIdle();
// Defined in home_wifi.h, which the .ino includes later (through console.h): a Wi-Fi scan of the
// join machine is running (loop task).
inline bool wifiScanRunning();

// Re-pair and the console task never run TLS at the same time (one TLS session on the C6).
// The console task enters a sync only while no re-pair is active (consoleSyncEnter); a re-pair
// step waits while a console sync is still running, and while a Hue job is still on the wire.
// Both flags change under gHueTlsMux, so the check and the claim are one step for each side.
// The wait is short: once gHueRepairActive is set, a running sync stops at its next step
// (consoleDoSync, hueStreamResource) and an OTA download aborts at its next read (otaDownload);
// the Hue worker takes no new jobs (hueJobPost) and the queued ones run with the cleared key,
// which makes no call. What is left is the one call already on the wire: a Clip stream (20 s
// timeout), a console request (15 s) or a Bridge PUT (8 s) once connected. The TLS handshake
// itself is bounded only by NetworkClientSecure's default handshake timeout (120 s, core 3.3.12):
// no client here sets its own except the scan probe (hueScanProbe), so the console, the OTA
// download, hueHttpKey and hueClipStream can each hold a handshake that long on a bad link.
inline portMUX_TYPE gHueTlsMux = portMUX_INITIALIZER_UNLOCKED;
inline volatile bool gHueRepairActive = false;   // loop: HUEPAIR / BOOT-hold session running
inline volatile bool gConsoleSyncActive = false;  // console task: inside its pass (set every 100 ms)
// Console task: a sync with requests (consoleDoSync) is running. Read by the loop's Wi-Fi join
// machine (home_wifi.h): no roam or backup scan while it may hold a TLS session (TIN-1536).
inline volatile bool gConsoleNetActive = false;

inline bool consoleSyncEnter() {
  portENTER_CRITICAL(&gHueTlsMux);
  const bool ok = !gHueRepairActive;
  if (ok) {
    gConsoleSyncActive = true;
  }
  portEXIT_CRITICAL(&gHueTlsMux);
  return ok;
}

inline void consoleSyncLeave() {
  portENTER_CRITICAL(&gHueTlsMux);
  gConsoleSyncActive = false;
  portEXIT_CRITICAL(&gHueTlsMux);
}

inline void hueRepairSetActive(bool on) {
  portENTER_CRITICAL(&gHueTlsMux);
  gHueRepairActive = on;
  portEXIT_CRITICAL(&gHueTlsMux);
}

inline bool hueConsoleSyncRunning() {
  portENTER_CRITICAL(&gHueTlsMux);
  const bool busy = gConsoleSyncActive;
  portEXIT_CRITICAL(&gHueTlsMux);
  return busy;
}

inline bool hueLooksLikeIp(const String &s) {
  if (s.length() < 7 || s.indexOf('x') >= 0) {
    return false;
  }
  int dots = 0;
  for (unsigned i = 0; i < s.length(); i++) {
    const char c = s[i];
    if (c == '.') {
      dots++;
    } else if (c < '0' || c > '9') {
      return false;
    }
  }
  return dots == 3;
}

inline bool hueLooksLikeKey(const String &s) {
  return s.length() >= 20 && s.indexOf("your-") < 0;
}

inline void hueRefreshIdentity() {
  gHueKeyUsable = hueLooksLikeKey(gHueAppKey);
  gHueIpUsable = hueLooksLikeIp(gHueBridgeIp);
}

inline bool hueProbeBridge(const String &ip, String *bridgeId) {
  String body;
  const int code = hueHttp("https://" + ip + "/api/config", "GET", nullptr, &body, false, true);
  if (code != HTTP_CODE_OK) {
    return false;
  }
  String id;
  if (!jsonStringField(body, "bridgeid", &id)) {
    return false;
  }
  if (bridgeId) {
    *bridgeId = id;
  }
  return true;
}

inline void hueLoadStore() {
  Preferences prefs;
  prefs.begin("hue", true);
  gHueBridgeIp = prefs.getString("ip", "");
  gHueAppKey = prefs.getString("key", "");
  gHueBridgeId = prefs.getString("bid", "");
  prefs.end();

  if (!hueLooksLikeIp(gHueBridgeIp) && hueLooksLikeIp(HUE_BRIDGE_IP)) {
    gHueBridgeIp = HUE_BRIDGE_IP;
  }
  if (!hueLooksLikeKey(gHueAppKey) && hueLooksLikeKey(HUE_APP_KEY)) {
    gHueAppKey = HUE_APP_KEY;
  }
  hueRefreshIdentity();
}

inline void hueSaveStore() {
  Preferences prefs;
  prefs.begin("hue", false);
  prefs.putString("ip", gHueBridgeIp);
  prefs.putString("key", gHueAppKey);
  prefs.putString("bid", gHueBridgeId);
  prefs.end();
}

inline bool hueDiscoverMdns() {
  String host = "hue-sw-";
  host += String((uint16_t)(ESP.getEfuseMac() & 0xFFFF), HEX);
  if (!MDNS.begin(host.c_str())) {
    LOGLN("mDNS begin failed");
    return false;
  }

  const int n = MDNS.queryService("hue", "tcp");
  LOG("mDNS _hue._tcp: %d\n", n);
  String chosen;
  for (int i = 0; i < n; i++) {
    const IPAddress ip = MDNS.address(i);
    if (ip == IPAddress()) {
      continue;
    }
    const String ipStr = ip.toString();
    const String bid = MDNS.hasTxt(i, "bridgeid") ? MDNS.txt(i, "bridgeid") : String();
    LOG("  %s  %s  bridgeid=%s\n", MDNS.instanceName(i).c_str(), ipStr.c_str(), bid.c_str());
    if (gHueBridgeId.length() && bid.length() && bid.equalsIgnoreCase(gHueBridgeId)) {
      chosen = ipStr;
      break;
    }
    if (!chosen.length()) {
      chosen = ipStr;
    }
  }

  if (!chosen.length()) {
    return false;
  }
  gHueBridgeIp = chosen;
  return true;
}

inline bool hueDiscoverCloud() {
  String body;
  const int code = hueHttp("https://discovery.meethue.com/", "GET", nullptr, &body, false, false);
  LOG("discovery.meethue.com %d\n", code);
  if (code == HTTP_CODE_TOO_MANY_REQUESTS) {
    // Rate limited for this public IP: asking again only extends it. Re-pair goes on to the scan.
    LOGLN("  meethue rate limited (429), not retrying");
  }
  if (code != HTTP_CODE_OK) {
    return false;
  }
  String ip;
  if (!jsonStringField(body, "internalipaddress", &ip) || !hueLooksLikeIp(ip)) {
    return false;
  }
  LOG("  cloud IP %s\n", ip.c_str());
  gHueBridgeIp = ip;
  return true;
}

inline bool hueFindBridge() {
  const String cached = gHueBridgeIp;
  bool ok = false;

  if (hueDiscoverMdns()) {
    String id;
    if (hueProbeBridge(gHueBridgeIp, &id)) {
      gHueBridgeId = id;
      LOG("Bridge via mDNS %s id=%s\n", gHueBridgeIp.c_str(), gHueBridgeId.c_str());
      ok = true;
    }
  }

  if (!ok && hueLooksLikeIp(cached) && hueProbeBridge(cached, &gHueBridgeId)) {
    gHueBridgeIp = cached;
    LOG("Bridge via cache %s\n", gHueBridgeIp.c_str());
    ok = true;
  }

  if (!ok && hueLooksLikeIp(HUE_BRIDGE_IP) && hueProbeBridge(HUE_BRIDGE_IP, &gHueBridgeId)) {
    gHueBridgeIp = HUE_BRIDGE_IP;
    LOG("Bridge via config.h %s\n", gHueBridgeIp.c_str());
    ok = true;
  }

  if (!ok && hueDiscoverCloud() && hueProbeBridge(gHueBridgeIp, &gHueBridgeId)) {
    LOG("Bridge via cloud %s\n", gHueBridgeIp.c_str());
    ok = true;
  }

  if (!ok) {
    LOGLN("Bridge not found");
  }
  hueRefreshIdentity();
  return ok;
}

// HUEPAIR does not block the USB parser: one mDNS, one HTTP, one scan TCP connect or one scan
// probe per usbPoll.
// gHuePairHold covers the blocking pair at boot so the step does not re-enter.

// Subnet scan timing. A host that is not there (no ARP answer) costs the full connect timeout;
// one that refuses 443 answers at once. Wi-Fi sleep is off (usb.h), so a LAN host answers well
// inside 75 ms. A host that accepts 443 gets one probe (hueScanProbe): TCP connect <= 1.5 s, TLS
// handshake <= 3 s, then the response is read until kHueProbeMaxMs after the probe started, so a
// probe never takes longer than that. A connect or a probe starts only if it still ends inside
// kHueScanBudgetMs (hueScanFits), so the scan always ends within the budget:
// 253 x 75 ms = 19 s of connects for a /24 leaves 21 s, three full worst-case probes
// (3 x 6.5 s) and the Bridge's own (about 1-2 s). The first host connect can still miss the
// 75 ms (a Bridge Pro did, on the first re-pair after a restart), so a first pass that finds no
// Bridge is followed by a second (hueScanSecondPass) in what is left of the same budget, without
// the hosts that already answered HTTP. A Bridge high in the range may not be reached by then.
static const int32_t kHueScanConnectMs = 75;
static const unsigned long kHueScanBudgetMs = 40000;
static const uint16_t kHueBridgePort = 443;
static const int32_t kHueProbeConnectMs = 1500;
static const unsigned long kHueProbeHandshakeS = 3;  // NetworkClientSecure takes seconds
static const unsigned long kHueProbeMaxMs = 6500;    // connect + handshake + read, absolute
static const size_t kHueProbeBufSize = 2048;         // headers + /api/config (about 0.5 KB)
inline char gHueProbeBuf[kHueProbeBufSize];

enum HuePairStep : uint8_t {
  HUE_PAIR_IDLE = 0,
  HUE_PAIR_MDNS,
  HUE_PAIR_PROBE_MDNS,
  HUE_PAIR_PROBE_CACHED,
  HUE_PAIR_PROBE_CONFIG,
  HUE_PAIR_CLOUD,
  HUE_PAIR_PROBE_CLOUD,
  HUE_PAIR_SCAN,
  HUE_PAIR_BUTTON,
  HUE_PAIR_CONFIRM,
};

inline HuePairStep gHuePairStep = HUE_PAIR_IDLE;
inline bool gHuePairHold = false;
inline volatile bool gHuePairCancel = false;
inline bool gHuePairSync = false;
inline bool gHueReady = false;
inline String gHuePairCachedIp;
inline unsigned long gHuePairStartMs = 0;
inline unsigned long gHuePairNextPostMs = 0;
inline HueScan gHueScan;
inline unsigned long gHueScanStartMs = 0;
inline uint32_t gHueScanOpenIp = 0;  // host that accepted 443, probed on the next step

inline bool huePairBusy() {
  return gHuePairHold || gHuePairStep != HUE_PAIR_IDLE || gHuePairing;
}

inline void hueClearSavedKey() {
  gHueAppKey = "";
  hueRefreshIdentity();
  gHueAuthRejected = false;
  gHuePairTimeout = false;
  Preferences prefs;
  if (!prefs.begin("hue", false)) {
    return;
  }
  if (prefs.isKey("key")) {
    prefs.remove("key");
  }
  prefs.end();
}

inline void hueForgetSaved() {
  Preferences prefs;
  if (prefs.begin("hue", false)) {
    prefs.clear();
    prefs.end();
  }
  gHueBridgeIp = "";
  gHueAppKey = "";
  gHueBridgeId = "";
  hueRefreshIdentity();
  gHueAuthRejected = false;
  gHuePairTimeout = false;
  gHueBridgeMissing = false;
  gHuePairing = false;
  gHueReady = false;
  gHuePairSync = false;
  gHuePairStep = HUE_PAIR_IDLE;
}

inline void huePairStop() {
  gHuePairCancel = true;
  gHuePairStep = HUE_PAIR_IDLE;
  gHuePairing = false;
  gHuePairTimeout = false;
  gHuePairSync = false;
  gHuePairNextPostMs = 0;
  ledPoll(millis());
}

// Pause between pairing POSTs. Returns early if HUECLR asked to cancel.
inline void hueWaitMs(unsigned long ms) {
  const unsigned long start = millis();
  while (!gHuePairCancel && (millis() - start) < ms) {
    ledPoll(millis());
    if (gOnHueWait) {
      gOnHueWait();
    }
    if (gHuePairCancel) {
      break;
    }
    const unsigned long elapsed = millis() - start;
    if (elapsed >= ms) {
      break;
    }
    unsigned long slice = ms - elapsed;
    if (slice > 10) {
      slice = 10;
    }
    delay(slice);
  }
}

// One pairing POST. Does not log the body if it carries username (the key).
inline bool huePairPostOnce() {
  if (gHuePairCancel || !hueLooksLikeIp(gHueBridgeIp)) {
    return false;
  }
  String body;
  const int code = hueHttp("https://" + gHueBridgeIp + "/api", "POST",
                           "{\"devicetype\":\"hue-simple-switch#xiao\"}", &body, false, true);
  if (gHuePairCancel) {
    return false;
  }
  String user;
  if (jsonStringField(body, "username", &user) && hueLooksLikeKey(user)) {
    gHueAppKey = user;
    hueRefreshIdentity();
    hueAuthGraceArm(20000);
    gHuePairTimeout = false;
    gHueBridgeMissing = false;
    LOGLN("Paired (key stored in flash)");
    return true;
  }
  if (body.indexOf("username") < 0 && body.indexOf("link button not pressed") < 0 && code > 0) {
    LOG("Pair POST %d %s\n", code, body.c_str());
  }
  return false;
}

// POST /api until the Bridge button is pressed (or timeout).
// The orange LED is the classifier's pattern #3 (gHuePairing), not a blink of its own.
// Only used at boot (hueEnsureReady), never by the USB parser.
inline bool huePairAppKey() {
  if (gHuePairCancel || !hueLooksLikeIp(gHueBridgeIp)) {
    return false;
  }

  LOGLN("Pairing: press the Bridge link button");
  gHuePairing = true;
  gHuePairTimeout = false;
  ledPoll(millis());

  bool paired = false;
  const unsigned long start = millis();
  while (!gHuePairCancel && (millis() - start) < kPairTimeoutMs) {
    ledPoll(millis());
    if (huePairPostOnce()) {
      paired = true;
      break;
    }
    if (gHuePairCancel) {
      break;
    }
    hueWaitMs(400);
  }

  gHuePairing = false;
  if (gHuePairCancel) {
    ledPoll(millis());
    return false;
  }
  if (!paired) {
    gHuePairTimeout = true;
    LOGLN("Pairing timeout");
  }
  ledPoll(millis());
  return paired;
}

inline bool hueKeyWorks() {
  if (!hueLooksLikeKey(gHueAppKey) || !hueLooksLikeIp(gHueBridgeIp)) {
    return false;
  }
  String body;
  const int code = hueHttp("https://" + gHueBridgeIp + "/clip/v2/resource/bridge", "GET", nullptr, &body, true, true);
  LOG("Hue auth GET %d\n", code);
  return code == HTTP_CODE_OK;
}

inline bool hueEnsureReady() {
  if (gHuePairHold || gHuePairStep != HUE_PAIR_IDLE) {
    return false;
  }
  gHuePairHold = true;
  gHuePairCancel = false;
  bool ok = false;
  hueLoadStore();
  if (!gHuePairCancel && hueFindBridge()) {
    gHueBridgeMissing = false;
    const bool works = !gHuePairCancel && hueKeyWorks();
    if (!gHuePairCancel && (works || (huePairAppKey() && !gHuePairCancel && hueKeyWorks()))) {
      ok = true;
    }
  } else if (!gHuePairCancel) {
    gHueBridgeMissing = true;
  }
  if (ok && !gHuePairCancel) {
    hueSaveStore();
  } else {
    ok = false;
  }
  ledPoll(millis());
  gHuePairHold = false;
  return ok;
}

inline void huePairBeginButton() {
  gHuePairing = true;
  gHuePairTimeout = false;
  gHueBridgeMissing = false;
  gHuePairStartMs = millis();
  gHuePairNextPostMs = 0;
  gHuePairStep = HUE_PAIR_BUTTON;
  LOGLN("Pairing: press the Bridge link button");
  ledPoll(millis());
}

inline void huePairFailSearch() {
  gHueBridgeIp = gHuePairCachedIp;
  hueRefreshIdentity();
  gHueBridgeMissing = true;
  gHuePairing = false;
  gHuePairStep = HUE_PAIR_IDLE;
  LOGLN("Bridge not found");
  ledPoll(millis());
}

inline void huePairAcceptProbe(const String &ip, const String &id, const char *how) {
  gHueBridgeIp = ip;
  gHueBridgeId = id;
  hueRefreshIdentity();
  if (strcmp(how, "mDNS") == 0) {
    LOG("Bridge via mDNS %s id=%s\n", gHueBridgeIp.c_str(), gHueBridgeId.c_str());
  } else if (strcmp(how, "cache") == 0) {
    LOG("Bridge via cache %s\n", gHueBridgeIp.c_str());
  } else if (strcmp(how, "config") == 0) {
    LOG("Bridge via config.h %s\n", gHueBridgeIp.c_str());
  } else if (strcmp(how, "scan") == 0) {
    LOG("Bridge via subnet scan %s id=%s\n", gHueBridgeIp.c_str(), gHueBridgeId.c_str());
  } else {
    LOG("Bridge via cloud %s\n", gHueBridgeIp.c_str());
  }
  huePairBeginButton();
}

inline uint32_t hueIp4From(const IPAddress &a) { return hueIp4(a[0], a[1], a[2], a[3]); }

inline IPAddress hueIp4Address(uint32_t ip) {
  return IPAddress((uint8_t)(ip >> 24), (uint8_t)(ip >> 16), (uint8_t)(ip >> 8), (uint8_t)ip);
}

// Plain TCP only (no TLS): the client is closed before any probe opens its TLS session.
inline bool hueScanPortOpen(uint32_t ip) {
  NetworkClient client;
  const bool open = client.connect(hueIp4Address(ip), kHueBridgePort, kHueScanConnectMs) == 1;
  client.stop();
  return open;
}

// GET https://<ip>/api/config with every part bounded (see the timing note above), the response
// read into gHueProbeBuf and capped there, the connection closed after it (Connection: close).
// True only for a Hue Bridge (hueBridgeConfigValid); its id goes to id (17 bytes). *httpCode is
// the HTTP status the host answered, or -1 when it gave no HTTP response. *complete: the whole
// response arrived (hueHttpResponseComplete). *tlsFailed: the peer rejected the handshake with a
// TLS protocol or alert error (hueScanTlsFailed); transient failures never set it.
// No usbPoll inside: a probe blocks the loop for at most kHueProbeMaxMs.
inline bool hueScanProbe(uint32_t ip, char *id, int *httpCode, bool *complete, bool *tlsFailed) {
  *httpCode = -1;
  *complete = false;
  *tlsFailed = false;
  const unsigned long start = millis();
  char host[16];
  hueIp4Format(ip, host);
  NetworkClientSecure client;
  client.setInsecure();  // the Bridge's certificate is self-signed (LAN only, as hueHttpKey)
  client.setHandshakeTimeout(kHueProbeHandshakeS);
  if (!client.connect(hueIp4Address(ip), kHueBridgePort, kHueProbeConnectMs)) {
    char err[8];
    const int sslErr = client.lastError(err, sizeof(err));  // kept by stop() (ssl_client.cpp)
    *tlsFailed = hueScanTlsFailed(sslErr);
    LOG("  scan %s connect failed (%d)%s\n", host, sslErr, *tlsFailed ? ", TLS" : "");
    client.stop();
    return false;
  }
  char req[96];
  const int reqLen = snprintf(req, sizeof(req),
                              "GET /api/config HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", host);
  if (reqLen <= 0 || reqLen >= (int)sizeof(req) ||
      client.write((const uint8_t *)req, (size_t)reqLen) != (size_t)reqLen) {
    client.stop();
    return false;
  }
  size_t n = 0;
  bool closed = false;
  while (n < kHueProbeBufSize - 1 && (unsigned long)(millis() - start) < kHueProbeMaxMs) {
    const int avail = client.available();
    if (avail > 0) {
      size_t want = kHueProbeBufSize - 1 - n;
      if ((size_t)avail < want) {
        want = (size_t)avail;
      }
      const int r = client.read((uint8_t *)gHueProbeBuf + n, want);
      if (r > 0) {
        n += (size_t)r;
        if (hueHttpComplete(gHueProbeBuf, n)) {
          break;
        }
      }
      continue;
    }
    if (!client.connected()) {
      closed = true;  // everything it sent is in the buffer (available() was 0)
      break;
    }
    delay(5);
  }
  client.stop();
  *complete = hueHttpResponseComplete(gHueProbeBuf, n, closed);
  char *body = nullptr;
  const int code = hueHttpParse(gHueProbeBuf, n, &body);
  *httpCode = code;
  const bool ok = code == HTTP_CODE_OK && hueBridgeConfigValid(body, id);
  LOG("  scan %s HTTP %d%s (%lu ms)\n", host, code, ok ? " Bridge" : "",
      (unsigned long)(millis() - start));
  return ok;
}

inline bool hueScanNetworkChanged() {
  return hueScanNetChanged(gHueScan, WiFi.status() == WL_CONNECTED, hueIp4From(WiFi.localIP()),
                           hueIp4From(WiFi.subnetMask()));
}

// After meethue: scan the board's own subnet, or give up if there is nothing to scan.
inline void huePairScanStart() {
  gHueScanOpenIp = 0;
  gHueScanStartMs = millis();
  if (WiFi.status() != WL_CONNECTED ||
      !hueScanBegin(gHueScan, hueIp4From(WiFi.localIP()), hueIp4From(WiFi.subnetMask()))) {
    LOGLN("Subnet scan: no hosts");
    huePairFailSearch();
    return;
  }
  char a[16];
  char b[16];
  hueIp4Format(gHueScan.first, a);
  hueIp4Format(gHueScan.last, b);
  LOG("Subnet scan %s - %s\n", a, b);
  gHuePairStep = HUE_PAIR_SCAN;
}

inline void huePairScanAccept() {
  char ip[16];
  hueIp4Format(gHueScan.pickIp, ip);
  huePairAcceptProbe(String(ip), String(gHueScan.pickId), "scan");
}

inline void huePairScanGiveUp(const char *why) {
  gHueScanOpenIp = 0;
  LOG("Subnet scan: %s (%lu ms)\n", why, (unsigned long)(millis() - gHueScanStartMs));
  huePairFailSearch();
}

// One host per call: a TCP connect (at most kHueScanConnectMs), or the probe of the host that
// accepted on the previous call (at most kHueProbeMaxMs). usbPoll (and so the USB parser and
// HUECLR) runs between calls.
inline void huePairScanStep() {
  if (hueScanNetworkChanged()) {
    huePairScanGiveUp("Wi-Fi changed");
    return;
  }
  const uint32_t elapsed = (uint32_t)(millis() - gHueScanStartMs);
  if (gHueScanOpenIp != 0) {
    const uint32_t ip = gHueScanOpenIp;
    gHueScanOpenIp = 0;
    if (!hueScanFits(elapsed, kHueScanBudgetMs, kHueProbeMaxMs)) {
      huePairScanGiveUp("budget spent");
      return;
    }
    char id[17];
    int httpCode = -1;
    bool complete = false;
    bool tlsFailed = false;
    const bool bridge = hueScanProbe(ip, id, &httpCode, &complete, &tlsFailed);
    // Pass 2 skips a host that answered (whole, or not a 200) or failed TLS; it tries again one
    // that gave a cut-off 200 or no answer (TIN-1352).
    if (hueScanProbeAnswered(httpCode, complete) || tlsFailed) {
      hueScanMarkAnswered(gHueScan, ip);
    }
    if (gHuePairCancel) {
      gHuePairStep = HUE_PAIR_IDLE;
      gHuePairing = false;
      return;
    }
    if (bridge && hueScanNetworkChanged()) {
      huePairScanGiveUp("Wi-Fi changed");
      return;
    }
    if (bridge) {
      LOG("  scan bridgeid=%s\n", id);
      if (hueScanOffer(gHueScan, ip, id, gHueBridgeId.c_str())) {
        huePairScanAccept();
      } else {
        LOGLN("  not the stored Bridge, skipped");
      }
    }
    return;
  }
  uint32_t ip = 0;
  if (!hueScanFits(elapsed, kHueScanBudgetMs, (uint32_t)kHueScanConnectMs)) {
    huePairScanGiveUp("budget spent");
    return;
  }
  if (!hueScanNext(gHueScan, &ip)) {
    if (!hueScanSecondPass(gHueScan) || !hueScanNext(gHueScan, &ip)) {
      huePairScanGiveUp("no Bridge");
      return;
    }
    LOG("Subnet scan: second pass (%lu ms)\n", (unsigned long)elapsed);
  }
  if (hueScanPortOpen(ip)) {
    gHueScanOpenIp = ip;
  }
}

inline void huePairPollStep();

// The session's console-TLS guard ends when the step machine is back at idle (pairing done,
// failed, cancelled, HUECLR).
inline void huePairPoll() {
  if (!gHuePairHold && gHuePairStep != HUE_PAIR_IDLE && !gHuePairCancel &&
      (hueConsoleSyncRunning() || !hueWorkerIdle() || wifiScanRunning())) {
    // A console sync or a Hue job still holds a TLS session, or a Wi-Fi scan is running (the
    // next wifiLoop pass stops a connected one: huePairBusy() makes the network busy): wait.
    return;
  }
  huePairPollStep();
  if (gHueRepairActive && gHuePairStep == HUE_PAIR_IDLE) {
    hueRepairSetActive(false);
  }
}

inline void huePairPollStep() {
  if (gHuePairHold || gHuePairStep == HUE_PAIR_IDLE) {
    return;
  }
  if (gHuePairCancel) {
    gHuePairStep = HUE_PAIR_IDLE;
    gHuePairing = false;
    return;
  }

  switch (gHuePairStep) {
    case HUE_PAIR_IDLE:
      return;
    case HUE_PAIR_MDNS: {
      const bool found = hueDiscoverMdns();
      if (gHuePairCancel) {
        gHuePairStep = HUE_PAIR_IDLE;
        gHuePairing = false;
        return;
      }
      gHuePairStep = found ? HUE_PAIR_PROBE_MDNS : HUE_PAIR_PROBE_CACHED;
      return;
    }
    case HUE_PAIR_PROBE_MDNS: {
      String id;
      const String ip = gHueBridgeIp;
      if (hueProbeBridge(ip, &id)) {
        huePairAcceptProbe(ip, id, "mDNS");
        return;
      }
      if (gHuePairCancel) {
        gHuePairStep = HUE_PAIR_IDLE;
        gHuePairing = false;
        return;
      }
      gHuePairStep = HUE_PAIR_PROBE_CACHED;
      return;
    }
    case HUE_PAIR_PROBE_CACHED: {
      if (hueLooksLikeIp(gHuePairCachedIp)) {
        String id;
        if (hueProbeBridge(gHuePairCachedIp, &id)) {
          huePairAcceptProbe(gHuePairCachedIp, id, "cache");
          return;
        }
      }
      if (gHuePairCancel) {
        gHuePairStep = HUE_PAIR_IDLE;
        gHuePairing = false;
        return;
      }
      gHuePairStep = HUE_PAIR_PROBE_CONFIG;
      return;
    }
    case HUE_PAIR_PROBE_CONFIG: {
      if (hueLooksLikeIp(HUE_BRIDGE_IP)) {
        String id;
        if (hueProbeBridge(String(HUE_BRIDGE_IP), &id)) {
          huePairAcceptProbe(String(HUE_BRIDGE_IP), id, "config");
          return;
        }
      }
      if (gHuePairCancel) {
        gHuePairStep = HUE_PAIR_IDLE;
        gHuePairing = false;
        return;
      }
      gHuePairStep = HUE_PAIR_CLOUD;
      return;
    }
    case HUE_PAIR_CLOUD: {
      const bool found = hueDiscoverCloud();
      if (gHuePairCancel) {
        gHuePairStep = HUE_PAIR_IDLE;
        gHuePairing = false;
        return;
      }
      if (!found) {
        huePairScanStart();
        return;
      }
      gHuePairStep = HUE_PAIR_PROBE_CLOUD;
      return;
    }
    case HUE_PAIR_PROBE_CLOUD: {
      String id;
      const String ip = gHueBridgeIp;
      if (hueProbeBridge(ip, &id)) {
        huePairAcceptProbe(ip, id, "cloud");
        return;
      }
      if (gHuePairCancel) {
        gHuePairStep = HUE_PAIR_IDLE;
        gHuePairing = false;
        return;
      }
      huePairScanStart();
      return;
    }
    case HUE_PAIR_SCAN:
      huePairScanStep();
      return;
    case HUE_PAIR_BUTTON: {
      const unsigned long now = millis();
      if (gHuePairNextPostMs != 0 && (long)(gHuePairNextPostMs - now) > 0) {
        unsigned long wait = gHuePairNextPostMs - now;
        if (wait > 10) {
          wait = 10;
        }
        delay(wait);
        return;
      }
      if ((unsigned long)(now - gHuePairStartMs) >= kPairTimeoutMs) {
        gHuePairTimeout = true;
        gHuePairing = false;
        gHuePairStep = HUE_PAIR_IDLE;
        LOGLN("Pairing timeout");
        ledPoll(millis());
        return;
      }
      if (huePairPostOnce()) {
        gHuePairing = false;
        if (gHuePairCancel) {
          gHuePairStep = HUE_PAIR_IDLE;
          return;
        }
        hueSaveStore();
        gHuePairStep = HUE_PAIR_CONFIRM;
        ledPoll(millis());
        return;
      }
      if (gHuePairCancel) {
        gHuePairing = false;
        gHuePairStep = HUE_PAIR_IDLE;
        return;
      }
      gHuePairNextPostMs = millis() + 400;
      return;
    }
    case HUE_PAIR_CONFIRM: {
      hueKeyWorks();
      gHuePairStep = HUE_PAIR_IDLE;
      gHuePairing = false;
      if (gHuePairCancel) {
        return;
      }
      // The POST already delivered the key. If the check GET fails, do not leave the LED on #3.
      if (hueLooksLikeKey(gHueAppKey)) {
        gHueAuthRejected = false;
        LOG("Using Bridge %s\n", gHueBridgeIp.c_str());
        gHuePairSync = true;
        gHueReady = true;
      }
      ledPoll(millis());
      return;
    }
  }
}

inline void huePairSessionBegin() {
  if (huePairBusy()) {
    return;
  }
  gHuePairCancel = false;
  gHuePairSync = false;
  gHueReady = false;
  hueClearSavedKey();
  gHueBridgeMissing = false;
  gHuePairing = false;
  gHuePairCachedIp = gHueBridgeIp;
  // Keep the console task out from here on, and hand it (and the Hue worker) the cleared key now.
  hueRepairSetActive(true);
  hueWorkerPublishCreds();
  gHuePairStep = HUE_PAIR_MDNS;
  LOGLN("Re-pair requested");
  ledPoll(millis());
}
