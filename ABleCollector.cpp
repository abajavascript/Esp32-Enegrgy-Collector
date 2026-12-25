#include "ABleCollector.h"

#include <NimBLEDevice.h>
#include <freertos/message_buffer.h>
#include "AAtorch.h"
#include "ADeviceConfig.h"
#include "AJkBms.h"

#define BLE_CONNECT_TIMEOUT 5         //seconds, one connection attempt
#define BLE_READ_TIMEOUT 20000        //ms for one device in a poll cycle
#define BLE_ATORCH_WAIT 3000          //ms to wait for an unprompted Atorch frame
#define BLE_JK_WAIT 5000              //ms to wait for an answer of the BMS, also the repeat interval
#define BLE_LOST_AFTER 3              //failed reads in a row
#define BLE_QUEUE_SIZE 24             //readings kept while Firebase is not available
#define BLE_NOTICE_SIZE 16
#define BLE_TASK_STACK 8192

static const NimBLEUUID SERVICE_UUID((uint16_t)0xFFE0);
static const NimBLEUUID CHARACTERISTIC_UUID((uint16_t)0xFFE1);

struct ABleDevice {
  bool used;
  bool unknown; //answered neither as Atorch nor as JK; tried again after the next scan
  bool online;
  bool lost;
  bool infoPending;
  uint8_t addressType;
  uint8_t misses;
  uint8_t cellCount;
  AJkLayout layout;
  uint64_t address;
  ABleDeviceInfo info;
};

struct ASession {
  NimBLEClient *client;
  NimBLERemoteCharacteristic *characteristic;
  MessageBufferHandle_t received; //filled by the NimBLE host task, one message per notification
  int device; //index in devices, -1 = free
  bool open;
  bool fresh;       //reading holds a value not taken yet
  bool infoSeen;
  bool foreignLogged;
  uint8_t attempt;  //reconnect attempts in live mode
  uint32_t retryAt;
  uint32_t requestedAt;
  uint32_t frameAt;
  uint16_t rxChunks;
  uint16_t rxBytes;
  uint8_t rxHead[16];
  AJkFramer jk;
  AAtorchFramer atorch;
  AEnergyReading reading;
};

//lock guards everything shared with loop(): devices, scanned, the queue and the notices
static SemaphoreHandle_t lock = NULL;
static ABleDevice devices[MAX_ENERGY_DEVICES];
static ABleScanResult scanned[MAX_SCAN_RESULTS];
static uint64_t scannedAddress[MAX_SCAN_RESULTS];
static uint8_t scannedType[MAX_SCAN_RESULTS];
static int scannedCount = 0;
static AEnergyReading queueItems[BLE_QUEUE_SIZE];
static uint32_t queueSeq[BLE_QUEUE_SIZE];
static int queueHead = 0, queueCount = 0;
static uint32_t nextSeq = 1;
static ABleNotice notices[BLE_NOTICE_SIZE];
static int noticeHead = 0, noticeCount = 0;

static ASession sessions[MAX_LIVE_DEVICES]; //used by the Bluetooth task only

static volatile bool pauseRequested = false, pauseReached = false;
static volatile uint32_t scanTicket = 0, scanTicketDone = 0, scanCount = 0;
static volatile uint32_t pollTicket = 0, pollTicketDone = 0, pollCount = 0;
static volatile bool liveRequested = false;
static volatile uint32_t liveStep = 5000, liveDuration = 60000; //ms
static volatile uint32_t liveGeneration = 0;

struct Guard {
  Guard() { xSemaphoreTake(lock, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(lock); }
};

static void addNotice(AEventSrc src, const char *id, const char *note) {
  Guard guard;
  ABleNotice &item = notices[(noticeHead + noticeCount) % BLE_NOTICE_SIZE];
  if (noticeCount == BLE_NOTICE_SIZE) noticeHead = (noticeHead + 1) % BLE_NOTICE_SIZE;
  else noticeCount++;
  item.src = src;
  strlcpy(item.id, id, sizeof(item.id));
  copyUtf8(item.note, sizeof(item.note), note);
}

static void addReading(const AEnergyReading &reading) {
  Guard guard;
  int slot = (queueHead + queueCount) % BLE_QUEUE_SIZE;
  if (queueCount == BLE_QUEUE_SIZE) queueHead = (queueHead + 1) % BLE_QUEUE_SIZE; //the oldest one is lost
  else queueCount++;
  queueItems[slot] = reading;
  queueSeq[slot] = nextSeq++;
}

/********* Known devices **************/

static bool macListed(const char (*list)[MAC_ID_LEN], uint8_t count, const char *id) {
  for (uint8_t i = 0; i < count; i++) if (!strcmp(list[i], id)) return true;
  return false;
}

static int typedCount() {
  int count = 0;
  for (auto &device : devices) if (device.used && device.info.type != ENERGY_UNKNOWN) count++;
  return count;
}

static void markSuccess(ABleDevice &device) {
  bool wasLost = device.lost;
  {
    Guard guard;
    device.online = true;
    device.lost = false;
    device.misses = 0;
  }
  if (wasLost) addNotice(EVT_RESTORED, device.info.id, device.info.name);
}

//Returns true when a new scan is worth doing
static bool markMiss(ABleDevice &device) {
  bool nowLost = false, rescan;
  {
    Guard guard;
    device.online = false;
    if (device.misses < 255) device.misses++;
    rescan = device.misses % BLE_LOST_AFTER == 0;
    //A device that was never identified was not found yet, so it cannot be lost
    if (device.misses >= BLE_LOST_AFTER && !device.lost && device.info.type != ENERGY_UNKNOWN) nowLost = device.lost = true;
  }
  if (nowLost) addNotice(EVT_LOST, device.info.id, device.info.name);
  return rescan;
}

static void setType(ABleDevice &device, AEnergyType type) {
  if (device.info.type == type) return;
  {
    Guard guard;
    device.info.type = type;
    device.infoPending = true;
  }
  char note[48];
  snprintf(note, sizeof(note), "%s %s", type == ENERGY_JK ? "JK" : "Atorch", device.info.name);
  addNotice(EVT_FOUND, device.info.id, note);
}

/********* Scan **************/

class ScanCallbacks : public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice *found) override {
    uint64_t address = (uint64_t)found->getAddress();
    bool service = found->isAdvertisingService(SERVICE_UUID);
    Guard guard;
    int slot = 0;
    while (slot < scannedCount && scannedAddress[slot] != address) slot++;
    if (slot == scannedCount) {
      if (scannedCount < MAX_SCAN_RESULTS) {
        scannedCount++;
      } else {
        //Full: a possible energy device takes the place of any other one
        if (!service) return;
        for (slot = 0; slot < MAX_SCAN_RESULTS && scanned[slot].service; slot++) {}
        if (slot == MAX_SCAN_RESULTS) return;
      }
      memset(&scanned[slot], 0, sizeof(scanned[slot]));
      scannedAddress[slot] = address;
      scannedType[slot] = found->getAddress().getType();
      String id = found->getAddress().toString().c_str();
      id.replace(":", "-");
      id.toUpperCase();
      strlcpy(scanned[slot].id, id.c_str(), sizeof(scanned[slot].id));
    }
    scanned[slot].rssi = (int8_t)found->getRSSI();
    scanned[slot].service = scanned[slot].service || service;
    if (found->haveName()) copyUtf8(scanned[slot].name, sizeof(scanned[slot].name), found->getName().c_str());
  }
};
static ScanCallbacks scanCallbacks;

//Adds the candidates of a finished scan to devices. Returns the number of new ones.
static int mergeScan() {
  static AEnergyConfig config;
  getEnergyConfig(config);
  Guard guard;
  for (auto &device : devices) {
    if (device.used && macListed(config.ignore, config.ignoreCount, device.info.id)) device.used = false;
    device.unknown = false;
  }
  int added = 0;
  for (int i = 0; i < scannedCount; i++) {
    const ABleScanResult &result = scanned[i];
    if (!result.service && !macListed(config.add, config.addCount, result.id)) continue;
    if (macListed(config.ignore, config.ignoreCount, result.id)) continue;
    ABleDevice *known = nullptr, *empty = nullptr, *untyped = nullptr;
    for (auto &device : devices) {
      if (device.used && !strcmp(device.info.id, result.id)) known = &device;
      else if (!device.used) empty = &device;
      else if (device.info.type == ENERGY_UNKNOWN && device.misses) untyped = &device;
    }
    if (!known) {
      known = empty ? empty : untyped;
      if (!known) {
        Serial.printf("BLE: no room for %s\n", result.id);
        continue;
      }
      memset(known, 0, sizeof(*known));
      known->used = true;
      strlcpy(known->info.id, result.id, sizeof(known->info.id));
      added++;
    }
    known->address = scannedAddress[i];
    known->addressType = scannedType[i];
    if (result.name[0] && strcmp(known->info.name, result.name)) {
      strlcpy(known->info.name, result.name, sizeof(known->info.name));
      known->infoPending = known->info.type != ENERGY_UNKNOWN;
    }
  }
  return added;
}

//Returns the number of new candidates
static int runScan() {
  AEnergyConfig *config = new AEnergyConfig;
  getEnergyConfig(*config);
  uint32_t duration = config->scanDuration;
  delete config;

  uint32_t ticket = scanTicket;
  {
    Guard guard;
    scannedCount = 0;
  }
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(&scanCallbacks, false);
  scan->setMaxResults(0); //results go to the callback only
  scan->setActiveScan(true); //names usually come in the scan response
  scan->setInterval(100);
  scan->setWindow(50); //half of the time is left for Wi-Fi
  Serial.printf("[%lu] BLE: scan for %u s\n", millis(), duration);
  bool started = scan->start(duration, nullptr, false);
  uint32_t startedAt = millis();
  while (started && scan->isScanning() && millis() - startedAt < (duration + 2) * 1000) {
    if (pauseRequested) break;
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  if (scan->isScanning()) scan->stop();
  vTaskDelay(pdMS_TO_TICKS(50)); //the last callbacks

  int added = mergeScan();
  Serial.printf("[%lu] BLE: scan %s, %d device(s) in range, %d new candidate(s)\n", millis(), started ? "done" : "failed", scannedCount, added);
  if (added) {
    char note[40];
    snprintf(note, sizeof(note), "%d new candidate(s)", added);
    addNotice(EVT_SCAN, "", note);
  }
  scanTicketDone = ticket;
  scanCount = scanCount + 1;
  return added;
}

/********* One connection **************/

static bool sessionConnected(ASession &session) {
  return session.open && session.client->isConnected();
}

static void closeSession(ASession &session) {
  session.open = false;
  session.characteristic = nullptr;
  if (!session.client || !session.client->isConnected()) return;
  session.client->disconnect();
  //The client refuses a new connection until this one is reported closed
  for (int i = 0; i < 40 && session.client->isConnected(); i++) vTaskDelay(pdMS_TO_TICKS(50));
  vTaskDelay(pdMS_TO_TICKS(50));
}

static bool openSession(ASession &session, int deviceIndex) {
  ABleDevice &device = devices[deviceIndex];
  closeSession(session);
  session.device = deviceIndex;
  session.fresh = session.infoSeen = session.foreignLogged = false;
  session.rxChunks = session.rxBytes = 0;
  session.jk.reset();
  session.atorch.reset();
  session.reading.rssi = 0;
  xMessageBufferReset(session.received);

  NimBLEAddress address(device.address, device.addressType);
  uint32_t startedAt = millis();
  if (!session.client->connect(address, true)) {
    Serial.printf("[%lu] BLE: %s did not connect in %lu ms\n", millis(), device.info.id, millis() - startedAt);
    closeSession(session);
    return false;
  }
  NimBLERemoteService *service = session.client->getService(SERVICE_UUID);
  NimBLERemoteCharacteristic *characteristic = service ? service->getCharacteristic(CHARACTERISTIC_UUID) : nullptr;
  MessageBufferHandle_t received = session.received;
  auto cb = [received](NimBLERemoteCharacteristic *, uint8_t *data, size_t length, bool) {
    //Runs in the NimBLE task: copy only. A chunk that does not fit is dropped as a whole.
    xMessageBufferSend(received, data, length, 0);
  };
  //BLE spec requires write-with-response for CCCD; fall back to no-response if a device refuses it
  bool ok = characteristic && characteristic->canNotify() &&
            (characteristic->subscribe(true, cb, true) || characteristic->subscribe(true, cb, false));
  if (!ok) {
    Serial.printf("[%lu] BLE: %s has no usable 0xFFE1\n", millis(), device.info.id);
    if (!characteristic && session.client->isConnected()) device.unknown = device.info.type == ENERGY_UNKNOWN;
    closeSession(session);
    return false;
  }
  session.characteristic = characteristic;
  session.open = true;
  session.frameAt = session.requestedAt = millis();
  Serial.printf("[%lu] BLE: connected to %s %s\n", millis(), device.info.id, device.info.name);
  return true;
}

static void sendJkCommand(ASession &session, uint8_t command) {
  uint8_t frame[JK_COMMAND_LENGTH];
  session.requestedAt = millis();
  if (!sessionConnected(session) || !jkBuildCommand(command, frame)) return;
  //The BMS accepts the write but never confirms it
  session.characteristic->writeValue(frame, sizeof(frame), false);
}

static void takeReading(ASession &session, AEnergyType type) {
  AEnergyReading &reading = session.reading;
  strlcpy(reading.id, devices[session.device].info.id, sizeof(reading.id));
  reading.type = type;
  reading.takenAt = session.frameAt = millis();
  session.fresh = true;
}

static void handleJkFrame(ASession &session) {
  ABleDevice &device = devices[session.device];
  const uint8_t *frame = session.jk.data;
  setType(device, ENERGY_JK);
  switch (frame[4]) {
    case JK_FRAME_SETTINGS:
      device.cellCount = jkDecodeCellCount(frame);
      break;
    case JK_FRAME_DEVICE_INFO: {
      AJkDeviceInfo info;
      jkDecodeDeviceInfo(frame, info);
      session.infoSeen = true;
      device.layout = info.layout;
      Guard guard;
      if (strcmp(device.info.model, info.model) || strcmp(device.info.hardware, info.hardware) || strcmp(device.info.software, info.software)) {
        strlcpy(device.info.model, info.model, sizeof(device.info.model));
        strlcpy(device.info.hardware, info.hardware, sizeof(device.info.hardware));
        strlcpy(device.info.software, info.software, sizeof(device.info.software));
        device.infoPending = true;
      }
      break;
    }
    case JK_FRAME_CELL_INFO:
      jkDecodeCellInfo(frame, device.layout, device.cellCount, session.reading.jk);
      takeReading(session, ENERGY_JK);
      break;
  }
}

static void handleAtorchFrame(ASession &session) {
  const uint8_t *frame = session.atorch.data;
  if (!atorchIsAcReport(frame)) {
    if (frame[2] != 0x01 || session.foreignLogged) return;
    session.foreignLogged = true;
    Serial.printf("BLE: %s is an Atorch meter of type %02X, not supported:", devices[session.device].info.id, frame[3]);
    for (int i = 0; i < session.atorch.length; i++) Serial.printf(" %02X", frame[i]);
    Serial.println();
    return;
  }
  setType(devices[session.device], ENERGY_ATORCH);
  atorchDecode(frame, session.reading.atorch);
  takeReading(session, ENERGY_ATORCH);
}

//Decodes everything received so far
static void pumpSession(ASession &session) {
  static uint8_t chunk[512];
  size_t length;
  while ((length = xMessageBufferReceive(session.received, chunk, sizeof(chunk), 0)) > 0) {
    if (!session.rxChunks) {
      size_t take = length < sizeof(session.rxHead) ? length : sizeof(session.rxHead);
      memcpy(session.rxHead, chunk, take);
    }
    session.rxChunks++;
    session.rxBytes = (uint16_t)(session.rxBytes + length);
    AEnergyType type = devices[session.device].info.type;
    if (type != ENERGY_JK && session.atorch.push(chunk, length)) handleAtorchFrame(session);
    if (type == ENERGY_ATORCH) continue;
    session.jk.beginChunk(chunk, length);
    for (size_t i = 0; i < length; i++) {
      if (session.jk.push(chunk[i])) handleJkFrame(session);
    }
  }
}

//Decodes until the flag is set, the time is over or the link is gone
static bool waitFor(ASession &session, const bool &flag, uint32_t ms) {
  uint32_t startedAt = millis();
  for (;;) {
    pumpSession(session);
    if (flag) return true;
    if (millis() - startedAt >= ms || pauseRequested || !sessionConnected(session)) return false;
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

static void publishReading(ASession &session) {
  if (sessionConnected(session)) session.reading.rssi = (int8_t)session.client->getRssi();
  session.fresh = false;
  addReading(session.reading);
  markSuccess(devices[session.device]);
}

//Finds out the type if needed and requests the data from a BMS
static void startReading(ASession &session) {
  ABleDevice &device = devices[session.device];
  if (device.info.type == ENERGY_ATORCH) return;
  if (device.info.type == ENERGY_UNKNOWN) {
    waitFor(session, session.fresh, BLE_ATORCH_WAIT);
    if (device.info.type == ENERGY_ATORCH) return;
    if (session.foreignLogged) {
      device.unknown = true;
      return;
    }
  }
  sendJkCommand(session, JK_CMD_DEVICE_INFO);
  waitFor(session, session.infoSeen, BLE_JK_WAIT);
  if (device.info.type == ENERGY_JK) {
    sendJkCommand(session, JK_CMD_CELL_INFO);
  } else if (sessionConnected(session) && !pauseRequested) {
    device.unknown = true;
    Serial.printf("[%lu] BLE: %s is neither JK nor Atorch (rx %u chunks, %u bytes", millis(), device.info.id, session.rxChunks, session.rxBytes);
    if (session.rxBytes) {
      Serial.print(", head:");
      size_t n = session.rxBytes < sizeof(session.rxHead) ? session.rxBytes : sizeof(session.rxHead);
      for (size_t i = 0; i < n; i++) Serial.printf(" %02X", session.rxHead[i]);
    }
    Serial.println(")");
  }
}

/********* Poll cycle **************/

static bool readDevice(int index) {
  ASession &session = sessions[0];
  uint32_t startedAt = millis();
  if (!openSession(session, index)) {
    if (pauseRequested || devices[index].unknown || !openSession(session, index)) return false;
  }
  startReading(session);
  while (!session.fresh && !devices[index].unknown && sessionConnected(session) && !pauseRequested && millis() - startedAt < BLE_READ_TIMEOUT) {
    if (waitFor(session, session.fresh, BLE_JK_WAIT)) break;
    if (devices[index].info.type == ENERGY_JK) sendJkCommand(session, JK_CMD_CELL_INFO);
  }
  bool ok = session.fresh;
  if (ok) publishReading(session);
  closeSession(session);
  return ok;
}

//Returns true when a scan should follow
static bool runPoll() {
  uint32_t ticket = pollTicket;
  bool rescan = false;
  for (int i = 0; i < MAX_ENERGY_DEVICES && !pauseRequested; i++) {
    if (!devices[i].used || devices[i].unknown) continue;
    if (readDevice(i) || pauseRequested) continue;
    //Somebody else's device is no reason to search again
    if (markMiss(devices[i]) && !devices[i].unknown) rescan = true;
  }
  int count, online;
  bleDeviceCounts(count, online);
  Serial.printf("[%lu] BLE: poll done, %d of %d device(s) online, free heap %u, min %u, max block %u, stack left %u\n", millis(), online, count,
                ESP.getFreeHeap(), ESP.getMinFreeHeap(), ESP.getMaxAllocHeap(), uxTaskGetStackHighWaterMark(NULL));
  if (!pauseRequested) pollTicketDone = ticket;
  pollCount = pollCount + 1;
  return rescan;
}

/********* Live mode **************/

static bool liveRunning = false;
static uint32_t liveSeen = 0; //generation of the request being served
static uint32_t liveStartedAt = 0, liveTickAt = 0;

static void endLive(const char *note) {
  for (auto &session : sessions) {
    closeSession(session);
    session.device = -1;
  }
  liveRunning = false;
  addNotice(EVT_LIVE, "", note);
}

static bool beginLive() {
  int used = 0, skipped = 0;
  for (auto &session : sessions) session.device = -1;
  for (int i = 0; i < MAX_ENERGY_DEVICES; i++) {
    if (!devices[i].used || devices[i].info.type == ENERGY_UNKNOWN) continue;
    if (used == MAX_LIVE_DEVICES) {
      skipped++;
      continue;
    }
    sessions[used].device = i;
    sessions[used].attempt = 0;
    sessions[used].retryAt = millis();
    used++;
  }
  if (!used) {
    addNotice(EVT_LIVE, "", "no devices");
    return false;
  }
  char note[40];
  snprintf(note, sizeof(note), "start %us %umin, %d skipped", (unsigned)(liveStep / 1000), (unsigned)(liveDuration / 60000), skipped);
  addNotice(EVT_LIVE, "", note);
  liveRunning = true;
  liveStartedAt = 0;
  return true;
}

static void connectLive(ASession &session) {
  static const uint8_t DELAYS[] = {1, 2, 4, 8, 15}; //seconds
  if ((int32_t)(millis() - session.retryAt) < 0) return;
  if (openSession(session, session.device)) {
    session.attempt = 0;
    startReading(session);
    return;
  }
  markMiss(devices[session.device]);
  session.retryAt = millis() + DELAYS[session.attempt] * 1000UL;
  if (session.attempt < sizeof(DELAYS) - 1) session.attempt++;
}

static void serviceLive() {
  for (auto &session : sessions) {
    if (session.device < 0 || pauseRequested) continue;
    if (session.open && !session.client->isConnected()) {
      Serial.printf("[%lu] BLE: link to %s lost\n", millis(), devices[session.device].info.id);
      closeSession(session);
      session.retryAt = millis() + 1000;
    }
    if (!session.open) {
      connectLive(session);
      continue;
    }
    pumpSession(session);
    //After 0x96 the BMS streams on its own. A silent link is asked again, then opened again.
    if (millis() - session.frameAt >= BLE_READ_TIMEOUT) {
      markMiss(devices[session.device]);
      closeSession(session);
      session.retryAt = millis() + 1000;
    } else if (devices[session.device].info.type == ENERGY_JK && millis() - session.frameAt >= BLE_JK_WAIT && millis() - session.requestedAt >= BLE_JK_WAIT) {
      sendJkCommand(session, JK_CMD_CELL_INFO);
    }
  }

  uint32_t now = millis();
  if (!liveStartedAt) { //the time starts after the first connection attempts
    liveStartedAt = now ? now : 1;
    liveTickAt = now;
  }
  if (now - liveStartedAt >= liveDuration) {
    if (liveGeneration == liveSeen) liveRequested = false; //a newer request stays
    return;
  }
  if ((int32_t)(now - liveTickAt) < 0) return;
  bool any = false;
  for (auto &session : sessions) {
    if (session.device < 0 || !session.fresh) continue;
    publishReading(session);
    any = true;
  }
  if (!any) return; //the step starts when the first frame arrives
  liveTickAt += liveStep;
  if ((int32_t)(now - liveTickAt) >= 0) liveTickAt = now + liveStep;
}

/********* Task **************/

static void bleTask(void *) {
  bool scanDue = true, pollDue = false;
  bool scanTried = false; //one search per poll cycle when no device is known
  uint32_t scannedAt = 0, polledAt = millis();
  for (;;) {
    if (pauseRequested) {
      for (auto &session : sessions) closeSession(session);
      pauseReached = true;
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    pauseReached = false;

    //A newer request, or the end of the time, replaces the running live mode
    uint32_t generation = liveGeneration;
    if (liveRunning && (!liveRequested || generation != liveSeen)) {
      endLive("stop");
      polledAt = millis();
    }
    if (liveRequested && !liveRunning) {
      liveSeen = generation;
      if (!beginLive()) liveRequested = false;
    }
    if (liveRunning) {
      pollTicketDone = pollTicket; //fresh data is being written anyway
      serviceLive();
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }

    static AEnergyConfig config;
    getEnergyConfig(config);
    if (millis() - polledAt >= config.pollInterval * 1000 || pollTicket != pollTicketDone) pollDue = true;
    if (millis() - scannedAt >= config.scanInterval * 1000 || scanTicket != scanTicketDone) scanDue = true;
    if (pollDue && !scanTried && !typedCount()) scanDue = true;

    if (scanDue) {
      scanDue = false;
      if (runScan()) pollDue = true;
      scannedAt = millis();
      scanTried = true;
      continue; //a pause or live request may be waiting
    }
    if (pollDue) {
      pollDue = false;
      polledAt = millis();
      scanDue = runPoll();
      scanTried = false;
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

void bleCollectorBegin() {
  lock = xSemaphoreCreateMutex();
  NimBLEDevice::init("");
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  for (auto &session : sessions) {
    session.device = -1;
    session.received = xMessageBufferCreate(1536);
    session.client = NimBLEDevice::createClient();
    session.client->setConnectTimeout(BLE_CONNECT_TIMEOUT);
  }
  bool ok = xTaskCreatePinnedToCore(bleTask, "ble", BLE_TASK_STACK, NULL, 1, NULL, 1) == pdPASS;
  Serial.printf("[%lu] BLE: task %s, free heap %u\n", millis(), ok ? "started" : "not created", ESP.getFreeHeap());
}

/********* Interface for loop() **************/

uint32_t bleRequestScan() {
  scanTicket = scanTicket + 1;
  return scanTicket;
}

bool bleScanDone(uint32_t ticket) {
  return (int32_t)(scanTicketDone - ticket) >= 0;
}

uint32_t bleRequestPoll() {
  pollTicket = pollTicket + 1;
  return pollTicket;
}

bool blePollDone(uint32_t ticket) {
  return (int32_t)(pollTicketDone - ticket) >= 0;
}

void bleStartLive(uint32_t stepSeconds, uint32_t minutes) {
  liveStep = stepSeconds * 1000;
  liveDuration = minutes * 60000;
  liveGeneration = liveGeneration + 1;
  liveRequested = true;
}

void bleStopLive() {
  liveRequested = false;
}

bool bleLiveActive() {
  return liveRequested;
}

void blePause(bool paused) {
  if (!lock) return;
  if (paused) pauseReached = false;
  pauseRequested = paused;
  uint32_t startedAt = millis();
  while (paused && !pauseReached && millis() - startedAt < 8000) delay(20);
}

uint32_t blePollCount() {
  return pollCount;
}

uint32_t bleScanCount() {
  return scanCount;
}

void bleDeviceCounts(int &count, int &online) {
  Guard guard;
  count = online = 0;
  for (auto &device : devices) {
    if (!device.used || device.info.type == ENERGY_UNKNOWN) continue;
    count++;
    if (device.online) online++;
  }
}

int bleCopyScan(ABleScanResult *out, int size) {
  Guard guard;
  int count = scannedCount < size ? scannedCount : size;
  memcpy(out, scanned, count * sizeof(ABleScanResult));
  return count;
}

bool bleTakeNotice(ABleNotice &out) {
  Guard guard;
  if (!noticeCount) return false;
  out = notices[noticeHead];
  noticeHead = (noticeHead + 1) % BLE_NOTICE_SIZE;
  noticeCount--;
  return true;
}

bool blePeekInfo(ABleDeviceInfo &out) {
  Guard guard;
  for (auto &device : devices) {
    if (!device.used || !device.infoPending) continue;
    out = device.info;
    return true;
  }
  return false;
}

void bleInfoStored(const ABleDeviceInfo &info) {
  Guard guard;
  for (auto &device : devices) {
    //Changed while it was being stored: leave it pending
    if (device.used && !memcmp(&device.info, &info, sizeof(info))) device.infoPending = false;
  }
}

bool blePeekReading(AEnergyReading &out, uint32_t &seq, bool &newest) {
  Guard guard;
  if (!queueCount) return false;
  out = queueItems[queueHead];
  seq = queueSeq[queueHead];
  newest = true;
  for (int i = 1; i < queueCount; i++) {
    if (!strcmp(queueItems[(queueHead + i) % BLE_QUEUE_SIZE].id, out.id)) newest = false;
  }
  return true;
}

void bleDropReading(uint32_t seq) {
  Guard guard;
  if (!queueCount || queueSeq[queueHead] != seq) return; //already pushed out by a newer reading
  queueHead = (queueHead + 1) % BLE_QUEUE_SIZE;
  queueCount--;
}
