#include "ADeviceConfig.h"
#include "AWiFi.h"
#include "ABasicOTA.h"
#include "ADirectOTA.h"
#include "ANTPTime.h"
#include "AFirebase.h"
#include "ABleCollector.h"
#include "AEventLog.h"
#include "AEnergySelfTest.h"
#include <Preferences.h>

//General configuration. Intervals of reading and scanning are in the device config, see ADeviceConfigDefault.h
#define UPLOAD_RETRY_INTERVAL 30 //interval in seconds to repeat a failed upload
#define LIVE_STATE_INTERVAL 60 //interval in seconds to update the state of the board in live mode
#define RECOVER_RESTART_INTERVAL (6 * 3600) //seconds between restarts of the board because of Bluetooth
#define COMMAND_TIMEOUT 300 //seconds to wait for Bluetooth before a command is answered with an error

bool statePending = true; //state of the board not yet stored in Firebase; true at boot for the first upload
bool scanPending = false; //result of the last scan not yet stored in Firebase
bool uploadFailed = false;
uint32_t uploadFailedAt, stateStoredAt;
String uploadError;

//Command that waits for the Bluetooth task
enum PendingCommand { PENDING_NONE, PENDING_REFRESH, PENDING_RESCAN };
PendingCommand pendingCommand = PENDING_NONE;
uint32_t pendingTicket, pendingSince;
String pendingError;
bool pendingDiagnostics = false; //the diagnostics of this refresh were not stored, one more attempt is left

void setup() {
  // put your setup code here, to run once:
  Serial.begin(115200);
  Serial.printf("Firmware %s\n", FIRMWARE_VERSION);

#ifdef ENERGY_SELF_TEST
  energySelfTest([](const char *line) { Serial.println(line); });
#endif

  eventLogBegin();

  if (!readDeviceConfig()) { //a damaged copy in EEPROM must not stop the device
    clearAllPreferences();
    readDeviceConfig();
  }

  //Reset reason reaches NVS before the Wi-Fi startup delay.
  eventLogBoot();

  initDeviceId();

  //Readings are collected and queued even when there is no Wi-Fi
  bleCollectorBegin();

  //OTA and Firebase start from loop() when the station gets an IP
  initBasicOTA();
  initWiFi();

  Serial.printf("[%lu] Setup done\n", millis());
}

//Remembers the failure, so without internet the next attempt comes only after UPLOAD_RETRY_INTERVAL
bool uploadResult(bool ok) {
  uploadFailed = !ok;
  if (!ok) {
    uploadFailedAt = millis();
    uploadError = fbdo.errorReason();
  }
  return ok;
}

void startPending(PendingCommand command, uint32_t ticket) {
  pendingCommand = command;
  pendingTicket = ticket;
  pendingSince = millis();
}

//Process commands received from webapp
void handleCommands() {
  if (fbCommandResetReceived) {
    fbCommandResetReceived = false;
    resetConfig();
  }
  //These need Firebase. If the connection was lost after the command, they wait for it.
  if (!fbCommandWaiting() || !fbReady()) return;

  if (fbCommandSaveConfigReceived) {
    fbCommandSaveConfigReceived = false;
    saveConfigToFirebase();
  }
  if (fbCommandLoadConfigReceived) {
    fbCommandLoadConfigReceived = false;
    loadConfigFromFirebase();
  }
  if (fbCommandRescanReceived) {
    fbCommandRescanReceived = false;
    if (bleLiveActive()) fbFailCommand("live is running, send live:off first");
    else startPending(PENDING_RESCAN, bleRequestScan());
  }
  if (fbCommandLiveReceived) {
    fbCommandLiveReceived = false;
    int seconds = fbCommandLiveSeconds, minutes = fbCommandLiveMinutes;
    int devices, online;
    bleDeviceCounts(devices, online);
    if (seconds == 0) {
      bleStopLive();
      fbClearCommand();
    } else if (seconds < 5 || seconds > 60 || minutes < 1 || minutes > 60) {
      fbFailCommand("use live:<5..60 seconds>:<1..60 minutes> or live:off");
    } else if (!devices) {
      fbFailCommand("no devices found, send rescan");
    } else {
      bleStartLive(seconds, minutes);
      fbClearCommand();
    }
  }
  if (fbCommandRefreshReceived) {
    fbCommandRefreshReceived = false;
    bool diagnosticsRequested = fbCommandDiagnosticsReceived;
    fbCommandDiagnosticsReceived = false;
    pendingError = "";
    pendingDiagnostics = !fbStoreDiagnostics(diagnosticsRequested, pendingError) && diagnosticsRequested;
    startPending(PENDING_REFRESH, bleRequestPoll());
  }
}

//Answers a command after the Bluetooth task did its part and the result is in Firebase
void handlePending() {
  if (pendingCommand == PENDING_NONE) return;
  bool timeout = millis() - pendingSince >= COMMAND_TIMEOUT * 1000UL;
  bool done = pendingCommand == PENDING_REFRESH ? blePollDone(pendingTicket) : bleScanDone(pendingTicket);
  if (!done && !timeout) return;

  static AEnergyReading reading;
  uint32_t seq;
  bool newest;
  bool uploaded = !statePending && !scanPending && (bleLiveActive() || !blePeekReading(reading, seq, newest));
  if (done && !uploaded && !uploadFailed && !timeout) return; //still uploading
  if (!fbReady()) return;

  if (pendingCommand == PENDING_REFRESH && pendingDiagnostics) {
    pendingDiagnostics = false;
    String reason;
    pendingError = fbStoreDiagnostics(true, reason) ? String() : reason;
  }

  String error = pendingCommand == PENDING_REFRESH ? pendingError : String();
  if (!done) error = "bluetooth did not answer in time";
  else if (!uploaded) error = "upload " + uploadError;
  pendingCommand = PENDING_NONE;
  if (error.length()) fbFailCommand(error);
  else fbClearCommand();
}

//One request per pass: OTA, Wi-Fi and commands are served in between
void handleUploads() {
  static uint32_t polls = 0, scans = 0;
  if (polls != blePollCount()) {
    polls = blePollCount();
    statePending = true;
  }
  if (scans != bleScanCount()) {
    scans = bleScanCount();
    scanPending = true;
  }
  if (bleLiveActive() && millis() - stateStoredAt >= LIVE_STATE_INTERVAL * 1000UL) statePending = true;

  if (uploadFailed && millis() - uploadFailedAt < UPLOAD_RETRY_INTERVAL * 1000UL) return;
  if (!fbReady() || !getNow()) return;

  if (statePending) {
    if (!uploadResult(fbStoreSensorData())) return;
    statePending = false;
    stateStoredAt = millis();
    return;
  }
  if (scanPending) {
    if (uploadResult(fbStoreScan())) scanPending = false;
    return;
  }
  if (!uploadResult(fbStoreDeviceInfo())) return;
  if (!uploadResult(fbStoreDeviceSettings())) return;
  uploadResult(fbStoreReading());
}

//Last resort when Bluetooth does not connect even after its own restart
void handleRecovery() {
  bool hung = bleStackHung();
  if (!hung) {
    if (!bleBoardRestartWanted() || bleLiveActive() || pendingCommand != PENDING_NONE || fbCommandWaiting()) return;
    static AEnergyReading reading;
    uint32_t seq;
    bool newest;
    if (blePeekReading(reading, seq, newest)) return; //a restart would lose it
  }
  static uint32_t checkedAt = 0;
  if (!hung && checkedAt && millis() - checkedAt < 60000) return;
  checkedAt = millis();

  time_t now = getCachedNow();
  if (!hung && !now) return; //the interval cannot be checked
  Preferences prefs;
  if (!prefs.begin("recover", false)) {
    if (!hung) return;
  } else {
    uint32_t last = prefs.getULong("restart", 0);
    bool early = last && (uint32_t)now >= last && (uint32_t)now - last < RECOVER_RESTART_INTERVAL;
    //A hung Bluetooth collects nothing until the restart, so it does not wait for the interval
    bool allowed = hung || !early;
    if (allowed && now && !prefs.putULong("restart", (uint32_t)now)) allowed = hung; //without the mark it could repeat endlessly
    prefs.end();
    if (!allowed) return;
  }
  eventLogPush(EVT_RECOVER, "", hung ? "board restart, bluetooth hung" : "board restart");
  Serial.flush();
  ESP.restart();
}

void loop() {
  static bool loopStarted = false;
  if (!loopStarted) {
    loopStarted = true;
    Serial.printf("[%lu] Loop started\n", millis());
  }

  //Configuration portal and Wi-Fi reconnect
  handleWiFi();

  //Handle OTA requests if needed
  handleBasicOTA();
  handleDirectOTA();

  //Handle Firebase start and authentication
  handleFirebase();

  //Changes reported by the Bluetooth task
  ABleNotice notice;
  if (bleTakeNotice(notice)) eventLogPush(notice.src, notice.id, notice.note);

  handleCommands();

  //Persist and upload the journal
  eventLogService();

  handleUploads();

  handlePending();

  handleRecovery();

  delay(2); //the Bluetooth task has the same priority on the same core
}
