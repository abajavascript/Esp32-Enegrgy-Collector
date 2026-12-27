#include "AEnergySelfTest.h"

//The samples come from SAMPLE_HEX in jk-bms/js/protocol.js and atorch-s1wp/js/protocol.js
#ifdef ENERGY_SELF_TEST

#include "AAtorch.h"
#include "AJkBms.h"

#include <stdio.h>
#include <string.h>
static const char SAMPLE_JK_SETTINGS[] =
  "55aaeb90017a58020000f00a0000860b0000ac0d00007a0d00000a000000ac0d0000f00a00000000000000000000280a0000"
  "60ea00001e0000003c000000400d03002c0100003c0000003c000000e8030000bc02000058020000bc020000580200001400"
  "00001e000000e8030000200300000400000001000000010000000100000048e80100dc050000160d00000000000000000000"
  "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
  "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
  "00000000000000000000000000000000000000000000000000000000b0710b0000003c3200fcf9ffff1f2d00000000000012";

static const char SAMPLE_JK_CELL_INFO[] =
  "55aaeb90027aff0c000dff0cff0c000000000000000000000000000000000000000000000000000000000000000000000000"
  "00000000000000000000000000000000000000000f000000ff0c030000013300330034003400000000000000000000000000"
  "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000f40000000000"
  "fd3300000000000000000000d200d1000000000000000062f9b701000cc101000e000000deda18005c000000fd5134010101"
  "0000000000000000000000000000ff00010000003a03000000009e4a4240000000003205201c00010001bb0500009ceb2700"
  "00000000f40000000000000000000000000000000000000000000000000000000000000000feff7fdc0f010000000000005d";

static const char SAMPLE_JK_DEVICE_INFO[] =
  "55aaeb90037a4a4b5f4231413853323050000000000031312e585700000031312e32383700004c513401290000004a4b5f42"
  "3141385332305000000000003132333400000000000000000000000032333131303500003030303030303030303000313233"
  "3400496e707574205573657264617461000031323334353600000000000000000000496e7075742055736572646174610000"
  "fcf9ffff1f2d000000000000900f00000000c0d8030000000001000000000000000000000000000000000000000000000000"
  "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
  "00000000000000000000000000000000000000000000000000000000000000000000000000fe2f000000000000000000007a";

static const char SAMPLE_ATORCH[] =
  "ff55010100084a0000ce0000900000111d00006401f401490020014c26053c000000007e";

static void (*report)(const char *line);
static int failures;

static void check(const char *what, long actual, long expected) {
  char line[96];
  bool ok = actual == expected;
  if (!ok) failures++;
  snprintf(line, sizeof(line), "%s %s: %ld, expected %ld", ok ? "ok  " : "FAIL", what, actual, expected);
  report(line);
}

static int fromHex(const char *hex, uint8_t *out, int size) {
  int n = 0;
  for (; hex[0] && hex[1] && n < size; hex += 2) {
    unsigned value = 0;
    sscanf(hex, "%2x", &value);
    out[n++] = (uint8_t)value;
  }
  return n;
}

//Feeds a frame the way Bluetooth delivers it and returns the number of complete frames
static int feedJk(AJkFramer &framer, const uint8_t *bytes, int length, int chunk) {
  int frames = 0;
  for (int i = 0; i < length; i += chunk) {
    int size = length - i < chunk ? length - i : chunk;
    framer.beginChunk(bytes + i, size);
    for (int k = 0; k < size; k++) frames += framer.push(bytes[i + k]) ? 1 : 0;
  }
  return frames;
}

static int feedAtorch(AAtorchFramer &framer, const uint8_t *bytes, int length, int chunk) {
  int frames = 0;
  for (int i = 0; i < length; i += chunk) frames += framer.push(bytes + i, length - i < chunk ? length - i : chunk) ? 1 : 0;
  return frames;
}

bool energySelfTest(void (*print)(const char *line)) {
  report = print;
  failures = 0;
  static uint8_t bytes[JK_FRAME_LENGTH + 20];
  static AJkFramer jk;
  static AEnergyReading reading;
  static char json[1400];

  memset(&reading, 0, sizeof(reading));
  jk.reset();
  int length = fromHex(SAMPLE_JK_SETTINGS, bytes, JK_FRAME_LENGTH);
  check("JK settings frame", feedJk(jk, bytes, length, 128), 1);
  uint8_t cells = jkDecodeCellCount(jk.data);
  check("JK cell count", cells, 4);
  AJkSettings jkSettings;
  jkDecodeSettings(jk.data, jkSettings);
  check("JK settings cellCount", jkSettings.cellCount, 4);
  check("JK settings cellUvp, mV", jkSettings.cellUvp, 2800);
  check("JK settings cellOvp, mV", jkSettings.cellOvp, 3500);
  check("JK settings maxChargeCurrent, mA", jkSettings.maxChargeCurrent, 60000);
  check("JK settings maxDischargeCurrent, mA", jkSettings.maxDischargeCurrent, 200000);
  check("JK settings nominalCapacity, mAh", jkSettings.nominalCapacity, 125000);
  check("JK settings JSON fits", jkSettingsToJson(jkSettings, json, sizeof(json)) > 0, 1);
  report(json);

  length = fromHex(SAMPLE_JK_DEVICE_INFO, bytes, JK_FRAME_LENGTH);
  check("JK device info frame", feedJk(jk, bytes, length, 20), 1);
  AJkDeviceInfo info;
  jkDecodeDeviceInfo(jk.data, info);
  check("JK layout", info.layout, JK02_32S);
  check("JK model", strcmp(info.model, "JK_B1A8S20P"), 0);
  check("JK hardware", strcmp(info.hardware, "11.XW"), 0);
  check("JK software", strcmp(info.software, "11.287"), 0);

  length = fromHex(SAMPLE_JK_CELL_INFO, bytes, JK_FRAME_LENGTH);
  check("JK incomplete frame", feedJk(jk, bytes, 128, 128), 0);
  check("JK frame after a lost chunk", feedJk(jk, bytes, length, 128), 1);
  bytes[150] ^= 1;
  check("JK damaged frame", feedJk(jk, bytes, length, 128), 0);
  bytes[150] ^= 1;
  check("JK frame with 20 extra bytes", feedJk(jk, bytes, JK_FRAME_LENGTH + 20, 128), 1);

  //v19 framing: AT\r\n interleaved between two 150-byte chunks
  static const uint8_t AT_KEEPALIVE[4] = {0x41, 0x54, 0x0D, 0x0A};
  static const uint8_t JK_ACK_OK[JK_COMMAND_LENGTH] = {
    0xAA, 0x55, 0x90, 0xEB, 0xC8, 0x01, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x44
  };
  jk.reset();
  int v19Frames = feedJk(jk, bytes, 150, 150);
  v19Frames += feedJk(jk, AT_KEEPALIVE, sizeof(AT_KEEPALIVE), 4);
  v19Frames += feedJk(jk, bytes + 150, 150, 150);
  check("JK v19 frame with AT\\r\\n between chunks", v19Frames, 1);

  //v19 framing: AT\r\n + 55 AA EB 90 packed in the same notification after an incomplete frame
  static uint8_t packed[4 + JK_FRAME_LENGTH];
  memcpy(packed, AT_KEEPALIVE, 4);
  memcpy(packed + 4, bytes, JK_FRAME_LENGTH);
  jk.reset();
  feedJk(jk, bytes, 128, 128);
  check("JK v19 AT\\r\\n + header packed in chunk", feedJk(jk, packed, sizeof(packed), 154), 1);

  //v19 framing: 20-byte command ACK detection
  jk.reset();
  feedJk(jk, JK_ACK_OK, sizeof(JK_ACK_OK), 20);
  check("JK v19 command ACK detected", jk.consumeAck() ? 1 : 0, 1);

  check("JK cell info frame", feedJk(jk, bytes, length, 128), 1);
  reading.type = ENERGY_JK;
  jkDecodeCellInfo(jk.data, info.layout, 0, reading.jk);
  check("JK cells from the enabled mask", reading.jk.cellCount, 4);
  jkDecodeCellInfo(jk.data, info.layout, cells, reading.jk);
  check("JK voltage, mV", reading.jk.voltage, 13309);
  check("JK SOC", reading.jk.soc, 98);
  check("JK SOH", reading.jk.soh, 92);
  check("JK cell 1, mV", reading.jk.cells[0], 3327);
  check("JK cell 2, mV", reading.jk.cells[1], 3328);
  check("JK cell 3, mV", reading.jk.cells[2], 3327);
  check("JK cell 4, mV", reading.jk.cells[3], 3327);
  check("JK resistance 3, mOhm", reading.jk.resistances[2], 52);
  check("JK remaining, mAh", reading.jk.remaining, 112633);
  check("JK full, mAh", reading.jk.full, 114956);
  check("JK cycles", reading.jk.cycles, 14);
  check("JK mosfet, 0.1 C", reading.jk.mosTemperature, 244);
  check("JK T1, 0.1 C", reading.jk.temperatures[0], 210);
  check("JK runtime, s", reading.jk.runtime, 20206077);
  check("JK charge mosfet", reading.jk.chargeMosfet, 1);
  size_t written = energyReadingToJson(reading, json, sizeof(json));
  check("JK JSON fits", written > 0, 1);
  report(json);
  reading.jk.cellCount = JK_MAX_CELLS;
  reading.jk.current = -123456;
  check("JK JSON with 32 cells fits", energyReadingToJson(reading, json, sizeof(json)) > 0, 1);
  check("JK negative current", strstr(json, "\"i\":-123.456,\"p\":-1643.075") != NULL, 1);

  uint8_t command[JK_COMMAND_LENGTH];
  check("JK read command", jkBuildCommand(JK_CMD_CELL_INFO, command) && command[19] == 0x10, 1);
  check("JK info command", jkBuildCommand(JK_CMD_DEVICE_INFO, command) && command[19] == 0x11, 1);
  check("JK other commands refused", jkBuildCommand(0x1D, command), 0);

  static AAtorchFramer atorch;
  atorch.reset();
  length = fromHex(SAMPLE_ATORCH, bytes, sizeof(bytes));
  check("Atorch frame in one chunk", feedAtorch(atorch, bytes, length, 64), 1);
  check("Atorch tail alone", feedAtorch(atorch, bytes + 20, length - 20, 64), 0);
  check("Atorch frame in 20 byte chunks", feedAtorch(atorch, bytes, length, 20), 1);
  check("Atorch AC report", atorchIsAcReport(atorch.data), 1);
  reading.type = ENERGY_ATORCH;
  atorchDecode(atorch.data, reading.atorch);
  check("Atorch voltage, 0.1 V", reading.atorch.voltage, 2122);
  check("Atorch current, mA", reading.atorch.current, 206);
  check("Atorch power, 0.1 W", reading.atorch.power, 144);
  check("Atorch energy, 0.01 kWh", reading.atorch.energy, 4381);
  check("Atorch frequency, 0.1 Hz", reading.atorch.frequency, 500);
  check("Atorch JSON fits", energyReadingToJson(reading, json, sizeof(json)) > 0, 1);
  report(json);

  char line[48];
  snprintf(line, sizeof(line), "Self test: %d failure(s)", failures);
  report(line);
  return failures == 0;
}

#endif