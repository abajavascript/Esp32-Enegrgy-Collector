#include "AAtorch.h"

#include <string.h>

static uint32_t readBE(const uint8_t *bytes, int start, int length) {
  uint32_t result = 0;
  for (int i = 0; i < length; i++) result = (result << 8) | bytes[start + i];
  return result;
}

bool AAtorchFramer::push(const uint8_t *bytes, size_t size) {
  bool starts = size >= 2 && bytes[0] == 0xFF && bytes[1] == 0x55;
  if (starts || length >= ATORCH_MIN_LENGTH) length = 0;
  if (!starts && !length) return false; //the tail of a frame whose beginning was missed
  size_t room = ATORCH_FRAME_LENGTH - length;
  size_t take = size < room ? size : room;
  memcpy(data + length, bytes, take);
  length = (uint8_t)(length + take);
  return length >= ATORCH_MIN_LENGTH;
}

bool atorchIsAcReport(const uint8_t *frame) {
  return frame[2] == 0x01 && frame[3] == 0x01;
}

void atorchDecode(const uint8_t *frame, AAtorchReading &out) {
  memset(&out, 0, sizeof(out));
  out.voltage = readBE(frame, 4, 3);
  out.current = readBE(frame, 7, 3);
  out.power = readBE(frame, 10, 3);
  out.energy = readBE(frame, 13, 4);
  out.price = readBE(frame, 17, 3);
  out.frequency = (uint16_t)readBE(frame, 20, 2);
  out.powerFactor = (uint16_t)readBE(frame, 22, 2);
  out.temperature = (uint16_t)readBE(frame, 24, 2);
  out.runtime = readBE(frame, 26, 2) * 3600 + frame[28] * 60 + frame[29];
  out.standby = frame[30];
}
