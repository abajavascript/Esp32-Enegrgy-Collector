#ifndef ANTPTime_h
#define ANTPTime_h

#include <Arduino.h>
#include <time.h>

//All of these belong to loop(): the time libraries keep static caches and are not thread safe.
time_t getNow(void);
// Last NTP sample plus elapsed millis. No network call; 0 until this session has synced.
time_t getCachedNow(void);
// Local time of a moment in the past given by its millis() value. 0 until this session has synced.
time_t getLocalTimeAt(uint32_t ms);
String getTimeAsPath(void);           // yyyy/mm/dd/hh/nn or empty
String formatTimePathSeconds(time_t t); // yyyy/mm/dd/hh/nn/ss

#endif
