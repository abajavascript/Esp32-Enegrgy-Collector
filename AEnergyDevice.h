#ifndef AEnergyDevice_h
#define AEnergyDevice_h

//Plain data shared by the decoders, the Bluetooth task and the uploader.
//No Arduino dependency, so the decoders can also be compiled and checked on a computer.
#include <stddef.h>
#include <stdint.h>

#define JK_MAX_CELLS 32

enum AEnergyType : uint8_t { ENERGY_UNKNOWN = 0, ENERGY_JK, ENERGY_ATORCH };

//Values stay in the integer units of the protocol, the JSON writer places the decimal point
struct AJkReading {
  uint32_t voltage;      //mV
  int32_t current;       //mA, negative = discharge
  uint32_t remaining;    //mAh
  uint32_t full;         //mAh
  uint32_t cycles;
  uint32_t cycleCapacity; //mAh
  uint32_t errors;
  uint32_t wireWarning;
  uint32_t runtime;      //s
  uint32_t cellAverage;  //0.1 mV
  uint16_t cells[JK_MAX_CELLS];       //mV
  uint16_t resistances[JK_MAX_CELLS]; //mOhm
  uint16_t cellMin;      //mV
  uint16_t cellMax;      //mV
  int16_t mosTemperature;  //0.1 C
  int16_t temperatures[5]; //0.1 C, T1..T5. T3..T5 read 0 when the input is not used
  int16_t balanceCurrent;  //mA
  uint8_t balanceAction;   //0 off, 1 charging, 2 discharging
  uint8_t cellCount;
  uint8_t soc;             //%
  uint8_t soh;             //%
  uint8_t chargeMosfet;
  uint8_t dischargeMosfet;
};

struct AAtorchReading {
  uint32_t voltage;   //0.1 V
  uint32_t current;   //mA
  uint32_t power;     //0.1 W
  uint32_t energy;    //0.01 kWh
  uint32_t price;     //raw
  uint32_t runtime;   //s
  uint16_t frequency; //0.1 Hz
  uint16_t powerFactor; //0.001
  uint16_t temperature; //C
  uint8_t standby;    //raw
};

struct AEnergyReading {
  uint32_t takenAt; //millis()
  char id[18];      //Bluetooth MAC with dashes
  AEnergyType type;
  int8_t rssi;
  union {
    AJkReading jk;
    AAtorchReading atorch;
  };
};

//Writes the reading as a JSON object without closing brace, so the caller can add fields.
//Returns the length, 0 when the buffer is too small.
size_t energyReadingToJson(const AEnergyReading &reading, char *out, size_t size);

#endif
