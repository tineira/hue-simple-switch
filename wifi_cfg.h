#pragma once

// Home Wi-Fi networks: every tunable value in one place (console docs/device-api.md, § Home
// Wi-Fi networks; design TIN-1526). Starting values; tune them on a board.

#include <stdint.h>

// --- Joining and staying connected ---
static const int8_t kWifiPoorRssi = -75;                         // dBm: below this, look for a better network
static const int8_t kWifiRoamMarginDb = 10;                      // move only to a network this much stronger
static const int8_t kWifiTieDb = 5;                              // within this, primary before secondary, current before next
static const uint32_t kWifiRoamScanMs = 15UL * 60UL * 1000UL;    // scan this often while the signal is poor
static const uint32_t kWifiBackupAfterMs = 3UL * 60UL * 1000UL;  // every home network down this long: backup allowed
static const uint32_t kWifiBackupScanMs = 60UL * 1000UL;         // on the backup: scan this often
static const uint32_t kWifiIdleBeforeScanMs = 30UL * 1000UL;     // a scan while connected waits this long without input
static const uint32_t kWifiBackoffFirstMs = 10UL * 60UL * 1000UL;  // leaving the backup failed: retry after this…
static const uint32_t kWifiBackoffMaxMs = 60UL * 60UL * 1000UL;    // …doubling up to this, until the list changes
static const uint32_t kWifiDriverRestartMs = 30UL * 60UL * 1000UL;  // no network this long: restart the Wi-Fi driver (every time)
static const uint32_t kWifiChipRestartMs = 60UL * 60UL * 1000UL;    // no network this long: restart the chip (once per outage)
static const uint32_t kWifiJoinAttemptMs = 15UL * 1000UL;   // one join attempt (association and DHCP)
static const uint32_t kWifiScanTimeoutMs = 10UL * 1000UL;   // a scan that has not finished by then counts as failed
static const uint32_t kWifiScanMsPerChannel = 120;          // active scan time per channel (~1.6 s for 13 channels)
static const uint32_t kWifiCycleGapMs = 2UL * 1000UL;       // pause between two passes over every credential

// --- The list ---
// Five listed credentials (primary and secondary current and next, backup) plus at most two kept
// (dropped, not yet erasable) ones, at most one per role (console docs: up to 7).
static const uint8_t kWifiMaxListed = 5;
static const uint8_t kWifiMaxKept = 2;
static const uint8_t kWifiMaxCreds = kWifiMaxListed + kWifiMaxKept;
static const uint8_t kWifiMaxItems = 8;  // items accepted in a `networks` list before it is rejected
static const uint32_t kWifiMaxCounter = 9999999UL;  // `u` ids stop at u9999999 (8 characters)

// Erase rule for a dropped `backup` and for a dropped credential of a role the list no longer has
// at all (docs: "decided per firmware release"; Tomas, 2026-12-08: erase it). true: erased at once
// when the list drops it, unless the switch is on it; then after the switch's next successful join
// to another credential (never on leaving it, so it can always go back). false: kept for good.
// A dropped home credential whose role is still listed follows the same-role rule either way.
// The host tests build with both values (WIFI_ERASE_DROPPED_WITHOUT_SAME_ROLE).
#ifndef WIFI_ERASE_DROPPED_WITHOUT_SAME_ROLE
#define WIFI_ERASE_DROPPED_WITHOUT_SAME_ROLE 1
#endif
static const bool kEraseDroppedWithoutSameRole = WIFI_ERASE_DROPPED_WITHOUT_SAME_ROLE != 0;
