#ifndef AEventLog_h
#define AEventLog_h

#include <Arduino.h>

// Journal of state changes. Everything here belongs to loop(): the Bluetooth task
// reports through bleTakeNotice(). The newest events are kept in NVS until uploaded.
enum AEventSrc : uint8_t {
  EVT_BOOT = 1,
  EVT_CONFIG,
  EVT_SCAN,
  EVT_FOUND,
  EVT_LOST,
  EVT_RESTORED,
  EVT_LIVE,
  EVT_RECOVER
};

void eventLogBegin();
void eventLogBoot();
// deviceMac is empty for events of the board itself.
void eventLogPush(AEventSrc src, const char *deviceMac, const char *note);
void eventLogService();

// Copies whole UTF-8 characters only and drops control characters, so the result is valid in JSON.
void copyUtf8(char *dst, size_t size, const char *src);

#endif
