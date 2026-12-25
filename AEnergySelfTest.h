#ifndef AEnergySelfTest_h
#define AEnergySelfTest_h

//Uncomment to check the decoders on captured frames at every boot. Results go to Serial.
//#define ENERGY_SELF_TEST

#ifdef ENERGY_SELF_TEST
bool energySelfTest(void (*print)(const char *line));
#endif

#endif
