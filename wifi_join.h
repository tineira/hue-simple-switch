#pragma once

// Home Wi-Fi networks: which credential to join, when to scan, when to move and when to restart,
// as a state machine driven by a clock value, the link state and scan results. No device
// includes: test/host drives it with a stub clock; home_wifi.h runs its actions on the board.
// Rules: console docs/device-api.md and contract #101, "Joining and staying connected"; design
// TIN-1526, "Firmware rules the review added". Values: wifi_cfg.h.
//
// - Not connected: scan (it only ranks), then try every credential in turn, then pause and start
//   again, forever. Order: listed home credentials (primary, secondary) seen by the scan, by
//   signal (ties within kWifiTieDb: primary before secondary, current before next); then listed
//   home credentials the scan did not see (hidden SSIDs, tried directly); then kept (dropped)
//   home credentials; then, only once every home network has been down for kWifiBackupAfterMs
//   (or there is no home credential at all), the backup.
// - On a home network with a poor signal: scan every kWifiRoamScanMs, only after
//   kWifiIdleBeforeScanMs without input, and move to a listed home network at least
//   kWifiRoamMarginDb stronger, only while idle.
// - On the backup: scan every kWifiBackupScanMs (same idle rule) and try a home network as soon as
//   it shows up; a hidden one is tried on the backoff schedule. A failed try goes back to the
//   backup at once and backs that SSID off (kWifiBackoffFirstMs doubling to kWifiBackoffMaxMs)
//   until the list changes.
// - Any input stops a scan that runs while connected. So does the switch's own network traffic
//   (netBusy: a console request or update download, a Hue call, a Bridge search): no roam or
//   backup scan starts, and no move is decided, while one of its TLS sessions may be open. Scans
//   and joins without a network are not held back (there is no session to cut).
// - After every successful join (never on leaving a network, so the switch can always go back):
//   the kept credentials of a home role it joined a listed credential of, and, with
//   kEraseDroppedWithoutSameRole, a kept backup or removed-role credential it is not on
//   (WJA_ERASE_KEPT, carried out by home_wifi.h).
// - Without any network: restart the Wi-Fi driver every kWifiDriverRestartMs, and the chip once
//   per outage after kWifiChipRestartMs, never while an update waits for its confirmation.
// - The migration fallback (home_wifi.h, a network the driver still held that could not be
//   written to NVS) is candidate kWifiFallbackId: a kept primary, so it comes after every listed
//   home credential, is never a roam target, and never causes or receives an erase.

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "wifi_cfg.h"
#include "wifi_seal.h"

// The migration fallback's candidate id. Not a valid credential id (wifiIdValid), so it is never
// registered, reported in a poll's `wifi`, or stored.
static const char kWifiFallbackId[] = "~m";

inline bool wifiIsFallbackId(const char *id) { return id && strcmp(id, kWifiFallbackId) == 0; }

struct WifiJoinCand {
  char id[9];
  uint8_t role;
  bool next;
  bool kept;
  uint8_t ssidLen;
  uint8_t ssid[33];
};

struct WifiScanAp {
  uint8_t ssidLen;
  uint8_t ssid[33];
  int8_t rssi;
  uint8_t bssid[6];
  uint8_t channel;
};

struct WifiJoinIn {
  uint32_t now;
  bool connected;      // associated with an IP
  int8_t rssi;         // while connected
  uint8_t bssid[6];    // while connected
  bool inputBusy;      // a gesture is under way on some pin
  bool otaPending;     // a freshly installed image waits for its confirmation
  bool usbBusy;        // Improv is joining or scanning: hands off
  bool netBusy;        // one of the switch's own TLS requests may be open (console, Hue, Bridge search)
  bool joinFailed;     // the driver reported a failed join since the last JOIN action
};

enum WifiActKind {
  WJA_NONE = 0,
  WJA_SCAN,            // start an all-channel scan (async)
  WJA_SCAN_STOP,       // stop the running scan (input while connected, or USB)
  WJA_JOIN,            // join id (at bssid/channel when haveAp), leaving the current network first
  WJA_JOIN_FAILED,     // the attempt at id failed (log only)
  WJA_JOINED,          // now on id (log; persist "not in an outage")
  WJA_ERASE_KEPT,      // after a join: erase the kept credentials of `role` (a listed one of that
                       // home role was joined; 0: none) and, if `dropped`, the kept backup and
                       // removed-role credentials except `id` (kEraseDroppedWithoutSameRole)
  WJA_DRIVER_RESTART,  // stop and start the Wi-Fi driver
  WJA_CHIP_RESTART,    // persist "restarted for this outage", then restart the chip
};

struct WifiAct {
  WifiActKind kind;
  char id[9];
  uint8_t role;
  bool haveAp;
  uint8_t bssid[6];
  uint8_t channel;
  int8_t rssi;
  bool dropped;
  uint32_t gen;        // WJA_ERASE_KEPT: the candidate generation it was decided on (setCandidates)
  const char *why;
};

class WifiJoin {
 public:
  enum State { ST_IDLE = 0, ST_START, ST_SCAN, ST_ATTEMPT, ST_GAP, ST_CONNECTED, ST_USB };
  enum Purpose { P_CYCLE = 0, P_ROAM, P_LEAVE_BACKUP };
  enum ScanKind { SC_NONE = 0, SC_OUTAGE, SC_ROAM, SC_BACKUP };

  static const uint8_t kMaxAps = 16;
  static const uint8_t kMaxOrder = 16;

  void begin(uint32_t now, bool chipRestartUsed) {
    memset(this, 0, sizeof(*this));
    noNetSince_ = now;
    homeDown_ = true;  // no home network yet: the backup clock runs from boot
    homeDownSince_ = now;
    lastInputAt_ = now;
    chipRestartUsed_ = chipRestartUsed;
    state_ = ST_START;
  }

  // The list changed (or was loaded). Backoffs reset; an attempt order keeps ids, so a credential
  // that is gone is skipped when its turn comes. gen: the list generation these candidates come
  // from; an erase decided on them carries it (WifiAct::gen), so the glue drops it if the list
  // changed in between.
  void setCandidates(const WifiJoinCand *c, uint8_t n, uint32_t now, uint32_t gen = 0) {
    if (n > kWifiSlots_) {
      n = kWifiSlots_;
    }
    memcpy(cands_, c, sizeof(WifiJoinCand) * n);
    nc_ = n;
    gen_ = gen;
    nBackoff_ = 0;
    if (state_ == ST_CONNECTED) {
      const int i = find(curId_);
      if (i >= 0) {
        curRole_ = cands_[i].role;
        curKept_ = cands_[i].kept;
      }
    }
    if (state_ == ST_IDLE && nc_ > 0) {
      noNetSince_ = now;
      homeDown_ = true;
      homeDownSince_ = now;
      driverRestarts_ = 0;
      state_ = ST_START;
    }
  }

  // Improv joined a network on its own and it is now credential id.
  void noteExternalJoined(const char *id, uint32_t now) {
    copyId(curId_, id);
    const int i = find(id);
    curRole_ = i >= 0 ? cands_[i].role : static_cast<uint8_t>(WIFI_ROLE_PRIMARY);
    curKept_ = i >= 0 && cands_[i].kept;
    enterConnected(now);
    afterJoinPending_ = true;  // checked at the next step, once the new list is loaded
  }

  // An erase the glue could not carry out (the list changed, NVS failed): decide it again from the
  // current candidates at the next step while connected.
  void rearmAfterJoin() { afterJoinPending_ = true; }

  // Scan results for the scan this machine asked for (ok = false: failed or stopped).
  void onScanDone(const WifiScanAp *aps, uint8_t n, bool ok, uint32_t now) {
    if (scan_ == SC_NONE) {
      return;
    }
    const ScanKind kind = scan_;
    scan_ = SC_NONE;
    nAps_ = 0;
    if (ok) {
      for (uint8_t i = 0; i < n && nAps_ < kMaxAps; i++) {
        aps_[nAps_++] = aps[i];
      }
    }
    scanResultKind_ = kind;
    scanResultOk_ = ok;
    scanResultReady_ = true;
    (void)now;
  }

  WifiAct step(const WifiJoinIn &in) {
    WifiAct a = act(WJA_NONE, "");
    const uint32_t now = in.now;
    if (in.inputBusy) {
      lastInputAt_ = now;
    }
    // Improv owns the radio while it joins or scans.
    if (in.usbBusy) {
      if (state_ != ST_USB) {
        prevState_ = state_;
        state_ = ST_USB;
        if (pending_.kind == WJA_ERASE_KEPT) {
          afterJoinPending_ = true;  // dropped here: decided again once connected after USB
        }
        pending_ = act(WJA_NONE, "");
        if (scan_ != SC_NONE) {
          scan_ = SC_NONE;
          return act(WJA_SCAN_STOP, "usb");
        }
      }
      return a;
    }
    if (afterJoinPending_ && state_ == ST_CONNECTED && in.connected) {
      afterJoinPending_ = false;
      const int i = find(curId_);
      if (i >= 0) {
        curRole_ = cands_[i].role;
        curKept_ = cands_[i].kept;
      }
      pending_ = afterJoinErase();
    }
    if (pending_.kind != WJA_NONE) {
      a = pending_;
      pending_ = act(WJA_NONE, "");
      return a;
    }
    if (state_ == ST_USB) {
      state_ = in.connected && prevState_ == ST_CONNECTED ? ST_CONNECTED : ST_START;
      if (state_ == ST_START) {
        lost(now);
      }
    }
    // A scan while connected stops on any input, and on the switch's own network traffic.
    if (scan_ != SC_NONE && scan_ != SC_OUTAGE && (in.inputBusy || in.netBusy)) {
      scan_ = SC_NONE;
      // Try again once idle, not a whole interval later.
      rewindScans(now);
      return act(WJA_SCAN_STOP, in.inputBusy ? "input" : "network busy");
    }
    switch (state_) {
      case ST_CONNECTED:
        return stepConnected(in);
      case ST_ATTEMPT:
        return stepAttempt(in);
      default:
        break;
    }
    // Not connected (an attempt that connects is handled above).
    if (in.connected && state_ != ST_ATTEMPT) {
      // The driver is on a network this machine did not pick (should not happen): treat it as joined.
      return a;
    }
    if (nc_ == 0) {
      state_ = ST_IDLE;
      scan_ = SC_NONE;
      return a;
    }
    const WifiAct r = restarts(in);
    if (r.kind != WJA_NONE) {
      return r;
    }
    switch (state_) {
      case ST_IDLE:
      case ST_START:
        scan_ = SC_OUTAGE;
        scanStartedAt_ = now;
        scanResultReady_ = false;
        state_ = ST_SCAN;
        return act(WJA_SCAN, "outage");
      case ST_SCAN:
        if (scanResultReady_ && scanResultKind_ == SC_OUTAGE) {
          scanResultReady_ = false;
          buildCycle(now);
          purpose_ = P_CYCLE;
          pos_ = 0;
          return nextAttempt(now);
        }
        if (now - scanStartedAt_ >= kWifiScanTimeoutMs) {
          // Scan lost: rank nothing, try every credential directly.
          scan_ = SC_NONE;
          nAps_ = 0;
          buildCycle(now);
          purpose_ = P_CYCLE;
          pos_ = 0;
          return nextAttempt(now);
        }
        return a;
      case ST_GAP:
        if (now - gapAt_ >= kWifiCycleGapMs) {
          state_ = ST_START;
        }
        return a;
      default:
        return a;
    }
  }

  // --- read-only views (glue and tests) ---
  State state() const { return state_; }
  const char *currentId() const { return state_ == ST_CONNECTED ? curId_ : ""; }
  uint8_t currentRole() const { return state_ == ST_CONNECTED ? curRole_ : static_cast<uint8_t>(WIFI_ROLE_NONE); }
  bool chipRestartUsed() const { return chipRestartUsed_; }
  bool scanning() const { return scan_ != SC_NONE; }
  uint32_t backoffDelay(const uint8_t *ssid, uint8_t len) const {
    const int b = findBackoff(ssid, len);
    return b >= 0 ? backoff_[b].delay : 0;
  }
  uint32_t backoffAt(const uint8_t *ssid, uint8_t len) const {
    const int b = findBackoff(ssid, len);
    return b >= 0 ? backoff_[b].at : 0;
  }

 private:
  static const uint8_t kWifiSlots_ = 16;

  struct OrderEntry {
    char id[9];
    bool haveAp;
    uint8_t bssid[6];
    uint8_t channel;
    int8_t rssi;
    const char *why;
  };
  struct Backoff {
    uint8_t ssidLen;
    uint8_t ssid[33];
    uint32_t at;     // next try not before
    uint32_t delay;  // the delay that set `at`
    uint32_t leaveTry;
  };

  WifiJoinCand cands_[kWifiSlots_];
  uint8_t nc_;
  State state_;
  State prevState_;
  ScanKind scan_;
  uint32_t scanStartedAt_;
  bool scanResultReady_;
  bool scanResultOk_;
  ScanKind scanResultKind_;
  WifiScanAp aps_[kMaxAps];
  uint8_t nAps_;
  OrderEntry order_[kMaxOrder];
  uint8_t nOrder_;
  uint8_t pos_;
  Purpose purpose_;
  uint32_t attemptAt_;
  char backupId_[9];  // the backup to go back to after a failed try from it
  uint8_t leaveSsidLen_;
  uint8_t leaveSsid_[33];
  uint32_t gapAt_;
  char curId_[9];
  uint8_t curRole_;
  bool curKept_;
  uint32_t noNetSince_;
  uint32_t homeDownSince_;
  bool homeDown_;
  uint8_t driverRestarts_;
  bool chipRestartUsed_;
  uint32_t lastInputAt_;
  uint32_t lastRoamScanAt_;
  uint32_t lastBackupScanAt_;
  Backoff backoff_[kWifiSlots_];
  uint8_t nBackoff_;
  uint32_t hiddenAt_;  // on the backup: hidden home networks without a backoff are due then
  uint32_t leaveTry_;
  bool afterJoinPending_;
  WifiAct pending_;
  uint32_t gen_;  // generation of cands_ (setCandidates)

  static void copyId(char *dst, const char *src) {
    size_t n = strlen(src);
    if (n > 8) {
      n = 8;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
  }

  static WifiAct act(WifiActKind k, const char *why) {
    WifiAct a;
    memset(&a, 0, sizeof(a));
    a.kind = k;
    a.why = why;
    return a;
  }

  static bool isHome(uint8_t role) { return role == WIFI_ROLE_PRIMARY || role == WIFI_ROLE_SECONDARY; }

  int find(const char *id) const {
    for (uint8_t i = 0; i < nc_; i++) {
      if (strcmp(cands_[i].id, id) == 0) {
        return i;
      }
    }
    return -1;
  }

  bool idle(uint32_t now, bool inputBusy) const {
    return !inputBusy && now - lastInputAt_ >= kWifiIdleBeforeScanMs;
  }

  // A connected scan was stopped or its results dropped: due again at once, once quiet.
  void rewindScans(uint32_t now) {
    lastRoamScanAt_ = now - kWifiRoamScanMs;
    lastBackupScanAt_ = now - kWifiBackupScanMs;
  }

  // Strongest AP seen for a candidate's SSID.
  int bestAp(const WifiJoinCand &c) const {
    int best = -1;
    for (uint8_t i = 0; i < nAps_; i++) {
      if (aps_[i].ssidLen == c.ssidLen && memcmp(aps_[i].ssid, c.ssid, c.ssidLen) == 0 &&
          (best < 0 || aps_[i].rssi > aps_[best].rssi)) {
        best = i;
      }
    }
    return best;
  }

  bool hasHomeCand() const {
    for (uint8_t i = 0; i < nc_; i++) {
      if (isHome(cands_[i].role)) {
        return true;
      }
    }
    return false;
  }

  void push(const WifiJoinCand &c, int ap, const char *why) {
    if (nOrder_ >= kMaxOrder) {
      return;
    }
    for (uint8_t i = 0; i < nOrder_; i++) {
      if (strcmp(order_[i].id, c.id) == 0) {
        return;
      }
    }
    OrderEntry &e = order_[nOrder_++];
    memset(&e, 0, sizeof(e));
    copyId(e.id, c.id);
    e.why = why;
    if (ap >= 0) {
      e.haveAp = true;
      memcpy(e.bssid, aps_[ap].bssid, 6);
      e.channel = aps_[ap].channel;
      e.rssi = aps_[ap].rssi;
    }
  }

  // Lower is tried first among candidates within kWifiTieDb of each other.
  static int tieKey(const WifiJoinCand &c) { return (c.role == WIFI_ROLE_PRIMARY ? 0 : 2) + (c.next ? 1 : 0); }

  // Appends the visible candidates selected by `want`, ranked by signal with the tie rule: take
  // the strongest remaining signal, then, among those within kWifiTieDb of it, the lowest tieKey.
  template <typename F>
  void pushRanked(F want, const char *why) {
    bool used[kWifiSlots_];
    memset(used, 0, sizeof(used));
    for (;;) {
      int top = -1000;
      for (uint8_t i = 0; i < nc_; i++) {
        const int ap = bestAp(cands_[i]);
        if (!used[i] && want(cands_[i]) && ap >= 0 && aps_[ap].rssi > top) {
          top = aps_[ap].rssi;
        }
      }
      if (top == -1000) {
        return;
      }
      int pick = -1;
      for (uint8_t i = 0; i < nc_; i++) {
        const int ap = bestAp(cands_[i]);
        if (used[i] || !want(cands_[i]) || ap < 0 || aps_[ap].rssi < top - kWifiTieDb) {
          continue;
        }
        if (pick < 0 || tieKey(cands_[i]) < tieKey(cands_[pick]) ||
            (tieKey(cands_[i]) == tieKey(cands_[pick]) &&
             aps_[ap].rssi > aps_[bestAp(cands_[pick])].rssi)) {
          pick = i;
        }
      }
      used[pick] = true;
      push(cands_[pick], bestAp(cands_[pick]), why);
    }
  }

  // Appends the candidates selected by `want` that the scan did not see, primary before
  // secondary, current before next.
  template <typename F>
  void pushHidden(F want, const char *why) {
    for (int key = 0; key < 4; key++) {
      for (uint8_t i = 0; i < nc_; i++) {
        if (want(cands_[i]) && bestAp(cands_[i]) < 0 && tieKey(cands_[i]) == key) {
          push(cands_[i], -1, why);
        }
      }
    }
  }

  bool backupAllowed(uint32_t now) const {
    return !hasHomeCand() || (homeDown_ && now - homeDownSince_ >= kWifiBackupAfterMs);
  }

  void buildCycle(uint32_t now) {
    nOrder_ = 0;
    pushRanked([](const WifiJoinCand &c) { return isHome(c.role) && !c.kept; }, "best signal");
    pushHidden([](const WifiJoinCand &c) { return isHome(c.role) && !c.kept; }, "not seen, tried directly");
    pushRanked([](const WifiJoinCand &c) { return isHome(c.role) && c.kept; }, "kept, last resort");
    pushHidden([](const WifiJoinCand &c) { return isHome(c.role) && c.kept; }, "kept, last resort");
    if (backupAllowed(now)) {
      const char *why = hasHomeCand() ? "every home network down 3 min" : "no home network";
      pushRanked([](const WifiJoinCand &c) { return c.role == WIFI_ROLE_BACKUP && !c.kept; }, why);
      pushHidden([](const WifiJoinCand &c) { return c.role == WIFI_ROLE_BACKUP && !c.kept; }, why);
      pushRanked([](const WifiJoinCand &c) { return c.role == WIFI_ROLE_BACKUP && c.kept; }, why);
      pushHidden([](const WifiJoinCand &c) { return c.role == WIFI_ROLE_BACKUP && c.kept; }, why);
    }
  }

  WifiAct joinAct(const OrderEntry &e, const WifiJoinCand &c, uint32_t now) {
    WifiAct a = act(WJA_JOIN, e.why);
    copyId(a.id, e.id);
    a.role = c.role;
    a.haveAp = e.haveAp;
    memcpy(a.bssid, e.bssid, 6);
    a.channel = e.channel;
    a.rssi = e.rssi;
    attemptAt_ = now;
    state_ = ST_ATTEMPT;
    return a;
  }

  // The next entry of the order that still exists; past the end, the purpose decides.
  WifiAct nextAttempt(uint32_t now) {
    while (pos_ < nOrder_) {
      const OrderEntry &e = order_[pos_++];
      const int i = find(e.id);
      if (i >= 0) {
        return joinAct(e, cands_[i], now);
      }
    }
    if (purpose_ == P_LEAVE_BACKUP && backupId_[0]) {
      // Every try from the backup failed: back to it at once.
      const int i = find(backupId_);
      backupId_[0] = 0;
      if (i >= 0) {
        nOrder_ = 0;
        pos_ = 0;
        push(cands_[i], -1, "back to the backup");
        pos_ = 1;
        return joinAct(order_[0], cands_[i], now);
      }
    }
    // End of a pass: pause, then scan and go again (never give up).
    purpose_ = P_CYCLE;
    state_ = ST_GAP;
    gapAt_ = now;
    return act(WJA_NONE, "");
  }

  void enterConnected(uint32_t now) {
    state_ = ST_CONNECTED;
    noNetSince_ = now;
    driverRestarts_ = 0;
    chipRestartUsed_ = false;
    lastRoamScanAt_ = now;
    lastBackupScanAt_ = now;
    purpose_ = P_CYCLE;
    backupId_[0] = 0;
    if (isHome(curRole_)) {
      homeDown_ = false;
      nBackoff_ = 0;
    } else if (curRole_ == WIFI_ROLE_BACKUP) {
      // Hidden home networks are tried from the backup on the backoff schedule, first after
      // kWifiBackoffFirstMs (they were just tried before falling back). Seen ones: at once.
      hiddenAt_ = now + kWifiBackoffFirstMs;
    }
  }

  // Leaving a network on purpose (a move, or a try away from the backup).
  void leaving(uint32_t now) {
    noNetSince_ = now;
    driverRestarts_ = 0;
    curId_[0] = 0;
    leaveTry_++;
  }

  // The network went away (or this machine left it).
  void lost(uint32_t now) {
    noNetSince_ = now;
    driverRestarts_ = 0;
    if (!homeDown_) {
      homeDown_ = true;
      homeDownSince_ = now;
    }
  }

  // After any successful join (never on leaving a network, so the switch can always go back):
  // the kept credentials that may go now. Also covers one kept before a reboot (RAM forgets
  // which credential the switch was on).
  WifiAct afterJoinErase() const {
    WifiAct e = act(WJA_ERASE_KEPT, "after a join");
    copyId(e.id, curId_);
    e.gen = gen_;  // decided on these candidates (the glue checks the list is still this one)
    bool any = false;
    for (uint8_t k = 0; k < nc_; k++) {
      const WifiJoinCand &c = cands_[k];
      if (!c.kept || wifiIsFallbackId(c.id)) {
        continue;  // the migration fallback is not in the list: nothing to erase
      }
      if (isHome(curRole_) && !curKept_ && c.role == curRole_) {
        e.role = curRole_;  // joined a listed credential of this home role
        any = true;
      }
      if (kEraseDroppedWithoutSameRole && strcmp(c.id, curId_) != 0 &&
          (c.role == WIFI_ROLE_BACKUP || !hasListed(c.role))) {
        e.dropped = true;
        any = true;
      }
    }
    return any ? e : act(WJA_NONE, "");
  }

  bool hasListed(uint8_t role) const {
    for (uint8_t i = 0; i < nc_; i++) {
      if (!cands_[i].kept && cands_[i].role == role) {
        return true;
      }
    }
    return false;
  }

  WifiAct stepAttempt(const WifiJoinIn &in) {
    const uint32_t now = in.now;
    const OrderEntry &e = order_[pos_ > 0 ? pos_ - 1 : 0];
    if (in.connected) {
      const int i = find(e.id);
      copyId(curId_, e.id);
      curRole_ = i >= 0 ? cands_[i].role : static_cast<uint8_t>(WIFI_ROLE_NONE);
      curKept_ = i >= 0 && cands_[i].kept;
      enterConnected(now);
      WifiAct a = act(WJA_JOINED, e.why);
      copyId(a.id, curId_);
      a.role = curRole_;
      a.rssi = in.rssi;
      pending_ = afterJoinErase();
      afterJoinPending_ = false;  // decided just now, on the current candidates
      return a;
    }
    if (!in.joinFailed && now - attemptAt_ < kWifiJoinAttemptMs) {
      return act(WJA_NONE, "");
    }
    // This attempt failed.
    WifiAct f = act(WJA_JOIN_FAILED, in.joinFailed ? "driver gave up" : "timeout");
    copyId(f.id, e.id);
    const int i = find(e.id);
    f.role = i >= 0 ? cands_[i].role : static_cast<uint8_t>(WIFI_ROLE_NONE);
    if (purpose_ == P_LEAVE_BACKUP && i >= 0 && isHome(cands_[i].role)) {
      bumpBackoff(cands_[i].ssid, cands_[i].ssidLen, now);
    }
    if (purpose_ == P_ROAM) {
      // The move failed: start over (the old network is in the pass).
      purpose_ = P_CYCLE;
      lost(now);
      state_ = ST_START;
      return f;
    }
    if (purpose_ == P_LEAVE_BACKUP && backupId_[0] == 0) {
      // That was the way back to the backup and it failed too: a normal outage pass.
      purpose_ = P_CYCLE;
      state_ = ST_START;
      return f;
    }
    pending_ = nextAttempt(now);  // the next credential, or the end of the pass (ST_GAP)
    return f;
  }

  WifiAct stepConnected(const WifiJoinIn &in) {
    const uint32_t now = in.now;
    if (!in.connected) {
      lost(now);  // from the backup, home was already down: its clock keeps running
      curId_[0] = 0;
      state_ = ST_START;
      scan_ = SC_NONE;
      return act(WJA_NONE, "");
    }
    if (scan_ != SC_NONE && now - scanStartedAt_ >= kWifiScanTimeoutMs) {
      scan_ = SC_NONE;
      return act(WJA_SCAN_STOP, "scan timeout");
    }
    // Results of a scan started while connected. Never acted on while the switch's own TLS
    // traffic may be open: dropped, and the scan is due again once quiet.
    if (scanResultReady_) {
      scanResultReady_ = false;
      if (in.netBusy) {
        rewindScans(now);
        return act(WJA_NONE, "");
      }
      if (scanResultOk_ && idle(now, in.inputBusy)) {
        if (scanResultKind_ == SC_ROAM) {
          return roamDecision(in);
        }
        if (scanResultKind_ == SC_BACKUP) {
          return leaveBackupDecision(in);
        }
      }
      return act(WJA_NONE, "");
    }
    if (scan_ != SC_NONE) {
      return act(WJA_NONE, "");
    }
    if (in.netBusy) {
      return act(WJA_NONE, "");  // no scan starts while a TLS request may be open
    }
    if (isHome(curRole_)) {
      if (in.rssi < kWifiPoorRssi && now - lastRoamScanAt_ >= kWifiRoamScanMs && idle(now, in.inputBusy)) {
        lastRoamScanAt_ = now;
        scan_ = SC_ROAM;
        scanStartedAt_ = now;
        return act(WJA_SCAN, "poor signal");
      }
    } else if (curRole_ == WIFI_ROLE_BACKUP) {
      if (now - lastBackupScanAt_ >= kWifiBackupScanMs && idle(now, in.inputBusy)) {
        lastBackupScanAt_ = now;
        scan_ = SC_BACKUP;
        scanStartedAt_ = now;
        return act(WJA_SCAN, "on the backup");
      }
    }
    return act(WJA_NONE, "");
  }

  WifiAct roamDecision(const WifiJoinIn &in) {
    int pick = -1;
    int pickAp = -1;
    for (uint8_t i = 0; i < nc_; i++) {
      if (!isHome(cands_[i].role) || cands_[i].kept) {
        continue;
      }
      for (uint8_t k = 0; k < nAps_; k++) {
        const WifiScanAp &ap = aps_[k];
        if (ap.ssidLen != cands_[i].ssidLen || memcmp(ap.ssid, cands_[i].ssid, ap.ssidLen) != 0 ||
            memcmp(ap.bssid, in.bssid, 6) == 0 || ap.rssi < in.rssi + kWifiRoamMarginDb) {
          continue;
        }
        if (pick < 0 || ap.rssi > aps_[pickAp].rssi + kWifiTieDb ||
            (ap.rssi >= aps_[pickAp].rssi - kWifiTieDb && tieKey(cands_[i]) < tieKey(cands_[pick]))) {
          pick = i;
          pickAp = k;
        }
      }
    }
    if (pick < 0) {
      return act(WJA_NONE, "");
    }
    nOrder_ = 0;
    pos_ = 0;
    push(cands_[pick], pickAp, "stronger by 10 dB");
    purpose_ = P_ROAM;
    homeDown_ = true;  // a move: the backup clock starts if it fails
    homeDownSince_ = in.now;
    leaving(in.now);
    pos_ = 1;
    return joinAct(order_[0], cands_[pick], in.now);
  }

  WifiAct leaveBackupDecision(const WifiJoinIn &in) {
    const uint32_t now = in.now;
    // The best due home SSID: seen by the scan (strongest first) or hidden and due.
    int pick = -1;
    int pickRssi = -1000;
    for (uint8_t i = 0; i < nc_; i++) {
      const WifiJoinCand &c = cands_[i];
      if (!isHome(c.role) || c.kept) {
        continue;
      }
      const int b = findBackoff(c.ssid, c.ssidLen);
      const int ap = bestAp(c);
      // A failed try backs the SSID off; a hidden one waits for hiddenAt_ until it has one.
      const uint32_t dueAt = b >= 0 ? backoff_[b].at : (ap >= 0 ? now : hiddenAt_);
      if (static_cast<int32_t>(now - dueAt) < 0) {
        continue;
      }
      const int rssi = ap >= 0 ? aps_[ap].rssi : -999;
      if (pick < 0 || rssi > pickRssi + kWifiTieDb ||
          (rssi >= pickRssi - kWifiTieDb && tieKey(c) < tieKey(cands_[pick]))) {
        pick = i;
        pickRssi = rssi;
      }
    }
    if (pick < 0) {
      return act(WJA_NONE, "");
    }
    // Try that SSID's credentials (listed, then kept), then back to the backup.
    const WifiJoinCand &c = cands_[pick];
    leaveSsidLen_ = c.ssidLen;
    memcpy(leaveSsid_, c.ssid, c.ssidLen);
    nOrder_ = 0;
    pos_ = 0;
    for (int key = 0; key < 4; key++) {
      for (uint8_t i = 0; i < nc_; i++) {
        const WifiJoinCand &o = cands_[i];
        if (isHome(o.role) && !o.kept && tieKey(o) == key && o.ssidLen == c.ssidLen &&
            memcmp(o.ssid, c.ssid, c.ssidLen) == 0) {
          push(o, bestAp(o), bestAp(o) >= 0 ? "home network back" : "hidden home network, backoff due");
        }
      }
    }
    for (uint8_t i = 0; i < nc_; i++) {
      const WifiJoinCand &o = cands_[i];
      if (isHome(o.role) && o.kept && o.ssidLen == c.ssidLen && memcmp(o.ssid, c.ssid, c.ssidLen) == 0) {
        push(o, bestAp(o), "kept, last resort");
      }
    }
    copyId(backupId_, curId_);
    purpose_ = P_LEAVE_BACKUP;
    leaving(now);
    return nextAttempt(now);
  }

  WifiAct restarts(const WifiJoinIn &in) {
    const uint32_t out = in.now - noNetSince_;
    if (out >= kWifiChipRestartMs && !chipRestartUsed_ && !in.otaPending) {
      chipRestartUsed_ = true;
      return act(WJA_CHIP_RESTART, "60 min without a network");
    }
    if (out >= static_cast<uint32_t>(driverRestarts_ + 1) * kWifiDriverRestartMs && driverRestarts_ < 200) {
      driverRestarts_++;
      scan_ = SC_NONE;
      state_ = ST_START;
      return act(WJA_DRIVER_RESTART, "30 min without a network");
    }
    return act(WJA_NONE, "");
  }

  int findBackoff(const uint8_t *ssid, uint8_t len) const {
    for (uint8_t i = 0; i < nBackoff_; i++) {
      if (backoff_[i].ssidLen == len && memcmp(backoff_[i].ssid, ssid, len) == 0) {
        return i;
      }
    }
    return -1;
  }

  void addBackoff(const uint8_t *ssid, uint8_t len, uint32_t now, uint32_t delay) {
    if (nBackoff_ >= kWifiSlots_) {
      return;
    }
    Backoff &b = backoff_[nBackoff_++];
    memset(&b, 0, sizeof(b));
    b.ssidLen = len;
    memcpy(b.ssid, ssid, len);
    b.delay = delay;
    b.at = now + delay;
    b.leaveTry = leaveTry_;
  }

  // A try away from the backup failed for this SSID: 10 min, then doubling up to 60 min. Once per
  // try, however many credentials of the SSID failed in it.
  void bumpBackoff(const uint8_t *ssid, uint8_t len, uint32_t now) {
    const int i = findBackoff(ssid, len);
    if (i < 0) {
      addBackoff(ssid, len, now, kWifiBackoffFirstMs);
      return;
    }
    Backoff &b = backoff_[i];
    if (b.leaveTry == leaveTry_) {
      return;
    }
    uint32_t d = b.delay * 2;
    if (d > kWifiBackoffMaxMs) {
      d = kWifiBackoffMaxMs;
    }
    b.delay = d;
    b.at = now + d;
    b.leaveTry = leaveTry_;
  }
};
