#pragma once

// USB ASCII command lines (console docs/usb-protocol.md, "Port and framing"), with no device
// includes so test/host covers them: the 320-byte line reader and the HUENET fields.

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "wifi_seal.h"
#include "wifi_util.h"

// At most this many bytes before the `\n` (a trailing `\r` is not counted).
static const size_t kUsbLineMax = 320;

enum UsbLineEvent { USB_LINE_NONE = 0, USB_LINE_READY, USB_LINE_LONG };

// One line at a time. A line longer than kUsbLineMax is discarded up to its `\n`, which then
// reports USB_LINE_LONG (answer `HUEERR long`); the next line starts clean.
struct UsbLineReader {
  char buf[kUsbLineMax + 2];  // room for one `\r` and the NUL
  size_t len;
  bool overflow;

  void reset() {
    len = 0;
    overflow = false;
    buf[0] = 0;
  }

  // Feed one byte of a line that has started. READY: buf holds the line (no `\r\n`).
  UsbLineEvent feed(uint8_t b) {
    if (b == '\n') {
      if (overflow) {
        reset();
        return USB_LINE_LONG;
      }
      if (len && buf[len - 1] == '\r') {
        len--;
      }
      buf[len] = 0;
      return USB_LINE_READY;
    }
    if (overflow) {
      return USB_LINE_NONE;
    }
    // kUsbLineMax bytes plus a possible `\r` before the `\n`.
    if (len >= kUsbLineMax + 1 || (len == kUsbLineMax && b != '\r')) {
      overflow = true;
      return USB_LINE_NONE;
    }
    buf[len++] = static_cast<char>(b);
    return USB_LINE_NONE;
  }
};

// --- HUENET <role> <ssid> <password> ---

enum HuenetErr { HUENET_OK = 0, HUENET_ROLE, HUENET_ENCODING, HUENET_SSID, HUENET_PASSWORD };

struct HuenetArgs {
  uint8_t role;
  uint8_t ssid[33];
  size_t ssidLen;
  uint8_t pass[65];
  size_t passLen;
};

inline const char *huenetErrText(HuenetErr e) {
  switch (e) {
    case HUENET_ROLE: return "HUEERR role";
    case HUENET_ENCODING: return "HUEERR encoding";
    case HUENET_SSID: return "HUEERR ssid";
    case HUENET_PASSWORD: return "HUEERR password";
    default: return "HUEOK net";
  }
}

// line: the whole line, starting with "HUENET". Fields after it are separated by one space and
// percent-encoded; missing trailing fields are empty; more than three fields is an encoding error.
inline HuenetErr huenetParse(const char *line, HuenetArgs &out) {
  memset(&out, 0, sizeof(out));
  if (strncmp(line, "HUENET", 6) != 0 || (line[6] != 0 && line[6] != ' ')) {
    return HUENET_ROLE;
  }
  const char *f[3] = {"", "", ""};
  size_t fl[3] = {0, 0, 0};
  int nf = 0;
  if (line[6] == ' ') {
    const char *p = line + 7;
    for (;;) {
      const char *sp = strchr(p, ' ');
      const size_t n = sp ? static_cast<size_t>(sp - p) : strlen(p);
      if (nf >= 3) {
        return HUENET_ENCODING;
      }
      f[nf] = p;
      fl[nf] = n;
      nf++;
      if (!sp) {
        break;
      }
      p = sp + 1;
    }
  }
  out.role = wifiRoleFromName(f[0], fl[0]);
  if (out.role != WIFI_ROLE_SECONDARY && out.role != WIFI_ROLE_BACKUP) {
    return HUENET_ROLE;
  }
  size_t n = 0;
  WifiPctResult r = wifiPctDecode(f[1], fl[1], out.ssid, 32, &n);
  if (r == WIFI_PCT_ENCODING) {
    return HUENET_ENCODING;
  }
  const bool ssidLong = r == WIFI_PCT_TOO_LONG;
  out.ssidLen = ssidLong ? 0 : n;
  // No control bytes in a network name (they would reach the console's pages and logs).
  for (size_t i = 0; i < out.ssidLen; i++) {
    if (out.ssid[i] < 0x20 || out.ssid[i] == 0x7F) {
      return HUENET_ENCODING;
    }
  }
  r = wifiPctDecode(f[2], fl[2], out.pass, 64, &n);
  if (r == WIFI_PCT_ENCODING) {
    return HUENET_ENCODING;
  }
  if (ssidLong) {
    return HUENET_SSID;
  }
  if (r == WIFI_PCT_TOO_LONG) {
    return HUENET_PASSWORD;
  }
  out.passLen = n;
  if (out.ssidLen == 0 && out.passLen > 0) {
    return HUENET_PASSWORD;
  }
  return HUENET_OK;
}
