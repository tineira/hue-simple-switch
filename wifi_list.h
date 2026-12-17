#pragma once

// Home Wi-Fi networks: the switch's list of credentials and the rules that change it, with no
// device includes (test/host builds this file; home_wifi.h is the NVS and Wi-Fi glue).
// Contract: console docs/device-api.md, § Home Wi-Fi networks; design TIN-1526 (invariants 5–9).
//
// - Each credential is one NVS blob `n_<id>` in namespace `wifi` (wifiCredEncode below); `nrev`
//   is the applied list revision and `last` the `u` id counter. `jn` (since 0.9.1) lists the ids
//   the switch has joined at least once, comma-separated (wifiJoinedFormat); the blob format is
//   unchanged, so 0.9.0 reads everything 0.9.1 writes and ignores `jn`.
// - USB writes (Improv: primary; HUENET: secondary, backup; the migration: primary) take a new
//   `u` id from the counter, never reused, and set `nrev` to 0 (wifiUsbWrite).
// - A `networks` list from the poll is checked whole, then opened, then applied in this order:
//   write new ids, mark dropped credentials as kept, update the `next` flag of held ids, erase,
//   then write `nrev` last (wifiApplyNetworks). A power cut anywhere leaves either the old `nrev`
//   (the console sends the list again) or the new one; the join logic accepts any mix.
// - A dropped `primary` or `secondary` credential is erased only once the switch has joined a
//   listed credential of the same role (never after `backup`). Until then it is kept, marked in
//   its blob, left out of `wifi_list`, and tried last for its role. A dropped `backup` or a
//   credential of a role the list no longer has follows kEraseDroppedWithoutSameRole. At most one
//   kept credential per role (wifiKeptRank) and kWifiMaxKept in all, so at most 7 credentials.
//
// Nothing here logs a password or a sealed value.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "wifi_cfg.h"
#include "wifi_util.h"
#include "wifi_seal.h"

// Room for the steady state (kWifiMaxCreds) plus the new ids an apply writes before it erases the
// old ones, so a list read back after a power cut mid-apply always fits.
static const uint8_t kWifiSlots = kWifiMaxCreds + kWifiMaxListed;

struct WifiCred {
  char id[9];
  uint8_t role;
  bool next;
  bool kept;  // dropped by the console's list, not erasable yet; not reported in wifi_list
  bool joined;  // joined at least once (RAM; stored in `jn`, not in the blob)
  uint8_t ssidLen;
  uint8_t ssid[33];
  uint8_t passLen;
  char pass[65];
};

struct WifiList {
  WifiCred c[kWifiSlots];
  uint8_t n;
  uint32_t nrev;
  uint32_t last;
};

inline void wifiListClear(WifiList &l) {
  wifiWipe(&l, sizeof(l));
}

inline int wifiListFind(const WifiList &l, const char *id) {
  for (uint8_t i = 0; i < l.n; i++) {
    if (strcmp(l.c[i].id, id) == 0) {
      return i;
    }
  }
  return -1;
}

inline bool wifiSsidEq(const WifiCred &c, const uint8_t *ssid, size_t len) {
  return c.ssidLen == len && memcmp(c.ssid, ssid, len) == 0;
}

// The current primary's SSID (HUESTA `ssid`), or nullptr.
inline const WifiCred *wifiListCurrentPrimary(const WifiList &l) {
  for (uint8_t i = 0; i < l.n; i++) {
    const WifiCred &c = l.c[i];
    if (c.role == WIFI_ROLE_PRIMARY && !c.next && !c.kept) {
      return &c;
    }
  }
  return nullptr;
}

// --- NVS blob: 0x01, role, flags (bit 0 next, bit 1 kept), ssidLen, ssid, passLen, password ---

static const uint8_t kWifiBlobVersion = 0x01;
static const size_t kWifiBlobMax = 4 + 32 + 1 + 64;

inline void wifiCredKey(const char *id, char *key, size_t n) { snprintf(key, n, "n_%s", id); }

inline size_t wifiCredEncode(const WifiCred &c, uint8_t *out) {
  size_t n = 0;
  out[n++] = kWifiBlobVersion;
  out[n++] = c.role;
  out[n++] = static_cast<uint8_t>((c.next ? 1 : 0) | (c.kept ? 2 : 0));
  out[n++] = c.ssidLen;
  memcpy(out + n, c.ssid, c.ssidLen);
  n += c.ssidLen;
  out[n++] = c.passLen;
  memcpy(out + n, c.pass, c.passLen);
  n += c.passLen;
  return n;
}

inline bool wifiCredDecode(const char *id, const uint8_t *b, size_t len, WifiCred &c) {
  memset(&c, 0, sizeof(c));
  if (!wifiIdValid(id) || len < 6 || b[0] != kWifiBlobVersion) {
    return false;
  }
  const uint8_t role = b[1];
  const uint8_t flags = b[2];
  const uint8_t ssidLen = b[3];
  if (role < WIFI_ROLE_PRIMARY || role > WIFI_ROLE_BACKUP || (flags & ~3u) || ssidLen < 1 || ssidLen > 32 ||
      len < 4u + ssidLen + 1u) {
    return false;
  }
  const uint8_t passLen = b[4 + ssidLen];
  if (passLen > 64 || len != 4u + ssidLen + 1u + passLen) {
    return false;
  }
  snprintf(c.id, sizeof(c.id), "%s", id);
  c.role = role;
  c.next = flags & 1;
  c.kept = flags & 2;
  c.ssidLen = ssidLen;
  memcpy(c.ssid, b + 4, ssidLen);
  c.passLen = passLen;
  memcpy(c.pass, b + 5 + ssidLen, passLen);
  if (memchr(c.ssid, 0, ssidLen) || memchr(c.pass, 0, passLen) || (role == WIFI_ROLE_BACKUP && c.next)) {
    wifiWipe(&c, sizeof(c));
    return false;
  }
  return true;
}

// --- Storage, so the apply order can be checked on a PC (power cut after any step) ---

struct WifiStore {
  virtual bool putCred(const WifiCred &c) = 0;
  virtual bool eraseCred(const char *id) = 0;
  virtual bool putNrev(uint32_t nrev) = 0;
  virtual bool putLast(uint32_t last) = 0;
  virtual ~WifiStore() {}
};

// --- `networks` in the poll ---

struct WifiNetItem {
  char id[9];
  uint8_t role;
  bool next;
  uint8_t ssidLen;
  uint8_t ssid[33];
  bool hasSealed;
  uint16_t sealedLen;  // as received; only kWifiSealB64Len can open
  char sealed[kWifiSealB64Len + 1];
};

struct WifiNetList {
  bool present;    // the body has `networks`
  bool malformed;  // present but not a list this firmware can read: net_error=list
  bool revOk;      // rev parsed (a rejected list is not tried again at the same rev)
  uint32_t rev;
  uint8_t n;
  WifiNetItem items[kWifiMaxItems];
};

inline bool wifiJsonUint(const char *p, uint32_t *v) {
  if (*p < '0' || *p > '9') {
    return false;
  }
  uint64_t r = 0;
  while (*p >= '0' && *p <= '9') {
    r = r * 10 + static_cast<uint64_t>(*p - '0');
    if (r > 0xFFFFFFFFull) {
      return false;
    }
    p++;
  }
  if (*p == '.' || *p == 'e' || *p == 'E') {
    return false;
  }
  *v = static_cast<uint32_t>(r);
  return true;
}

inline bool wifiParseItem(const char *obj, WifiNetItem &it) {
  memset(&it, 0, sizeof(it));
  const char *v = wifiJsonMember(obj, "id");
  uint8_t buf[34];
  size_t len = 0;
  if (!v || !wifiJsonString(&v, buf, 8, &len)) {
    return false;
  }
  memcpy(it.id, buf, len);
  it.id[len] = 0;
  if (!wifiIdValid(it.id)) {
    return false;
  }
  v = wifiJsonMember(obj, "role");
  if (!v || !wifiJsonString(&v, buf, 9, &len)) {
    return false;
  }
  it.role = wifiRoleFromName(reinterpret_cast<const char *>(buf), len);
  if (it.role == WIFI_ROLE_NONE) {
    return false;
  }
  v = wifiJsonMember(obj, "next");
  if (!v) {
    return false;
  }
  if (strncmp(v, "true", 4) == 0) {
    it.next = true;
  } else if (strncmp(v, "false", 5) == 0) {
    it.next = false;
  } else {
    return false;
  }
  v = wifiJsonMember(obj, "ssid");
  if (!v || !wifiJsonString(&v, it.ssid, 32, &len) || len < 1) {
    return false;
  }
  it.ssidLen = static_cast<uint8_t>(len);
  v = wifiJsonMember(obj, "sealed");
  if (v && strncmp(v, "null", 4) != 0) {
    if (*v != '"') {
      return false;
    }
    // Base64url has no escapes: copy the raw text, remember its length; a wrong length fails to open.
    const char *q = v + 1;
    size_t n = 0;
    while (q[n] && q[n] != '"') {
      n++;
    }
    if (q[n] != '"') {
      return false;
    }
    it.hasSealed = true;
    it.sealedLen = n > 0xFFFF ? 0xFFFF : static_cast<uint16_t>(n);
    const size_t copy = n > kWifiSealB64Len ? kWifiSealB64Len : n;
    memcpy(it.sealed, q, copy);
    it.sealed[copy] = 0;
  }
  return true;
}

// Reads `networks` from a poll's 200 body (a top-level member). Absent: present = false.
inline void wifiParseNetworks(const char *body, WifiNetList &out) {
  memset(&out, 0, sizeof(out));
  // A body cut short is no body: nothing applied, nothing reported, the next poll retries.
  if (!wifiJsonComplete(body)) {
    return;
  }
  const char *net = wifiJsonMember(body, "networks");
  if (!net) {
    return;
  }
  out.present = true;
  if (*net != '{') {
    out.malformed = true;
    return;
  }
  const char *rev = wifiJsonMember(net, "rev");
  out.revOk = rev && wifiJsonUint(rev, &out.rev) && out.rev > 0;
  const char *items = wifiJsonMember(net, "items");
  if (!out.revOk || !items || *items != '[') {
    out.malformed = true;
    return;
  }
  const char *p = wifiJsonWs(items + 1);
  if (*p == ']') {
    return;  // empty: no current primary, rejected by the check
  }
  for (;;) {
    if (*p != '{' || out.n >= kWifiMaxItems) {
      out.malformed = true;
      return;
    }
    const char *end = wifiJsonSkip(p);
    if (!end || !wifiParseItem(p, out.items[out.n])) {
      out.malformed = true;
      return;
    }
    out.n++;
    p = wifiJsonWs(end);
    if (*p == ',') {
      p = wifiJsonWs(p + 1);
      continue;
    }
    if (*p == ']') {
      return;
    }
    out.malformed = true;
    return;
  }
}

// --- Checking and applying a list ---

enum WifiApplyErr { WIFI_APPLY_OK = 0, WIFI_APPLY_LIST, WIFI_APPLY_MISSING, WIFI_APPLY_OPEN, WIFI_APPLY_NVS };

struct WifiApplyResult {
  WifiApplyErr err;
  char errId[9];
};

// net_error value for a result: `list`, `missing:<id>`, `open:<id>` (empty for OK and NVS).
inline void wifiNetErrorText(const WifiApplyResult &r, char *out, size_t n) {
  switch (r.err) {
    case WIFI_APPLY_LIST: snprintf(out, n, "list"); break;
    case WIFI_APPLY_MISSING: snprintf(out, n, "missing:%s", r.errId); break;
    case WIFI_APPLY_OPEN: snprintf(out, n, "open:%s", r.errId); break;
    default: if (n) out[0] = 0; break;
  }
}

// Step 1 (check): the whole list, before anything is opened or written.
inline WifiApplyResult wifiCheckNetworks(const WifiList &held, const WifiNetList &in) {
  WifiApplyResult r = {WIFI_APPLY_OK, ""};
  if (!in.present) {
    return r;
  }
  if (in.malformed || in.n == 0) {
    r.err = WIFI_APPLY_LIST;
    return r;
  }
  uint8_t cur[4] = {0, 0, 0, 0};
  uint8_t nxt[4] = {0, 0, 0, 0};
  for (uint8_t i = 0; i < in.n; i++) {
    const WifiNetItem &it = in.items[i];
    for (uint8_t j = 0; j < i; j++) {
      if (strcmp(in.items[j].id, it.id) == 0) {
        r.err = WIFI_APPLY_LIST;  // ids repeat
        return r;
      }
    }
    if (it.role == WIFI_ROLE_BACKUP && it.next) {
      r.err = WIFI_APPLY_LIST;
      return r;
    }
    (it.next ? nxt : cur)[it.role]++;
    const int h = wifiListFind(held, it.id);
    if (h >= 0 && (held.c[h].role != it.role || !wifiSsidEq(held.c[h], it.ssid, it.ssidLen))) {
      r.err = WIFI_APPLY_LIST;  // a held id accepts only a change of `next`
      return r;
    }
  }
  for (uint8_t role = WIFI_ROLE_PRIMARY; role <= WIFI_ROLE_BACKUP; role++) {
    if (cur[role] > 1 || nxt[role] > 1) {
      r.err = WIFI_APPLY_LIST;
      return r;
    }
  }
  if (cur[WIFI_ROLE_PRIMARY] != 1) {
    r.err = WIFI_APPLY_LIST;
    return r;
  }
  // A `u` id is the board's own (USB writes): one it does not hold cannot come from the console,
  // and the console never seals one (it holds no password for it), held or not.
  for (uint8_t i = 0; i < in.n; i++) {
    if (in.items[i].id[0] == 'u' && (in.items[i].hasSealed || wifiListFind(held, in.items[i].id) < 0)) {
      r.err = WIFI_APPLY_LIST;
      return r;
    }
  }
  for (uint8_t i = 0; i < in.n; i++) {
    const WifiNetItem &it = in.items[i];
    if (wifiListFind(held, it.id) < 0 && !it.hasSealed) {
      r.err = WIFI_APPLY_MISSING;
      snprintf(r.errId, sizeof(r.errId), "%s", it.id);
      return r;
    }
  }
  return r;
}

// Opens one sealed item. The board passes wifiSealOpen with mbedTLS; tests pass their own.
struct WifiOpener {
  virtual bool open(const WifiNetItem &it, char pass[65], size_t *passLen) = 0;
  virtual ~WifiOpener() {}
};

// Which of two kept candidates of one role survives (higher wins): the one the switch is on now,
// then one the switch has joined at least once (`joined`, or already kept: it was kept because it
// had been in use), then the role's current just dropped, then a `next` just dropped. A
// credential that never joined never wins over one that did, unless it is the one in use.
inline int wifiKeptRank(const WifiCred &c, bool wasKept, const char *onId) {
  if (onId && onId[0] && strcmp(c.id, onId) == 0) {
    return 3;
  }
  if (wasKept || c.joined) {
    return 2;
  }
  return c.next ? 0 : 1;
}

// Steps 2–5. held is the switch's list; on success it becomes the new list (nrev = in.rev).
// onId: the credential the switch is on now ("" when not connected). scratch is caller memory
// (no large stack buffers in the console task). On failure the result says why; an NVS failure
// leaves NVS partly written, and the caller reloads the list from NVS (nrev is still the old one).
inline WifiApplyResult wifiApplyNetworks(WifiList &held, const WifiNetList &in, const char *onId, WifiOpener &opener,
                                         WifiStore &store, WifiList &scratch) {
  WifiApplyResult r = wifiCheckNetworks(held, in);
  if (r.err != WIFI_APPLY_OK || !in.present) {
    return r;
  }
  // Step 2 (open): every new id, into the target list.
  WifiList &t = scratch;
  wifiListClear(t);
  t.nrev = in.rev;
  t.last = held.last;
  for (uint8_t i = 0; i < in.n; i++) {
    const WifiNetItem &it = in.items[i];
    WifiCred &c = t.c[t.n++];
    const int h = wifiListFind(held, it.id);
    if (h >= 0) {
      c = held.c[h];
    } else {
      memset(&c, 0, sizeof(c));
      snprintf(c.id, sizeof(c.id), "%s", it.id);
      c.ssidLen = it.ssidLen;
      memcpy(c.ssid, it.ssid, it.ssidLen);
      size_t pl = 0;
      if (!opener.open(it, c.pass, &pl)) {
        r.err = WIFI_APPLY_OPEN;
        snprintf(r.errId, sizeof(r.errId), "%s", it.id);
        wifiListClear(t);
        return r;
      }
      c.passLen = static_cast<uint8_t>(pl);
    }
    c.role = it.role;
    c.next = it.next;
    c.kept = false;
  }
  // Which listed roles the new list has, and whether the switch is on a listed one of each.
  bool listedRole[4] = {false, false, false, false};
  bool onListedRole[4] = {false, false, false, false};
  for (uint8_t i = 0; i < t.n; i++) {
    listedRole[t.c[i].role] = true;
    if (onId && onId[0] && strcmp(t.c[i].id, onId) == 0) {
      onListedRole[t.c[i].role] = true;
    }
  }
  // Dropped credentials: kept (marked) or erased.
  bool eraseNow[kWifiSlots];
  bool keep[kWifiSlots];
  for (uint8_t i = 0; i < held.n; i++) {
    eraseNow[i] = false;
    keep[i] = false;
    const WifiCred &d = held.c[i];
    if (wifiListFind(t, d.id) >= 0) {
      continue;
    }
    const bool home = d.role == WIFI_ROLE_PRIMARY || d.role == WIFI_ROLE_SECONDARY;
    // A home role still listed: erased once the switch is on a listed one of it (never after the
    // backup). A backup or a removed role: with kEraseDroppedWithoutSameRole erased at once unless
    // the switch is on it, then after its next successful join elsewhere (the join machine,
    // wifiEraseDroppedNoSameRole); without it, kept.
    const bool on = onId && onId[0] && strcmp(d.id, onId) == 0;
    if (home && listedRole[d.role]) {
      keep[i] = !onListedRole[d.role];
    } else {
      keep[i] = kEraseDroppedWithoutSameRole ? on : true;
    }
    eraseNow[i] = !keep[i];
  }
  // At most one kept credential per role.
  for (uint8_t role = WIFI_ROLE_PRIMARY; role <= WIFI_ROLE_BACKUP; role++) {
    int best = -1;
    for (uint8_t i = 0; i < held.n; i++) {
      if (!keep[i] || held.c[i].role != role) {
        continue;
      }
      if (best < 0 || wifiKeptRank(held.c[i], held.c[i].kept, onId) >
                          wifiKeptRank(held.c[best], held.c[best].kept, onId)) {
        best = i;
      }
    }
    for (uint8_t i = 0; i < held.n; i++) {
      if (keep[i] && held.c[i].role == role && i != best) {
        keep[i] = false;
        eraseNow[i] = true;
      }
    }
  }
  // At most kWifiMaxKept in all: the one the switch is on, then home roles before the backup,
  // then the per-role rank. The others are erased now.
  for (;;) {
    int kept = 0;
    int worst = -1;
    int worstScore = 0;
    for (uint8_t i = 0; i < held.n; i++) {
      if (!keep[i]) {
        continue;
      }
      kept++;
      const WifiCred &c = held.c[i];
      const bool on = onId && onId[0] && strcmp(c.id, onId) == 0;
      const bool home = c.role == WIFI_ROLE_PRIMARY || c.role == WIFI_ROLE_SECONDARY;
      const int score = (on ? 100 : 0) + (home ? 10 : 0) + wifiKeptRank(c, c.kept, onId);
      if (worst < 0 || score < worstScore) {
        worst = i;
        worstScore = score;
      }
    }
    if (kept <= kWifiMaxKept) {
      break;
    }
    keep[worst] = false;
    eraseNow[worst] = true;
  }
  for (uint8_t i = 0; i < held.n; i++) {
    if (keep[i] && t.n < kWifiSlots) {
      WifiCred &k = t.c[t.n++];
      k = held.c[i];
      k.kept = true;
    }
  }

  // Step 3 (write and update): new ids, then kept marks, then the `next` flag of held ids.
  bool ok = true;
  for (uint8_t i = 0; ok && i < t.n; i++) {
    if (wifiListFind(held, t.c[i].id) < 0) {
      ok = store.putCred(t.c[i]);
    }
  }
  for (uint8_t i = 0; ok && i < t.n; i++) {
    const int h = wifiListFind(held, t.c[i].id);
    if (h >= 0 && t.c[i].kept && !held.c[h].kept) {
      ok = store.putCred(t.c[i]);
    }
  }
  for (uint8_t i = 0; ok && i < t.n; i++) {
    const int h = wifiListFind(held, t.c[i].id);
    if (h >= 0 && !t.c[i].kept && (held.c[h].next != t.c[i].next || held.c[h].kept)) {
      ok = store.putCred(t.c[i]);
    }
  }
  // Step 4 (erase).
  for (uint8_t i = 0; ok && i < held.n; i++) {
    if (eraseNow[i]) {
      ok = store.eraseCred(held.c[i].id);
    }
  }
  // Step 5: nrev last.
  if (ok) {
    ok = store.putNrev(in.rev);
  }
  if (!ok) {
    r.err = WIFI_APPLY_NVS;
    wifiListClear(t);
    return r;
  }
  held = t;
  wifiListClear(t);
  return r;
}

// --- USB writes (Improv primary, HUENET secondary or backup, the migration) ---

enum WifiUsbErr { WIFI_USB_OK = 0, WIFI_USB_NVS };

// Sets the role's current credential with a new `u` id, erases the role's previous current and
// `next` (and, when the switch has just joined it, the role's kept credential), and sets nrev to 0.
// ssidLen 0 removes the role (current and `next`) without taking an id. newId gets the id.
// Order: the counter, the new credential, the erases, nrev = 0. On WIFI_USB_NVS the caller
// reloads the list from NVS (some steps may have been written).
inline WifiUsbErr wifiUsbWrite(WifiList &l, uint8_t role, const uint8_t *ssid, size_t ssidLen, const char *pass,
                               size_t passLen, bool joined, WifiStore &store, char newId[9]) {
  if (newId) {
    newId[0] = 0;
  }
  WifiCred c;
  memset(&c, 0, sizeof(c));
  if (ssidLen > 0) {
    if (l.last >= kWifiMaxCounter || ssidLen > 32 || passLen > 64) {
      return WIFI_USB_NVS;
    }
    const uint32_t counter = l.last + 1;
    // The writes that can fail come first, so a failure leaves the previous credentials as they
    // were: the counter (a value is never reused, even if the next write fails), the new
    // credential, then nrev = 0.
    if (!store.putLast(counter)) {
      return WIFI_USB_NVS;
    }
    l.last = counter;
    snprintf(c.id, sizeof(c.id), "u%lu", static_cast<unsigned long>(counter));
    c.role = role;
    c.ssidLen = static_cast<uint8_t>(ssidLen);
    memcpy(c.ssid, ssid, ssidLen);
    c.passLen = static_cast<uint8_t>(passLen);
    memcpy(c.pass, pass, passLen);
    const bool wrote = store.putCred(c) && store.putNrev(0);
    if (!wrote) {
      wifiWipe(&c, sizeof(c));
      return WIFI_USB_NVS;  // the caller reloads: the new blob may be in NVS, the old ones are
    }
    l.nrev = 0;
  }
  // Then erase the role's previous credentials. A failed erase leaves that one stored and in RAM
  // (the join logic accepts extra credentials); RAM always matches NVS.
  bool erased = true;
  for (uint8_t i = 0; i < l.n;) {
    const WifiCred &o = l.c[i];
    if (o.role == role && (!o.kept || joined)) {
      if (!store.eraseCred(o.id)) {
        erased = false;
        i++;
        continue;
      }
      l.c[i] = l.c[l.n - 1];
      wifiWipe(&l.c[l.n - 1], sizeof(WifiCred));
      l.n--;
      continue;
    }
    i++;
  }
  if (ssidLen > 0) {
    if (l.n < kWifiSlots) {
      l.c[l.n++] = c;
    }
    if (newId) {
      snprintf(newId, 9, "%s", c.id);
    }
    wifiWipe(&c, sizeof(c));
    return WIFI_USB_OK;
  }
  // Removing a role: nrev = 0 once its credentials are gone.
  if (!erased || !store.putNrev(0)) {
    return WIFI_USB_NVS;
  }
  l.nrev = 0;
  return WIFI_USB_OK;
}

// Erases the kept credentials of a role (the switch joined a listed one of that role). *removed
// (optional) tells whether anything was erased, also when a later erase fails.
inline bool wifiEraseKept(WifiList &l, uint8_t role, WifiStore &store, bool *removed = nullptr) {
  for (uint8_t i = 0; i < l.n;) {
    const WifiCred &o = l.c[i];
    if (o.kept && o.role == role) {
      if (!store.eraseCred(o.id)) {
        return false;
      }
      if (removed) {
        *removed = true;
      }
      l.c[i] = l.c[l.n - 1];
      wifiWipe(&l.c[l.n - 1], sizeof(WifiCred));
      l.n--;
      continue;
    }
    i++;
  }
  return true;
}

// kEraseDroppedWithoutSameRole: a kept credential that is a backup, or whose role has no listed
// credential at all. Never a kept home credential whose role is still listed.
inline bool wifiDroppedNoSameRole(const WifiList &l, const WifiCred &o) {
  if (!o.kept) {
    return false;
  }
  if (o.role == WIFI_ROLE_BACKUP) {
    return true;
  }
  for (uint8_t i = 0; i < l.n; i++) {
    if (!l.c[i].kept && l.c[i].role == o.role) {
      return false;
    }
  }
  return true;
}

// After a successful join (kEraseDroppedWithoutSameRole only): erases those kept credentials,
// except onId, the one the switch is on now. *removed as for wifiEraseKept.
inline bool wifiEraseDroppedNoSameRole(WifiList &l, const char *onId, WifiStore &store, bool *removed = nullptr) {
  for (uint8_t i = 0; i < l.n;) {
    const WifiCred &o = l.c[i];
    if (wifiDroppedNoSameRole(l, o) && !(onId && strcmp(o.id, onId) == 0)) {
      if (!store.eraseCred(o.id)) {
        return false;
      }
      if (removed) {
        *removed = true;
      }
      l.c[i] = l.c[l.n - 1];
      wifiWipe(&l.c[l.n - 1], sizeof(WifiCred));
      l.n--;
      continue;
    }
    i++;
  }
  return true;
}

// --- `jn`: the ids joined at least once ---

// Room for every slot's id and a comma after each (the last one becomes the NUL).
static const size_t kWifiJoinedMax = kWifiSlots * 9;

// The ids of l marked joined, in list order, comma-separated, into out (kWifiJoinedMax bytes).
// Ids not in l (erased since) are left out, so each write also prunes the stored value.
inline void wifiJoinedFormat(const WifiList &l, char *out, size_t n) {
  size_t o = 0;
  if (n) {
    out[0] = 0;
  }
  for (uint8_t i = 0; i < l.n; i++) {
    if (!l.c[i].joined) {
      continue;
    }
    const size_t len = strlen(l.c[i].id);
    if (o + (o ? 1 : 0) + len + 1 > n) {
      return;
    }
    if (o) {
      out[o++] = ',';
    }
    memcpy(out + o, l.c[i].id, len);
    o += len;
    out[o] = 0;
  }
}

// Marks the held ids listed in s (a `jn` value) as joined. Unknown or malformed ids are ignored.
inline void wifiJoinedParse(const char *s, WifiList &l) {
  if (!s) {
    return;
  }
  while (*s) {
    const char *e = strchr(s, ',');
    const size_t len = e ? static_cast<size_t>(e - s) : strlen(s);
    if (len >= 1 && len <= 8) {
      char id[9];
      memcpy(id, s, len);
      id[len] = 0;
      const int i = wifiIdValid(id) ? wifiListFind(l, id) : -1;
      if (i >= 0) {
        l.c[i].joined = true;
      }
    }
    if (!e) {
      return;
    }
    s = e + 1;
  }
}

// --- The key pair in NVS: use it, create it, or stop (TIN-1536) ---

// One NVS call's outcome, from its esp_err_t (the glue maps it): only NOT_FOUND means "missing".
enum WifiNvsRes { WIFI_NVS_OK = 0, WIFI_NVS_NOT_FOUND, WIFI_NVS_ERROR };
enum WifiKeyDecision { WIFI_KEY_USE = 0, WIFI_KEY_CREATE, WIFI_KEY_FAULT };

// Reading `sk`: open the namespace read-only, find the key, read the blob. A new key is created
// only when NVS says the namespace or the key is not there; any other error, a key of another
// type or a blob that is not 32 bytes is a fault: nothing is written, the caller reports it, and
// the next call reads again (a passing error recovers). Never a silent new key.
inline WifiKeyDecision wifiKeyDecide(WifiNvsRes open, WifiNvsRes find, bool isBlob, WifiNvsRes get, size_t len) {
  if (open == WIFI_NVS_NOT_FOUND) {
    return WIFI_KEY_CREATE;
  }
  if (open != WIFI_NVS_OK) {
    return WIFI_KEY_FAULT;
  }
  if (find == WIFI_NVS_NOT_FOUND) {
    return WIFI_KEY_CREATE;
  }
  if (find != WIFI_NVS_OK || !isBlob) {
    return WIFI_KEY_FAULT;
  }
  return get == WIFI_NVS_OK && len == 32 ? WIFI_KEY_USE : WIFI_KEY_FAULT;
}

// --- Register: wifi_list (listed credentials, no passwords, no kept ones) ---

template <typename S>
inline void wifiListAppendJson(S &out, const WifiList &l) {
  out += '[';
  bool first = true;
  for (uint8_t i = 0; i < l.n; i++) {
    const WifiCred &c = l.c[i];
    if (c.kept) {
      continue;
    }
    if (!first) {
      out += ',';
    }
    first = false;
    out += "{\"id\":\"";
    out += c.id;
    out += "\",\"role\":\"";
    out += wifiRoleName(c.role);
    out += "\",\"next\":";
    out += c.next ? "true" : "false";
    out += ",\"ssid\":";
    wifiJsonAppendBytes(out, c.ssid, c.ssidLen);
    out += '}';
  }
  out += ']';
}
