#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// Pure rules of the Bridge subnet scan (TIN-1232), the last fallback when mDNS, the cached IP,
// HUE_BRIDGE_IP and discovery.meethue.com all fail. hue_discover.h runs the network part (a TCP
// connect to 443, then hueProbeBridge) one host per step. Host-tested in test/host.
//
// Addresses are IPv4 in host order, first octet in the high byte (192.168.1.2 = 0xC0A80102).
// The hosts are those of the board's own network, at most a /24's 254: a mask wider than /24
// (or not a valid mask) scans the /24 that holds the board's IP. The board's own IP, the network
// and the broadcast address are skipped; a /31 or /32 has no hosts to scan.

static const uint32_t kHueScanWidestMask = 0xFFFFFF00u;

struct HueScan {
  uint32_t self;
  uint32_t first;  // first host; first > last when there is nothing to scan
  uint32_t last;
  uint32_t next;   // cursor: next host to hand out
  bool done;
  // Chosen Bridge: the first whose id matches the stored one, else the first found.
  uint32_t pickIp;
  bool pickMatches;
  char pickId[40];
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
  return true;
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
    if (c == s.self) {
      continue;
    }
    *ip = c;
    return true;
  }
  return false;
}

// A Bridge answered at ip with this bridgeid. Returns true when the scan can stop: no stored id,
// or it equals the stored one (case-insensitive). Another Bridge is kept as the fallback (the
// first one found) while the scan looks on for the stored one.
inline bool hueScanOffer(HueScan &s, uint32_t ip, const char *id, const char *storedId) {
  if (!id || !id[0] || ip == 0) {
    return false;
  }
  const bool matches = !storedId || !storedId[0] || strcasecmp(id, storedId) == 0;
  if (matches || s.pickIp == 0) {
    s.pickIp = ip;
    s.pickMatches = matches;
    strncpy(s.pickId, id, sizeof(s.pickId) - 1);
    s.pickId[sizeof(s.pickId) - 1] = '\0';
  }
  return matches;
}

inline bool hueScanHasPick(const HueScan &s) { return s.pickIp != 0; }
