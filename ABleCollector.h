#ifndef ABleCollector_h
#define ABleCollector_h

#include <Arduino.h>
#include "AEnergyDevice.h"
#include "AEventLog.h"

//Finds JK BMS and Atorch meters by service 0xFFE0 and reads them.
//Connecting blocks for seconds, so all Bluetooth work runs in its own task.
//The functions below only exchange data with that task and are called from loop().

#define MAX_ENERGY_DEVICES 8
#define MAX_LIVE_DEVICES 3 //NimBLE keeps up to 3 connections
#define MAX_SCAN_RESULTS 32

struct ABleDeviceInfo {
  char id[18];  //Bluetooth MAC with dashes
  char name[32];
  char model[17];
  char hardware[9];
  char software[9];
  AEnergyType type;
};

struct ABleDeviceSettings {
  char id[18];  //Bluetooth MAC with dashes
  AJkSettings jk;
};

struct ABleScanResult {
  char id[18];
  char name[32];
  int8_t rssi;
  bool service; //advertises 0xFFE0
  bool connectable;
};

struct ABleNotice {
  AEventSrc src;
  char id[18];
  char note[40];
};

void bleCollectorBegin();

//Requests return a ticket; the matching ...Done() turns true when the work is finished
uint32_t bleRequestScan();
bool bleScanDone(uint32_t ticket);
uint32_t bleRequestPoll();
bool blePollDone(uint32_t ticket);

void bleStartLive(uint32_t stepSeconds, uint32_t minutes);
void bleStopLive();
bool bleLiveActive();

//Closes the connections and holds the task, for example during OTA. Waits up to 8 seconds.
void blePause(bool paused);

//The Bluetooth restart does not come back: only a restart of the board helps
bool bleStackHung();
//Restarting Bluetooth did not bring the connections back
bool bleBoardRestartWanted();

uint32_t blePollCount(); //grows after every finished poll cycle
uint32_t bleScanCount(); //grows after every finished scan
void bleDeviceCounts(int &devices, int &online);
int bleCopyScan(ABleScanResult *out, int size);

bool bleTakeNotice(ABleNotice &out);

//Device descriptions that are not in Firebase yet
bool blePeekInfo(ABleDeviceInfo &out);
void bleInfoStored(const ABleDeviceInfo &info);

//JK BMS settings that are not in Firebase yet (uploaded on first read and when changed)
bool blePeekSettings(ABleDeviceSettings &out);
void bleSettingsStored(const ABleDeviceSettings &settings);

//Oldest reading not in Firebase yet. newest: no later reading of the same device is waiting.
bool blePeekReading(AEnergyReading &out, uint32_t &seq, bool &newest);
void bleDropReading(uint32_t seq);

#endif
