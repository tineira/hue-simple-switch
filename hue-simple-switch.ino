#if defined(__has_include)
#if __has_include("config.h")
#include "config.h"
#endif
#endif
#include "log.h"
#include <WiFi.h>

String gHueBridgeIp;
String gHueAppKey;

#include "hue.h"
#include "hue_discover.h"
#include "recipes.h"
#include "channels.h"
#include "console.h"
#include "usb.h"
#include "led.h"

// The core would confirm a freshly updated image at startup; this firmware confirms it after
// its first successful console poll instead (ota.h), so a new image that cannot get that far
// goes back to the previous one on the next restart.
extern "C" bool verifyRollbackLater() { return true; }

static bool gWifiWasUp = false;

static void usbPump(unsigned long ms) {
  const unsigned long start = millis();
  usbPoll();
  while (millis() - start < ms) {
    delay(10);
    usbPoll();
  }
}

static void afterWifiUp() {
  LOG("IP: ");
  LOGLN(WiFi.localIP());
  LOG("mac %s\n", deviceMacHex().c_str());
  if (!hueEnsureReady()) {
    LOGLN("Hue setup failed — press Bridge button if pairing, check Wi-Fi LAN");
    gHueReady = false;
    // No sync follows: let the console task's own polls register, as they would without a Bridge check.
    gConsoleBootSyncDone = true;
    return;
  }
  gHueReady = true;
  LOG("Using Bridge %s id=%s\n", gHueBridgeIp.c_str(), gHueBridgeId.c_str());
  if (recipesBindBridge(gHueBridgeId)) {
    gConsoleRegistered = false;
  }
  if (!consoleConfigured()) {
    LOGLN("console: no token/url in NVS — HUESET on USB");
  }
  // The console task reads the Bridge from the published copy: publish before asking for a sync.
  hueWorkerPublishCreds();
  gNeedConsoleSync = true;
}

void setup() {
  Serial.begin(115200);
  // USB CDC: without a PC, write() waits for the host. 100 ms: 0 dropped writes when tx_lock was busy.
  Serial.setTxTimeoutMs(100);
  // Before anything reaches the Wi-Fi driver (an Improv packet included): persistence off, the
  // list and key loaded, the driver's old network migrated (home_wifi.h).
  wifiBegin();
  usbPoll();
  usbPump(200);

  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);
  ledBegin();

  LOG("hue-simple-switch\n");
  LOG("firmware %s\n", FIRMWARE_VERSION);
#if SERIAL_DEBUG
  wifiSelfTest();
#endif

  gOnHueWait = []() { usbPoll(); };

  consoleLoadNvs();
  otaBootCheck();
  recipesLoad();
  hueLoadStore();
  channelsBegin();
  hueWorkerPublishCreds();
  hueWorkerBegin();
  consoleWorkerBegin();
  usbPoll();

  // Web Serial DTR-resets the C6; Scan/ping can arrive during boot. The join machine (wifiLoop)
  // starts after this and keeps its hands off while Improv joins or scans.
  usbPump(1000);

  channelsPrime();
  LOGLN("GPIO: kinds from console channels[] (defaults: boot push button, d0-d2 toggle switch, d3-d5 unused)");
}

static void huePairApplySync() {
  if (!gHuePairSync) {
    return;
  }
  gHuePairSync = false;
  if (recipesBindBridge(gHueBridgeId)) {
    gConsoleRegistered = false;
  }
  hueWorkerPublishCreds();
  gNeedConsoleSync = true;
}

// Someone pressed Restart in the console (restart_offer.h): once nothing is under way. The console
// task ended its poll and saved what it brought before it asked. Nothing is erased; the outputs of
// this board drive no light, so none changes.
static void restartTick(unsigned long now) {
  // A contact that stays closed longer than any gesture (a dim hold ends at 30 s) is a stuck button
  // or a lever wired as one: it does not hold the restart back. Except BOOT, a strapping pin.
  static const unsigned long kRestartStuckMs = 60000;
  static unsigned long inputsQuietAt = 0;
  if (!gInputsBusy) {
    inputsQuietAt = now;
  }
  const bool inputsQuiet = !gInputsBusy || (now - inputsQuietAt >= kRestartStuckMs && digitalRead(kChannels[0].gpio) == HIGH);
  const RestartAsk ask = restartAskGet();
  if (!ask.wanted) {
    return;
  }
  const bool idle = !gConsoleNetActive && inputsQuiet && hueWorkerIdle() && !huePairBusy() && !gHueRepairActive &&
                    !usbWifiBusy() && !gWifiMoving && !gWifiScanActive && !gWifiErasePending &&
                    gWifiJoin.state() == WifiJoin::ST_CONNECTED;
  if (!restartDue(ask, wifiApSnapshot().boot, idle)) {
    return;
  }
  LOGLN("console: restart asked, restarting");
  delay(50);
  ESP.restart();
}

void loop() {
  const unsigned long now = millis();
  usbPoll();
  huePairApplySync();
  // Pairing and HUECLR (in usbPoll) change the Bridge IP and key: hand the Hue worker and the
  // console task the new copy.
  hueWorkerPublishCreds();
  channelsPoll(now);
  const bool sta = ledPoll(now);
  // Which network, when to scan, move or restart: wifi_join.h (after channelsPoll, so an input
  // edge stops a scan in the same pass).
  wifiLoop(now, usbWifiBusy());
  restartTick(now);

  if (!sta) {
    gWifiWasUp = false;
    return;
  }

  if (usbWifiBusy()) {
    return;
  }

  if (!gWifiWasUp) {
    gWifiWasUp = true;
    if (gHueReady) {
      gNeedConsoleSync = true;
    } else if (!huePairBusy()) {
      afterWifiUp();
    }
  }
}
