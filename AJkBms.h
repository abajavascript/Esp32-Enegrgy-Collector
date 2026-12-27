#ifndef AJkBms_h
#define AJkBms_h

#include "AEnergyDevice.h"

//JK-BMS read protocol, ported from jk-bms/js/protocol.js. JK04 float frames are not decoded.
#define JK_FRAME_LENGTH 300
#define JK_COMMAND_LENGTH 20
#define JK_CMD_CELL_INFO 0x96
#define JK_CMD_DEVICE_INFO 0x97

#define JK_FRAME_SETTINGS 0x01
#define JK_FRAME_CELL_INFO 0x02
#define JK_FRAME_DEVICE_INFO 0x03
#define JK_ACK_REGISTER 0xC8

//JK02_24S offsets are unverified against a real device
enum AJkLayout : uint8_t { JK_LAYOUT_UNKNOWN = 0, JK02_32S, JK02_24S };

struct AJkDeviceInfo {
  char model[17];
  char hardware[9];
  char software[9];
  AJkLayout layout;
};

//Collects notification chunks into checked 300 byte frames.
//Also ignores AT\r\n keepalives (hw 19), resyncs on 55 AA EB 90 anywhere in a chunk,
//and detects 20 byte AA 55 90 EB C8 command acknowledgements.
struct AJkFramer {
  uint8_t data[JK_FRAME_LENGTH];
  uint16_t length;
  uint8_t ackData[JK_COMMAND_LENGTH];
  uint8_t ackLength;
  bool ackSeen;
  uint8_t damaged; //frames with a wrong checksum since reset()
  void reset() { length = 0; ackLength = 0; ackSeen = false; damaged = 0; }
  //Consumes one byte. Returns true when data holds a complete frame with a valid checksum;
  //it stays valid until the next call.
  bool push(uint8_t byte);
  //Call before the bytes of every chunk: a chunk that starts a frame ends an incomplete one
  void beginChunk(const uint8_t *bytes, size_t size);
  bool consumeAck() { bool seen = ackSeen; ackSeen = false; return seen; }
};

//Read requests only: any other command, or a non-zero value, can change a BMS setting.
//Returns false for them.
bool jkBuildCommand(uint8_t command, uint8_t out[JK_COMMAND_LENGTH]);

//All expect a checked frame of the matching type
void jkDecodeDeviceInfo(const uint8_t *frame, AJkDeviceInfo &out);
uint8_t jkDecodeCellCount(const uint8_t *frame); //from the settings frame, 0 when not plausible
void jkDecodeSettings(const uint8_t *frame, AJkSettings &out);
//cellCount 0 takes the count from the mask of enabled cells
void jkDecodeCellInfo(const uint8_t *frame, AJkLayout layout, uint8_t cellCount, AJkReading &out);

#endif
