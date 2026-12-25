#ifndef AAtorch_h
#define AAtorch_h

#include "AEnergyDevice.h"

//Atorch AC meters S1WP and GR2PWS, ported from atorch-s1wp/js/protocol.js.
//The meter sends readings unprompted, nothing is ever written to it.
#define ATORCH_MIN_LENGTH 31
#define ATORCH_FRAME_LENGTH 36

//Joins notification chunks: with a small MTU one frame arrives in several of them
struct AAtorchFramer {
  uint8_t data[ATORCH_FRAME_LENGTH];
  uint8_t length;
  void reset() { length = 0; }
  //Returns true when data holds a complete frame; it stays valid until the next call
  bool push(const uint8_t *bytes, size_t size);
};

//Message type 01 (report) from meter type 01 (AC). Other meters have another field layout.
bool atorchIsAcReport(const uint8_t *frame);
void atorchDecode(const uint8_t *frame, AAtorchReading &out);

#endif
