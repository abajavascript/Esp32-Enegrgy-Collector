#include "AJkBms.h"

#include <string.h>

static const uint8_t JK_HEADER[4] = {0x55, 0xAA, 0xEB, 0x90};
static const uint8_t JK_CMD_HEADER[4] = {0xAA, 0x55, 0x90, 0xEB};
static const uint8_t JK_AT[4] = {0x41, 0x54, 0x0D, 0x0A}; //AT\r\n sent periodically by hw 19

static uint8_t checksum(const uint8_t *bytes, size_t length) {
  uint8_t sum = 0;
  for (size_t i = 0; i < length; i++) sum = (uint8_t)(sum + bytes[i]);
  return sum;
}

static uint16_t u16(const uint8_t *frame, int offset) {
  return (uint16_t)(frame[offset] | (frame[offset + 1] << 8));
}

static int16_t s16(const uint8_t *frame, int offset) {
  return (int16_t)u16(frame, offset);
}

static uint32_t u32(const uint8_t *frame, int offset) {
  return (uint32_t)u16(frame, offset) | ((uint32_t)u16(frame, offset + 2) << 16);
}

static void ascii(const uint8_t *frame, int offset, int length, char *out) {
  int n = 0;
  for (int i = 0; i < length && frame[offset + i]; i++) {
    uint8_t byte = frame[offset + i];
    if (byte >= 32 && byte <= 126) out[n++] = (char)byte;
  }
  out[n] = 0;
}

void AJkFramer::beginChunk(const uint8_t *bytes, size_t size) {
  if (size >= sizeof(JK_HEADER) && !memcmp(bytes, JK_HEADER, sizeof(JK_HEADER))) length = 0;
}

bool AJkFramer::push(uint8_t byte) {
  //Track 20 byte command acknowledgements (AA 55 90 EB C8 ...)
  if (ackLength >= JK_COMMAND_LENGTH) ackLength = 0;
  if (ackLength < sizeof(JK_CMD_HEADER) && byte != JK_CMD_HEADER[ackLength]) {
    ackLength = 0;
    if (byte == JK_CMD_HEADER[0]) ackData[ackLength++] = byte;
  } else {
    ackData[ackLength++] = byte;
    if (ackLength == JK_COMMAND_LENGTH) {
      if (ackData[4] == JK_ACK_REGISTER && checksum(ackData, JK_COMMAND_LENGTH - 1) == ackData[JK_COMMAND_LENGTH - 1]) {
        ackSeen = true;
      }
      ackLength = 0;
    }
  }

  if (length >= JK_FRAME_LENGTH) length = 0;
  if (length < sizeof(JK_HEADER) && byte != JK_HEADER[length]) {
    length = 0;
    if (byte != JK_HEADER[0]) return false;
  }
  data[length++] = byte;
  if (length > sizeof(JK_HEADER)) {
    //Ignore AT\r\n keepalives that hw 19 can interleave between frame chunks
    if (!memcmp(data + length - sizeof(JK_AT), JK_AT, sizeof(JK_AT))) {
      length -= sizeof(JK_AT);
      return false;
    }
    //Start a new frame wherever 55 AA EB 90 appears inside a notification
    if (!memcmp(data + length - sizeof(JK_HEADER), JK_HEADER, sizeof(JK_HEADER))) {
      memcpy(data, JK_HEADER, sizeof(JK_HEADER));
      length = sizeof(JK_HEADER);
      return false;
    }
  }
  if (length < JK_FRAME_LENGTH) return false;
  if (checksum(data, JK_FRAME_LENGTH - 1) == data[JK_FRAME_LENGTH - 1]) return true;
  damaged++;
  return false;
}

bool jkBuildCommand(uint8_t command, uint8_t out[JK_COMMAND_LENGTH]) {
  if (command != JK_CMD_CELL_INFO && command != JK_CMD_DEVICE_INFO) return false;
  memset(out, 0, JK_COMMAND_LENGTH);
  out[0] = 0xAA;
  out[1] = 0x55;
  out[2] = 0x90;
  out[3] = 0xEB;
  out[4] = command;
  out[JK_COMMAND_LENGTH - 1] = checksum(out, JK_COMMAND_LENGTH - 1);
  return true;
}

//Bytes 62, 97 and 118 of this frame hold passcodes. They are never read.
void jkDecodeDeviceInfo(const uint8_t *frame, AJkDeviceInfo &out) {
  ascii(frame, 6, 16, out.model);
  ascii(frame, 22, 8, out.hardware);
  ascii(frame, 30, 8, out.software);
  int major = 0;
  bool known = false;
  for (const char *c = out.hardware; *c >= '0' && *c <= '9'; c++) {
    major = major * 10 + (*c - '0');
    known = true;
  }
  out.layout = !known || major >= 11 ? JK02_32S : JK02_24S;
}

uint8_t jkDecodeCellCount(const uint8_t *frame) {
  uint32_t count = u32(frame, 114);
  return count <= JK_MAX_CELLS ? (uint8_t)count : 0;
}

void jkDecodeSettings(const uint8_t *frame, AJkSettings &out) {
  memset(&out, 0, sizeof(out));
  out.smartSleepVoltage = u32(frame, 6);
  out.cellUvp = u32(frame, 10);
  out.cellUvpr = u32(frame, 14);
  out.cellOvp = u32(frame, 18);
  out.cellOvpr = u32(frame, 22);
  out.balanceTrigger = u32(frame, 26);
  out.soc100Voltage = u32(frame, 30);
  out.soc0Voltage = u32(frame, 34);
  out.rcv = u32(frame, 38);
  out.rfv = u32(frame, 42);
  out.powerOffVoltage = u32(frame, 46);
  out.maxChargeCurrent = u32(frame, 50);
  out.chargeOcpDelay = u32(frame, 54);
  out.chargeOcpRecovery = u32(frame, 58);
  out.maxDischargeCurrent = u32(frame, 62);
  out.dischargeOcpDelay = u32(frame, 66);
  out.dischargeOcpRecovery = u32(frame, 70);
  out.scpRecovery = u32(frame, 74);
  out.maxBalanceCurrent = u32(frame, 78);
  out.chargeOtp = (int32_t)u32(frame, 82);
  out.chargeOtpRecovery = (int32_t)u32(frame, 86);
  out.dischargeOtp = (int32_t)u32(frame, 90);
  out.dischargeOtpRecovery = (int32_t)u32(frame, 94);
  out.chargeUtp = (int32_t)u32(frame, 98);
  out.chargeUtpRecovery = (int32_t)u32(frame, 102);
  out.mosOtp = (int32_t)u32(frame, 106);
  out.mosOtpRecovery = (int32_t)u32(frame, 110);
  out.cellCount = jkDecodeCellCount(frame);
  out.chargeSwitch = frame[118] ? 1 : 0;
  out.dischargeSwitch = frame[122] ? 1 : 0;
  out.balancerSwitch = frame[126] ? 1 : 0;
  out.nominalCapacity = u32(frame, 130);
  out.scpDelay = u32(frame, 134);
  out.startBalanceVoltage = u32(frame, 138);
  out.deviceAddress = u32(frame, 270);
  out.prechargeTime = u32(frame, 274);
  out.controls = u16(frame, 282);
  out.heatingStartTemp = (int8_t)frame[284];
  out.heatingStopTemp = (int8_t)frame[285];
  out.smartSleepHours = frame[286];
  out.dischargeUtp = (int8_t)frame[296];
  out.dischargeUtpRecovery = (int8_t)frame[297];
}

void jkDecodeCellInfo(const uint8_t *frame, AJkLayout layout, uint8_t cellCount, AJkReading &out) {
  bool small = layout == JK02_24S;
  int cell = small ? 0 : 16;
  int tail = small ? 0 : 32;
  int maxCells = small ? 24 : 32;
  memset(&out, 0, sizeof(out));

  uint32_t enabled = u32(frame, 54 + cell);
  int count = cellCount;
  if (!count) {
    for (int i = 0; i < maxCells; i++) if ((enabled >> i) & 1) count = i + 1;
  }
  if (count > maxCells) count = maxCells;
  out.cellCount = (uint8_t)count;

  //A 0 V reading is a cell with a broken sense wire, not the end of the list
  bool anyEnabled = false;
  for (int i = 0; i < count; i++) anyEnabled = anyEnabled || ((enabled >> i) & 1);
  uint32_t sum = 0;
  int used = 0;
  for (int i = 0; i < count; i++) {
    uint16_t mv = u16(frame, 6 + i * 2);
    out.cells[i] = mv;
    out.resistances[i] = u16(frame, 64 + cell + i * 2);
    if (anyEnabled && !((enabled >> i) & 1)) continue;
    if (!used || mv < out.cellMin) out.cellMin = mv;
    if (!used || mv > out.cellMax) out.cellMax = mv;
    sum += mv;
    used++;
  }
  if (used) out.cellAverage = (sum * 10 + used / 2) / used;

  out.mosTemperature = s16(frame, (small ? 134 : 112) + tail);
  out.wireWarning = u32(frame, 114 + tail);
  out.voltage = u32(frame, 118 + tail);
  out.current = (int32_t)u32(frame, 126 + tail);
  out.temperatures[0] = s16(frame, 130 + tail);
  out.temperatures[1] = s16(frame, 132 + tail);
  out.errors = small ? u16(frame, 136) : u32(frame, 134 + tail);
  out.balanceCurrent = s16(frame, 138 + tail);
  out.balanceAction = frame[140 + tail];
  out.soc = frame[141 + tail];
  out.remaining = u32(frame, 142 + tail);
  out.full = u32(frame, 146 + tail);
  out.cycles = u32(frame, 150 + tail);
  out.cycleCapacity = u32(frame, 154 + tail);
  out.soh = frame[158 + tail];
  out.runtime = u32(frame, 162 + tail);
  out.chargeMosfet = frame[166 + tail] ? 1 : 0;
  out.dischargeMosfet = frame[167 + tail] ? 1 : 0;
  if (!small) {
    out.temperatures[4] = s16(frame, 222 + tail);
    out.temperatures[3] = s16(frame, 224 + tail);
    out.temperatures[2] = s16(frame, 226 + tail);
  }
}
