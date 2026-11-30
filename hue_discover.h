#pragma once

#include <string.h>
#include <ESPmDNS.h>
#include <NetworkClient.h>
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

// HUEPAIR does not block the USB parser: one mDNS, one HTTP or one scan TCP connect per usbPoll.
// gHuePairHold covers the blocking pair at boot so the step does not re-enter.

// Subnet scan timing. A host that is not there (no ARP answer) costs the full connect timeout;
// one that refuses 443 answers at once. Worst case for a /24: 253 x 100 ms = 25.3 s of connects,
// plus one hueProbeBridge (TLS) per non-Bridge host that accepts 443. No new host is started after
// kHueScanBudgetMs, so the scan ends within that budget plus one probe, inside the console's
// 90 s pairing window. Wi-Fi sleep is off (usb.h), so a LAN host answers well inside 100 ms.
static const int32_t kHueScanConnectMs = 100;
static const unsigned long kHueScanBudgetMs = 30000;
static const uint16_t kHueBridgePort = 443;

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

// Plain TCP only (no TLS): the client is closed before any probe opens its TLS session.
inline bool hueScanPortOpen(uint32_t ip) {
  NetworkClient client;
  const IPAddress addr((uint8_t)(ip >> 24), (uint8_t)(ip >> 16), (uint8_t)(ip >> 8), (uint8_t)ip);
  const bool open = client.connect(addr, kHueBridgePort, kHueScanConnectMs) == 1;
  client.stop();
  return open;
}

// After meethue: scan the board's own subnet, or give up if there is nothing to scan.
inline void huePairScanStart() {
  gHueScanOpenIp = 0;
  gHueScanStartMs = millis();
  if (!hueScanBegin(gHueScan, hueIp4From(WiFi.localIP()), hueIp4From(WiFi.subnetMask()))) {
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

// One host per call: a TCP connect (at most kHueScanConnectMs), or the probe of the host that
// accepted on the previous call. usbPoll (and so the USB parser and HUECLR) runs between calls.
inline void huePairScanStep() {
  if (gHueScanOpenIp != 0) {
    const uint32_t ip = gHueScanOpenIp;
    gHueScanOpenIp = 0;
    char buf[16];
    hueIp4Format(ip, buf);
    String id;
    const bool bridge = hueProbeBridge(String(buf), &id);
    if (gHuePairCancel) {
      gHuePairStep = HUE_PAIR_IDLE;
      gHuePairing = false;
      return;
    }
    if (bridge) {
      LOG("  scan %s bridgeid=%s\n", buf, id.c_str());
      if (hueScanOffer(gHueScan, ip, id.c_str(), gHueBridgeId.c_str())) {
        huePairScanAccept();
      }
    }
    return;
  }
  uint32_t ip = 0;
  if ((unsigned long)(millis() - gHueScanStartMs) >= kHueScanBudgetMs || !hueScanNext(gHueScan, &ip)) {
    if (hueScanHasPick(gHueScan)) {
      huePairScanAccept();
    } else {
      LOG("Subnet scan: no Bridge (%lu ms)\n", (unsigned long)(millis() - gHueScanStartMs));
      huePairFailSearch();
    }
    return;
  }
  if (hueScanPortOpen(ip)) {
    gHueScanOpenIp = ip;
  }
}

inline void huePairPoll() {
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
  gHuePairStep = HUE_PAIR_MDNS;
  LOGLN("Re-pair requested");
  ledPoll(millis());
}
