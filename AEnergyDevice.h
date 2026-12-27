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

struct AJkSettings {
  uint32_t smartSleepVoltage;    //mV
  uint32_t cellUvp;              //mV
  uint32_t cellUvpr;             //mV
  uint32_t cellOvp;              //mV
  uint32_t cellOvpr;             //mV
  uint32_t balanceTrigger;       //mV
  uint32_t soc100Voltage;        //mV
  uint32_t soc0Voltage;          //mV
  uint32_t rcv;                  //mV, cell request charge voltage
  uint32_t rfv;                  //mV, cell request float voltage
  uint32_t powerOffVoltage;      //mV
  uint32_t maxChargeCurrent;     //mA
  uint32_t chargeOcpDelay;       //s
  uint32_t chargeOcpRecovery;    //s
  uint32_t maxDischargeCurrent;  //mA
  uint32_t dischargeOcpDelay;    //s
  uint32_t dischargeOcpRecovery; //s
  uint32_t scpRecovery;          //s
  uint32_t maxBalanceCurrent;    //mA
  int32_t chargeOtp;             //0.1 C
  int32_t chargeOtpRecovery;     //0.1 C
  int32_t dischargeOtp;          //0.1 C
  int32_t dischargeOtpRecovery;  //0.1 C
  int32_t chargeUtp;             //0.1 C
  int32_t chargeUtpRecovery;     //0.1 C
  int32_t mosOtp;                //0.1 C
  int32_t mosOtpRecovery;        //0.1 C
  uint32_t nominalCapacity;      //mAh
  uint32_t scpDelay;             //us
  uint32_t startBalanceVoltage;  //mV
  uint32_t deviceAddress;
  uint32_t prechargeTime;        //s
  uint16_t controls;             //controls bitmask
  int8_t heatingStartTemp;       //C
  int8_t heatingStopTemp;        //C
  int8_t dischargeUtp;           //C
  int8_t dischargeUtpRecovery;   //C
  uint8_t smartSleepHours;       //h
  uint8_t cellCount;
  uint8_t chargeSwitch;          //0/1
  uint8_t dischargeSwitch;       //0/1
  uint8_t balancerSwitch;        //0/1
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

//Writes JK BMS settings as a JSON object without closing brace, so the caller can add fields.
//Returns the length, 0 when the buffer is too small.
size_t jkSettingsToJson(const AJkSettings &settings, char *out, size_t size);

#endif
