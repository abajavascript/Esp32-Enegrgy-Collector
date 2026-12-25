#include "ANTPTime.h"

//network time needed
#include <WiFiUdp.h>
#include <NTPClient.h>
#include <TimeLib.h>
#include <Timezone.h>
#include "AWiFi.h"

/********* NTP staff **************/
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "europe.pool.ntp.org", 0 /* no timezone, return UTC time*/, 24*60*60*1000L /*refresh period in milliseconds - dayly*/);
TimeChangeRule uaEDT = {"UADT", Last, Sun, Mar, 3, 180};  //UTC + 3 hours
TimeChangeRule uaEST = {"UAST", Last, Sun, Oct, 4, 120};   //UTC + 2 hours
Timezone uaTimezone(uaEDT, uaEST);

#define NTP_RETRY_INTERVAL (30 * 1000UL) //ms to wait after a failed request

//A failed request blocks for a second or more, and every upload asks for the time.
//Offline the clock keeps running from the last sample.
static void syncClock(void) {
  static bool failed = false;
  static uint32_t failedAt = 0;
  if (!wifiReady()) return;
  if (failed && millis() - failedAt < NTP_RETRY_INTERVAL) return;
  uint32_t started = millis();
  //update() also returns false when no refresh is due, but then it returns at once
  failed = !timeClient.update() && millis() - started >= 1000;
  failedAt = millis();
}

time_t getNow(void){
  syncClock();
  return getCachedNow();
}

time_t getCachedNow(void) {
  unsigned long rawTime = timeClient.getEpochTime();
  if (year(rawTime) < 2020) return 0;
  return uaTimezone.toLocal(rawTime);
}

time_t getLocalTimeAt(uint32_t ms) {
  syncClock();
  unsigned long rawTime = timeClient.getEpochTime();
  if (year(rawTime) < 2020) return 0;
  return uaTimezone.toLocal(rawTime - (uint32_t)(millis() - ms) / 1000);
}

String getTimeAsPath(void) {
  time_t t = getNow();
  if (!t) return String(); //something wrong with time servers
  char str[20];
  snprintf(str, sizeof(str), "%04u/%02u/%02u/%02u/%02u", (unsigned)year(t), (unsigned)month(t), (unsigned)day(t), (unsigned)hour(t), (unsigned)minute(t));
  return String(str);
}

String formatTimePathSeconds(time_t t) {
  char str[24];
  snprintf(str, sizeof(str), "%04u/%02u/%02u/%02u/%02u/%02u", (unsigned)year(t), (unsigned)month(t), (unsigned)day(t), (unsigned)hour(t), (unsigned)minute(t), (unsigned)second(t));
  return String(str);
}
