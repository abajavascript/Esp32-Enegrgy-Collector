#include "AEventLog.h"

#include "ANTPTime.h"

#include <FirebaseESP32.h>
#include <Preferences.h>
#include <esp_system.h>
#include <stdio.h>
#include <string.h>

extern FirebaseData fbdo;
extern String deviceId;
bool fbReady();  // AFirebase.h

static const uint8_t EVENT_RAM = 32;
static const uint8_t EVENT_NVS = 8;
static const uint8_t EVENT_NOTE_LEN = 40;
static const uint8_t EVENT_VERSION = 1;

static const uint8_t EVT_HAS_TIME = 0x01;
static const uint8_t EVT_PENDING_UPLOAD = 0x02;
static const uint8_t EVT_OLD_BOOT = 0x04; //loaded from NVS: its millis() belong to an earlier start

static const uint32_t EVENT_CLOCK_WAIT = 600000; //ms after start to hold events until the clock is set

struct EnergyEvent {
  uint32_t stamp; //local time, or millis() when the clock is not set
  uint16_t msPart;
  uint16_t seq;
  uint8_t src;
  uint8_t detail;
  uint8_t flags;
  char device[18];
  char note[EVENT_NOTE_LEN];
};

struct EventNvsBlob {
  uint8_t version;
  uint8_t count;
  uint8_t pad[2];
  EnergyEvent items[EVENT_NVS];
};

static EnergyEvent ramLog[EVENT_RAM];
static uint8_t ramHead = 0;
static uint8_t ramCount = 0;
static uint16_t nextSeq = 1;
static bool nvsDirty = false;

static const char *srcName(uint8_t src) {
  switch (src) {
    case EVT_BOOT: return "boot";
    case EVT_CONFIG: return "config";
    case EVT_SCAN: return "scan";
    case EVT_FOUND: return "found";
    case EVT_LOST: return "lost";
    case EVT_RESTORED: return "restored";
    case EVT_LIVE: return "live";
    case EVT_RECOVER: return "recover";
    default: return "";
  }
}

static const char *resetReasonName(uint8_t reason) {
  switch (reason) {
    case ESP_RST_POWERON: return "POWERON";
    case ESP_RST_EXT: return "EXT";
    case ESP_RST_SW: return "SW";
    case ESP_RST_PANIC: return "PANIC";
    case ESP_RST_INT_WDT: return "INT_WDT";
    case ESP_RST_TASK_WDT: return "TASK_WDT";
    case ESP_RST_WDT: return "WDT";
    case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
    case ESP_RST_BROWNOUT: return "BROWNOUT";
    case ESP_RST_SDIO: return "SDIO";
    default: return "UNKNOWN";
  }
}

void copyUtf8(char *dst, size_t size, const char *src) {
  size_t out = 0;
  while (src && *src) {
    unsigned char lead = (unsigned char)*src;
    uint8_t need = lead < 0x80 ? 1 : (lead & 0xE0) == 0xC0 ? 2 : (lead & 0xF0) == 0xE0 ? 3 : (lead & 0xF8) == 0xF0 ? 4 : 0;
    bool whole = need > 0;
    for (uint8_t k = 1; whole && k < need; k++) whole = ((unsigned char)src[k] & 0xC0) == 0x80;
    if (!whole || lead < 0x20 || lead == 0x7F) {
      src++;
      continue;
    }
    if (out + need >= size) break;
    memcpy(dst + out, src, need);
    out += need;
    src += need;
  }
  dst[out] = 0;
}

static void eventLogPersist() {
  if (!nvsDirty) return;

  static EventNvsBlob blob;
  memset(&blob, 0, sizeof(blob));
  blob.version = EVENT_VERSION;
  blob.count = ramCount < EVENT_NVS ? ramCount : EVENT_NVS;
  uint8_t idx = (uint8_t)((ramHead + EVENT_RAM - blob.count) % EVENT_RAM);
  for (uint8_t i = 0; i < blob.count; i++) {
    blob.items[i] = ramLog[idx];
    idx = (uint8_t)((idx + 1) % EVENT_RAM);
  }

  nvsDirty = false; //a failed write is not repeated: the next event writes the whole blob again
  Preferences prefs;
  if (!prefs.begin("evt-log", false)) return;
  prefs.putBytes("log", &blob, sizeof(blob));
  prefs.end();
}

static void pushEvent(uint8_t src, uint8_t detail, const char *deviceMac, const char *note) {
  EnergyEvent &ev = ramLog[ramHead];
  memset(&ev, 0, sizeof(ev));
  uint32_t ms = millis();
  time_t now = getCachedNow();
  ev.stamp = now ? (uint32_t)now : ms;
  ev.flags = (uint8_t)(EVT_PENDING_UPLOAD | (now ? EVT_HAS_TIME : 0));
  ev.msPart = (uint16_t)(ms % 1000);
  ev.seq = nextSeq++;
  ev.src = src;
  ev.detail = detail;
  copyUtf8(ev.device, sizeof(ev.device), deviceMac);
  copyUtf8(ev.note, sizeof(ev.note), note);
  Serial.printf("[%lu] Event %s %s %s\n", millis(), srcName(src), ev.device, ev.note);

  ramHead = (uint8_t)((ramHead + 1) % EVENT_RAM);
  if (ramCount < EVENT_RAM) ramCount++;
  nvsDirty = true;
  eventLogPersist();
}

static void eventLogUploadOne() {
  static uint32_t failedAt = 0;
  static bool failed = false;
  if (failed && millis() - failedAt < 30000) return;
  if (!deviceId.length() || !ramCount) return;

  int slot = -1;
  uint8_t idx = (uint8_t)((ramHead + EVENT_RAM - ramCount) % EVENT_RAM);
  for (uint8_t n = 0; n < ramCount && slot < 0; n++) {
    if (ramLog[idx].flags & EVT_PENDING_UPLOAD) slot = idx;
    idx = (uint8_t)((idx + 1) % EVENT_RAM);
  }
  if (slot < 0 || !fbReady()) return;
  EnergyEvent &ev = ramLog[slot];

  //The boot event is older than the clock. Give it the real time as soon as that is known.
  if (!(ev.flags & (EVT_HAS_TIME | EVT_OLD_BOOT))) {
    time_t taken = getLocalTimeAt(ev.stamp);
    if (taken) {
      ev.stamp = (uint32_t)taken;
      ev.flags |= EVT_HAS_TIME;
      nvsDirty = true;
    } else if (millis() < EVENT_CLOCK_WAIT) {
      return;
    }
  }

  FirebaseJson json;
  json.set("src", String(srcName(ev.src)));
  if (ev.device[0]) json.set("dev", String(ev.device));
  if (ev.src == EVT_BOOT) {
    json.set("reset", String(ev.note));
    json.set("resetCode", (int)ev.detail);
  } else if (ev.note[0]) {
    json.set("note", String(ev.note));
  }

  String path = "/sensors/" + deviceId + "/events/";
  char leaf[24];
  if (ev.flags & EVT_HAS_TIME) {
    String clock = formatTimePathSeconds((time_t)ev.stamp);
    json.set("t", clock);
    // Second in the path, plus ms and seq so two events in the same second both remain.
    snprintf(leaf, sizeof(leaf), "/%03u-%u", ev.msPart, ev.seq);
    path += clock + leaf;
  } else {
    json.set("ms", String(ev.stamp));
    snprintf(leaf, sizeof(leaf), "ms/%lu-%u", (unsigned long)ev.stamp, ev.seq);
    path += leaf;
  }

  bool ok = Firebase.set(fbdo, path.c_str(), json);
  Serial.printf("Store event %s to %s... %s\n", srcName(ev.src), path.c_str(), ok ? "ok" : fbdo.errorReason().c_str());
  failed = !ok; // Without internet each try blocks loop() until it times out, so keep them rare.
  failedAt = millis();
  if (!ok) return;
  ev.flags = (uint8_t)(ev.flags & ~EVT_PENDING_UPLOAD);
  nvsDirty = true;
}

void eventLogBegin() {
  static EventNvsBlob blob;
  memset(&blob, 0, sizeof(blob));
  Preferences prefs;
  if (!prefs.begin("evt-log", true)) return;
  size_t n = prefs.getBytes("log", &blob, sizeof(blob));
  prefs.end();
  if (n != sizeof(blob) || blob.version != EVENT_VERSION || blob.count > EVENT_NVS) return;

  for (uint8_t i = 0; i < blob.count; i++) {
    ramLog[i] = blob.items[i];
    ramLog[i].flags |= EVT_OLD_BOOT;
    nextSeq = (uint16_t)(blob.items[i].seq + 1);
  }
  ramCount = blob.count;
  ramHead = blob.count;
  if (!nextSeq) nextSeq = 1;
}

void eventLogBoot() {
  uint8_t reason = (uint8_t)esp_reset_reason();
  pushEvent(EVT_BOOT, reason, "", resetReasonName(reason));
}

void eventLogPush(AEventSrc src, const char *deviceMac, const char *note) {
  pushEvent(src, 0, deviceMac, note);
}

void eventLogService() {
  eventLogUploadOne();
  eventLogPersist();
}
