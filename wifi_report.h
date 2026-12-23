#pragma once
// The Wi-Fi report each config poll carries: signal, drops since start, the last drop's reason
// and up time (console docs/device-api.md, "Wi-Fi report"; contract tineira/hue-switch-console#121),
// and the time on each access point (contract #124, second half of this file).
// Signal, drops and reason: the Wi-Fi event handlers (home_wifi.h) write the counters; the console task reads them. Each is
// one 32-bit word, so no lock. The writer stores the reason before the count and the poll reads the
// count before the reason, so a poll never sends a new count with an old reason (at worst a new
// reason with the old count, until the next poll).

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

inline volatile bool gWifiReportLinked = false;
inline volatile uint32_t gWifiReportDrops = 0;
inline volatile int32_t gWifiReportReason = -1;  // -1: no drop since start

// The console stores counts up to 2 000 000 000.
constexpr uint32_t kWifiReportMax = 2000000000u;

// Got an IP: the switch is on a network.
inline void wifiReportOnGotIp() { gWifiReportLinked = true; }

// A disconnect with ESP-IDF `reason`. It is a drop only when it ends a working link and the switch
// did not leave on purpose (`ownLeave`: a move to another network, a list change). A failed join
// attempt (no IP yet) is never a drop, so the first join and retries while offline don't count.
// `ownLeave` is reason 8 (ASSOC_LEAVE), as for the join logic; an access point that sends reason 8
// itself is not counted either, which the report accepts.
inline void wifiReportOnDisconnected(uint8_t reason, bool ownLeave) {
  const bool wasLinked = gWifiReportLinked;
  gWifiReportLinked = false;
  if (!wasLinked || ownLeave) {
    return;
  }
  gWifiReportReason = reason;
  if (gWifiReportDrops < kWifiReportMax) {
    gWifiReportDrops = gWifiReportDrops + 1;
  }
}

// The report's query parameters, `&rssi=…&wifi_drops=…[&wifi_reason=…]&uptime=…`, into `out`.
// `rssi` is sent only while joined and in the console's range (-127 to -1; the driver reads 0 off
// a link). Returns false if `out` is too small, with `out` empty.
inline bool wifiReportQuery(char *out, size_t size, bool joined, int rssi, uint32_t drops, int32_t reason,
                            uint64_t uptimeMin) {
  if (!out || size == 0) {
    return false;
  }
  out[0] = '\0';
  size_t len = 0;
  auto add = [&](const char *fmt, long long value) {
    if (len >= size) {
      return;
    }
    const int n = snprintf(out + len, size - len, fmt, value);
    len = n < 0 ? size : len + static_cast<size_t>(n);
  };
  if (joined && rssi < 0 && rssi >= -127) {
    add("&rssi=%lld", rssi);
  }
  add("&wifi_drops=%lld", drops > kWifiReportMax ? kWifiReportMax : drops);
  if (reason >= 0 && reason <= 255) {
    add("&wifi_reason=%lld", reason);
  }
  add("&uptime=%lld", static_cast<long long>(uptimeMin > kWifiReportMax ? kWifiReportMax : uptimeMin));
  if (len >= size) {
    out[0] = '\0';
    return false;
  }
  return true;
}

// --- Time on each access point (contract tineira/hue-switch-console#124) ---
//
// Running totals since the start: `boot`, `ap`, `aps`, `no_wifi`. Pure, without a lock: home_wifi.h
// owns the one instance, and every writer (Wi-Fi events, the loop) and the poll's copy go through
// its spinlock, so a poll never sees half an update.
// - Every whole second since the start is credited once, to where the switch is when it completes:
//   an access point (joined: with an IP, the drop count's rule), with that second's signal, or
//   no_wifi. So the totals add up to the up time, and a sum is never above seconds * 127.
// - The clock is esp_timer's 64 bits (millis() wraps after 49 days). Nothing has to run every
//   second: each call credits all the seconds since the last one.
// - More than kWifiApSlots access points: the one with the least time makes room and its totals go
//   to `other`. If the switch comes back to it, it starts again from zero.
// - Only the last three bytes of a BSSID are kept.
// - HUECLR resets the totals with a new `boot` (wifiApReset); they then add up to the time since it.

constexpr uint8_t kWifiApSlots = 6;

struct WifiApTotal {
  uint8_t ap[3];
  uint32_t sec;
  uint64_t sum;  // of the signal's absolute value over those seconds (32 bits last 391 days at -127)
};

struct WifiApTimes {
  uint32_t boot;
  uint32_t credited;  // whole seconds since the start already counted
  uint32_t noWifi;
  uint32_t waiting;  // seconds on this link before its first signal reading: in no total yet
  bool on;
  uint8_t cur[3];  // while on
  uint8_t signal;  // absolute value of this link's last reading; 0: none yet
  uint8_t n;
  WifiApTotal t[kWifiApSlots];
  WifiApTotal other;
};

// HUECLR: everything starts again from nowUs under a new boot number, not on any access point, so
// nothing of the old home is ever reported to the next one.
inline void wifiApReset(WifiApTimes &a, uint32_t boot, uint64_t nowUs) {
  memset(&a, 0, sizeof(a));
  a.boot = boot;
  a.credited = static_cast<uint32_t>(nowUs / 1000000ULL);
}

// 1 to 127, or 0 for no reading (the driver reads 0 off a link).
inline uint8_t wifiApSignal(int rssi) { return rssi < 0 && rssi >= -127 ? static_cast<uint8_t>(-rssi) : 0; }

inline int wifiApFind(const WifiApTimes &a, const uint8_t ap[3]) {
  for (uint8_t i = 0; i < a.n; i++) {
    if (memcmp(a.t[i].ap, ap, 3) == 0) {
      return i;
    }
  }
  return -1;
}

inline void wifiApAdd(WifiApTimes &a, uint32_t sec, uint8_t signal) {
  if (sec == 0) {
    return;
  }
  int k = wifiApFind(a, a.cur);
  if (k < 0) {
    if (a.n < kWifiApSlots) {
      k = a.n++;
    } else {
      k = 0;
      for (uint8_t i = 1; i < a.n; i++) {
        if (a.t[i].sec < a.t[k].sec) {
          k = i;
        }
      }
      a.other.sec += a.t[k].sec;
      a.other.sum += a.t[k].sum;
    }
    memset(&a.t[k], 0, sizeof(a.t[k]));
    memcpy(a.t[k].ap, a.cur, 3);
  }
  a.t[k].sec += sec;
  a.t[k].sum += static_cast<uint64_t>(sec) * signal;
}

// Credits the whole seconds up to nowUs (since the start) to where the switch has been.
inline void wifiApTick(WifiApTimes &a, uint64_t nowUs) {
  const uint32_t now = static_cast<uint32_t>(nowUs / 1000000ULL);
  if (now <= a.credited) {
    return;
  }
  const uint32_t d = now - a.credited;
  a.credited = now;
  if (!a.on) {
    a.noWifi += d;
  } else if (!a.signal) {
    a.waiting += d;
  } else {
    wifiApAdd(a, d, a.signal);
  }
}

// Not joined (any more). Seconds still without a reading take the access point's average so far;
// without one they count as no Wi-Fi, never as a signal of 0.
inline void wifiApLeave(WifiApTimes &a, uint64_t nowUs) {
  wifiApTick(a, nowUs);
  if (a.on && a.waiting) {
    const int k = wifiApFind(a, a.cur);
    if (k >= 0) {
      wifiApAdd(a, a.waiting, static_cast<uint8_t>(a.t[k].sum / a.t[k].sec));
    } else {
      a.noWifi += a.waiting;
    }
  }
  a.on = false;
  a.waiting = 0;
  a.signal = 0;
}

// Joined (with an IP) to bssid, at rssi (0: not read). Called for each reading too: another access
// point than the last one is a move, also one the driver made without a new IP.
inline void wifiApJoined(WifiApTimes &a, uint64_t nowUs, const uint8_t bssid[6], int rssi) {
  wifiApTick(a, nowUs);
  if (!a.on || memcmp(a.cur, bssid + 3, 3) != 0) {
    wifiApLeave(a, nowUs);
    memcpy(a.cur, bssid + 3, 3);
    a.on = true;
  }
  const uint8_t signal = wifiApSignal(rssi);
  if (signal) {
    a.signal = signal;
    wifiApAdd(a, a.waiting, signal);
    a.waiting = 0;
  }
}

// The longest query with its end: `&boot=` 8, `&ap=` 6, `&aps=`, six times 6 + 10 + 20 digits with
// two dots and a comma, `other` with 10 + 20 digits and two dots, `&no_wifi=` 10.
constexpr size_t kWifiApQueryMax =
    (6 + 8) + (4 + 6) + 5 + kWifiApSlots * (6 + 1 + 10 + 1 + 20 + 1) + (5 + 1 + 10 + 1 + 20) + (9 + 10) + 1;

// `&boot=…[&ap=…][&aps=…]&no_wifi=…` into `out`: `ap` only while joined, `aps` once an access point
// has a full second. Returns false if `out` is too small, with `out` empty (never a cut list).
inline bool wifiApQuery(char *out, size_t size, const WifiApTimes &a) {
  if (!out || size == 0) {
    return false;
  }
  size_t len = 0;
  auto fits = [&](int n) {
    len = n < 0 ? size : len + static_cast<size_t>(n);
    if (len >= size) {
      out[0] = '\0';
      return false;
    }
    return true;
  };
  if (!fits(snprintf(out, size, "&boot=%08lx", static_cast<unsigned long>(a.boot)))) {
    return false;
  }
  if (a.on && !fits(snprintf(out + len, size - len, "&ap=%02x%02x%02x", a.cur[0], a.cur[1], a.cur[2]))) {
    return false;
  }
  const char *sep = "&aps=";
  for (uint8_t i = 0; i < a.n; i++) {
    const WifiApTotal &t = a.t[i];
    if (!fits(snprintf(out + len, size - len, "%s%02x%02x%02x.%lu.%llu", sep, t.ap[0], t.ap[1], t.ap[2],
                       static_cast<unsigned long>(t.sec), static_cast<unsigned long long>(t.sum)))) {
      return false;
    }
    sep = ",";
  }
  if (a.other.sec && !fits(snprintf(out + len, size - len, "%sother.%lu.%llu", sep,
                                    static_cast<unsigned long>(a.other.sec),
                                    static_cast<unsigned long long>(a.other.sum)))) {
    return false;
  }
  return fits(snprintf(out + len, size - len, "&no_wifi=%lu", static_cast<unsigned long>(a.noWifi)));
}
