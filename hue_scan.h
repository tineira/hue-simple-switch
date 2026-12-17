#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "json_util.h"

// Pure rules of the Bridge subnet scan (TIN-1232), the last fallback when mDNS, the cached IP,
// HUE_BRIDGE_IP and discovery.meethue.com all fail. hue_discover.h runs the network part (a TCP
// connect to 443, then a bounded HTTPS GET /api/config) one host per step. Host-tested in
// test/host.
//
// Addresses are IPv4 in host order, first octet in the high byte (192.168.1.2 = 0xC0A80102).
// The hosts are those of the board's own network, at most a /24's 254: a mask wider than /24
// (or not a valid mask) scans the /24 that holds the board's IP. The board's own IP, the network
// and the broadcast address are skipped; a /31 or /32 has no hosts to scan.
//
// Only a Hue Bridge counts (hueBridgeConfigValid), and when a Bridge id is stored only that
// Bridge: the scan never pairs with another host or another Bridge.
//
// When the first pass finds no Bridge, a second pass (hueScanSecondPass) tries the hosts again,
// except those that already answered HTTP (a whole response, or any status but 200:
// hueScanProbeAnswered) and those whose TLS peer rejected the handshake in a way a Bridge never
// does (hueScanTlsFailed): neither is a Bridge that was missed. A host can miss the first pass's short connect (a real
// Bridge Pro did, on the first re-pair after a restart). The caller's time budget ends either pass.

static const uint32_t kHueScanWidestMask = 0xFFFFFF00u;

struct HueScan {
  uint32_t self;   // board IP and mask the scan started with (network-change check)
  uint32_t mask;
  uint32_t first;  // first host; first > last when there is nothing to scan
  uint32_t last;
  uint32_t next;   // cursor: next host to hand out
  bool done;
  uint8_t pass;          // 1, or 2 after hueScanSecondPass
  uint8_t answered[32];  // bit (ip - first): the host answered HTTP or failed TLS, so pass 2 skips it
  uint32_t pickIp;  // the accepted Bridge, 0 until one is found
  char pickId[17];
};

inline uint32_t hueIp4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)c << 8) | (uint32_t)d;
}

// Dotted form into out (at least 16 bytes).
inline void hueIp4Format(uint32_t ip, char *out) {
  snprintf(out, 16, "%u.%u.%u.%u", (unsigned)(ip >> 24), (unsigned)((ip >> 16) & 0xFF),
           (unsigned)((ip >> 8) & 0xFF), (unsigned)(ip & 0xFF));
}

// A netmask is ones then zeros: its complement plus one is a power of two (or zero).
inline bool hueMaskValid(uint32_t mask) {
  const uint32_t inv = ~mask;
  return mask != 0 && (inv & (inv + 1)) == 0;
}

// Returns false when there is no host to scan (no IP yet, /31, /32).
inline bool hueScanBegin(HueScan &s, uint32_t self, uint32_t mask) {
  memset(&s, 0, sizeof(s));
  s.self = self;
  s.mask = mask;
  s.first = 1;
  s.last = 0;
  s.done = true;
  if (self == 0) {
    return false;
  }
  if (!hueMaskValid(mask) || mask < kHueScanWidestMask) {
    mask = kHueScanWidestMask;
  }
  const uint32_t net = self & mask;
  const uint32_t bcast = net | ~mask;
  if (bcast - net < 2) {
    return false;
  }
  s.first = net + 1;
  s.last = bcast - 1;
  s.next = s.first;
  s.done = false;
  s.pass = 1;
  return true;
}

// The host answered an HTTP request (a Bridge or not), or failed TLS: pass 2 does not try it again.
inline void hueScanMarkAnswered(HueScan &s, uint32_t ip) {
  if (s.first > s.last || ip < s.first || ip > s.last) {
    return;
  }
  const uint32_t i = ip - s.first;  // < 254: the range is at most a /24
  s.answered[i >> 3] |= (uint8_t)(1u << (i & 7));
}

inline bool hueScanAnswered(const HueScan &s, uint32_t ip) {
  if (s.first > s.last || ip < s.first || ip > s.last) {
    return false;
  }
  const uint32_t i = ip - s.first;
  return (s.answered[i >> 3] & (1u << (i & 7))) != 0;
}

// Next host to try, in address order. False once every host was handed out.
inline bool hueScanNext(HueScan &s, uint32_t *ip) {
  while (!s.done) {
    const uint32_t c = s.next;
    if (c >= s.last) {
      s.done = true;
    } else {
      s.next = c + 1;
    }
    if (c == s.self || (s.pass > 1 && hueScanAnswered(s, c))) {
      continue;
    }
    *ip = c;
    return true;
  }
  return false;
}

// Once the first pass ran out: start the second one at the first host. False when the second
// pass already ran or there is nothing to scan.
inline bool hueScanSecondPass(HueScan &s) {
  if (s.pass != 1 || s.first > s.last) {
    return false;
  }
  s.pass = 2;
  s.next = s.first;
  s.done = false;
  return true;
}

// Wi-Fi dropped, or the board's IP or mask is not the one the scan started with: the hosts (and
// any host that accepted 443) belong to the old network, so the scan is abandoned.
inline bool hueScanNetChanged(const HueScan &s, bool connected, uint32_t self, uint32_t mask) {
  return !connected || self != s.self || mask != s.mask;
}

// Time budget: a step that may take up to costMs starts only if it still ends inside budgetMs.
inline bool hueScanFits(uint32_t elapsedMs, uint32_t budgetMs, uint32_t costMs) {
  return elapsedMs <= budgetMs && budgetMs - elapsedMs >= costMs;
}

inline bool hueIsHex(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// The unauthenticated GET /api/config of a Hue Bridge: "bridgeid" is 16 hex characters and
// "modelid" is BSB and digits only (BSB002 square Bridge, BSB003 Bridge Pro). The id goes to
// idOut (17 bytes). "mac" is not checked: a Bridge Pro reports a "mac" that is not the one in its
// bridgeid (TIN-1232). These fields only tell a Bridge from other HTTPS hosts; they prove nothing
// against a host that imitates one.
inline bool hueBridgeConfigValid(const char *body, char *idOut) {
  char id[24];
  char model[24];
  if (!body || !jsonGetString(body, "bridgeid", id, sizeof(id)) || strlen(id) != 16) {
    return false;
  }
  for (int i = 0; i < 16; i++) {
    if (!hueIsHex(id[i])) {
      return false;
    }
  }
  if (!jsonGetString(body, "modelid", model, sizeof(model)) || strncmp(model, "BSB", 3) != 0 ||
      !model[3]) {
    return false;
  }
  for (const char *m = model + 3; *m; m++) {
    if (*m < '0' || *m > '9') {
      return false;
    }
  }
  memcpy(idOut, id, 17);
  return true;
}

// A valid Bridge was found at ip. Accepted (true) when no id is stored or it is the stored one
// (case-insensitive); a different Bridge is never taken from the scan. So a replaced Bridge is
// not found by the scan until HUECLR has cleared the stored id (mDNS and meethue still find it).
inline bool hueScanOffer(HueScan &s, uint32_t ip, const char *id, const char *storedId) {
  if (!id || !id[0] || ip == 0) {
    return false;
  }
  if (storedId && storedId[0] && strcasecmp(id, storedId) != 0) {
    return false;
  }
  s.pickIp = ip;
  strncpy(s.pickId, id, sizeof(s.pickId) - 1);
  s.pickId[sizeof(s.pickId) - 1] = '\0';
  return true;
}

inline bool hueScanHasPick(const HueScan &s) { return s.pickIp != 0; }

// ---------------------------------------------------------------------------------------------
// Raw HTTP/1.x response of the scan probe, read into a fixed buffer (no HTTPClient: its body
// reads have no overall deadline and no size cap).

// Case-insensitive search for needle in [p, end).
inline const char *hueFindNoCase(const char *p, const char *end, const char *needle) {
  const size_t n = strlen(needle);
  for (; p && (size_t)(end - p) >= n; p++) {
    if (strncasecmp(p, needle, n) == 0) {
      return p;
    }
  }
  return nullptr;
}

// Offset of the body (after the blank line), or -1 while the headers are incomplete.
inline long hueHttpBodyOffset(const char *buf, size_t len) {
  for (size_t i = 0; i + 3 < len; i++) {
    if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
      return (long)(i + 4);
    }
  }
  return -1;
}

// Value of a header in the header block [buf, buf + bodyOff), or -1. Only Content-Length.
inline long hueHttpContentLength(const char *buf, long bodyOff) {
  const char *end = buf + bodyOff;
  const char *h = hueFindNoCase(buf, end, "\r\ncontent-length:");
  if (!h) {
    return -1;
  }
  h += 17;
  while (h < end && *h == ' ') {
    h++;
  }
  if (h >= end || *h < '0' || *h > '9') {
    return -1;
  }
  return strtol(h, nullptr, 10);
}

inline bool hueHttpChunked(const char *buf, long bodyOff) {
  const char *end = buf + bodyOff;
  const char *h = hueFindNoCase(buf, end, "\r\ntransfer-encoding:");
  if (!h) {
    return false;
  }
  const char *eol = hueFindNoCase(h + 2, end, "\r\n");
  return hueFindNoCase(h, eol ? eol : end, "chunked") != nullptr;
}

// True once the whole response is in the buffer, so the probe can stop before the peer closes.
inline bool hueHttpComplete(const char *buf, size_t len) {
  const long off = hueHttpBodyOffset(buf, len);
  if (off < 0) {
    return false;
  }
  if (hueHttpChunked(buf, off)) {
    return len >= (size_t)off + 5 && memcmp(buf + len - 5, "0\r\n\r\n", 5) == 0;
  }
  const long cl = hueHttpContentLength(buf, off);
  return cl >= 0 && len >= (size_t)off + (size_t)cl;
}

// The response is whole: by its own length (hueHttpComplete), or, once the peer has closed the
// connection, a response that has no length of its own (headers in, no Content-Length, not
// chunked) ends at that close. A cut-off body with a Content-Length or chunks is never whole.
inline bool hueHttpResponseComplete(const char *buf, size_t len, bool closed) {
  if (hueHttpComplete(buf, len)) {
    return true;
  }
  if (!closed) {
    return false;
  }
  const long off = hueHttpBodyOffset(buf, len);
  return off >= 0 && !hueHttpChunked(buf, off) && hueHttpContentLength(buf, off) < 0;
}

// A probe counts as answered (pass 2 skips the host) only for a whole response, or a status
// other than 200: a 200 cut off before its body was complete may be a Bridge slow to send it
// (TIN-1352).
inline bool hueScanProbeAnswered(int httpCode, bool complete) {
  return httpCode > 0 && (complete || httpCode != 200);
}

// The probe's handshake was rejected by what the peer sent: TLS protocol or alert errors only
// (sslErr is NetworkClientSecure::lastError()), which prove the host answered with something a
// Bridge never sends. Pass 2 skips such a host (TIN-1352). Anything that can be transient on a
// real Bridge is NOT one of these, and pass 2 tries the host again: -1 (TCP failure or the
// handshake timeout), every MBEDTLS_ERR_NET_* (transport, e.g. -0x0050 CONN_RESET),
// SSL_CONN_EOF, SSL_ALLOC_FAILED (local heap), SSL_TIMEOUT, any other code. Values from the
// core 3.3.12 mbedTLS (esp32c6-libs/3.3.12/include/mbedtls/mbedtls/include/mbedtls/ssl.h).
inline bool hueScanTlsFailed(int sslErr) {
  switch (sslErr) {
    case -0x7200:  // MBEDTLS_ERR_SSL_INVALID_RECORD (ssl.h:55): not TLS records
    case -0x7300:  // MBEDTLS_ERR_SSL_DECODE_ERROR (ssl.h:59)
    case -0x7500:  // MBEDTLS_ERR_SSL_UNSUPPORTED_EXTENSION (ssl.h:66)
    case -0x7700:  // MBEDTLS_ERR_SSL_UNEXPECTED_MESSAGE (ssl.h:74)
    case -0x7780:  // MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE (ssl.h:76): the peer sent a fatal alert
    case -0x6E80:  // MBEDTLS_ERR_SSL_BAD_PROTOCOL_VERSION (ssl.h:115)
    case -0x6E00:  // MBEDTLS_ERR_SSL_HANDSHAKE_FAILURE (ssl.h:117)
      return true;
    default:
      return false;
  }
}

// Parse a response in buf (len bytes, buf[len] writable). Returns the status code, or -1 if it
// is not an HTTP/1.x response with complete headers. *body points at the NUL-terminated body,
// decoded in place when chunked (a cut-off last chunk keeps what arrived).
inline int hueHttpParse(char *buf, size_t len, char **body) {
  buf[len] = '\0';
  *body = buf + len;
  if (len < 12 || strncmp(buf, "HTTP/1.", 7) != 0 || buf[8] != ' ') {
    return -1;
  }
  for (int i = 9; i < 12; i++) {
    if (buf[i] < '0' || buf[i] > '9') {
      return -1;
    }
  }
  const int code = (buf[9] - '0') * 100 + (buf[10] - '0') * 10 + (buf[11] - '0');
  const long off = hueHttpBodyOffset(buf, len);
  if (off < 0) {
    return -1;
  }
  char *const start = buf + off;
  char *const end = buf + len;
  *body = start;
  if (!hueHttpChunked(buf, off)) {
    return code;
  }
  char *p = start;
  char *d = start;
  while (p < end) {
    char *sizeEnd = nullptr;
    const unsigned long n = strtoul(p, &sizeEnd, 16);
    if (sizeEnd == p) {
      break;
    }
    char *line = strstr(sizeEnd, "\r\n");  // skips chunk extensions
    if (!line) {
      break;
    }
    p = line + 2;
    if (n == 0) {
      break;
    }
    const size_t avail = (size_t)(end - p);
    const size_t take = n < avail ? (size_t)n : avail;
    memmove(d, p, take);
    d += take;
    p += take;
    if (take < n || (size_t)(end - p) < 2) {
      break;
    }
    p += 2;  // CRLF after the chunk data
  }
  *d = '\0';
  return code;
}
