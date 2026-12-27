#ifndef AFirebase_h
#define AFirebase_h

#include "AWiFi.h"
#include "ANTPTime.h"
#include "AEventLog.h"
#include "ADiagnostics.h"
#include "ADeviceConfig.h"
#include "ABleCollector.h"

//Written by scripts/build.ps1: build time and commit
#if __has_include("AVersion.h")
#include "AVersion.h"
#endif
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION __DATE__ " " __TIME__
#endif

//Firebase related
#include <FirebaseESP32.h>
#include <addons/TokenHelper.h>
#include <addons/RTDBHelper.h>

//personal passwords predefined
#include "secret.h"
//or override below
#ifndef SECRET_H
#define API_KEY "fire base api key"
#define USER_EMAIL "user@server.com"
#define USER_PASSWORD "123456"
#define DATABASE_URL "https://database name.firebaseio.com" 
#endif

/********* Firebase **************/
/* Define the Firebase Data object */
FirebaseData fbdo;
FirebaseData stream;
/* Define the FirebaseAuth data for authentication data */
FirebaseAuth auth;
/* Define the FirebaseConfig data for config data */
FirebaseConfig config;
volatile bool fbCommandRefreshReceived = false;
volatile bool fbCommandDiagnosticsReceived = false; //set only by a live "refresh", never by one replayed on stream connect
volatile bool fbCommandResetReceived = false;
volatile bool fbCommandSaveConfigReceived = false;
volatile bool fbCommandLoadConfigReceived = false;
volatile bool fbCommandRescanReceived = false;
volatile bool fbCommandLiveReceived = false;
volatile int fbCommandLiveSeconds = 0; //0 and 0 = stop, -1 = the command was not understood
volatile int fbCommandLiveMinutes = 0;

String startTime = "";

enum FbState { FB_IDLE, FB_AUTH, FB_RUNNING };
static FbState fbState = FB_IDLE; //used by loop() only
static volatile bool fbAuthDone = false;
static TaskHandle_t fbAuthTaskHandle = NULL;

#define FB_AUTH_RETRY_INTERVAL 10000 //ms between sign-in attempts
#define FB_REFRESH_PAUSE 60000 //ms to leave Firebase alone after a token refresh that hung on the network

//The only check to use before a Firebase call. Never call Firebase.ready() from loop() directly:
//before the first token it does not return until the sign-in succeeds.
bool fbReady() {
  static bool paused = false;
  static uint32_t pausedAt = 0;
  if (fbState != FB_RUNNING || !wifiReady()) return false;
  if (paused && millis() - pausedAt < FB_REFRESH_PAUSE) return false;
  uint32_t started = millis();
  bool ready = Firebase.ready();
  paused = !ready && millis() - started > 1000;
  pausedAt = millis();
  return ready;
}

static bool fbPutString(const char *what, const String &path, const String &value) {
  bool ok = Firebase.setString(fbdo, path.c_str(), value.c_str());
  Serial.printf("%s to %s... %s\n", what, path.c_str(), ok ? "ok" : fbdo.errorReason().c_str());
  return ok;
}

static bool fbPutJson(const char *what, const String &path, FirebaseJson &json) {
  bool ok = Firebase.set(fbdo, path.c_str(), json);
  Serial.printf("%s to %s... %s\n", what, path.c_str(), ok ? "ok" : fbdo.errorReason().c_str());
  return ok;
}

//State of the board itself: that it is alive and how many devices answer.
//Stops at the first failure: without internet every further request would block until its timeout.
//The caller repeats the upload later.
bool fbStoreSensorData(void){
  //upload to DB

  if (!fbReady()) return false;

  String timePath =  getTimeAsPath(); // yyyy/mm/dd/hh/nn or empty is error
  if (!timePath.length()) return false;

  if (startTime == ""){
    if (!fbPutString("Store start time", "/sensors/" + deviceId + "/start/time", timePath)) return false;
    if (!fbPutString("Store sensor id", "/sensorsList/" + deviceId + "/mac", mac)) return false;
    if (!fbPutString("Insert uptime information", "/uptime/" + deviceId + "/" + timePath + "/last_time", timePath)) return false;
    startTime = timePath;//update start time when new sensors added
  } else {
    if (!fbPutString("Update uptime information", "/uptime/" + deviceId + "/" + startTime + "/last_time", timePath)) return false;
  }

  if (ip == "") {
    String currentIp = WiFi.localIP().toString();
    if (!fbPutString("Store sensor IP", "/sensorsList/" + deviceId + "/ip", currentIp)) return false;
    ip = currentIp;
  }

  //No "r" and no "t" here: the web app takes them for a light and for a thermometer
  int devices, online;
  bleDeviceCounts(devices, online);
  FirebaseJson json;
  json.set("time", timePath);
  json.set("devices", devices);
  json.set("online", online);
  json.set("freeHeap", (int)ESP.getFreeHeap());
  json.set("minFreeHeap", (int)ESP.getMinFreeHeap());
  json.set("maxAllocHeap", (int)ESP.getMaxAllocHeap());
  return fbPutJson("Store last state", "/sensors/" + deviceId + "/last", json);
}

//One reading per call, so OTA and Wi-Fi are served between the requests.
//Returns false on failure; the reading stays in the queue.
bool fbStoreReading(void) {
  static AEnergyReading reading; //only loop() gets here
  static char text[1500];
  uint32_t seq;
  bool newest;
  if (!blePeekReading(reading, seq, newest)) return true;
  if (!fbReady()) return false;
  time_t takenAt = getLocalTimeAt(reading.takenAt);
  if (!takenAt) return false;

  size_t length = energyReadingToJson(reading, text, sizeof(text) - 64);
  if (!length) {
    Serial.printf("Reading of %s does not fit\n", reading.id);
    bleDropReading(seq);
    return true;
  }
  String timePath = formatTimePathSeconds(takenAt);

  strcpy(text + length, "}");
  FirebaseJson json;
  json.setJsonData(text);
  if (!fbPutJson("Store reading", "/energy/" + deviceId + "/" + reading.id + "/" + timePath, json)) return false;

  if (newest) {
    snprintf(text + length, sizeof(text) - length, ",\"time\":\"%s\",\"rssi\":%d}", timePath.c_str(), reading.rssi);
    json.clear();
    json.setJsonData(text);
    if (!fbPutJson("Store last reading", "/sensors/" + deviceId + "/devices/" + reading.id + "/last", json)) return false;
  }
  bleDropReading(seq);
  return true;
}

//Description of one found device. Returns false on failure; it is repeated later.
bool fbStoreDeviceInfo(void) {
  ABleDeviceInfo info;
  if (!blePeekInfo(info)) return true;
  if (!fbReady()) return false;
  String bleMac = info.id;
  bleMac.replace("-", ":");
  FirebaseJson json;
  json.set("type", String(info.type == ENERGY_JK ? "JK" : "Atorch"));
  json.set("mac", bleMac);
  if (info.name[0]) json.set("name", String(info.name));
  if (info.model[0]) json.set("model", String(info.model));
  if (info.hardware[0]) json.set("hw", String(info.hardware));
  if (info.software[0]) json.set("sw", String(info.software));
  if (!fbPutJson("Store device info", "/sensors/" + deviceId + "/devices/" + info.id + "/info", json)) return false;
  bleInfoStored(info);
  return true;
}

//JK BMS settings (frame 0x01). Uploaded on first read and whenever a setting changes.
bool fbStoreDeviceSettings(void) {
  static ABleDeviceSettings settings;
  static char text[1024];
  if (!blePeekSettings(settings)) return true;
  if (!fbReady()) return false;
  String timePath = getTimeAsPath();
  if (!timePath.length()) return false;

  size_t length = jkSettingsToJson(settings.jk, text, sizeof(text) - 48);
  if (!length) {
    Serial.printf("Settings of %s do not fit\n", settings.id);
    bleSettingsStored(settings);
    return true;
  }
  snprintf(text + length, sizeof(text) - length, ",\"time\":\"%s\"}", timePath.c_str());
  FirebaseJson json;
  json.setJsonData(text);
  if (!fbPutJson("Store device settings", "/sensors/" + deviceId + "/devices/" + settings.id + "/settings", json)) return false;
  bleSettingsStored(settings);
  return true;
}

bool fbStoreScan(void) {
  if (!fbReady()) return false;
  String timePath = getTimeAsPath();
  if (!timePath.length()) return false;
  static ABleScanResult results[MAX_SCAN_RESULTS];
  int count = bleCopyScan(results, MAX_SCAN_RESULTS);
  FirebaseJson json;
  json.set("time", timePath);
  json.set("count", count);
  FirebaseJson found;
  for (int i = 0; i < count; i++) {
    FirebaseJson item;
    if (results[i].name[0]) item.set("name", String(results[i].name));
    item.set("rssi", (int)results[i].rssi);
    item.set("ffe0", results[i].service);
    item.set("conn", results[i].connectable);
    found.set(results[i].id, item);
  }
  if (count) json.set("found", found);
  return fbPutJson("Store scan", "/sensors/" + deviceId + "/scan", json);
}

//Writes the current ip and the whole diagnostics object in one request. mac, position and other children stay.
//On failure returns false and fills reason.
bool fbStoreDiagnostics(bool live, String &reason) {
  if (!live) {
    reason = "diagnostics skipped, send refresh again";
    return false;
  }
  if (!fbReady() || !deviceId.length()) {
    reason = "diagnostics not connected";
    return false;
  }

  ADiagnosticsApp app;
  app.deviceType = "Esp32-Energy-Collector";
  app.firmwareVersion = FIRMWARE_VERSION;

  FirebaseJson diagnostics;
  diagnosticsCollect(diagnostics, app);
  //Firebase replaces this with its own Unix time in milliseconds
  FirebaseJson serverTime;
  serverTime.add(".sv", "timestamp");
  diagnostics.add("updatedAt", serverTime);

  String currentIp = WiFi.localIP().toString();
  FirebaseJson json;
  json.add("ip", currentIp);
  json.add("diagnostics", diagnostics);

  String currentPath = "/sensorsList/" + deviceId;
  bool ok = Firebase.updateNode(fbdo, currentPath.c_str(), json);
  if (ok) ip = currentIp; //fbStoreSensorData has no need to write it again
  else reason = "diagnostics " + fbdo.errorReason();
  Serial.printf("Store diagnostics to %s... %s\n", currentPath.c_str(), ok ? "ok" : reason.c_str());
  return ok;
}

bool fbCommandWaiting(void) {
  return fbCommandRefreshReceived || fbCommandResetReceived || fbCommandRescanReceived || fbCommandLiveReceived ||
         fbCommandSaveConfigReceived || fbCommandLoadConfigReceived;
}

//The answer replaces the command in Firebase. A newer command is already there and gets its own answer.
void fbClearCommand(void) {
  if (fbCommandWaiting() || !fbReady()) return;
  String timePath =  getTimeAsPath(); // yyyy/mm/dd/hh/nn or empty is error
  fbPutString("Clear command", "/commands/" + mac, "Done " + timePath);
}

void fbFailCommand(const String &reason) {
  if (fbCommandWaiting() || !fbReady()) return;
  fbPutString("Command error", "/commands/" + mac, "Error " + reason);
}

//"live:<seconds>:<minutes>" or "live:off". The values are checked in loop().
static void parseLiveCommand(const String &str) {
  int seconds = -1, minutes = -1;
  char extra;
  if (str == "live:off") seconds = minutes = 0;
  else if (sscanf(str.c_str(), "live:%d:%d%c", &seconds, &minutes, &extra) != 2 || seconds <= 0 || minutes <= 0) seconds = minutes = -1;
  fbCommandLiveSeconds = seconds;
  fbCommandLiveMinutes = minutes;
  fbCommandLiveReceived = true;
}

void firebaseStreamCallback(StreamData data) {
  Serial.println("Function : firebaseStreamCallback:");
  Serial.printf("sream path : %s\nevent path : %s\ndata type : %s\nevent type : %s\n",
                data.streamPath().c_str(),
                data.dataPath().c_str(),
                data.dataType().c_str(),
                data.eventType().c_str());
  Serial.print("data : ");
  printResult(data); //see addons/RTDBHelper.h

  //This is the size of stream payload received (current and max value)
  //Max payload size is the payload size under the stream path since the stream connected
  //and read once and will not update until stream reconnection takes place.
  //This max value will be zero as no payload received in case of ESP8266 which
  //BearSSL reserved Rx buffer size is less than the actual stream payload.
  Serial.printf("Received stream payload size: %d (Max. %d)\n\n", data.payloadLength(), data.maxPayloadLength());

  //Due to limited of stack memory, do not perform any task that used large memory here especially starting connect to server.
  //Just set this flag and check it status later.
  
  //Only the value of /commands/<own mac> is a command for this device
  if (!mac.length() || !data.streamPath().endsWith("commands/" + mac) || data.dataPath() != "/") {
    Serial.println("Command ignored: not addressed to this device");
    return;
  }

  if (data.dataTypeEnum() != fb_esp_rtdb_data_type_string) return;
  String str = data.to<String>();

  if (str == "refresh") { //command that request fresh readings of all devices and the diagnostics
    //On every connect the stream first sends the value already stored, which can be an old command.
    //maxPayloadLength restarts on connect, so that first value is the longest so far. A live "refresh" is
    //shorter than the "Done ..." or "Error ..." it replaces.
    bool replayed = data.payloadLength() >= data.maxPayloadLength();
    if (!replayed) fbCommandDiagnosticsReceived = true;
    fbCommandRefreshReceived = true; //last: loop() reads the flag above after this one
  }
  
  if (str == "rescan") //command to search for Bluetooth devices now
    fbCommandRescanReceived = true;

  if (str.startsWith("live:")) //command to write readings more often for some time
    parseLiveCommand(str);

  if (str == "reset") //command that clear information in EEPROM sort of factory reset. Hardcoded defaults will be used
    fbCommandResetReceived = true;
  
  if (str == "save-config" || str == "save") //command to save Device Config JSON to Firebase
    fbCommandSaveConfigReceived = true;
  
  if (str == "load-config" || str == "load") //command to load Device Config from Firebase
    fbCommandLoadConfigReceived = true;
}

void firebaseStreamTimeoutCallback(bool timeout) {
  //Serial.printf("Function : firebaseStreamTimeoutCallback: %u\n", millis());
  if (timeout)
    Serial.println("Firebase stream timed out, resuming...\n");

  if (!stream.httpConnected())
    Serial.printf("Firebase error code: %d, reason: %s\n\n", stream.httpCode(), stream.errorReason().c_str());
}

//The library repeats a failed sign-in at once and forever. Holding the task here paces the attempts and,
//while Wi-Fi is down, keeps the library from starting a request it would never finish.
static void fbTokenStatusCallback(TokenInfo info) {
  tokenStatusCallback(info); //see addons/TokenHelper.h
  if (info.status != token_status_error || xTaskGetCurrentTaskHandle() != fbAuthTaskHandle) return;
  do {
    vTaskDelay(pdMS_TO_TICKS(FB_AUTH_RETRY_INTERVAL));
  } while (!wifiReady());
}

//First sign-in. Firebase.ready() blocks until a token arrives, so it must not run in loop().
//loop() does not touch Firebase until fbAuthDone is set. Later token refreshes are single bounded requests.
static void fbAuthTask(void *) {
  Firebase.begin(&config, &auth);
  while (!Firebase.ready()) vTaskDelay(pdMS_TO_TICKS(500));
  fbAuthTaskHandle = NULL;
  fbAuthDone = true;
  vTaskDelete(NULL);
}

static bool startFirebaseAuth(void){
  //Firebase initialization
  Serial.printf("Firebase Client v%s\n\n", FIREBASE_CLIENT_VERSION);
  config.api_key = API_KEY;
  config.database_url = DATABASE_URL;
  auth.user.email = USER_EMAIL;
  auth.user.password = USER_PASSWORD;
  Firebase.reconnectWiFi(false); //handleWiFi() is the only one who reconnects
  fbdo.setResponseSize(4096);
  // Assign the callback function for the long running token generation task 
  config.token_status_callback = fbTokenStatusCallback;
  // Assign the maximum retry of token generation 
  config.max_token_generation_retry = 5;
  // Report a lost connection quickly, so that fbTokenStatusCallback holds the sign-in
  config.timeout.tokenGenerationError = 1000;
  return xTaskCreatePinnedToCore(fbAuthTask, "fbAuth", 8192, NULL, 1, &fbAuthTaskHandle, 1) == pdPASS;
}

//Once per boot. After that the library restores the stream itself when the connection is back.
static void startFirebaseStream(void){
  String path = "/commands/" + mac;
  //create path for commands listener before
  fbPutString("Initializing command path", path, "Initializing commands");
  //listener on data change
  Serial.printf("[%lu] Firebase: listening to %s\n", millis(), path.c_str());
  if (!Firebase.beginStream(stream, path))
    Serial.printf("Firebase listen sream begin error, %s\n\n", stream.errorReason().c_str());
  Firebase.setStreamCallback(stream, firebaseStreamCallback, firebaseStreamTimeoutCallback);
}

//Called from loop(). Brings Firebase up once, after the first station IP, then keeps the token fresh.
void handleFirebase(void){
  static bool startFailed = false;
  static uint32_t startFailedAt = 0;

  if (!wifiReady() || !mac.length() || !deviceId.length()) return;

  switch (fbState) {
    case FB_IDLE:
      if (startFailed && millis() - startFailedAt < FB_AUTH_RETRY_INTERVAL) return;
      startFailed = !startFirebaseAuth();
      startFailedAt = millis();
      Serial.printf("[%lu] Firebase: sign-in %s\n", millis(), startFailed ? "task not created" : "started");
      if (!startFailed) fbState = FB_AUTH;
      break;
    case FB_AUTH:
      if (!fbAuthDone) return;
      Serial.printf("[%lu] Firebase: signed in\n", millis());
      startFirebaseStream();
      fbState = FB_RUNNING;
      break;
    case FB_RUNNING:
      fbReady();
      break;
  }
}

void saveConfigToFirebase(void) {
  FirebaseJson json;
  json.setJsonData(deviceConfig);
  if (fbPutJson("Store config", "/sensors/" + deviceId + "/config", json)) fbClearCommand();
  else fbFailCommand(fbdo.errorReason());
}

void loadConfigFromFirebase(void) {
  String currentPath = "/sensors/" + deviceId + "/config";

  bool res = Firebase.getJSON(fbdo, currentPath.c_str());
  // to<String>() is empty for a JSON node; the body is in payload().
  String payload = res ? fbdo.payload() : String();
  String reason = res ? String() : fbdo.errorReason();
  Serial.printf("Load config from %s... %s\n", currentPath.c_str(), res ? "ok" : reason.c_str());
  if (!res) {
    fbFailCommand(reason);
    return;
  }
  payload.trim();
  if (!payload.length() || !readDeviceConfig(payload, &reason)) {
    fbFailCommand(payload.length() ? reason : "empty payload");
    return;
  }
  eventLogPush(EVT_CONFIG, "", "load");
  bleRequestScan(); //the lists add and ignore are applied after a scan

  fbClearCommand();
}

void resetConfig(void) {
  clearAllPreferences();
  if (readDeviceConfig()) eventLogPush(EVT_CONFIG, "", "reset");

  fbClearCommand();
}

#endif
