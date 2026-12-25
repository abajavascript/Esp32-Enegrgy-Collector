#include "ADeviceConfig.h"
#include "AParseJSON.h"
#include <Preferences.h>
#include <json/FirebaseJson.h>

#include "ADeviceConfigDefault.h"

#define PREFS_NAME "energy-coll"

String deviceConfig;

static AEnergyConfig energyConfig = {300, 3600, 10, 0, 0, {}, {}};
static portMUX_TYPE configMux = portMUX_INITIALIZER_UNLOCKED;

void getEnergyConfig(AEnergyConfig &out) {
  portENTER_CRITICAL(&configMux);
  out = energyConfig;
  portEXIT_CRITICAL(&configMux);
}

static bool configError(String *errorOut, const String &reason) {
  Serial.printf("Config rejected: %s\n", reason.c_str());
  if (errorOut) *errorOut = reason;
  return false;
}

//A missing key keeps the default that is already in out
static bool readRange(FirebaseJson &json, const char *key, uint32_t low, uint32_t high, uint32_t &out) {
  FirebaseJsonData data;
  if (!jsonGet(json, key, data)) return true;
  int value = 0;
  if (!readJsonInt(json, key, value) || value < (int)low || value > (int)high) return false;
  out = (uint32_t)value;
  return true;
}

//Accepts aa:bb:cc:dd:ee:ff and AA-BB-CC-DD-EE-FF, stores the second form
static bool normalizeMac(String text, char *out) {
  text.trim();
  if (text.length() != MAC_ID_LEN - 1) return false;
  for (int i = 0; i < MAC_ID_LEN - 1; i++) {
    char c = text.charAt(i);
    if (i % 3 == 2) {
      if (c != ':' && c != '-') return false;
      out[i] = '-';
    } else {
      if (!isxdigit((unsigned char)c)) return false;
      out[i] = (char)toupper((unsigned char)c);
    }
  }
  out[MAC_ID_LEN - 1] = 0;
  return true;
}

//Firebase does not store an empty array, so a missing list is an empty one
static bool readMacList(FirebaseJson &json, const char *key, char (*list)[MAC_ID_LEN], uint8_t &count) {
  count = 0;
  FirebaseJsonData data;
  json.get(data, key);
  if (!data.success) return true;
  FirebaseJsonArray items;
  if (data.typeNum != FirebaseJson::JSON_ARRAY || !data.getArray(items)) return false;
  if (items.size() > MAX_CONFIG_MACS) return false;
  for (size_t i = 0; i < items.size(); i++) {
    FirebaseJsonData item;
    items.get(item, i);
    if (item.typeNum == FirebaseJson::JSON_NULL) continue; //a hole left by a deleted element
    if (!normalizeMac(item.stringValue, list[count])) return false;
    count++;
  }
  return true;
}

bool readDeviceConfig(const String &deviceConfigNew, String *errorOut) {
  bool fromOutside = deviceConfigNew.length() > 0;
  String text = deviceConfigNew;
  if (!fromOutside) {
    //Read device configuration from EEPROM or use default in deviceConfigDefault
    Preferences prefs;
    prefs.begin(PREFS_NAME);
    text = prefs.isKey("device-conf") ? prefs.getString("device-conf") : String(deviceConfigDefault);
    prefs.end();
  }
  Serial.println(text);

  FirebaseJson json;
  if (!json.setJsonData(text)) return configError(errorOut, "bad json");

  static AEnergyConfig next; //too large for the stack of a nested call
  memset(&next, 0, sizeof(next));
  next.pollInterval = 300;
  next.scanInterval = 3600;
  next.scanDuration = 10;
  if (!readRange(json, "pollInterval", 30, 86400, next.pollInterval)) return configError(errorOut, "pollInterval must be 30..86400");
  if (!readRange(json, "scanInterval", 300, 86400, next.scanInterval)) return configError(errorOut, "scanInterval must be 300..86400");
  if (!readRange(json, "scanDuration", 3, 30, next.scanDuration)) return configError(errorOut, "scanDuration must be 3..30");
  if (!readMacList(json, "add", next.add, next.addCount)) return configError(errorOut, "bad MAC list add");
  if (!readMacList(json, "ignore", next.ignore, next.ignoreCount)) return configError(errorOut, "bad MAC list ignore");

  if (fromOutside) {
    //Write device configuration received from Firebase to EEPROM
    Preferences prefs;
    prefs.begin(PREFS_NAME);
    size_t wrote = prefs.putString("device-conf", text);
    prefs.end();
    if (!wrote) return configError(errorOut, "nvs write failed");
    Serial.println("Stored device config in EEPROM");
  }

  deviceConfig = text;
  portENTER_CRITICAL(&configMux);
  energyConfig = next;
  portEXIT_CRITICAL(&configMux);
  Serial.printf("Config: poll %u s, scan every %u s for %u s, add %u, ignore %u\n", next.pollInterval, next.scanInterval,
                next.scanDuration, next.addCount, next.ignoreCount);
  return true;
}

void clearAllPreferences(void) {
  Preferences prefs;
  prefs.begin(PREFS_NAME);
  prefs.remove("device-conf");
  prefs.end();
  Serial.println("Device config removed from EEPROM");
}
