//**************************************************************//
//  Name    : presenceCheck                                     //
//  Author  : Alex Fuchs                                        //
//  Date    : 25 Nov, 2013                                      //
//  Version : 0.6                                               //
//****************************************************************

#include <Adafruit_CC3000.h>
#include <ccspi.h>
#include <SPI.h>
#include <string.h>
#include "utility/debug.h"
#include <avr/wdt.h>

// These are the interrupt and control pins
#define ADAFRUIT_CC3000_IRQ   3  // MUST be an interrupt pin!
// These can be any two pins
#define ADAFRUIT_CC3000_VBAT  5
#define ADAFRUIT_CC3000_CS    10

// Use hardware SPI for the remaining pins
// On an UNO, SCK = 13, MISO = 12, and MOSI = 11
Adafruit_CC3000 cc3000 = Adafruit_CC3000(ADAFRUIT_CC3000_CS, ADAFRUIT_CC3000_IRQ, ADAFRUIT_CC3000_VBAT, SPI_CLOCK_DIV2);

#define WLAN_SSID       "Vinothek Gallo Nero"   // cannot be longer than 32 characters!
#define WLAN_PASS       "vinothek11j"
//#define WLAN_SSID       "Burrow"
//#define WLAN_PASS       "wrzlbrnft"
// Security can be WLAN_SEC_UNSEC, WLAN_SEC_WEP, WLAN_SEC_WPA or WLAN_SEC_WPA2
#define WLAN_SECURITY   WLAN_SEC_WPA2

#define IDLE_TIMEOUT_MS   3000      // Timeout for idle TCP connection
#define UPDATE_DELAY_MS   10000UL   // Wait this long after a change before sending
#define DHCP_TIMEOUT_MS   15000UL   // Max time to wait for DHCP lease
#define DNS_RETRIES       10        // Max DNS lookup attempts

// What page to grab!
#define WEBSITE      "www.wasserbueffel-frankfurt.de"
#define WEBPAGE      "/Anwesenheit/Anwesenheit.php"

uint32_t ip;

// Port definition
const int latchPin    = 4;
const int clockInPin  = 6;
const int dataInPin   = 7;
const int clockOutPin = 8;
const int dataOutPin  = 9;

// State variables
unsigned int Mask           = 0;
unsigned int lastMask       = 0;
unsigned int Status         = 0;
unsigned int lastStatus     = 0;
boolean Grossarlig          = false;
boolean UpdateNeeded        = true;
unsigned long lastChangeTime = 0;

// Forward declarations
bool connect();
void SendData(unsigned int lStatus);
void convertString(unsigned int lStatus, char* buf);

//setup ==========================================================================================
void setup() {
  wdt_enable(WDTO_8S);  // Watchdog: reset if loop stalls for more than 8 seconds

  Serial.begin(115200);
  pinMode(clockInPin,  OUTPUT);
  pinMode(dataInPin,   INPUT);
  pinMode(latchPin,    OUTPUT);
  pinMode(clockOutPin, OUTPUT);
  pinMode(dataOutPin,  OUTPUT);

  // Short LED test as startup sequence
  for (int y = 0; y < 6; y++) {
    Status = B1;
    for (int i = 0; i <= 15; i++) {
      wdt_reset();
      digitalWrite(latchPin, LOW);
      delayMicroseconds(20);
      shiftOut(dataOutPin, clockOutPin, MSBFIRST, Status >> 8);
      shiftOut(dataOutPin, clockOutPin, MSBFIRST, Status);
      digitalWrite(latchPin, HIGH);
      tone(2, 1000 + i * 100, 10);
      delay(10);
      Status = Status << 1;
    }
  }
  Status = 0;

  // Read initial switch state and update display
  digitalWrite(latchPin, LOW);
  delayMicroseconds(20);
  digitalWrite(clockInPin, HIGH);
  delayMicroseconds(20);
  digitalWrite(latchPin, HIGH);
  Mask = shiftIn(dataInPin, clockInPin, LSBFIRST);  // LSBFIRST because switch is first value
  Mask = Mask << 8;
  Mask = Mask | shiftIn(dataInPin, clockInPin, LSBFIRST);
  Status = Status ^ Mask;
  digitalWrite(latchPin, LOW);
  delayMicroseconds(50);
  shiftOut(dataOutPin, clockOutPin, MSBFIRST, Status >> 8);
  shiftOut(dataOutPin, clockOutPin, MSBFIRST, Status);
  digitalWrite(latchPin, HIGH);
  delay(10);
  wdt_reset();

  // Initialize CC3000
  Serial.println(F("\nInitializing..."));
  if (!cc3000.begin()) {
    Serial.println(F("Couldn't begin()! Check your wiring?"));
    // Do not freeze with while(1) — let the watchdog trigger a reset instead
    delay(9000);
    return;
  }
  wdt_reset();
}

void loop() {
  wdt_reset();

  // Read the input shift register (74HC165 latches on HIGH)
  digitalWrite(latchPin, LOW);
  delayMicroseconds(20);
  digitalWrite(clockInPin, HIGH);
  delayMicroseconds(20);
  digitalWrite(latchPin, HIGH);
  Mask = shiftIn(dataInPin, clockInPin, LSBFIRST);  // LSBFIRST: switch is first in stream
  Mask = Mask << 8;
  Mask = Mask | shiftIn(dataInPin, clockInPin, LSBFIRST);

  // Extract switch state before clearing its bit
  Grossarlig = (Mask & 32768) != 0;
  bitClear(Mask, 15);

  // Toggle LED on button press (only on transition, not while held)
  if (Mask != lastMask) {
    if (Mask != 0) {
      Status = Status ^ Mask;
    }
  }
  lastMask = Mask;

  // Apply switch bit to status
  if (Grossarlig) {
    bitSet(Status, 15);
  } else {
    bitClear(Status, 15);
  }

  // Status changed: update display and schedule upload
  if (lastStatus != Status) {
    tone(2, 2400, 10);
    lastStatus = Status;
    digitalWrite(latchPin, LOW);
    delayMicroseconds(50);
    shiftOut(dataOutPin, clockOutPin, MSBFIRST, Status >> 8);
    shiftOut(dataOutPin, clockOutPin, MSBFIRST, Status);
    digitalWrite(latchPin, HIGH);
    lastChangeTime = millis();
    UpdateNeeded = true;
    Serial.println(F("Update needed"));
  }

  // Send update after debounce period has elapsed
  if (UpdateNeeded && (millis() - lastChangeTime > UPDATE_DELAY_MS)) {
    Serial.println(F("\nUpdating...."));
    SendData(Status);
    UpdateNeeded = false;
  }
}

// Send the current status to the webpage
void SendData(unsigned int lStatus) {
  if (!connect()) {
    Serial.println(F("Connect failed, skipping update"));
    return;
  }

  Adafruit_CC3000_Client www = cc3000.connectTCP(ip, 80);
  if (www.connected()) {
    char statusStr[17];
    convertString(lStatus, statusStr);

    www.fastrprint(F("GET "));
    www.fastrprint(WEBPAGE);
    www.fastrprint(F("?Mask="));
    Serial.print(F("Status before sending: "));
    Serial.println(lStatus, BIN);
    www.print(statusStr);
    www.fastrprint(F(" HTTP/1.1\r\n"));
    www.fastrprint(F("Host: ")); www.fastrprint(WEBSITE); www.fastrprint(F("\r\n"));
    www.fastrprint(F("\r\n"));
    www.println();  // required by HTTP protocol
    Serial.println(F("Updated!"));
    tone(2, 4000, 200);
    Serial.println(F("----------------------"));
    delay(2000);
    wdt_reset();
  } else {
    Serial.println(F("Connection failed"));
  }

  www.close();
  // Must disconnect cleanly or CC3000 can fail on the next connect attempt
  Serial.println(F("\nDisconnecting"));
  cc3000.disconnect();
}

// Convert unsigned int to a fixed 16-char binary string (no heap allocation)
void convertString(unsigned int lStatus, char* buf) {
  for (int i = 15; i >= 0; i--) {
    buf[15 - i] = (lStatus & (1 << i)) ? '1' : '0';
  }
  buf[16] = '\0';
  Serial.print(F("Status after conversion: "));
  Serial.println(buf);
}

// Connect to WLAN and resolve hostname. Returns true on success.
bool connect() {
  if (!cc3000.checkDHCP()) {
    Serial.println(F("No WLAN connection, connecting..."));
    if (!cc3000.connectToAP(WLAN_SSID, WLAN_PASS, WLAN_SECURITY)) {
      Serial.println(F("AP connect failed!"));
      return false;
    }
    // Wait for DHCP with timeout
    unsigned long dhcpStart = millis();
    while (!cc3000.checkDHCP()) {
      if (millis() - dhcpStart > DHCP_TIMEOUT_MS) {
        Serial.println(F("DHCP timeout!"));
        return false;
      }
      wdt_reset();
      delay(100);
    }
  } else {
    Serial.println(F("WLAN connection still active"));
  }

  // DNS lookup with retry limit
  ip = 0;
  Serial.print(WEBSITE); Serial.print(F(" -> "));
  for (int i = 0; i < DNS_RETRIES && ip == 0; i++) {
    wdt_reset();
    if (!cc3000.getHostByName(WEBSITE, &ip)) {
      Serial.println(F("DNS lookup failed, retrying..."));
    }
    if (ip == 0) delay(500);
  }

  if (ip == 0) {
    Serial.println(F("Could not resolve hostname!"));
    return false;
  }

  cc3000.printIPdotsRev(ip);
  Serial.println();
  return true;
}
