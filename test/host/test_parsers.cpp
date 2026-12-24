// Host tests for the JSON helpers (json_util.h), the config-poll parsers (recipes.h), the
// update offer (ota_offer.h), the toggle switch's event rules (channel_input.h) and the Hue job
// queue rules (hue_jobs.h) and the Bridge subnet scan rules (hue_scan.h).
// Plain C++ against the stubs in test/host/stubs; no board. Run with test/host/run.sh.

#define LOG(...) ((void)0)
#define LOGS(s) ((void)0)
#define LOGLN(s) ((void)0)

#include "json_util.h"
#include "recipes.h"
#include "ota_offer.h"
#include "restart_offer.h"
#include "channel_input.h"
#include "hue_jobs.h"
#include "hue_scan.h"
#include "wifi_report.h"

#include <algorithm>
#include <string>
#include <vector>

static int gChecks = 0;
static int gFailures = 0;

#define CHECK(cond)                                                    \
  do {                                                                 \
    gChecks++;                                                         \
    if (!(cond)) {                                                     \
      gFailures++;                                                     \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
    }                                                                  \
  } while (0)

#define CHECK_STR(actual, expected)                                                        \
  do {                                                                                     \
    gChecks++;                                                                             \
    const std::string a_(actual);                                                          \
    const std::string e_(expected);                                                        \
    if (a_ != e_) {                                                                        \
      gFailures++;                                                                         \
      fprintf(stderr, "%s:%d: %s is \"%s\", expected \"%s\"\n", __FILE__, __LINE__, #actual, \
              a_.c_str(), e_.c_str());                                                     \
    }                                                                                      \
  } while (0)

// ---------------------------------------------------------------------------------------------
// json_util.h: field helpers

static void testGetString() {
  char out[32];
  CHECK(jsonGetString("{\"a\":\"x\",\"b\":\"yz\"}", "b", out, sizeof(out)));
  CHECK_STR(out, "yz");
  CHECK(jsonGetString("{\"a\": \n \"spaced\"}", "a", out, sizeof(out)));
  CHECK_STR(out, "spaced");
  CHECK(jsonGetString("{\"a\":\"q\\\"t\\\\b\\nc\"}", "a", out, sizeof(out)));
  CHECK_STR(out, "q\"t\\b\nc");
  CHECK(jsonGetString("{\"a\":\"\"}", "a", out, sizeof(out)));
  CHECK_STR(out, "");
  // Truncated to the buffer, still terminated.
  char small[4];
  CHECK(jsonGetString("{\"a\":\"abcdef\"}", "a", small, sizeof(small)));
  CHECK_STR(small, "abc");
  CHECK(!jsonGetString("{\"a\":\"x\"}", "missing", out, sizeof(out)));
  CHECK(!jsonGetString("{\"a\":12}", "a", out, sizeof(out)));
  CHECK(!jsonGetString("{\"a\":null}", "a", out, sizeof(out)));
  CHECK(!jsonGetString(nullptr, "a", out, sizeof(out)));
  CHECK(!jsonGetString("{\"a\":\"x\"}", "a", out, 1));
}

static void testGetInt() {
  CHECK(jsonGetInt("{\"rev\":42}", "rev", -1) == 42);
  CHECK(jsonGetInt("{\"rev\": 7,\"x\":1}", "rev", -1) == 7);
  CHECK(jsonGetInt("{\"rev\":-3}", "rev", 0) == -3);
  CHECK(jsonGetInt("{\"rev\":\"5\"}", "rev", -1) == -1);
  CHECK(jsonGetInt("{\"rev\":null}", "rev", -1) == -1);
  CHECK(jsonGetInt("{}", "rev", 9) == 9);
  CHECK(jsonGetInt(nullptr, "rev", 9) == 9);
}

static void testObjectStringAndHasKey() {
  char out[40];
  const char *j = "{\"id\":\"s1\",\"metadata\":{\"name\":\"Relax\"},\"group\": {\"rtype\":\"room\",\"rid\":\"r1\"}}";
  CHECK(jsonGetObjectString(j, "metadata", "name", out, sizeof(out)));
  CHECK_STR(out, "Relax");
  CHECK(jsonGetObjectString(j, "group", "rid", out, sizeof(out)));
  CHECK_STR(out, "r1");
  CHECK(!jsonGetObjectString(j, "id", "name", out, sizeof(out)));  // not an object
  CHECK(!jsonGetObjectString(j, "owner", "rid", out, sizeof(out)));
  CHECK(jsonHasKey(j, "metadata"));
  CHECK(!jsonHasKey(j, "meta"));
  CHECK(!jsonHasKey(nullptr, "id"));
}

static void testHueOnAndBrightness() {
  bool on = false;
  CHECK(jsonHueOn("{\"id\":\"l1\",\"on\":{\"on\":true},\"dimming\":{\"brightness\":50.5}}", &on));
  CHECK(on);
  CHECK(jsonHueOn("{\"on\" : { \"on\" : false }}", &on));
  CHECK(!on);
  CHECK(!jsonHueOn("{\"id\":\"l1\"}", &on));

  float bri = -1;
  CHECK(jsonHueBrightness("{\"dimming\":{\"brightness\":42.3,\"min_dim_level\":0.2}}", &bri));
  CHECK(bri > 42.2f && bri < 42.4f);
  // Only the first dimming object counts; powerup.dimming further down is not read.
  CHECK(!jsonHueBrightness("{\"dimming\":{\"min_dim_level\":1},\"powerup\":{\"dimming\":{\"brightness\":9}}}",
                           &bri));
  CHECK(!jsonHueBrightness("{\"on\":{\"on\":true}}", &bri));
}

static void testFindRidByRtype() {
  char out[40];
  const char *room =
      "{\"id\":\"room1\",\"services\":[{\"rid\":\"gl-1\",\"rtype\":\"grouped_light\"}],"
      "\"children\":[{\"rid\":\"dev-1\",\"rtype\":\"device\"}]}";
  CHECK(jsonFindRidByRtype(room, "grouped_light", out, sizeof(out)));
  CHECK_STR(out, "gl-1");
  CHECK(jsonFindRidByRtype(room, "device", out, sizeof(out)));
  CHECK_STR(out, "dev-1");
  CHECK(jsonFindRidByRtype("{\"services\":[{\"rid\":\"x\", \"rtype\": \"light\"}]}", "light", out,
                           sizeof(out)));
  CHECK_STR(out, "x");
  CHECK(!jsonFindRidByRtype(room, "light", out, sizeof(out)));
}

static void collectObjects(const char *obj, void *ctx) {
  static_cast<std::vector<std::string> *>(ctx)->push_back(obj);
}

static void testEachArrayObject() {
  std::vector<std::string> got;
  jsonEachArrayObject(
      "{\"items\":[{\"a\":{\"b\":1}}, {\"s\":\"has } and { and \\\" inside\"},{}],\"after\":[{\"no\":1}]}",
      "items", collectObjects, &got);
  CHECK(got.size() == 3);
  if (got.size() == 3) {
    CHECK_STR(got[0], "{\"a\":{\"b\":1}}");
    CHECK_STR(got[1], "{\"s\":\"has } and { and \\\" inside\"}");
    CHECK_STR(got[2], "{}");
  }
  got.clear();
  jsonEachArrayObject("{\"items\":[]}", "items", collectObjects, &got);
  CHECK(got.empty());
  jsonEachArrayObject("{\"other\":[{}]}", "items", collectObjects, &got);
  CHECK(got.empty());
}

static void testAppendEscapedRoundTrip() {
  const char *raw = "Living \"room\" \\ 1\n\ttab";
  String s = "{\"name\":";
  jsonAppendEscaped(s, raw);
  s += '}';
  char out[64];
  CHECK(jsonGetString(s.c_str(), "name", out, sizeof(out)));
  CHECK_STR(out, raw);
  // Other control characters are dropped.
  String c;
  jsonAppendEscaped(c, "a\x01" "b");
  CHECK_STR(c.c_str(), "\"ab\"");
  String n;
  jsonAppendEscaped(n, nullptr);
  CHECK_STR(n.c_str(), "\"\"");
}

// ---------------------------------------------------------------------------------------------
// json_util.h: JsonDataSink (streamed Clip v2 bodies)

struct SinkObj {
  std::string id;
  std::string name;
  std::string raw;
};

static void sinkCollect(const char *obj, void *ctx) {
  SinkObj o;
  char buf[96];
  if (jsonGetString(obj, "id", buf, sizeof(buf))) {
    o.id = buf;
  }
  if (jsonGetObjectString(obj, "metadata", "name", buf, sizeof(buf))) {
    o.name = buf;
  }
  o.raw = obj;
  static_cast<std::vector<SinkObj> *>(ctx)->push_back(o);
}

// Feeds body in pieces of `step` bytes (0 = one write, 1 = byte by byte through write(uint8_t)).
static std::vector<SinkObj> sinkRun(const std::string &body, size_t step, JsonDataSink *keep = nullptr) {
  std::vector<SinkObj> got;
  JsonDataSink local;
  JsonDataSink &sink = keep ? *keep : local;
  sink.onObject = sinkCollect;
  sink.ctx = &got;
  const uint8_t *p = reinterpret_cast<const uint8_t *>(body.data());
  if (step == 0) {
    sink.write(p, body.size());
  } else if (step == 1) {
    for (size_t i = 0; i < body.size(); i++) {
      sink.write(p[i]);
    }
  } else {
    for (size_t i = 0; i < body.size(); i += step) {
      sink.write(p + i, std::min(step, body.size() - i));
    }
  }
  return got;
}

// A Clip v2 scene action entry, ~200 bytes.
static std::string sceneAction(int i) {
  char buf[256];
  snprintf(buf, sizeof(buf),
           "{\"target\":{\"rid\":\"%08d-0000-4000-8000-000000000000\",\"rtype\":\"light\"},"
           "\"action\":{\"on\":{\"on\":true},\"dimming\":{\"brightness\":%d.0},"
           "\"color\":{\"xy\":{\"x\":0.4573,\"y\":0.41}},\"note\":\"} ] { \\\" \"}}",
           i, i % 100);
  return buf;
}

static void testSinkBasic() {
  const std::string body =
      "{\"errors\":[],\"data\":[{\"id\":\"a\",\"metadata\":{\"name\":\"One\"}},"
      "{\"id\":\"b\",\"metadata\":{\"name\":\"Two, {braces}\"}}]}";
  for (size_t step : {0, 1, 3, 7}) {
    JsonDataSink sink;
    const std::vector<SinkObj> got = sinkRun(body, step, &sink);
    CHECK(got.size() == 2);
    CHECK(sink.objects == 2);
    CHECK(!sink.overflow);
    if (got.size() == 2) {
      CHECK_STR(got[0].id, "a");
      CHECK_STR(got[0].name, "One");
      CHECK_STR(got[1].id, "b");
      CHECK_STR(got[1].name, "Two, {braces}");
    }
  }
  // Pretty-printed, with whitespace around the colon and between objects.
  const std::string pretty = "{\n  \"errors\": [],\n  \"data\" : [\n    { \"id\": \"p\" } ,\n    { \"id\": \"q\" }\n  ]\n}";
  const std::vector<SinkObj> got = sinkRun(pretty, 0);
  CHECK(got.size() == 2);
  if (got.size() == 2) {
    CHECK_STR(got[0].id, "p");
    CHECK_STR(got[1].id, "q");
  }
  // No data array, or an empty one: nothing.
  CHECK(sinkRun("{\"errors\":[{\"description\":\"unauthorized user\"}]}", 0).empty());
  CHECK(sinkRun("{\"errors\":[],\"data\":[]}", 0).empty());
}

static void testSinkSceneWithHugeActions() {
  // A scene whose actions alone are larger than the object buffer.
  std::string actions = "[";
  int n = 0;
  while (actions.size() < JsonDataSink::kMaxObj + 4096) {
    if (n) {
      actions += ',';
    }
    actions += sceneAction(n++);
  }
  actions += ']';
  CHECK(actions.size() > JsonDataSink::kMaxObj);

  const std::string body = "{\"errors\":[],\"data\":[{\"id\":\"scene-big\",\"type\":\"scene\",\"actions\":" + actions +
                           ",\"metadata\":{\"name\":\"Big scene\"},\"group\":{\"rid\":\"room-1\",\"rtype\":\"room\"}},"
                           "{\"id\":\"scene-small\",\"actions\":[" + sceneAction(1) +
                           "],\"metadata\":{\"name\":\"Small\"}}]}";
  for (size_t step : {0, 1, 512}) {
    JsonDataSink sink;
    const std::vector<SinkObj> got = sinkRun(body, step, &sink);
    CHECK(got.size() == 2);
    CHECK(sink.objects == 2);
    CHECK(!sink.overflow);
    if (got.size() == 2) {
      CHECK_STR(got[0].id, "scene-big");
      CHECK_STR(got[0].name, "Big scene");
      // actions is replaced by an empty array; the fields after it are kept.
      CHECK(got[0].raw.find("\"actions\":[]") != std::string::npos);
      CHECK(got[0].raw.size() < 200);
      char rid[40];
      CHECK(jsonGetObjectString(got[0].raw.c_str(), "group", "rid", rid, sizeof(rid)));
      CHECK_STR(rid, "room-1");
      CHECK_STR(got[1].id, "scene-small");
      CHECK_STR(got[1].name, "Small");
    }
  }
}

static void testSinkActionsPrimitive() {
  // actions as a scalar, at the end of the object and before another key.
  const std::string body =
      "{\"data\":[{\"id\":\"n\",\"actions\":null},{\"id\":\"s\",\"actions\": \"x,}\\\"]\",\"metadata\":{\"name\":\"S\"}},"
      "{\"id\":\"k\",\"actions\":7}]}";
  for (size_t step : {0, 1}) {
    const std::vector<SinkObj> got = sinkRun(body, step);
    CHECK(got.size() == 3);
    if (got.size() == 3) {
      CHECK_STR(got[0].id, "n");
      CHECK_STR(got[1].id, "s");
      CHECK_STR(got[1].name, "S");
      CHECK_STR(got[2].id, "k");
    }
  }
}

static void testSinkOversizedObjectDropped() {
  // An object over kMaxObj with no actions to skip is dropped; the next one still arrives.
  const std::string filler(JsonDataSink::kMaxObj + 100, 'x');
  const std::string body = "{\"data\":[{\"id\":\"huge\",\"blob\":\"" + filler + "\"},{\"id\":\"after\"}]}";
  JsonDataSink sink;
  const std::vector<SinkObj> got = sinkRun(body, 0, &sink);
  CHECK(got.size() == 1);
  CHECK(sink.objects == 1);
  if (got.size() == 1) {
    CHECK_STR(got[0].id, "after");
  }
  // The flag outlives the dropped object, so the caller can log it after the stream.
  CHECK(sink.overflow);
  CHECK(sink.dropped == 1);
}

static void testSinkOverflowCountsEachDrop() {
  const std::string filler(JsonDataSink::kMaxObj + 1, 'x');
  const std::string huge = "{\"id\":\"huge\",\"blob\":\"" + filler + "\"}";
  const std::string body = "{\"data\":[" + huge + ",{\"id\":\"a\"}," + huge + "," + huge + ",{\"id\":\"b\"}]}";
  for (size_t step : {size_t(1), size_t(4096)}) {
    JsonDataSink sink;
    const std::vector<SinkObj> got = sinkRun(body, step, &sink);
    CHECK(got.size() == 2);
    CHECK(sink.objects == 2);
    CHECK(sink.overflow);
    CHECK(sink.dropped == 3);
  }
  // Nothing dropped: no flag.
  JsonDataSink sink;
  sinkRun("{\"data\":[{\"id\":\"a\"},{\"id\":\"b\"}]}", 0, &sink);
  CHECK(sink.objects == 2);
  CHECK(!sink.overflow);
  CHECK(sink.dropped == 0);
}

// A body cut short hands over whole objects, so only the end of data[] says the list is complete
// (snapshot.h refuses it otherwise: the console would lose the lights that did not arrive).
static void testSinkCutBody() {
  const std::string body =
      "{\"errors\":[],\"data\":[{\"id\":\"a\",\"metadata\":{\"name\":\"One ] }\"}},{\"id\":\"b\",\"n\":[1,[2]]}]}";
  const size_t end = body.size() - 1;  // up to and with the ']' that ends data[]
  for (size_t cut = 0; cut <= body.size(); cut++) {
    for (size_t step : {size_t(1), size_t(16)}) {
      JsonDataSink sink;
      sinkRun(body.substr(0, cut), step, &sink);
      CHECK(sink.complete() == (cut >= end));
      CHECK(!sink.complete() || sink.objects == 2);
    }
  }
  // Many lights, with and without the last one.
  std::string many = "{\"data\":[";
  for (int i = 0; i < 300; i++) many += (i ? ",{\"id\":\"l" : "{\"id\":\"l") + std::to_string(i) + "\"}";
  JsonDataSink all;
  sinkRun(many + "]}", 512, &all);
  CHECK(all.complete() && all.objects == 300);
  JsonDataSink part;
  sinkRun(many, 512, &part);
  CHECK(!part.complete() && part.objects == 300);
  // An empty list is complete; an answer without one, or nothing at all, is not. Neither is one whose
  // actions are cut inside.
  for (const auto &c : std::vector<std::pair<std::string, bool>>{{"{\"errors\":[],\"data\":[]}", true},
                                                                  {"{\"errors\":[{\"description\":\"x\"}]}", false},
                                                                  {"", false},
                                                                  {"{\"data\":[{\"id\":\"s\",\"actions\":[{\"a\":[1]}", false}}) {
    JsonDataSink s;
    sinkRun(c.first, 1, &s);
    CHECK(s.complete() == c.second);
  }
}

// ---------------------------------------------------------------------------------------------
// restart_offer.h: the console's Restart (contract #125)

static void testRestartParse() {
  const uint32_t boot = 0x9f2c01abu;
  CHECK(restartParse("{\"rev\":3,\"restart\":{\"boot\":\"9f2c01ab\"},\"recipes\":[]}", boot));
  CHECK(restartParse("{\"rev\":3,\"restart\": {\n \"boot\":\"9f2c01ab\" }}", boot));
  CHECK(restartParse("{\"restart\":{\"boot\":\"0000000a\"}}", 10));
  // Another start's number, or none.
  CHECK(!restartParse("{\"restart\":{\"boot\":\"9f2c01ac\"}}", boot));
  CHECK(!restartParse("{\"restart\":{\"boot\":\"9f2c01ab\"}}", 0x11111111u));
  CHECK(!restartParse("{\"rev\":3,\"recipes\":[]}", boot));
  CHECK(!restartParse(nullptr, boot));
  CHECK(!restartParse("", boot));
  // Malformed.
  for (const char *b : {"null", "true", "\"9f2c01ab\"", "{}", "[]", "{\"boot\":null}", "{\"boot\":2670461355}", "{\"boot\":\"\"}",
                        "{\"boot\":\"9F2C01AB\"}", "{\"boot\":\"9f2c01ab0\"}", "{\"boot\":\"09f2c01ab\"}",
                        "{\"boot\":\"9f2c01a\"}", "{\"boot\":\"9f2c01ab"}) {
    CHECK(!restartParse((std::string("{\"restart\":") + b + "}").c_str(), boot));
  }
  const std::string pad(200, 'x');
  CHECK(!restartParse(("{\"restart\":{\"pad\":\"" + pad + "\",\"boot\":\"9f2c01ab\"}}").c_str(), boot));
  // Next to an offer, in either order.
  const std::string ota = "\"ota\":" + std::string("{\"version\":\"0.13.0\",\"url\":\"/f\",\"size\":5}");
  CHECK(restartParse(("{" + ota + ",\"restart\":{\"boot\":\"9f2c01ab\"}}").c_str(), boot));
  CHECK(restartParse(("{\"restart\":{\"boot\":\"9f2c01ab\"}," + ota + "}").c_str(), boot));
}

static void testRestartOnce() {
  const std::string answer = "{\"restart\":{\"boot\":\"00000007\"}}";
  const RestartAsk ask = restartAfterPoll(restartParse(answer.c_str(), 7), 7, false);
  CHECK(!restartDue(ask, 7, false));  // busy: later
  CHECK(restartDue(ask, 7, true));
  // It restarted (or HUECLR ran): another number. The old ask and a repeated answer do nothing.
  CHECK(!restartDue(ask, 8, true));
  CHECK(!restartDue(restartAfterPoll(restartParse(answer.c_str(), 8), 8, false), 8, true));
  // Cancelled: the next answer has none.
  CHECK(!restartDue(restartAfterPoll(false, 7, false), 7, true));
}

static void testRestartWithOta() {
  const uint32_t hour = 3600000;
  struct Case {
    const char *blocked;
    const char *failed;
    uint32_t since;
    OtaGo go;
  };
  for (const Case &c : {Case{"", "", 0, OTA_GO}, Case{"", "0.13.0", hour, OTA_GO}, Case{"0.12.9", "0.12.9", 5, OTA_GO},
                        Case{"", "0.13.0", hour - 1, OTA_GO_WAIT}, Case{"0.13.0", "0.13.0", 5, OTA_GO_BLOCKED},
                        Case{"0.13.0", "0.13.0", 9 * hour, OTA_GO_BLOCKED}}) {
    const OtaGo go = otaGo("0.13.0", "0.12.0", c.blocked, c.failed, c.since, hour);
    CHECK(go == c.go);
    // The update that starts wins; one held back does not keep the switch from restarting.
    CHECK(restartDue(restartAfterPoll(true, 7, go == OTA_GO), 7, true) == (go != OTA_GO));
  }
  CHECK(otaGo("0.12.0", "0.12.0", "", "", 0, hour) == OTA_GO_SAME);
}

// ---------------------------------------------------------------------------------------------
// ota_offer.h: the `ota` block of a 200 config body

static const char *kSha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

static std::string otaBlock(const std::string &version, const std::string &url, const std::string &sha,
                            const std::string &size) {
  return "{\"version\":\"" + version + "\",\"url\":\"" + url + "\",\"sha256\":\"" + sha + "\",\"size\":" + size +
         "}";
}

static std::string otaBody(const std::string &block) { return "{\"rev\":3,\"ota\":" + block + ",\"recipes\":[]}"; }

// Parses `body`; an earlier valid offer must not survive a bad one.
static bool otaParses(const std::string &body) {
  gOtaOfferValid = true;
  otaParseOffer(body.c_str());
  return gOtaOfferValid;
}

static void testOtaOfferValid() {
  const std::string block = otaBlock("0.8.0", "/firmware/simple/0.8.0/firmware.bin", kSha, "1234567");
  CHECK(otaParses(otaBody(block)));
  CHECK_STR(gOtaOffer.version, "0.8.0");
  CHECK_STR(gOtaOffer.url, "/firmware/simple/0.8.0/firmware.bin");
  CHECK_STR(gOtaOffer.sha256, kSha);
  CHECK(gOtaOffer.size == 1234567u);
  // Fields in another order, with spaces and newlines around the object and inside it.
  CHECK(otaParses("{\"rev\":3,\"ota\": \r\n\t{ \"size\": 42,\n \"sha256\": \"" + std::string(kSha) +
                  "\", \"url\": \"/f.bin\", \"version\": \"10.20.30\" }\n}"));
  CHECK_STR(gOtaOffer.version, "10.20.30");
  CHECK_STR(gOtaOffer.url, "/f.bin");
  CHECK(gOtaOffer.size == 42u);
  // The last field of the body.
  CHECK(otaParses("{\"rev\":3,\"ota\":" + block + "}"));
}

static void testOtaOfferAbsent() {
  CHECK(!otaParses("{\"rev\":3,\"recipes\":[]}"));
  CHECK(!otaParses(otaBody("null")));
  CHECK(!otaParses(otaBody("\"0.8.0\"")));
  CHECK(!otaParses(""));
  gOtaOfferValid = true;
  otaParseOffer(nullptr);
  CHECK(!gOtaOfferValid);
}

static void testOtaOfferBadVersion() {
  const std::string url = "/firmware/simple/x/firmware.bin";
  CHECK(!otaParses(otaBody(otaBlock("", url, kSha, "100"))));
  CHECK(!otaParses(otaBody(otaBlock("0.8", url, kSha, "100"))));
  CHECK(!otaParses(otaBody(otaBlock("0.8.0.1", url, kSha, "100"))));
  CHECK(!otaParses(otaBody(otaBlock("v0.8.0", url, kSha, "100"))));
  CHECK(!otaParses(otaBody(otaBlock("0.8.0-rc1", url, kSha, "100"))));
  CHECK(!otaParses(otaBody("{\"version\":80,\"url\":\"" + url + "\",\"sha256\":\"" + kSha + "\",\"size\":100}")));
  CHECK(!otaParses(otaBody("{\"url\":\"" + url + "\",\"sha256\":\"" + kSha + "\",\"size\":100}")));
}

static void testOtaOfferBadSha() {
  const std::string url = "/f.bin";
  const std::string sha(kSha);
  CHECK(!otaParses(otaBody(otaBlock("0.8.0", url, sha.substr(0, 63), "100"))));   // 63 chars
  // Longer strings are cut to their buffer (64 hex chars here) before the check; a wrong hash
  // then fails the download's sha256 check, so this is accepted.
  CHECK(otaParses(otaBody(otaBlock("0.8.0", url, sha + "0", "100"))));
  CHECK_STR(gOtaOffer.sha256, kSha);
  CHECK(!otaParses(otaBody(otaBlock("0.8.0", url, "ABCDEF" + sha.substr(6), "100"))));  // uppercase
  CHECK(!otaParses(otaBody(otaBlock("0.8.0", url, "g" + sha.substr(1), "100"))));       // not hex
  CHECK(!otaParses(otaBody(otaBlock("0.8.0", url, "", "100"))));
  CHECK(!otaParses(otaBody("{\"version\":\"0.8.0\",\"url\":\"/f.bin\",\"size\":100}")));
}

static void testOtaOfferUrl() {
  // Only a path on the console the board already talks to; never an absolute URL.
  CHECK(otaParses(otaBody(otaBlock("0.8.0", "/f.bin", kSha, "100"))));
  CHECK(!otaParses(otaBody(otaBlock("0.8.0", "https://evil.example/f.bin", kSha, "100"))));
  CHECK(!otaParses(otaBody(otaBlock("0.8.0", "firmware.bin", kSha, "100"))));
  CHECK(!otaParses(otaBody(otaBlock("0.8.0", "", kSha, "100"))));
  CHECK(!otaParses(otaBody("{\"version\":\"0.8.0\",\"sha256\":\"" + std::string(kSha) + "\",\"size\":100}")));
}

static void testOtaOfferSizeLimits() {
  const std::string url = "/f.bin";
  CHECK(!otaParses(otaBody(otaBlock("0.8.0", url, kSha, "0"))));
  CHECK(!otaParses(otaBody(otaBlock("0.8.0", url, kSha, "-5"))));
  CHECK(!otaParses(otaBody(otaBlock("0.8.0", url, kSha, "\"100\""))));
  CHECK(!otaParses(otaBody(otaBlock("0.8.0", url, kSha, "null"))));
  CHECK(!otaParses(otaBody("{\"version\":\"0.8.0\",\"url\":\"/f.bin\",\"sha256\":\"" + std::string(kSha) + "\"}")));
  CHECK(otaParses(otaBody(otaBlock("0.8.0", url, kSha, "1"))));
  CHECK(gOtaOffer.size == 1u);
  CHECK(otaParses(otaBody(otaBlock("0.8.0", url, kSha, "1966080"))));  // the whole app slot
  CHECK(gOtaOffer.size == 1966080u);

  // The block, from '{' to the first '}', is at most 401 bytes (the '}' at most 400 bytes after
  // the '{'). Padding sits in the url.
  const std::string base = otaBlock("0.8.0", "/", kSha, "100");
  const std::string fits = otaBlock("0.8.0", "/" + std::string(401 - base.size(), 'a'), kSha, "100");
  CHECK(fits.size() == 401);
  // A url over 127 chars is cut to its buffer, like the sha above; the download then fails.
  CHECK(otaParses(otaBody(fits)));
  CHECK(strlen(gOtaOffer.url) == sizeof(gOtaOffer.url) - 1);
  const std::string over = otaBlock("0.8.0", "/" + std::string(402 - base.size(), 'a'), kSha, "100");
  CHECK(over.size() == 402);
  CHECK(!otaParses(otaBody(over)));
  // No closing brace at all.
  CHECK(!otaParses("{\"rev\":3,\"ota\":{\"version\":\"0.8.0\""));
}

// TIN-1536 item 9: a body cut short (a timeout mid-body: HTTPClient::getString returns what
// arrived) carries no offer, wherever the cut falls, even when the `ota` block itself is whole.
static void testOtaOfferCutBody() {
  const std::string block = otaBlock("0.8.0", "/firmware/simple/0.8.0/firmware.bin", kSha, "1234567");
  const std::string full = otaBody(block);
  CHECK(otaParses(full));
  const size_t blockEnd = full.find(block) + block.size();
  bool any = false;
  for (size_t cut = 0; cut < full.size(); cut++) {
    any = any || otaParses(full.substr(0, cut));
  }
  CHECK(!any);
  CHECK(!otaParses(full.substr(0, blockEnd)));  // cut right after the block, inside the body
  CHECK(!otaParses(full.substr(0, blockEnd - 10)));  // cut inside `ota`
  CHECK(!otaParses(""));
  CHECK(!otaParses(full + "x"));  // trailing junk: not one object either
}

// ---------------------------------------------------------------------------------------------
// recipes.h: GET /api/device/config body

static const char *kConfigBody =
    "{\"rev\":12,\"ota\":null,"
    "\"channels\":[{\"id\":\"boot\",\"kind\":\"momentary\"},{\"id\":\"d0\",\"kind\":\"maintained\"},"
    "{\"id\":\"d1\",\"kind\":\"sideways\"},{\"kind\":\"momentary\"}],"
    "\"recipes\":["
    // 0: light on
    "{\"channelId\":\"d0\",\"event\":\"on\",\"action\":\"on\",\"target\":{\"rtype\":\"light\",\"rid\":\"L1\"}},"
    // 1: grouped_light off, with a name the firmware ignores
    "{\"channelId\":\"d0\",\"event\":\"off\",\"action\":\"off\",\"target\":{\"rtype\":\"grouped_light\",\"rid\":\"G1\",\"name\":\"Kitchen\"}},"
    // 2: scene list, one non-scene target skipped
    "{\"channelId\":\"boot\",\"event\":\"short\",\"action\":\"recall_scene\",\"targets\":["
    "{\"rtype\":\"scene\",\"rid\":\"S1\",\"name\":\"Read\"},{\"rtype\":\"light\",\"rid\":\"L9\"},{\"rtype\":\"scene\",\"rid\":\"S2\"}]},"
    // 3: the old single scene target
    "{\"channelId\":\"d1\",\"event\":\"double_click\",\"action\":\"recall_scene\",\"target\":{\"rtype\":\"scene\",\"rid\":\"S3\"}},"
    // 4: dim on hold
    "{\"channelId\":\"boot\",\"event\":\"hold\",\"action\":\"dim\",\"target\":{\"rtype\":\"grouped_light\",\"rid\":\"G2\"}},"
    // rejected: dim on short, unknown event, unknown action, scene rtype for on, no target, no channel
    "{\"channelId\":\"d2\",\"event\":\"short\",\"action\":\"dim\",\"target\":{\"rtype\":\"light\",\"rid\":\"L2\"}},"
    "{\"channelId\":\"d2\",\"event\":\"triple\",\"action\":\"on\",\"target\":{\"rtype\":\"light\",\"rid\":\"L2\"}},"
    "{\"channelId\":\"d2\",\"event\":\"on\",\"action\":\"blink\",\"target\":{\"rtype\":\"light\",\"rid\":\"L2\"}},"
    "{\"channelId\":\"d2\",\"event\":\"on\",\"action\":\"on\",\"target\":{\"rtype\":\"scene\",\"rid\":\"S4\"}},"
    "{\"channelId\":\"d2\",\"event\":\"on\",\"action\":\"toggle\"},"
    "{\"event\":\"on\",\"action\":\"on\",\"target\":{\"rtype\":\"light\",\"rid\":\"L2\"}},"
    // 5: toggle, spaced out
    "{ \"channelId\": \"d2\", \"event\": \"on\", \"action\": \"toggle\", \"target\": { \"rtype\": \"light\", \"rid\": \"L3\" } }"
    "]}";

static void testParseConfig() {
  uint32_t rev = 0;
  CHECK(recipesParseConfig(kConfigBody, &rev));
  CHECK(rev == 12);
  const RecipeConfig &c = gRecipeStage;
  CHECK(c.fromConsole);
  CHECK(c.channelCount == 2);
  if (c.channelCount == 2) {
    CHECK_STR(c.channels[0].id, "boot");
    CHECK(c.channels[0].kind == CHK_MOMENTARY);
    CHECK_STR(c.channels[1].id, "d0");
    CHECK(c.channels[1].kind == CHK_MAINTAINED);
  }
  CHECK(c.recipeCount == 6);
  if (c.recipeCount != 6) {
    return;
  }
  CHECK_STR(c.recipes[0].channelId, "d0");
  CHECK_STR(c.recipes[0].event, "on");
  CHECK_STR(c.recipes[0].action, "on");
  CHECK_STR(c.recipes[0].rtype, "light");
  CHECK_STR(c.recipes[0].rid, "L1");
  CHECK(c.recipes[0].sceneCount == 0);

  CHECK_STR(c.recipes[1].rtype, "grouped_light");
  CHECK_STR(c.recipes[1].rid, "G1");

  CHECK_STR(c.recipes[2].action, "recall_scene");
  CHECK(c.recipes[2].sceneCount == 2);
  CHECK_STR(c.recipes[2].scenes[0], "S1");
  CHECK_STR(c.recipes[2].scenes[1], "S2");

  CHECK_STR(c.recipes[3].event, "double_click");
  CHECK(c.recipes[3].sceneCount == 1);
  CHECK_STR(c.recipes[3].scenes[0], "S3");

  CHECK_STR(c.recipes[4].event, "hold");
  CHECK_STR(c.recipes[4].action, "dim");
  CHECK_STR(c.recipes[4].rid, "G2");

  CHECK_STR(c.recipes[5].channelId, "d2");
  CHECK_STR(c.recipes[5].action, "toggle");
  CHECK_STR(c.recipes[5].rid, "L3");
}

static void testParseConfigRejects() {
  uint32_t rev = 99;
  CHECK(!recipesParseConfig("{\"recipes\":[]}", &rev));
  CHECK(!recipesParseConfig("{\"rev\":3}", &rev));
  CHECK(!recipesParseConfig("{\"rev\":-1,\"recipes\":[]}", &rev));
  CHECK(!recipesParseConfig("{\"rev\":\"3\",\"recipes\":[]}", &rev));
  CHECK(!recipesParseConfig(nullptr, &rev));
  CHECK(rev == 99);
  // An empty config is valid: it clears the recipes.
  CHECK(recipesParseConfig("{\"rev\":0,\"recipes\":[],\"channels\":[]}", &rev));
  CHECK(rev == 0);
  CHECK(gRecipeStage.recipeCount == 0);
  CHECK(gRecipeStage.fromConsole);
}

// TIN-1536 item 9: a cut-short config body is refused whole, wherever the cut falls (inside a
// recipe, between recipes, after the list), so no recipe set is applied with some missing.
static void testParseConfigCutBody() {
  const std::string full = kConfigBody;
  uint32_t rev = 0;
  CHECK(recipesParseConfig(full.c_str(), &rev));
  bool any = false;
  for (size_t cut = 0; cut < full.size(); cut++) {
    rev = 77;
    const bool ok = recipesParseConfig(full.substr(0, cut).c_str(), &rev);
    any = any || ok || rev != 77;
  }
  CHECK(!any);
  const size_t inRecipes = full.find("\"recipes\":[") + 40;
  CHECK(!recipesParseConfig(full.substr(0, inRecipes).c_str(), &rev));
  CHECK(!recipesParseConfig(full.substr(0, full.size() - 1).c_str(), &rev));  // only the last `}` missing
  CHECK(!recipesParseConfig("", &rev));
}

static void testParseOldPayload() {
  // No channels[]: the old payload, compiled defaults for every pin.
  uint32_t rev = 0;
  CHECK(recipesParseConfig(
      "{\"rev\":4,\"recipes\":[{\"channelId\":\"d0\",\"event\":\"on\",\"action\":\"on\","
      "\"target\":{\"rtype\":\"light\",\"rid\":\"L1\"}}]}",
      &rev));
  CHECK(rev == 4);
  CHECK(!gRecipeStage.fromConsole);
  CHECK(gRecipeStage.channelCount == 0);
  CHECK(gRecipeStage.recipeCount == 1);
}

static void testParseLimits() {
  // More than kMaxSceneTargets scenes: the first 8 are kept.
  std::string body = "{\"rev\":1,\"recipes\":[{\"channelId\":\"d0\",\"event\":\"on\",\"action\":\"recall_scene\",\"targets\":[";
  for (int i = 0; i < 11; i++) {
    body += (i ? "," : "");
    body += "{\"rtype\":\"scene\",\"rid\":\"S" + std::to_string(i) + "\"}";
  }
  body += "]}";
  // Then more recipes than kMaxRecipes: the rest are dropped.
  for (int i = 0; i < kMaxRecipes + 5; i++) {
    body += ",{\"channelId\":\"d1\",\"event\":\"on\",\"action\":\"on\",\"target\":{\"rtype\":\"light\",\"rid\":\"R" +
            std::to_string(i) + "\"}}";
  }
  body += "]}";
  uint32_t rev = 0;
  CHECK(recipesParseConfig(body.c_str(), &rev));
  CHECK(gRecipeStage.recipeCount == kMaxRecipes);
  CHECK(gRecipeStage.recipes[0].sceneCount == kMaxSceneTargets);
  CHECK_STR(gRecipeStage.recipes[0].scenes[7], "S7");
  CHECK_STR(gRecipeStage.recipes[kMaxRecipes - 1].rid, "R19");

  // Channel settings are capped at kMaxChannelSettings.
  std::string ch = "{\"channels\":[";
  for (int i = 0; i < kMaxChannelSettings + 3; i++) {
    ch += (i ? "," : "");
    ch += "{\"id\":\"c" + std::to_string(i) + "\",\"kind\":\"momentary\"}";
  }
  ch += "],\"recipes\":[]}";
  RecipeConfig cfg;
  recipesParseInto(ch.c_str(), &cfg);
  CHECK(cfg.channelCount == kMaxChannelSettings);

  // A rid longer than the field is cut, not overrun.
  const std::string longRid(80, 'z');
  recipesParseInto(("{\"recipes\":[{\"channelId\":\"d0\",\"event\":\"on\",\"action\":\"on\",\"target\":{\"rtype\":\"light\",\"rid\":\"" +
                    longRid + "\"}}]}")
                       .c_str(),
                   &cfg);
  CHECK(cfg.recipeCount == 1);
  CHECK(strlen(cfg.recipes[0].rid) == sizeof(cfg.recipes[0].rid) - 1);
}

// The NVS blob per channel (recipesChannelJson) parses back to the same recipes and settings.
static void testChannelBlobRoundTrip() {
  uint32_t rev = 0;
  CHECK(recipesParseConfig(kConfigBody, &rev));
  const RecipeConfig original = gRecipeStage;
  recipesApply(original);

  RecipeConfig back;
  memset(&back, 0, sizeof(back));
  back.fromConsole = true;
  const char *ids[] = {"boot", "d0", "d1", "d2"};
  for (const char *id : ids) {
    const String blob = recipesChannelJson(id);
    uint8_t before = back.recipeCount;
    jsonEachArrayObject(blob.c_str(), "channels", channelSettingParseOne, &back);
    jsonEachArrayObject(blob.c_str(), "recipes", recipesParseOne, &back);
    int n = jsonGetInt(blob.c_str(), "n", -1);
    CHECK(n == back.recipeCount - before);
  }
  CHECK(back.recipeCount == original.recipeCount);
  CHECK(back.channelCount == original.channelCount);
  for (uint8_t i = 0; i < back.recipeCount; i++) {
    // Order is per channel in the blobs; find each original recipe.
    const HueRecipe &o = original.recipes[i];
    bool found = false;
    for (uint8_t k = 0; k < back.recipeCount && !found; k++) {
      const HueRecipe &b = back.recipes[k];
      found = strcmp(o.channelId, b.channelId) == 0 && strcmp(o.event, b.event) == 0 &&
              strcmp(o.action, b.action) == 0 && strcmp(o.rtype, b.rtype) == 0 && strcmp(o.rid, b.rid) == 0 &&
              o.sceneCount == b.sceneCount && memcmp(o.scenes, b.scenes, sizeof(o.scenes)) == 0;
    }
    CHECK(found);
  }
  const HueRecipe *r = recipesFind("boot", "short");
  CHECK(r && r->sceneCount == 2);
  CHECK(recipesFind("boot", "on") == nullptr);
  CHECK(recipesChannelKind("d0") == CHK_MAINTAINED);
  CHECK(recipesChannelKind("d5") == CHK_NONE);
}

// Toggle switch flip setting: "toggle" on a maintained channel only; absent or unknown = set.
static void testParseFlip() {
  uint32_t rev = 0;
  CHECK(recipesParseConfig(
      "{\"rev\":5,\"channels\":["
      "{\"id\":\"d0\",\"kind\":\"maintained\",\"flip\":\"toggle\",\"group\":{\"rtype\":\"room\",\"rid\":\"r1\"}},"
      "{\"id\":\"d1\",\"kind\":\"maintained\",\"flip\":\"set\"},"
      "{\"id\":\"d2\",\"kind\":\"maintained\"},"
      "{\"id\":\"d3\",\"kind\":\"maintained\",\"flip\":\"sideways\"},"
      "{\"id\":\"d4\",\"kind\":\"momentary\",\"flip\":\"toggle\"},"
      "{\"id\":\"d5\",\"kind\":\"maintained\",\"flip\":true}],"
      "\"recipes\":["
      "{\"channelId\":\"d0\",\"event\":\"on\",\"action\":\"toggle\",\"target\":{\"rtype\":\"grouped_light\",\"rid\":\"G1\"}},"
      "{\"channelId\":\"d0\",\"event\":\"off\",\"action\":\"toggle\",\"target\":{\"rtype\":\"grouped_light\",\"rid\":\"G1\"}}]}",
      &rev));
  const RecipeConfig &c = gRecipeStage;
  CHECK(c.channelCount == 6);
  if (c.channelCount != 6) {
    return;
  }
  CHECK(c.channels[0].flip == CHF_TOGGLE);
  CHECK(c.channels[1].flip == CHF_SET);
  CHECK(c.channels[2].flip == CHF_SET);
  CHECK(c.channels[3].flip == CHF_SET);
  CHECK(c.channels[4].kind == CHK_MOMENTARY);
  CHECK(c.channels[4].flip == CHF_SET);
  CHECK(c.channels[5].flip == CHF_SET);
  CHECK(c.recipeCount == 2);

  // The NVS blob keeps the flip, and writes it only in toggle mode.
  const RecipeConfig original = gRecipeStage;
  recipesApply(original);
  CHECK(recipesChannelFlip("d0") == CHF_TOGGLE);
  CHECK(recipesChannelFlip("d2") == CHF_SET);
  CHECK(recipesChannelFlip("boot") == CHF_SET);
  const String blob0 = recipesChannelJson("d0");
  const String blob2 = recipesChannelJson("d2");
  CHECK(strstr(blob0.c_str(), "\"flip\":\"toggle\"") != nullptr);
  CHECK(strstr(blob2.c_str(), "flip") == nullptr);
  RecipeConfig back;
  memset(&back, 0, sizeof(back));
  back.fromConsole = true;
  jsonEachArrayObject(blob0.c_str(), "channels", channelSettingParseOne, &back);
  jsonEachArrayObject(blob2.c_str(), "channels", channelSettingParseOne, &back);
  CHECK(back.channelCount == 2);
  CHECK(back.channels[0].flip == CHF_TOGGLE);
  CHECK(back.channels[1].flip == CHF_SET);
}

// ---------------------------------------------------------------------------------------------
// channel_input.h: toggle switch events

struct PostedEvent {
  unsigned long atMs;
  uint8_t event;
  uint8_t flags;
};

// One toggle switch, primed at startReading (as at boot: nothing posted), driven through a pin
// trace. hold() keeps the pin at `reading` for forMs, polled every ms.
struct LeverSim {
  ChannelRuntime st;
  unsigned long now = 1000;
  bool flipToggle;
  bool hasDouble;
  std::vector<PostedEvent> posted;

  LeverSim(int startReading, bool toggle, bool dbl) : flipToggle(toggle), hasDouble(dbl) {
    memset(&st, 0, sizeof(st));
    st.lastReading = startReading;
    st.stable = startReading;
    st.lastChangeMs = now;
    st.primed = true;
  }
  void hold(int reading, unsigned long forMs) {
    for (unsigned long t = 0; t < forMs; t++, now++) {
      uint8_t ev = 0xff;
      uint8_t fl = 0xff;
      if (channelMaintainedStep(st, reading, now, flipToggle, hasDouble, &ev, &fl)) {
        posted.push_back({now, ev, fl});
      }
    }
  }
  bool is(size_t k, uint8_t ev, uint8_t fl) const {
    return k < posted.size() && posted[k].event == ev && posted[k].flags == fl;
  }
};

static const uint8_t kToggleFlags = HJF_TOGGLE | HJF_MAY_EXPIRE;

// Flip set: unchanged from 0.7.x.
static void testLeverSetMode() {
  LeverSim s(HIGH, false, true);
  s.hold(HIGH, 1000);  // primed: no event at startup
  CHECK(s.posted.empty());
  s.hold(LOW, 100);  // closed: on, after the debounce
  CHECK(s.posted.size() == 1 && s.is(0, HJ_ON, 0));
  s.hold(HIGH, 300);  // opened: off waits for the window
  CHECK(s.posted.size() == 1);
  s.hold(HIGH, 300);
  CHECK(s.posted.size() == 2 && s.is(1, HJ_OFF, 0));
  if (s.posted.size() == 2) {
    CHECK(s.posted[1].atMs - s.posted[0].atMs >= 100 + kDoubleClickMs);
  }
  s.hold(LOW, 100);   // on
  s.hold(HIGH, 150);  // flick open and back: double_click (on when there is no recipe)
  s.hold(LOW, 1000);
  CHECK(s.posted.size() == 4 && s.is(2, HJ_ON, 0) && s.is(3, HJ_DOUBLE, HJF_FALLBACK_ON));
}

// Flip toggle, no double_click recipe: each flip posts at once, both ways; a flick is two.
static void testLeverToggleNoDouble() {
  LeverSim s(HIGH, true, false);
  s.hold(HIGH, 1000);
  CHECK(s.posted.empty());
  s.hold(LOW, 100);
  CHECK(s.posted.size() == 1 && s.is(0, HJ_ON, kToggleFlags));
  s.hold(HIGH, 100);
  CHECK(s.posted.size() == 2 && s.is(1, HJ_OFF, kToggleFlags));
  if (s.posted.size() == 2) {
    CHECK(s.posted[1].atMs - s.posted[0].atMs == 100);  // no window on the way off
  }
  s.hold(LOW, 80);
  s.hold(HIGH, 1000);
  CHECK(s.posted.size() == 4 && s.is(2, HJ_ON, kToggleFlags) && s.is(3, HJ_OFF, kToggleFlags));
  // A bouncing contact is one flip.
  s.hold(LOW, 10);
  s.hold(HIGH, 5);
  s.hold(LOW, 1000);
  CHECK(s.posted.size() == 5 && s.is(4, HJ_ON, kToggleFlags));
}

// Flip toggle with a double_click recipe: a flip either way waits for the window; a second
// flip inside it is double_click from either lever position.
static void testLeverToggleDouble() {
  LeverSim s(LOW, true, true);
  s.hold(LOW, 1000);
  CHECK(s.posted.empty());
  s.hold(HIGH, 300);  // flip open: waits
  CHECK(s.posted.empty());
  s.hold(HIGH, 300);  // window expired: the flip's own event
  CHECK(s.posted.size() == 1 && s.is(0, HJ_OFF, kToggleFlags));
  const unsigned long closedAt = s.now;
  s.hold(LOW, 1000);  // flip closed: waits, then on
  CHECK(s.posted.size() == 2 && s.is(1, HJ_ON, kToggleFlags));
  if (s.posted.size() == 2) {
    CHECK(s.posted[1].atMs - closedAt >= kDebounceMs + kDoubleClickMs);
  }
  // Quick flick from closed: double_click only.
  s.hold(HIGH, 150);
  s.hold(LOW, 1000);
  CHECK(s.posted.size() == 3 && s.is(2, HJ_DOUBLE, HJF_MAY_EXPIRE));
  // Quick flick from open: double_click only.
  s.hold(HIGH, 1000);
  CHECK(s.posted.size() == 4 && s.is(3, HJ_OFF, kToggleFlags));
  s.hold(LOW, 150);
  s.hold(HIGH, 1000);
  CHECK(s.posted.size() == 5 && s.is(4, HJ_DOUBLE, HJF_MAY_EXPIRE));
  // The next flip after a double-click starts a new window.
  s.hold(LOW, 1000);
  CHECK(s.posted.size() == 6 && s.is(5, HJ_ON, kToggleFlags));
}

// ---------------------------------------------------------------------------------------------
// hue_jobs.h: one channel's queue

static HueJobEntry job(uint8_t ev, uint8_t fl) { return HueJobEntry{ev, fl, 0, 0}; }

static void testQueueSetModeLeverWins() {
  HueJobQueue q;
  memset(&q, 0, sizeof(q));
  CHECK(hueJobQueuePush(q, job(HJ_ON, 0)));
  CHECK(hueJobQueuePush(q, job(HJ_DOUBLE, HJF_FALLBACK_ON)));
  CHECK(hueJobQueuePush(q, job(HJ_OFF, 0)));  // drops both, nothing to reset
  CHECK(q.n == 1 && q.e[0].event == HJ_OFF && q.e[0].flags == 0);
  CHECK(hueJobQueuePush(q, job(HJ_ON, 0)));  // drops the off, and inherits its scene reset
  CHECK(q.n == 1 && q.e[0].event == HJ_ON && (q.e[0].flags & HJF_RESET_SCENE));
  CHECK(hueJobQueuePush(q, job(HJ_DOUBLE, HJF_FALLBACK_ON)));
  CHECK(hueJobQueuePush(q, job(HJ_ON, 0)));  // keeps the double, drops the on (and its reset)
  CHECK(q.n == 2 && q.e[0].event == HJ_DOUBLE && q.e[1].event == HJ_ON &&
        (q.e[1].flags & HJF_RESET_SCENE));
}

static void testQueueToggleModeInOrder() {
  HueJobQueue q;
  memset(&q, 0, sizeof(q));
  CHECK(hueJobQueuePush(q, job(HJ_ON, kToggleFlags)));
  CHECK(hueJobQueuePush(q, job(HJ_OFF, kToggleFlags)));
  CHECK(hueJobQueuePush(q, job(HJ_ON, kToggleFlags)));
  CHECK(q.n == 3);
  CHECK(q.e[0].event == HJ_ON && q.e[1].event == HJ_OFF && q.e[2].event == HJ_ON);
  for (uint8_t k = 0; k < q.n; k++) {
    CHECK(q.e[k].flags == kToggleFlags);  // never a scene reset from merging
  }
  CHECK(!hueJobQueuePush(q, job(HJ_OFF, kToggleFlags)));  // full: the new one is dropped
  CHECK(q.n == 3 && q.e[2].event == HJ_ON);
  CHECK(hueJobQueuePush(q, job(HJ_RELEASE, 0)));  // the release slot stays free
  CHECK(q.n == 4);

  // Double-clicks queue among toggles.
  memset(&q, 0, sizeof(q));
  CHECK(hueJobQueuePush(q, job(HJ_OFF, kToggleFlags)));
  CHECK(hueJobQueuePush(q, job(HJ_DOUBLE, HJF_MAY_EXPIRE)));
  CHECK(hueJobQueuePush(q, job(HJ_OFF, kToggleFlags)));
  CHECK(q.n == 3 && q.e[0].event == HJ_OFF && q.e[1].event == HJ_DOUBLE && q.e[2].event == HJ_OFF);

  // A toggle-mode off left from before a flip change is not a lever off: a set-mode on keeps it
  // and inherits no scene reset; a set-mode off drops it without one.
  memset(&q, 0, sizeof(q));
  CHECK(hueJobQueuePush(q, job(HJ_OFF, kToggleFlags)));
  CHECK(hueJobQueuePush(q, job(HJ_ON, 0)));
  CHECK(q.n == 2 && !(q.e[1].flags & HJF_RESET_SCENE));
  CHECK(hueJobQueuePush(q, job(HJ_OFF, 0)));
  CHECK(q.n == 1 && q.e[0].event == HJ_OFF && q.e[0].flags == 0);
}

// ---------------------------------------------------------------------------------------------
// hue_scan.h: Bridge subnet scan

static std::vector<uint32_t> scanAll(HueScan &s) {
  std::vector<uint32_t> out;
  uint32_t ip = 0;
  while (hueScanNext(s, &ip)) {
    out.push_back(ip);
    if (out.size() > 300) {
      break;  // a runaway cursor fails the size checks instead of hanging
    }
  }
  return out;
}

static std::string ipStr(uint32_t ip) {
  char buf[16];
  hueIp4Format(ip, buf);
  return buf;
}

static void testScanSlash24() {
  // TIN-1232: board 192.168.100.44, Bridge Pro at 192.168.100.12.
  HueScan s;
  CHECK(hueScanBegin(s, hueIp4(192, 168, 100, 44), hueIp4(255, 255, 255, 0)));
  const std::vector<uint32_t> hosts = scanAll(s);
  CHECK(hosts.size() == 253);  // 254 hosts minus the board itself
  CHECK_STR(ipStr(hosts.front()), "192.168.100.1");
  CHECK_STR(ipStr(hosts.back()), "192.168.100.254");
  CHECK(std::find(hosts.begin(), hosts.end(), hueIp4(192, 168, 100, 44)) == hosts.end());
  CHECK(std::find(hosts.begin(), hosts.end(), hueIp4(192, 168, 100, 0)) == hosts.end());
  CHECK(std::find(hosts.begin(), hosts.end(), hueIp4(192, 168, 100, 255)) == hosts.end());
  CHECK(std::is_sorted(hosts.begin(), hosts.end()));
  CHECK(std::find(hosts.begin(), hosts.end(), hueIp4(192, 168, 100, 12)) - hosts.begin() == 11);
  uint32_t ip = 0;
  CHECK(!hueScanNext(s, &ip));  // stays done
}

static void testScanWideMaskCappedToOwn24() {
  HueScan s;
  CHECK(hueScanBegin(s, hueIp4(10, 0, 7, 9), hueIp4(255, 255, 0, 0)));
  const std::vector<uint32_t> hosts = scanAll(s);
  CHECK(hosts.size() == 253);
  CHECK_STR(ipStr(hosts.front()), "10.0.7.1");
  CHECK_STR(ipStr(hosts.back()), "10.0.7.254");
  // A /8 and a /0-like or broken mask fall back to the board's /24 too.
  CHECK(hueScanBegin(s, hueIp4(10, 1, 2, 3), hueIp4(255, 0, 0, 0)));
  CHECK(scanAll(s).size() == 253);
  CHECK(hueScanBegin(s, hueIp4(10, 1, 2, 3), 0));
  CHECK(scanAll(s).size() == 253);
  CHECK(hueScanBegin(s, hueIp4(10, 1, 2, 3), hueIp4(255, 0, 255, 0)));  // not contiguous
  CHECK(scanAll(s).size() == 253);
}

static void testScanNarrowMasks() {
  HueScan s;
  // /25, upper half: .129 to .254, board .200 skipped.
  CHECK(hueScanBegin(s, hueIp4(192, 168, 1, 200), hueIp4(255, 255, 255, 128)));
  std::vector<uint32_t> hosts = scanAll(s);
  CHECK(hosts.size() == 125);
  CHECK_STR(ipStr(hosts.front()), "192.168.1.129");
  CHECK_STR(ipStr(hosts.back()), "192.168.1.254");
  // /30: two hosts, one is the board.
  CHECK(hueScanBegin(s, hueIp4(172, 16, 0, 1), hueIp4(255, 255, 255, 252)));
  hosts = scanAll(s);
  CHECK(hosts.size() == 1);
  CHECK_STR(ipStr(hosts[0]), "172.16.0.2");
  // Board on the last host: the cursor still ends.
  CHECK(hueScanBegin(s, hueIp4(172, 16, 0, 2), hueIp4(255, 255, 255, 252)));
  hosts = scanAll(s);
  CHECK(hosts.size() == 1);
  CHECK_STR(ipStr(hosts[0]), "172.16.0.1");
  // /31, /32 and no IP yet: nothing to scan.
  CHECK(!hueScanBegin(s, hueIp4(172, 16, 0, 1), hueIp4(255, 255, 255, 254)));
  CHECK(scanAll(s).empty());
  CHECK(!hueScanBegin(s, hueIp4(172, 16, 0, 1), 0xFFFFFFFFu));
  CHECK(scanAll(s).empty());
  CHECK(!hueScanBegin(s, 0, hueIp4(255, 255, 255, 0)));
  CHECK(scanAll(s).empty());
}

static void testScanTopOfAddressSpace() {
  // The last /24 of the space: the cursor must not wrap past 255.255.255.254.
  HueScan s;
  CHECK(hueScanBegin(s, hueIp4(255, 255, 255, 1), hueIp4(255, 255, 255, 0)));
  const std::vector<uint32_t> hosts = scanAll(s);
  CHECK(hosts.size() == 253);
  CHECK_STR(ipStr(hosts.back()), "255.255.255.254");
}

static void testScanSecondPass() {
  // TIN-1232 board test: .4 and .7 answered HTTP on the first pass, the Bridge (.12) missed it.
  HueScan s;
  CHECK(hueScanBegin(s, hueIp4(192, 168, 100, 253), hueIp4(255, 255, 255, 0)));
  CHECK(s.pass == 1);
  hueScanMarkAnswered(s, hueIp4(192, 168, 100, 4));
  hueScanMarkAnswered(s, hueIp4(192, 168, 100, 7));
  CHECK(hueScanAnswered(s, hueIp4(192, 168, 100, 4)));
  CHECK(!hueScanAnswered(s, hueIp4(192, 168, 100, 12)));
  // The first pass still hands out every host, answered or not.
  std::vector<uint32_t> hosts = scanAll(s);
  CHECK(hosts.size() == 253);
  // The second pass skips the board and the hosts that answered, and starts at the bottom.
  CHECK(hueScanSecondPass(s));
  CHECK(s.pass == 2);
  hosts = scanAll(s);
  CHECK(hosts.size() == 251);
  CHECK_STR(ipStr(hosts.front()), "192.168.100.1");
  CHECK_STR(ipStr(hosts.back()), "192.168.100.254");
  CHECK(std::find(hosts.begin(), hosts.end(), hueIp4(192, 168, 100, 4)) == hosts.end());
  CHECK(std::find(hosts.begin(), hosts.end(), hueIp4(192, 168, 100, 7)) == hosts.end());
  CHECK(std::find(hosts.begin(), hosts.end(), hueIp4(192, 168, 100, 253)) == hosts.end());
  CHECK(std::find(hosts.begin(), hosts.end(), hueIp4(192, 168, 100, 12)) - hosts.begin() == 9);
  // Only one second pass; the cursor stays done.
  CHECK(!hueScanSecondPass(s));
  uint32_t ip = 0;
  CHECK(!hueScanNext(s, &ip));

  // Addresses outside the range are ignored; the first and last host have their own bits.
  CHECK(hueScanBegin(s, hueIp4(192, 168, 100, 253), hueIp4(255, 255, 255, 0)));
  hueScanMarkAnswered(s, hueIp4(192, 168, 100, 0));
  hueScanMarkAnswered(s, hueIp4(192, 168, 100, 255));
  hueScanMarkAnswered(s, hueIp4(10, 0, 0, 1));
  hueScanMarkAnswered(s, hueIp4(192, 168, 100, 1));
  hueScanMarkAnswered(s, hueIp4(192, 168, 100, 254));
  CHECK(!hueScanAnswered(s, hueIp4(192, 168, 100, 0)));
  CHECK(!hueScanAnswered(s, hueIp4(192, 168, 100, 255)));
  CHECK(!hueScanAnswered(s, hueIp4(10, 0, 0, 1)));
  scanAll(s);
  CHECK(hueScanSecondPass(s));
  hosts = scanAll(s);
  CHECK(hosts.size() == 251);  // 253 minus .1 and .254 (the board, .253, is never handed out)
  CHECK_STR(ipStr(hosts.front()), "192.168.100.2");
  CHECK_STR(ipStr(hosts.back()), "192.168.100.252");

  // A second pass can start before the first one ran out (the firmware never does), and a
  // scan with nothing to scan has no second pass.
  CHECK(hueScanBegin(s, hueIp4(172, 16, 0, 1), hueIp4(255, 255, 255, 252)));
  CHECK(hueScanSecondPass(s));
  hosts = scanAll(s);
  CHECK(hosts.size() == 1 && hosts[0] == hueIp4(172, 16, 0, 2));
  CHECK(!hueScanBegin(s, hueIp4(172, 16, 0, 1), 0xFFFFFFFFu));
  CHECK(!hueScanSecondPass(s));
  CHECK(scanAll(s).empty());
}

static void testScanOnlyStoredBridge() {
  HueScan s;
  hueScanBegin(s, hueIp4(192, 168, 100, 44), hueIp4(255, 255, 255, 0));
  CHECK(!hueScanHasPick(s));

  // No stored id (after HUECLR): the first valid Bridge wins.
  CHECK(hueScanOffer(s, hueIp4(192, 168, 100, 12), "C42996FFFECA6703", ""));
  CHECK(hueScanHasPick(s) && s.pickIp == hueIp4(192, 168, 100, 12));
  CHECK_STR(s.pickId, "C42996FFFECA6703");

  // Stored id set: another Bridge is never taken, not even as a fallback.
  hueScanBegin(s, hueIp4(192, 168, 100, 44), hueIp4(255, 255, 255, 0));
  CHECK(!hueScanOffer(s, hueIp4(192, 168, 100, 5), "001788FFFE000001", "c42996fffeca6703"));
  CHECK(!hueScanHasPick(s));
  // The stored one, any case, is accepted.
  CHECK(hueScanOffer(s, hueIp4(192, 168, 100, 12), "C42996FFFECA6703", "c42996fffeca6703"));
  CHECK(s.pickIp == hueIp4(192, 168, 100, 12));

  // An empty id is not a Bridge; a null stored id means none stored.
  hueScanBegin(s, hueIp4(192, 168, 100, 44), hueIp4(255, 255, 255, 0));
  CHECK(!hueScanOffer(s, hueIp4(192, 168, 100, 9), "", nullptr));
  CHECK(!hueScanOffer(s, hueIp4(192, 168, 100, 9), nullptr, nullptr));
  CHECK(!hueScanHasPick(s));
  CHECK(hueScanOffer(s, hueIp4(192, 168, 100, 9), "C42996FFFECA6703", nullptr));
}

// The TIN-1232 Bridge Pro's unauthenticated /api/config as it answered on 2026-12-03. Its "mac"
// (…:ba:67:03) is not the MAC in its bridgeid (…CA6703, also its ARP MAC), so "mac" is not checked.
static const char *kBridgeProConfig =
    "{\"name\":\"Hue Bridge pro\",\"datastoreversion\":\"199\",\"swversion\":\"2071632000\","
    "\"apiversion\":\"1.78.0\",\"mac\":\"c4:29:96:ba:67:03\",\"bridgeid\":\"C42996FFFECA6703\","
    "\"factorynew\":false,\"replacesbridgeid\":null,\"modelid\":\"BSB003\",\"starterkitid\":\"\"}";

static void testBridgeConfigValid() {
  char id[17] = "";
  CHECK(hueBridgeConfigValid(kBridgeProConfig, id));
  CHECK_STR(id, "C42996FFFECA6703");
  // Square Bridge, lower-case id.
  CHECK(hueBridgeConfigValid(
      "{\"mac\":\"00:17:88:AB:CD:EF\",\"bridgeid\":\"001788fffeabcdef\",\"modelid\":\"BSB002\"}", id));
  CHECK_STR(id, "001788fffeabcdef");
  // "mac" is ignored: missing, malformed or not matching the bridgeid.
  CHECK(hueBridgeConfigValid("{\"bridgeid\":\"C42996FFFECA6703\",\"modelid\":\"BSB003\"}", id));
  CHECK(hueBridgeConfigValid(
      "{\"mac\":\"c42996ca6703\",\"bridgeid\":\"C42996FFFECA6703\",\"modelid\":\"BSB003\"}", id));
  CHECK(hueBridgeConfigValid(
      "{\"mac\":\"c4:29:96:ca:67:04\",\"bridgeid\":\"C42996FFFECA6703\",\"modelid\":\"BSB003\"}", id));

  // A bridgeid alone (any HTTPS host could send one) is not enough.
  CHECK(!hueBridgeConfigValid("{\"bridgeid\":\"C42996FFFECA6703\"}", id));
  // Not a Bridge model.
  CHECK(!hueBridgeConfigValid(
      "{\"mac\":\"c4:29:96:ca:67:03\",\"bridgeid\":\"C42996FFFECA6703\",\"modelid\":\"RT-AX88U\"}", id));
  CHECK(!hueBridgeConfigValid(
      "{\"mac\":\"c4:29:96:ca:67:03\",\"bridgeid\":\"C42996FFFECA6703\",\"modelid\":\"BSB\"}", id));
  CHECK(!hueBridgeConfigValid(
      "{\"mac\":\"c4:29:96:ca:67:03\",\"bridgeid\":\"C42996FFFECA6703\",\"modelid\":\"BSB00X\"}", id));
  CHECK(!hueBridgeConfigValid(
      "{\"mac\":\"c4:29:96:ca:67:03\",\"bridgeid\":\"C42996FFFECA6703\",\"modelid\":\"BSB003 \"}", id));
  CHECK(!hueBridgeConfigValid(
      "{\"mac\":\"c4:29:96:ca:67:03\",\"bridgeid\":\"C42996FFFECA6703\",\"modelid\":\"BSB-003\"}", id));
  // Malformed ids.
  CHECK(!hueBridgeConfigValid(
      "{\"mac\":\"c4:29:96:ca:67:03\",\"bridgeid\":\"C42996FFFECA670\",\"modelid\":\"BSB003\"}", id));
  CHECK(!hueBridgeConfigValid(
      "{\"mac\":\"c4:29:96:ca:67:03\",\"bridgeid\":\"C42996FFFECA67031\",\"modelid\":\"BSB003\"}", id));
  CHECK(!hueBridgeConfigValid(
      "{\"mac\":\"c4:29:96:ca:67:03\",\"bridgeid\":\"C42996FFFECA67GZ\",\"modelid\":\"BSB003\"}", id));
  CHECK(!hueBridgeConfigValid(
      "{\"mac\":\"c4:29:96:ca:67:0x\",\"bridgeid\":\"C42996FFFECA670X\",\"modelid\":\"BSB003\"}", id));
  CHECK(!hueBridgeConfigValid("{\"bridgeid\":\"\",\"modelid\":\"BSB003\"}", id));
  CHECK(!hueBridgeConfigValid("", id));
  CHECK(!hueBridgeConfigValid(nullptr, id));
  CHECK(!hueBridgeConfigValid("<html>404</html>", id));
}

static std::string httpBody(const std::string &raw, int *code) {
  std::vector<char> buf(raw.begin(), raw.end());
  buf.push_back('\0');
  char *body = nullptr;
  *code = hueHttpParse(buf.data(), raw.size(), &body);
  return body ? std::string(body) : std::string();
}

static void testHttpParse() {
  int code = 0;
  const std::string json = kBridgeProConfig;
  std::string raw = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                    std::to_string(json.size()) + "\r\nConnection: close\r\n\r\n" + json;
  CHECK(hueHttpComplete(raw.c_str(), raw.size()));
  CHECK(!hueHttpComplete(raw.c_str(), raw.size() - 1));
  CHECK_STR(httpBody(raw, &code), json);
  CHECK(code == 200);

  // Chunked, split inside a value: decoded back into one body, which validates.
  const std::string c1 = json.substr(0, 100);
  const std::string c2 = json.substr(100);
  char hex1[16];
  char hex2[16];
  snprintf(hex1, sizeof(hex1), "%zx", c1.size());
  snprintf(hex2, sizeof(hex2), "%zX;ext=1", c2.size());
  raw = std::string("HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n\r\n") + hex1 + "\r\n" + c1 +
        "\r\n" + hex2 + "\r\n" + c2 + "\r\n0\r\n\r\n";
  CHECK(hueHttpComplete(raw.c_str(), raw.size()));
  CHECK(!hueHttpComplete(raw.c_str(), raw.size() - 2));
  const std::string body = httpBody(raw, &code);
  CHECK(code == 200);
  CHECK_STR(body, json);
  char id[17];
  CHECK(hueBridgeConfigValid(body.c_str(), id));

  // A chunked body cut off by the buffer cap keeps what arrived.
  raw = std::string("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n") + hex1 + "\r\n" +
        c1.substr(0, 40);
  CHECK_STR(httpBody(raw, &code), c1.substr(0, 40));

  // A huge chunk size keeps only what is in the buffer; a garbage size line ends the body.
  raw = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nFFFFFFFFFFFFFFFFFFFFFFFF\r\n{\"a\":1}";
  CHECK_STR(httpBody(raw, &code), "{\"a\":1}");
  CHECK(code == 200);
  raw = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n{\"a\":1}\r\n0\r\n\r\n";
  CHECK_STR(httpBody(raw, &code), "");
  CHECK(code == 200);
  raw = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n7\r\n{\"a\":1}\r\nzz\r\nrest";
  CHECK_STR(httpBody(raw, &code), "{\"a\":1}");
  raw = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5";  // size line not finished
  CHECK_STR(httpBody(raw, &code), "");

  // Other statuses, no Content-Length (read until close), and junk.
  raw = "HTTP/1.1 302 Found\r\nLocation: /login\r\n\r\n";
  CHECK(!hueHttpComplete(raw.c_str(), raw.size()));
  httpBody(raw, &code);
  CHECK(code == 302);
  raw = "HTTP/1.0 404 Not Found\r\ncontent-length: 0\r\n\r\n";
  CHECK(hueHttpComplete(raw.c_str(), raw.size()));
  CHECK_STR(httpBody(raw, &code), "");
  CHECK(code == 404);
  raw = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n";  // headers not finished
  CHECK(!hueHttpComplete(raw.c_str(), raw.size()));
  httpBody(raw, &code);
  CHECK(code == -1);
  raw = "SSH-2.0-OpenSSH_9.6\r\n";
  httpBody(raw, &code);
  CHECK(code == -1);
  httpBody("", &code);
  CHECK(code == -1);
}

// TIN-1352: which probes count as answered (pass 2 skips them), and a TLS failure.
static void testScanProbeAnswered() {
  const std::string json = kBridgeProConfig;
  // Content-Length: whole only once every byte is in, closed or not.
  const std::string withLen = "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(json.size()) + "\r\n\r\n" + json;
  CHECK(hueHttpResponseComplete(withLen.c_str(), withLen.size(), false));
  CHECK(!hueHttpResponseComplete(withLen.c_str(), withLen.size() - 1, false));
  CHECK(!hueHttpResponseComplete(withLen.c_str(), withLen.size() - 1, true));  // cut, then closed
  // No length of its own (Connection: close): whole when the peer closed, not before.
  const std::string noLen = "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n" + json;
  CHECK(!hueHttpResponseComplete(noLen.c_str(), noLen.size(), false));
  CHECK(hueHttpResponseComplete(noLen.c_str(), noLen.size(), true));
  // Chunked and closed before the last chunk: cut.
  const std::string chunked = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n10\r\n0123456789abcdef\r\n";
  CHECK(!hueHttpResponseComplete(chunked.c_str(), chunked.size(), true));
  CHECK(hueHttpResponseComplete((chunked + "0\r\n\r\n").c_str(), chunked.size() + 5, true));
  // Headers not finished: never whole.
  const std::string half = "HTTP/1.1 200 OK\r\nConnection: close\r\n";
  CHECK(!hueHttpResponseComplete(half.c_str(), half.size(), true));
  CHECK(!hueHttpResponseComplete("", 0, true));

  // A 200 counts only when whole; any other status counts as soon as it arrives; no HTTP never.
  CHECK(hueScanProbeAnswered(200, true));
  CHECK(!hueScanProbeAnswered(200, false));  // a Bridge slow to send /api/config: pass 2 tries again
  CHECK(hueScanProbeAnswered(404, false));
  CHECK(hueScanProbeAnswered(302, true));
  CHECK(!hueScanProbeAnswered(-1, false));
  CHECK(!hueScanProbeAnswered(-1, true));
  // End to end for the probe's two exits: a non-Bridge 200 with Connection: close and no length,
  // read until the close, counts; the same response cut before the close does not.
  CHECK(hueScanProbeAnswered(200, hueHttpResponseComplete(noLen.c_str(), noLen.size(), true)));
  CHECK(!hueScanProbeAnswered(200, hueHttpResponseComplete(noLen.c_str(), noLen.size() - 3, false)));

  // TLS failures: only protocol or alert errors from the peer (ssl.h, core 3.3.12) mark a host.
  CHECK(hueScanTlsFailed(-0x7200));   // MBEDTLS_ERR_SSL_INVALID_RECORD
  CHECK(hueScanTlsFailed(-0x7300));   // MBEDTLS_ERR_SSL_DECODE_ERROR
  CHECK(hueScanTlsFailed(-0x7500));   // MBEDTLS_ERR_SSL_UNSUPPORTED_EXTENSION
  CHECK(hueScanTlsFailed(-0x7700));   // MBEDTLS_ERR_SSL_UNEXPECTED_MESSAGE
  CHECK(hueScanTlsFailed(-0x7780));   // MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE
  CHECK(hueScanTlsFailed(-0x6E80));   // MBEDTLS_ERR_SSL_BAD_PROTOCOL_VERSION
  CHECK(hueScanTlsFailed(-0x6E00));   // MBEDTLS_ERR_SSL_HANDSHAKE_FAILURE
  // Never a failure that can be transient on a real Bridge: pass 2 tries it again.
  CHECK(!hueScanTlsFailed(-1));       // TCP failure or the 3 s handshake timeout
  for (int net = -0x0052; net <= -0x0042; net++) {
    CHECK(!hueScanTlsFailed(net));    // every MBEDTLS_ERR_NET_* (-0x0050 is CONN_RESET)
  }
  CHECK(!hueScanTlsFailed(-0x7280));  // MBEDTLS_ERR_SSL_CONN_EOF
  CHECK(!hueScanTlsFailed(-0x7F00));  // MBEDTLS_ERR_SSL_ALLOC_FAILED (local heap)
  CHECK(!hueScanTlsFailed(-0x6800));  // MBEDTLS_ERR_SSL_TIMEOUT
  CHECK(!hueScanTlsFailed(-0x7880));  // MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY
  CHECK(!hueScanTlsFailed(-0x7A00));  // MBEDTLS_ERR_SSL_BAD_CERTIFICATE (not checked: setInsecure)
  CHECK(!hueScanTlsFailed(0));        // connected
  // Pass 2 skips a host marked for either reason.
  HueScan s;
  CHECK(hueScanBegin(s, hueIp4(192, 168, 1, 50), hueIp4(255, 255, 255, 0)));
  hueScanMarkAnswered(s, hueIp4(192, 168, 1, 7));   // TLS failed
  uint32_t ip = 0;
  while (hueScanNext(s, &ip)) {
  }
  CHECK(hueScanSecondPass(s));
  bool seen7 = false;
  while (hueScanNext(s, &ip)) {
    seen7 = seen7 || ip == hueIp4(192, 168, 1, 7);
  }
  CHECK(!seen7);
}

static void testScanBudgetAndNetwork() {
  // A step starts only if it still ends inside the budget.
  CHECK(hueScanFits(0, 40000, 75));
  CHECK(hueScanFits(39925, 40000, 75));
  CHECK(!hueScanFits(39926, 40000, 75));
  CHECK(hueScanFits(33500, 40000, 6500));
  CHECK(!hueScanFits(33501, 40000, 6500));
  CHECK(!hueScanFits(41000, 40000, 0));

  HueScan s;
  const uint32_t self = hueIp4(192, 168, 100, 44);
  const uint32_t mask = hueIp4(255, 255, 255, 0);
  hueScanBegin(s, self, mask);
  CHECK(!hueScanNetChanged(s, true, self, mask));
  CHECK(hueScanNetChanged(s, false, self, mask));                     // Wi-Fi dropped
  CHECK(hueScanNetChanged(s, true, hueIp4(192, 168, 100, 45), mask));  // new lease
  CHECK(hueScanNetChanged(s, true, hueIp4(10, 0, 0, 5), mask));        // other network
  CHECK(hueScanNetChanged(s, true, self, hueIp4(255, 255, 0, 0)));     // other mask
  CHECK(hueScanNetChanged(s, true, 0, 0));                             // no IP

  // Worst case for a /24 at the firmware's numbers fits the 40 s budget with three full probes.
  CHECK(253u * 75u + 3u * 6500u <= 40000u);
}

static void testIp4Format() {
  CHECK_STR(ipStr(hueIp4(0, 0, 0, 0)), "0.0.0.0");
  CHECK_STR(ipStr(hueIp4(255, 255, 255, 255)), "255.255.255.255");
  CHECK_STR(ipStr(hueIp4(192, 168, 100, 12)), "192.168.100.12");
  CHECK(hueIp4(192, 168, 1, 2) == 0xC0A80102u);
}

// --- Wi-Fi report (wifi_report.h; console docs/device-api.md, "Wi-Fi report") ---

static void wifiReportReset() {
  gWifiReportLinked = false;
  gWifiReportDrops = 0;
  gWifiReportReason = -1;
}

static void testWifiReportDrops() {
  wifiReportReset();
  // Failed join attempts before the first IP are not drops.
  wifiReportOnDisconnected(201, false);
  wifiReportOnDisconnected(15, false);
  CHECK(gWifiReportDrops == 0);
  CHECK(gWifiReportReason == -1);
  // A working link that ends is one drop, with its reason; the retries after it are not.
  wifiReportOnGotIp();
  wifiReportOnDisconnected(200, false);
  wifiReportOnDisconnected(201, false);
  CHECK(gWifiReportDrops == 1);
  CHECK(gWifiReportReason == 200);
  // Leaving on purpose ends the link without a drop.
  wifiReportOnGotIp();
  wifiReportOnDisconnected(8, true);
  CHECK(gWifiReportDrops == 1);
  CHECK(gWifiReportReason == 200);
  wifiReportOnGotIp();
  wifiReportOnDisconnected(6, false);
  CHECK(gWifiReportDrops == 2);
  CHECK(gWifiReportReason == 6);
  // The count stops at the console's limit.
  gWifiReportDrops = kWifiReportMax;
  wifiReportOnGotIp();
  wifiReportOnDisconnected(200, false);
  CHECK(gWifiReportDrops == kWifiReportMax);
}

static void testWifiReportQuery() {
  char q[96];
  CHECK(wifiReportQuery(q, sizeof(q), true, -58, 2, 200, 4321));
  CHECK_STR(q, "&rssi=-58&wifi_drops=2&wifi_reason=200&uptime=4321");
  // No drop yet: no reason. Off a link: no signal.
  CHECK(wifiReportQuery(q, sizeof(q), false, -58, 0, -1, 0));
  CHECK_STR(q, "&wifi_drops=0&uptime=0");
  // The driver reads 0 or out-of-range values off a link: no signal.
  CHECK(wifiReportQuery(q, sizeof(q), true, 0, 0, -1, 1));
  CHECK_STR(q, "&wifi_drops=0&uptime=1");
  CHECK(wifiReportQuery(q, sizeof(q), true, -128, 0, -1, 1));
  CHECK_STR(q, "&wifi_drops=0&uptime=1");
  CHECK(wifiReportQuery(q, sizeof(q), true, -127, 0, 300, 1));
  CHECK_STR(q, "&rssi=-127&wifi_drops=0&uptime=1");
  // Up time and counts are capped at the console's limit.
  CHECK(wifiReportQuery(q, sizeof(q), true, -60, 0xFFFFFFFFu, 8, 0xFFFFFFFFFFULL));
  CHECK_STR(q, "&rssi=-60&wifi_drops=2000000000&wifi_reason=8&uptime=2000000000");
  // Too small a buffer: false and empty, never a cut parameter.
  char tiny[12];
  CHECK(!wifiReportQuery(tiny, sizeof(tiny), true, -58, 2, 200, 4321));
  CHECK_STR(tiny, "");
}

// --- Time on each access point (wifi_report.h; contract tineira/hue-switch-console#124) ---

static const uint64_t kSec = 1000000ULL;

static std::string apQuery(const WifiApTimes &a) {
  char q[kWifiApQueryMax];
  CHECK(wifiApQuery(q, sizeof(q), a));
  return q;
}

static uint64_t apTotal(const WifiApTimes &a) {
  uint64_t n = static_cast<uint64_t>(a.noWifi) + a.other.sec + a.waiting;
  for (uint8_t i = 0; i < a.n; i++) {
    n += a.t[i].sec;
    CHECK(a.t[i].sum <= static_cast<uint64_t>(a.t[i].sec) * 127);
  }
  return n;
}

static void testWifiApTimes() {
  const uint8_t b1[6] = {0x11, 0x22, 0x33, 0xAA, 0xBB, 0x01};
  const uint8_t b2[6] = {0x11, 0x22, 0x33, 0xAA, 0xBB, 0x02};
  WifiApTimes a = {};
  a.boot = 0x00C0FFEE;
  // Before the first join: no `ap`, no `aps`.
  wifiApTick(a, 7 * kSec + 900000);
  CHECK_STR(apQuery(a).c_str(), "&boot=00c0ffee&no_wifi=7");
  // Joined, under one full second: `ap` but still no `aps`. Only the last three bytes are sent.
  wifiApJoined(a, 8 * kSec, b1, -70);
  CHECK_STR(apQuery(a).c_str(), "&boot=00c0ffee&ap=aabb01&no_wifi=8");
  // Seconds at each signal, whole ones only.
  wifiApJoined(a, 18 * kSec, b1, -80);
  wifiApTick(a, 20 * kSec + 999999);
  CHECK_STR(apQuery(a).c_str(), "&boot=00c0ffee&ap=aabb01&aps=aabb01.12.860&no_wifi=8");
  // A change the driver made without a new IP is seen in the reading.
  wifiApJoined(a, 30 * kSec, b2, -60);
  wifiApLeave(a, 40 * kSec);
  wifiApTick(a, 45 * kSec);
  CHECK_STR(apQuery(a).c_str(), "&boot=00c0ffee&aps=aabb01.22.1660,aabb02.10.600&no_wifi=13");
  CHECK(apTotal(a) == 45);
  // A clock that did not advance, or a late caller, changes nothing.
  wifiApTick(a, 44 * kSec);
  CHECK(apTotal(a) == 45);
  // No reading yet: the seconds wait for it, and are never credited at 0 dBm.
  WifiApTimes w = {};
  wifiApJoined(w, 5 * kSec, b1, 0);
  wifiApTick(w, 9 * kSec);
  CHECK(w.waiting == 4 && w.n == 0);
  wifiApJoined(w, 9 * kSec, b1, -50);
  CHECK(w.waiting == 0 && w.n == 1 && w.t[0].sec == 4 && w.t[0].sum == 200);
  wifiApLeave(w, 10 * kSec);
  wifiApJoined(w, 10 * kSec, b1, 0);
  wifiApLeave(w, 12 * kSec);  // never a reading: the average so far
  CHECK(w.t[0].sec == 7 && w.t[0].sum == 350);
  wifiApJoined(w, 12 * kSec, b2, 0);
  wifiApLeave(w, 14 * kSec);  // nor an average: no Wi-Fi
  CHECK(w.n == 1 && w.noWifi == 7 && apTotal(w) == 14);
  // Past 49 days (millis() would have wrapped) in one call.
  wifiApJoined(w, 14 * kSec, b1, -50);
  wifiApTick(w, 14 * kSec + 60ULL * 86400ULL * kSec);
  CHECK(w.t[0].sec == 7 + 60u * 86400u && apTotal(w) == 14 + 60ULL * 86400ULL);
  // Hundreds of short stays with fractions: every second is still counted once.
  WifiApTimes f = {};
  uint64_t t = 0;
  for (int i = 0; i < 999; i++) {
    t += 370000 + (i * 7919) % 1300000;
    if (i % 3 == 0) wifiApLeave(f, t);
    else wifiApJoined(f, t, i % 3 == 1 ? b1 : b2, -(40 + i % 60));
  }
  wifiApTick(f, t);
  CHECK(apTotal(f) == t / kSec);
}

static void testWifiApSlots() {
  // Seven access points: the one with the least time makes room, its totals go to `other`.
  WifiApTimes a = {};
  uint8_t b[6] = {1, 2, 3, 0, 0, 0};
  uint64_t t = 0;
  const int stay[7] = {60, 50, 5, 40, 30, 20, 10};
  for (int i = 0; i < 7; i++) {
    b[5] = static_cast<uint8_t>(i + 1);
    wifiApJoined(a, t * kSec, b, -70);
    t += stay[i];
    wifiApTick(a, t * kSec);
  }
  CHECK(a.n == kWifiApSlots && a.other.sec == 5 && a.other.sum == 350);
  CHECK_STR(apQuery(a).c_str(),
            "&boot=00000000&ap=000007&aps=000001.60.4200,000002.50.3500,000007.10.700,000004.40.2800,"
            "000005.30.2100,000006.20.1400,other.5.350&no_wifi=0");
  // The one let go comes back: from zero, its old seconds stay in `other`; the current one stays.
  b[5] = 3;
  wifiApJoined(a, t * kSec, b, -60);
  wifiApTick(a, (t + 2) * kSec);
  const int k = wifiApFind(a, b + 3);
  CHECK(k >= 0 && a.t[k].sec == 2 && a.t[k].sum == 120);
  CHECK(a.other.sec == 15);
  CHECK(apTotal(a) == t + 2);
}

static void testWifiApReset() {
  // HUECLR while joined, with every slot and `other` in use: a new boot number, nothing of the old
  // home, and the time before it is not counted again.
  WifiApTimes a = {};
  a.boot = 1;
  uint8_t b[6] = {1, 2, 3, 0, 0, 0};
  for (uint8_t i = 0; i < 8; i++) {
    b[5] = i;
    wifiApJoined(a, (100 + i * 10) * kSec, b, -70);
  }
  wifiApTick(a, 200 * kSec);
  CHECK(a.n == kWifiApSlots && a.other.sec > 0 && a.noWifi == 100);
  wifiApReset(a, 0xABCDEF01u, 205 * kSec);
  CHECK_STR(apQuery(a).c_str(), "&boot=abcdef01&no_wifi=0");
  // The old link's disconnect event comes after it: still nothing.
  wifiApLeave(a, 206 * kSec);
  b[5] = 0x42;
  wifiApJoined(a, 210 * kSec, b, -60);
  wifiApTick(a, 213 * kSec);
  CHECK_STR(apQuery(a).c_str(), "&boot=abcdef01&ap=000042&aps=000042.3.180&no_wifi=5");
}

static void testWifiApQuerySize() {
  // The worst case fits exactly; one byte less gives an empty string, never a cut list.
  WifiApTimes a = {};
  a.boot = 0xFFFFFFFFu;
  a.on = true;
  a.n = kWifiApSlots;
  memset(a.cur, 0xFF, 3);
  a.noWifi = 0xFFFFFFFFu;
  for (uint8_t i = 0; i < kWifiApSlots; i++) {
    memset(a.t[i].ap, 0xF0 + i, 3);
    a.t[i].sec = 0xFFFFFFFFu;
    a.t[i].sum = UINT64_MAX;
  }
  a.other.sec = 0xFFFFFFFFu;
  a.other.sum = UINT64_MAX;
  const std::string q = apQuery(a);
  CHECK(q.size() + 1 <= kWifiApQueryMax && q.size() + 2 >= kWifiApQueryMax);
  std::vector<char> small(q.size());
  CHECK(!wifiApQuery(small.data(), small.size(), a));
  CHECK_STR(small.data(), "");
}

int main() {
  testGetString();
  testGetInt();
  testObjectStringAndHasKey();
  testHueOnAndBrightness();
  testFindRidByRtype();
  testEachArrayObject();
  testAppendEscapedRoundTrip();
  testSinkBasic();
  testSinkSceneWithHugeActions();
  testSinkActionsPrimitive();
  testSinkOversizedObjectDropped();
  testSinkOverflowCountsEachDrop();
  testSinkCutBody();
  testRestartParse();
  testRestartOnce();
  testRestartWithOta();
  testParseConfig();
  testParseConfigRejects();
  testParseOldPayload();
  testParseLimits();
  testChannelBlobRoundTrip();
  testParseFlip();
  testLeverSetMode();
  testLeverToggleNoDouble();
  testLeverToggleDouble();
  testQueueSetModeLeverWins();
  testQueueToggleModeInOrder();
  testOtaOfferValid();
  testOtaOfferAbsent();
  testOtaOfferBadVersion();
  testOtaOfferBadSha();
  testOtaOfferUrl();
  testOtaOfferSizeLimits();
  testOtaOfferCutBody();
  testParseConfigCutBody();
  testScanSlash24();
  testScanWideMaskCappedToOwn24();
  testScanNarrowMasks();
  testScanTopOfAddressSpace();
  testScanSecondPass();
  testScanOnlyStoredBridge();
  testBridgeConfigValid();
  testHttpParse();
  testScanProbeAnswered();
  testScanBudgetAndNetwork();
  testIp4Format();
  testWifiReportDrops();
  testWifiReportQuery();
  testWifiApTimes();
  testWifiApSlots();
  testWifiApReset();
  testWifiApQuerySize();
  if (gFailures) {
    fprintf(stderr, "%d of %d checks failed\n", gFailures, gChecks);
    return 1;
  }
  printf("host tests: %d checks passed\n", gChecks);
  return 0;
}
