#ifndef ADirectOTA_h
#define ADirectOTA_h

//Update over Wi-Fi where the computer connects to the board. ArduinoOTA works the other way round:
//the board connects back to the computer, and a firewall there can drop that connection.
//
//Board:    "ECOTA1 <nonce>\n"
//Computer: "<size> <md5> <hmac>\n", hmac = HMAC-SHA256(OTA_PASSWORD, "<nonce> <size> <md5>") in hex
//Board:    "OK\n", then the computer sends the firmware
//Board:    "DONE\n" and restarts, or "ERR <reason>\n" at any step
#include <Update.h>
#include <esp_system.h>
#include <mbedtls/md.h>
#include "AWiFi.h"
#include "ABleCollector.h"

//personal passwords predefined
#include "secret.h"
//or override below
#ifndef SECRET_H
#ifndef OTA_PASSWORD
#define OTA_PASSWORD "Admin"
#endif
#endif

#define DIRECT_OTA_PORT 3233
#define DIRECT_OTA_HEADER_TIMEOUT 5000 //ms, loop() is blocked meanwhile
#define DIRECT_OTA_DATA_TIMEOUT 15000  //ms without any data

static WiFiServer directOtaServer(DIRECT_OTA_PORT, 1);

static void directOtaHex(const uint8_t *bytes, size_t size, char *out) {
  for (size_t i = 0; i < size; i++) snprintf(out + i * 2, 3, "%02x", bytes[i]);
}

static bool directOtaFail(WiFiClient &client, const char *reason) {
  Serial.printf("[%lu] Direct OTA: %s\n", millis(), reason);
  client.printf("ERR %s\n", reason);
  return false;
}

//Reads one line without its end. Returns false when it is too long or does not arrive in time.
static bool directOtaLine(WiFiClient &client, char *line, size_t size) {
  size_t length = 0;
  uint32_t startedAt = millis();
  while (millis() - startedAt < DIRECT_OTA_HEADER_TIMEOUT) {
    int byte = client.available() ? client.read() : -1;
    if (byte < 0) {
      if (!client.connected()) return false;
      delay(2);
      continue;
    }
    if (byte == '\n') {
      line[length] = 0;
      return true;
    }
    if (length + 1 >= size) return false;
    line[length++] = (char)byte;
  }
  return false;
}

static bool directOtaAuthorized(const char *nonce, unsigned size, const char *md5, const char *hmac) {
  char message[96];
  int length = snprintf(message, sizeof(message), "%s %u %s", nonce, size, md5);
  uint8_t digest[32];
  if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t *)OTA_PASSWORD, strlen(OTA_PASSWORD),
                      (const uint8_t *)message, length, digest)) return false;
  char expected[65];
  directOtaHex(digest, sizeof(digest), expected);
  if (strlen(hmac) != 64) return false;
  uint8_t difference = 0;
  for (int i = 0; i < 64; i++) difference |= (uint8_t)(expected[i] ^ hmac[i]);
  return !difference;
}

static bool directOtaReceive(WiFiClient &client, uint32_t size) {
  static uint8_t buffer[1460];
  uint32_t received = 0, dataAt = millis();
  int shown = -1;
  while (received < size) {
    int available = client.available();
    if (available <= 0) {
      if (!client.connected()) return directOtaFail(client, "connection lost");
      if (millis() - dataAt >= DIRECT_OTA_DATA_TIMEOUT) return directOtaFail(client, "no data");
      delay(1);
      continue;
    }
    size_t want = size - received < sizeof(buffer) ? size - received : sizeof(buffer);
    int length = client.read(buffer, want);
    if (length <= 0) {
      delay(1);
      continue;
    }
    if (Update.write(buffer, length) != (size_t)length) return directOtaFail(client, Update.errorString());
    received += length;
    dataAt = millis();
    int percent = (int)((uint64_t)received * 100 / size);
    if (percent / 10 != shown) {
      shown = percent / 10;
      Serial.printf("Direct OTA: %d%%\n", percent);
    }
  }
  return true;
}

static bool directOtaSession(WiFiClient &client) {
  uint8_t random[16];
  esp_fill_random(random, sizeof(random));
  char nonce[33];
  directOtaHex(random, sizeof(random), nonce);
  client.printf("ECOTA1 %s\n", nonce);

  char line[128], md5[33], hmac[65];
  unsigned size = 0;
  if (!directOtaLine(client, line, sizeof(line))) return directOtaFail(client, "no request");
  if (sscanf(line, "%u %32s %64s", &size, md5, hmac) != 3 || !size || strlen(md5) != 32) return directOtaFail(client, "bad request");
  if (!directOtaAuthorized(nonce, size, md5, hmac)) return directOtaFail(client, "wrong password");

  //Bluetooth shares the radio with Wi-Fi and would slow the upload down
  blePause(true);
  bool ok = false;
  if (!Update.begin(size)) {
    directOtaFail(client, Update.errorString());
  } else {
    Update.setMD5(md5);
    client.print("OK\n");
    ok = directOtaReceive(client, size);
    if (!ok) Update.abort();
    else if (!Update.end()) ok = directOtaFail(client, Update.errorString());
  }
  if (!ok) blePause(false);
  return ok;
}

//Called from loop(), which is blocked while an update runs
void handleDirectOTA() {
  static bool listening = false;
  if (!wifiReady()) return;
  if (!listening) {
    directOtaServer.begin();
    listening = true;
    Serial.printf("[%lu] Direct OTA: port %d\n", millis(), DIRECT_OTA_PORT);
  }
  WiFiClient client = directOtaServer.available();
  if (!client) return;
  Serial.printf("[%lu] Direct OTA: connection from %s\n", millis(), client.remoteIP().toString().c_str());
  client.setNoDelay(true);
  bool ok = directOtaSession(client);
  if (ok) client.print("DONE\n");
  delay(200); //the answer has to leave before the connection closes
  client.stop();
  if (!ok) return;
  Serial.println("Direct OTA: done, restarting");
  Serial.flush();
  delay(200);
  ESP.restart();
}

#endif
