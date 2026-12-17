#pragma once

#include <string.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_system.h>
#include "soc/soc.h"
#include "soc/lp_aon_reg.h"
#include "log.h"
#include "console.h"
#include "usb_line.h"
#include "home_wifi.h"

// Improv Serial + ASCII HUESET/HUEGET/HUEPAIR/HUECLR/HUEBOOT/HUEPUB/HUENET; contract: console
// docs/usb-protocol.md. HUEBOOT restarts into the ROM serial bootloader so the console can flash
// without the BOOT button. No WebServer / SoftAP. Wi-Fi credentials live in NVS `wifi` (home_wifi.h):
// Improv writes the primary, HUENET the secondary and the backup. NVS `console` holds token/url.
// ASCII lines: at most 320 bytes before the `\n` (usb_line.h); a longer one answers HUEERR long.
// A HUENET line carries a password: it is never logged and wiped once parsed.

static const uint8_t kImprovVer = 1;
static const uint8_t kImprovState = 0x01;
static const uint8_t kImprovError = 0x02;
static const uint8_t kImprovRpc = 0x03;
static const uint8_t kImprovRpcResult = 0x04;

static const uint8_t kImprovReady = 0x02;
static const uint8_t kImprovProvisioning = 0x03;
static const uint8_t kImprovProvisioned = 0x04;

static const uint8_t kImprovErrNone = 0x00;
static const uint8_t kImprovErrInvalid = 0x01;
static const uint8_t kImprovErrUnknown = 0x02;
static const uint8_t kImprovErrConnect = 0x03;
static const uint8_t kImprovErrUnknownError = 0xFF;  // joined, but the network could not be stored

static const uint8_t kImprovWifiSettings = 0x01;
static const uint8_t kImprovReqState = 0x02;
static const uint8_t kImprovReqInfo = 0x03;
static const uint8_t kImprovReqScan = 0x04;

static const unsigned long kImprovConnectMs = 20000UL;
static const unsigned long kImprovByteMs = 500;
static const size_t kUsbImprovMax = 280;

enum UsbParse {
  USB_IDLE = 0,
  USB_IMPROV,
  USB_ASCII,
};

inline UsbParse gUsbParse = USB_IDLE;
inline uint8_t gUsbImprov[kUsbImprovMax];
inline size_t gUsbImprovLen = 0;
inline unsigned long gUsbImprovMs = 0;
inline UsbLineReader gUsbLine;

inline bool gImprovConnecting = false;
// The network Improv is joining, stored as the primary once it connects (wiped either way).
inline uint8_t gImprovSsid[33];
inline size_t gImprovSsidLen = 0;
inline char gImprovPass[65];
inline size_t gImprovPassLen = 0;
inline unsigned long gImprovConnectAt = 0;
inline volatile bool gImprovScanPending = false;
inline bool gImprovScanStarted = false;
inline bool gImprovScanDefer = false;
inline unsigned long gImprovScanAt = 0;
inline unsigned long gImprovScanKickAt = 0;

// Drops the Improv packet being read: wiped first (it may hold a password), on every path that
// ends one (handled, oversize, bad header, too long, byte timeout).
inline void usbImprovReset() {
  wifiWipe(gUsbImprov, sizeof(gUsbImprov));
  gUsbParse = USB_IDLE;
  gUsbImprovLen = 0;
}

inline bool usbWifiBusy() {
  return gImprovConnecting || gImprovScanPending;
}

inline uint8_t usbImprovState() {
  if (gImprovConnecting) {
    return kImprovProvisioning;
  }
  if (WiFi.status() == WL_CONNECTED) {
    return kImprovProvisioned;
  }
  return kImprovReady;
}

inline void usbSendRaw(const uint8_t *data, size_t n) {
  Serial.write(data, n);
}

inline void usbSendPacket(uint8_t type, const uint8_t *data, uint8_t len) {
  uint8_t pkt[9 + 255 + 2];
  pkt[0] = 'I';
  pkt[1] = 'M';
  pkt[2] = 'P';
  pkt[3] = 'R';
  pkt[4] = 'O';
  pkt[5] = 'V';
  pkt[6] = kImprovVer;
  pkt[7] = type;
  pkt[8] = len;
  if (len && data) {
    memcpy(pkt + 9, data, len);
  }
  uint16_t sum = 0;
  const size_t body = 9u + len;
  for (size_t i = 0; i < body; i++) {
    sum = (uint16_t)(sum + pkt[i]);
  }
  pkt[body] = (uint8_t)(sum & 0xFF);
  pkt[body + 1] = '\n';
  usbSendRaw(pkt, body + 2);
}

inline void usbSendState() {
  const uint8_t st = usbImprovState();
  usbSendPacket(kImprovState, &st, 1);
}

inline void usbSendError(uint8_t err) {
  usbSendPacket(kImprovError, &err, 1);
}

inline void usbSendRpcResult(uint8_t cmd, const char *const *strs, int n) {
  uint8_t buf[255];
  size_t i = 0;
  buf[i++] = cmd;
  buf[i++] = 0;
  const size_t payloadAt = i;
  for (int s = 0; s < n; s++) {
    const char *str = strs[s] ? strs[s] : "";
    size_t len = strlen(str);
    if (len > 255) {
      len = 255;
    }
    if (i + 1 + len > sizeof(buf)) {
      break;
    }
    buf[i++] = (uint8_t)len;
    memcpy(buf + i, str, len);
    i += len;
  }
  buf[1] = (uint8_t)(i - payloadAt);
  usbSendPacket(kImprovRpcResult, buf, (uint8_t)i);
}

inline void usbSendRpcEmpty(uint8_t cmd) {
  usbSendRpcResult(cmd, nullptr, 0);
}

inline void usbSendNextUrl(uint8_t cmd) {
  const char *empty = "";
  usbSendRpcResult(cmd, &empty, 1);
}

inline void usbReplyLine(const char *s) {
  Serial.print(s);
  Serial.print('\n');
}

inline void usbImprovWipe() {
  wifiWipe(gImprovSsid, sizeof(gImprovSsid));
  wifiWipe(gImprovPass, sizeof(gImprovPass));
  gImprovSsidLen = 0;
  gImprovPassLen = 0;
}

// HUECLR: the credentials and the key (home_wifi.h), and any Improv in progress.
inline bool usbForgetWifi() {
  gImprovConnecting = false;
  gImprovScanPending = false;
  gImprovScanStarted = false;
  gImprovScanDefer = false;
  usbImprovWipe();
  return wifiForgetAll();
}

inline void usbHandleWifiSettings(const uint8_t *data, uint8_t dataLen) {
  if (dataLen < 2) {
    usbSendError(kImprovErrInvalid);
    return;
  }
  const uint8_t ssidLen = data[0];
  if ((uint16_t)ssidLen + 1u + 1u > dataLen) {
    usbSendError(kImprovErrInvalid);
    return;
  }
  const uint8_t passLen = data[1 + ssidLen];
  if ((uint16_t)ssidLen + 1u + 1u + passLen != dataLen) {
    usbSendError(kImprovErrInvalid);
    return;
  }
  if (ssidLen == 0 || ssidLen > 32 || passLen > 64) {
    usbSendError(kImprovErrInvalid);
    return;
  }

  // A NUL inside the name or password cannot reach the Wi-Fi driver; no control bytes in a name.
  bool bad = memchr(data + 2 + ssidLen, 0, passLen) != nullptr;
  for (uint8_t i = 0; i < ssidLen; i++) {
    bad = bad || data[1 + i] < 0x20 || data[1 + i] == 0x7F;
  }
  if (bad) {
    usbSendError(kImprovErrInvalid);
    return;
  }
  usbImprovWipe();
  memcpy(gImprovSsid, data + 1, ssidLen);
  gImprovSsid[ssidLen] = 0;
  gImprovSsidLen = ssidLen;
  memcpy(gImprovPass, data + 2 + ssidLen, passLen);
  gImprovPass[passLen] = 0;
  gImprovPassLen = passLen;

  gImprovScanPending = false;
  gImprovScanStarted = false;
  gImprovScanDefer = false;
  WiFi.scanDelete();
  gImprovConnecting = true;
  gImprovConnectAt = millis();
  // The driver stores nothing (WiFi.persistent(false) since boot): the list gets the network only
  // once the join works (usbPoll), so a failed join stores nothing.
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.disconnect(false, false);
  WiFi.begin(reinterpret_cast<const char *>(gImprovSsid), gImprovPass);
  usbSendState();
}

inline void usbHandleInfo() {
  const char *info[4] = {"hue-simple-switch", FIRMWARE_VERSION, "XIAO_ESP32C6/esp32-c6", "Hue simple switch"};
  usbSendRpcResult(kImprovReqInfo, info, 4);
}

inline void usbStartScan() {
  if (gImprovConnecting) {
    usbSendState();
    usbSendRpcEmpty(kImprovReqScan);
    return;
  }
  // Acknowledge the state now: scanNetworks/mode can block the CDC and the wizard
  // sees 4 s of silence. The scan starts on the next usbPoll.
  gImprovScanPending = true;
  gImprovScanStarted = false;
  gImprovScanDefer = true;
  gImprovScanAt = millis();
  usbSendState();
}

// Start the async scan. The join machine may be mid-attempt: it is cut (nothing is stored, the
// driver keeps no copy) or scanNetworks keeps failing. The machine holds off while Improv scans.
inline void usbKickScan() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.disconnect();
  WiFi.scanDelete();
  WiFi.scanNetworks(true, true);
  gImprovScanKickAt = millis();
}

inline void usbBeginScan() {
  if (!gImprovScanPending || gImprovScanStarted) {
    return;
  }
  gImprovScanStarted = true;
  gImprovScanAt = millis();
  usbKickScan();
}

inline void usbFlushScan() {
  if (!gImprovScanStarted) {
    return;
  }
  const int16_t n = WiFi.scanComplete();
  const unsigned long elapsed = millis() - gImprovScanAt;
  if (n == WIFI_SCAN_RUNNING) {
    return;
  }
  // FAILED (or 0 too early): retry every ~400 ms for up to 15 s, never sitting idle.
  if ((n == WIFI_SCAN_FAILED || (n == 0 && elapsed < 3000UL)) && elapsed < 15000UL) {
    if (millis() - gImprovScanKickAt >= 400UL) {
      usbKickScan();
    }
    return;
  }
  gImprovScanPending = false;
  gImprovScanStarted = false;
  gImprovScanDefer = false;
  if (n > 0) {
    for (int i = 0; i < n; i++) {
      const String ssid = WiFi.SSID(i);
      if (!ssid.length()) {
        continue;
      }
      char rssi[8];
      snprintf(rssi, sizeof(rssi), "%d", WiFi.RSSI(i));
      const char *auth = (WiFi.encryptionType(i) == WIFI_AUTH_OPEN) ? "NO" : "YES";
      const char *row[3] = {ssid.c_str(), rssi, auth};
      usbSendRpcResult(kImprovReqScan, row, 3);
    }
  }
  usbSendRpcEmpty(kImprovReqScan);
  WiFi.scanDelete();
}

inline void usbHandleRpc(const uint8_t *data, uint8_t len) {
  if (len < 2) {
    usbSendError(kImprovErrInvalid);
    return;
  }
  const uint8_t cmd = data[0];
  const uint8_t dataLen = data[1];
  if ((uint16_t)dataLen + 2u != len) {
    usbSendError(kImprovErrInvalid);
    return;
  }
  usbSendError(kImprovErrNone);
  const uint8_t *payload = data + 2;
  switch (cmd) {
    case kImprovWifiSettings:
      usbHandleWifiSettings(payload, dataLen);
      break;
    case kImprovReqState:
      usbSendState();
      if (usbImprovState() == kImprovProvisioned) {
        usbSendNextUrl(kImprovReqState);
      }
      break;
    case kImprovReqInfo:
      usbHandleInfo();
      break;
    case kImprovReqScan:
      usbStartScan();
      break;
    default:
      usbSendError(kImprovErrUnknown);
      break;
  }
}

inline void usbHandleImprovPacket() {
  if (gUsbImprovLen < 10) {
    return;
  }
  if (memcmp(gUsbImprov, "IMPROV", 6) != 0) {
    return;
  }
  const uint8_t ver = gUsbImprov[6];
  const uint8_t type = gUsbImprov[7];
  const uint8_t dlen = gUsbImprov[8];
  if (ver != kImprovVer) {
    return;
  }
  if (gUsbImprovLen != (size_t)9 + dlen + 1) {
    return;
  }
  uint16_t sum = 0;
  for (size_t i = 0; i + 1 < gUsbImprovLen; i++) {
    sum = (uint16_t)(sum + gUsbImprov[i]);
  }
  if ((uint8_t)(sum & 0xFF) != gUsbImprov[gUsbImprovLen - 1]) {
    usbSendError(kImprovErrInvalid);
    return;
  }
  if (type != kImprovRpc) {
    return;
  }
  usbHandleRpc(gUsbImprov + 9, dlen);
}

inline void usbHandleHueset(char *line) {
  // line: "HUESET token …" / "HUESET url …"
  if (strncmp(line, "HUESET", 6) != 0) {
    return;
  }
  char *p = line + 6;
  while (*p == ' ') {
    p++;
  }
  if (!*p) {
    usbReplyLine("HUEERR syntax");
    return;
  }
  char *key = p;
  while (*p && *p != ' ') {
    p++;
  }
  char *val = nullptr;
  if (*p == ' ') {
    *p++ = 0;
    while (*p == ' ') {
      p++;
    }
    val = p;
  } else {
    val = p;
  }
  if (!val) {
    val = (char *)"";
  }
  size_t n = strlen(val);
  while (n && (val[n - 1] == ' ' || val[n - 1] == '\r')) {
    val[--n] = 0;
  }

  if (strcmp(key, "token") == 0) {
    if (!n) {
      usbReplyLine("HUEERR empty token");
      return;
    }
    if (!consoleSetToken(val)) {
      usbReplyLine("HUEERR token");
      return;
    }
    gNeedConsoleSync = true;
    usbReplyLine("HUEOK token");
    return;
  }
  if (strcmp(key, "url") == 0) {
    if (!n) {
      usbReplyLine("HUEERR empty url");
      return;
    }
    if (strncmp(val, "https://", 8) != 0 && strncmp(val, "http://", 7) != 0) {
      usbReplyLine("HUEERR url");
      return;
    }
    if (!consoleSetUrl(val)) {
      usbReplyLine("HUEERR url");
      return;
    }
    gNeedConsoleSync = true;
    usbReplyLine("HUEOK url");
    return;
  }
  usbReplyLine("HUEERR unknown");
}

inline bool usbUnreserved(uint8_t c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
         c == '_' || c == '~';
}

inline void usbAppendPct(String &out, const char *val) {
  static const char hex[] = "0123456789ABCDEF";
  if (!val) {
    return;
  }
  for (const uint8_t *p = (const uint8_t *)val; *p; p++) {
    const uint8_t c = *p;
    if (usbUnreserved(c)) {
      out += (char)c;
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 0x0F];
    }
  }
}

inline void usbAppendField(String &out, const char *key, const char *val) {
  out += ' ';
  out += key;
  out += '=';
  usbAppendPct(out, val);
}

inline String usbNvsString(const char *ns, const char *key) {
  Preferences prefs;
  if (!prefs.begin(ns, true)) {
    return String();
  }
  const String v = prefs.getString(key, "");
  prefs.end();
  return v;
}

inline void usbHandleHueget() {
  const bool up = WiFi.status() == WL_CONNECTED;
  char ssid[33];
  wifiPrimarySsid(ssid);  // the current primary's SSID, not the network in use
  const String ip = up ? WiFi.localIP().toString() : String();
  const String bid = usbNvsString("hue", "bid");
  const String bip = usbNvsString("hue", "ip");
  const String url = usbNvsString("console", "url");
  bool tokenOk = false;
  bool keyOk = false;
  {
    const String token = usbNvsString("console", "token");
    const String key = usbNvsString("hue", "key");
    tokenOk = consoleLooksLikeToken(token);
    keyOk = hueLooksLikeKey(key);
  }

  String line;
  line.reserve(384);
  line = "HUESTA";
  usbAppendField(line, "mac", deviceMacHex().c_str());
  usbAppendField(line, "product", "simple");
  usbAppendField(line, "ver", FIRMWARE_VERSION);
#if defined(CONFIG_IDF_TARGET_ESP32S3)
  usbAppendField(line, "chip", "s3");
#else
  usbAppendField(line, "chip", "c6");
#endif
  usbAppendField(line, "ssid", ssid);
  usbAppendField(line, "wifi", up ? "up" : "down");
  usbAppendField(line, "ip", up ? ip.c_str() : "");
  usbAppendField(line, "bid", bid.c_str());
  usbAppendField(line, "bip", bip.c_str());
  usbAppendField(line, "url", url.c_str());
  usbAppendField(line, "token", tokenOk ? "1" : "0");
  usbAppendField(line, "key", keyOk ? "1" : "0");
  usbReplyLine(line.c_str());
}

inline void usbHandleHuepair() {
  if (WiFi.status() != WL_CONNECTED) {
    usbReplyLine("HUEERR no-wifi");
    return;
  }
  if (!huePairBusy()) {
    huePairSessionBegin();
  }
  usbReplyLine("HUEOK pair");
}

inline void usbHandleHueclr() {
  gNvsEpoch++;
  gNeedConsoleSync = false;
  huePairStop();
  const bool wifiCleared = usbForgetWifi();
  consoleForgetSaved();
  hueForgetSaved();
  recipesWipe();
  // The Wi-Fi namespace or the driver's copy could not be erased (tried twice).
  usbReplyLine(wifiCleared ? "HUEOK clear" : "HUEERR nvs");
}

// HUEPUB: the Wi-Fi public key, created first if there is none (also right after HUECLR).
inline void usbHandleHuepub() {
  char pk[48];
  if (!wifiPublicKey(pk)) {
    usbReplyLine("HUEERR key");
    return;
  }
  char line[64];
  snprintf(line, sizeof(line), "HUEPUB %s", pk);
  usbReplyLine(line);
}

// HUENET <role> <ssid> <password>: the current secondary or backup (an empty SSID removes the
// role). Does not join. The line holds a password: wiped here, never logged.
inline void usbHandleHuenet(char *line) {
  static HuenetArgs a;
  const HuenetErr e = huenetParse(line, a);
  wifiWipe(line, strlen(line));
  if (e != HUENET_OK) {
    wifiWipe(&a, sizeof(a));
    usbReplyLine(huenetErrText(e));
    return;
  }
  if (!wifiKeyEnsure()) {
    wifiWipe(&a, sizeof(a));
    usbReplyLine("HUEERR key");
    return;
  }
  char id[9];
  const bool ok = wifiUsbStore(a.role, a.ssid, a.ssidLen, reinterpret_cast<const char *>(a.pass), a.passLen, false, id);
  wifiWipe(&a, sizeof(a));
  if (!ok) {
    usbReplyLine("HUEERR nvs");
    return;
  }
  // Register again with the new wifi_list before the next poll.
  gNeedConsoleSync = true;
  usbReplyLine("HUEOK net");
}

// Reply, let the line leave over USB, then restart into ROM download mode.
// NVS and flash are untouched. The console clears the flag after flashing.
inline void usbHandleHueboot() {
  usbReplyLine("HUEOK boot");
  Serial.flush();
  delay(100);
  REG_SET_BIT(LP_AON_SYS_CFG_REG, LP_AON_FORCE_DOWNLOAD_BOOT);
  esp_restart();
}

inline void usbTrimAscii(char *line) {
  size_t n = strlen(line);
  while (n && (line[n - 1] == ' ' || line[n - 1] == '\r' || line[n - 1] == '\t')) {
    line[--n] = 0;
  }
}

inline void usbHandleAscii(char *line) {
  usbTrimAscii(line);
  if (strcmp(line, "HUEGET") == 0) {
    usbHandleHueget();
    return;
  }
  if (strcmp(line, "HUEPAIR") == 0) {
    usbHandleHuepair();
    return;
  }
  if (strcmp(line, "HUECLR") == 0) {
    usbHandleHueclr();
    return;
  }
  if (strcmp(line, "HUEBOOT") == 0) {
    usbHandleHueboot();
    return;
  }
  if (strcmp(line, "HUEPUB") == 0) {
    usbHandleHuepub();
    return;
  }
  if (strncmp(line, "HUENET", 6) == 0 && (line[6] == 0 || line[6] == ' ')) {
    usbHandleHuenet(line);
    return;
  }
  if (strncmp(line, "HUESET", 6) == 0 && (line[6] == 0 || line[6] == ' ')) {
    usbHandleHueset(line);
    return;
  }
  usbReplyLine("HUEERR unknown");
}

inline void usbFeed(uint8_t b) {
  if (gUsbParse == USB_IDLE) {
    if (b == '\n' || b == '\r') {
      return;
    }
    if (b == 'I') {
      gUsbParse = USB_IMPROV;
      gUsbImprovLen = 0;
      gUsbImprovMs = millis();
      gUsbImprov[gUsbImprovLen++] = b;
      return;
    }
    if (b >= 32 && b < 127) {
      gUsbParse = USB_ASCII;
      gUsbLine.reset();
      gUsbLine.feed(b);
    }
    return;
  }

  if (gUsbParse == USB_IMPROV) {
    if (gUsbImprovLen >= kUsbImprovMax) {
      usbImprovReset();
      return;
    }
    gUsbImprov[gUsbImprovLen++] = b;
    gUsbImprovMs = millis();
    if (gUsbImprovLen == 6 && memcmp(gUsbImprov, "IMPROV", 6) != 0) {
      usbImprovReset();
      return;
    }
    if (gUsbImprovLen >= 9) {
      const uint8_t dlen = gUsbImprov[8];
      const size_t need = (size_t)9 + dlen + 1;
      if (need > kUsbImprovMax) {
        usbImprovReset();
        return;
      }
      if (gUsbImprovLen == need) {
        usbHandleImprovPacket();
        usbImprovReset();  // it may have carried a password
      }
    }
    return;
  }

  // ASCII: at most 320 bytes; a longer line is discarded up to its `\n` and answered once.
  const UsbLineEvent ev = gUsbLine.feed(b);
  if (ev == USB_LINE_READY) {
    usbHandleAscii(gUsbLine.buf);
    wifiWipe(gUsbLine.buf, sizeof(gUsbLine.buf));
    gUsbLine.reset();
    gUsbParse = USB_IDLE;
  } else if (ev == USB_LINE_LONG) {
    wifiWipe(gUsbLine.buf, sizeof(gUsbLine.buf));
    gUsbLine.reset();
    gUsbParse = USB_IDLE;
    usbReplyLine("HUEERR long");
  }
}

inline void usbPoll() {
  if (gUsbParse == USB_IMPROV && gUsbImprovLen > 0 && (millis() - gUsbImprovMs) > kImprovByteMs) {
    usbImprovReset();
  }
  while (Serial.available() > 0) {
    usbFeed((uint8_t)Serial.read());
  }

  if (gImprovConnecting) {
    // The network Improv asked for, not one the board was still on.
    if (WiFi.status() == WL_CONNECTED && WiFi.SSID() == String(reinterpret_cast<const char *>(gImprovSsid))) {
      gImprovConnecting = false;
      // Joined: the current primary with a new `u` id (erases the primary's next and the driver's
      // copy, nrev = 0), then register again before the next poll.
      const bool stored = wifiImprovStored(gImprovSsid, gImprovSsidLen, gImprovPass, gImprovPassLen);
      usbImprovWipe();
      if (stored) {
        gNeedConsoleSync = true;
        usbSendState();
        usbSendNextUrl(kImprovWifiSettings);
      } else {
        usbSendError(kImprovErrUnknownError);
        usbSendState();
      }
    } else if (millis() - gImprovConnectAt >= kImprovConnectMs) {
      gImprovConnecting = false;
      usbImprovWipe();
      WiFi.disconnect(false, false);
      usbSendError(kImprovErrConnect);
      usbSendState();
    }
  }

  if (gImprovScanPending) {
    if (gImprovScanDefer) {
      gImprovScanDefer = false;
    } else {
      usbBeginScan();
      usbFlushScan();
    }
  }
  huePairPoll();
}
