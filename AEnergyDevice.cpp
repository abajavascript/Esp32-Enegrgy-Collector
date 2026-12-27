#include "AEnergyDevice.h"

#include <stdarg.h>
#include <stdio.h>

struct JsonText {
  char *out;
  size_t size;
  size_t length;
  bool failed;
};

static void put(JsonText &json, const char *format, ...) {
  if (json.failed) return;
  va_list args;
  va_start(args, format);
  int n = vsnprintf(json.out + json.length, json.size - json.length, format, args);
  va_end(args);
  if (n < 0 || (size_t)n >= json.size - json.length) json.failed = true;
  else json.length += (size_t)n;
}

//value / 10^decimals without floating point, so 3327 is written as 3.327 and not as 3.32699990
static void putFixed(JsonText &json, int64_t value, int decimals) {
  long long scale = 1;
  for (int i = 0; i < decimals; i++) scale *= 10;
  long long positive = value < 0 ? -value : value;
  if (decimals) put(json, "%s%lld.%0*lld", value < 0 ? "-" : "", positive / scale, decimals, positive % scale);
  else put(json, "%lld", (long long)value);
}

static void putField(JsonText &json, const char *key, int64_t value, int decimals = 0) {
  put(json, "%s\"%s\":", json.length > 1 ? "," : "", key);
  putFixed(json, value, decimals);
}

static void putArray(JsonText &json, const char *key, const uint16_t *values, int count, int decimals) {
  if (!count) return;
  put(json, ",\"%s\":[", key);
  for (int i = 0; i < count; i++) {
    if (i) put(json, ",");
    putFixed(json, values[i], decimals);
  }
  put(json, "]");
}

static void putJk(JsonText &json, const AJkReading &r) {
  putField(json, "v", r.voltage, 3);
  putField(json, "i", r.current, 3);
  putField(json, "p", (int64_t)r.voltage * r.current / 1000, 3); //the power field of the BMS has no sign
  putField(json, "soc", r.soc);
  putField(json, "soh", r.soh);
  putField(json, "rem", r.remaining, 3);
  putField(json, "full", r.full, 3);
  putField(json, "cyc", r.cycles);
  putField(json, "cycAh", r.cycleCapacity, 3);
  putArray(json, "cells", r.cells, r.cellCount, 3);
  putArray(json, "res", r.resistances, r.cellCount, 3);
  if (r.cellCount) {
    putField(json, "cMin", r.cellMin, 3);
    putField(json, "cMax", r.cellMax, 3);
    putField(json, "cAvg", r.cellAverage, 4);
    putField(json, "cDelta", r.cellMax - r.cellMin, 3);
  }
  putField(json, "tMos", r.mosTemperature, 1);
  putField(json, "t1", r.temperatures[0], 1);
  putField(json, "t2", r.temperatures[1], 1);
  if (r.temperatures[2]) putField(json, "t3", r.temperatures[2], 1);
  if (r.temperatures[3]) putField(json, "t4", r.temperatures[3], 1);
  if (r.temperatures[4]) putField(json, "t5", r.temperatures[4], 1);
  putField(json, "bal", r.balanceCurrent, 3);
  putField(json, "balAct", r.balanceAction);
  putField(json, "chg", r.chargeMosfet);
  putField(json, "dsg", r.dischargeMosfet);
  putField(json, "err", r.errors);
  putField(json, "wireWarn", r.wireWarning);
  putField(json, "run", r.runtime);
}

static void putAtorch(JsonText &json, const AAtorchReading &r) {
  putField(json, "v", r.voltage, 1);
  putField(json, "i", r.current, 3);
  putField(json, "p", r.power, 1);
  putField(json, "e", r.energy, 2);
  putField(json, "price", r.price);
  putField(json, "f", r.frequency, 1);
  putField(json, "pf", r.powerFactor, 3);
  putField(json, "t", r.temperature);
  putField(json, "run", r.runtime);
  putField(json, "stby", r.standby);
}

size_t energyReadingToJson(const AEnergyReading &reading, char *out, size_t size) {
  JsonText json = {out, size, 0, false};
  put(json, "{");
  if (reading.type == ENERGY_JK) putJk(json, reading.jk);
  else if (reading.type == ENERGY_ATORCH) putAtorch(json, reading.atorch);
  return json.failed || json.length < 2 ? 0 : json.length;
}

size_t jkSettingsToJson(const AJkSettings &s, char *out, size_t size) {
  JsonText json = {out, size, 0, false};
  put(json, "{");
  putField(json, "cellCount", s.cellCount);
  putField(json, "capacity", s.nominalCapacity, 3);
  putField(json, "cellOvp", s.cellOvp, 3);
  putField(json, "cellOvpr", s.cellOvpr, 3);
  putField(json, "cellUvp", s.cellUvp, 3);
  putField(json, "cellUvpr", s.cellUvpr, 3);
  putField(json, "powerOff", s.powerOffVoltage, 3);
  putField(json, "balTrig", s.balanceTrigger, 3);
  putField(json, "balStart", s.startBalanceVoltage, 3);
  putField(json, "soc100", s.soc100Voltage, 3);
  putField(json, "soc0", s.soc0Voltage, 3);
  putField(json, "rcv", s.rcv, 3);
  putField(json, "rfv", s.rfv, 3);
  putField(json, "smartSleepV", s.smartSleepVoltage, 3);
  putField(json, "maxChgI", s.maxChargeCurrent, 3);
  putField(json, "chgOcpDelay", s.chargeOcpDelay);
  putField(json, "chgOcpRec", s.chargeOcpRecovery);
  putField(json, "maxDsgI", s.maxDischargeCurrent, 3);
  putField(json, "dsgOcpDelay", s.dischargeOcpDelay);
  putField(json, "dsgOcpRec", s.dischargeOcpRecovery);
  putField(json, "scpDelayUs", s.scpDelay);
  putField(json, "scpRec", s.scpRecovery);
  putField(json, "maxBalI", s.maxBalanceCurrent, 3);
  putField(json, "chgOtp", s.chargeOtp, 1);
  putField(json, "chgOtpRec", s.chargeOtpRecovery, 1);
  putField(json, "dsgOtp", s.dischargeOtp, 1);
  putField(json, "dsgOtpRec", s.dischargeOtpRecovery, 1);
  putField(json, "chgUtp", s.chargeUtp, 1);
  putField(json, "chgUtpRec", s.chargeUtpRecovery, 1);
  putField(json, "dsgUtp", s.dischargeUtp);
  putField(json, "dsgUtpRec", s.dischargeUtpRecovery);
  putField(json, "mosOtp", s.mosOtp, 1);
  putField(json, "mosOtpRec", s.mosOtpRecovery, 1);
  putField(json, "chgSw", s.chargeSwitch);
  putField(json, "dsgSw", s.dischargeSwitch);
  putField(json, "balSw", s.balancerSwitch);
  putField(json, "ctrl", s.controls);
  putField(json, "heatStart", s.heatingStartTemp);
  putField(json, "heatStop", s.heatingStopTemp);
  putField(json, "smartSleepH", s.smartSleepHours);
  putField(json, "precharge", s.prechargeTime);
  putField(json, "addr", s.deviceAddress);
  return json.failed || json.length < 2 ? 0 : json.length;
}
