#ifndef ADeviceConfig_h
#define ADeviceConfig_h

#include <Arduino.h>

#define MAX_CONFIG_MACS 16
#define MAC_ID_LEN 18 //AA-BB-CC-DD-EE-FF and the terminating zero

struct AEnergyConfig {
  uint32_t pollInterval; //seconds
  uint32_t scanInterval; //seconds
  uint32_t scanDuration; //seconds
  uint8_t addCount;
  uint8_t ignoreCount;
  char add[MAX_CONFIG_MACS][MAC_ID_LEN];
  char ignore[MAX_CONFIG_MACS][MAC_ID_LEN];
};

// Empty deviceConfigNew reads NVS or the factory configuration. A payload that is not
// valid is rejected: errorOut receives a short reason and the live configuration stays.
bool readDeviceConfig(const String &deviceConfigNew = "", String *errorOut = nullptr);
void clearAllPreferences(void);

// A copy, safe to call from any task.
void getEnergyConfig(AEnergyConfig &out);

extern String deviceConfig; //JSON text of the live configuration, used by loop() only

#endif
