#include <WiFi.h>
#include <esp_now.h>
#include "BluetoothSerial.h"

#define RED_LED 12
#define BLUE_LED 14
#define PROX_PIN 13
#define BUTTON_PIN 21

uint8_t peerMac[] = {0x80,0xF3,0xDA,0x62,0xD7,0x80};

BluetoothSerial SerialBT;


// ================= STATE =================

enum SystemState {
  IDLE,
  ARMED
};

SystemState state = IDLE;

bool synced = false;
unsigned long lastSyncReceived = 0;
unsigned long lastSyncSend = 0;
const unsigned long SYNC_TIMEOUT = 2000;

// sync offset
long clockOffset = 0;
uint32_t startTimeRemote = 0;


// ================= LED =================

unsigned long lastRedBlink = 0;
unsigned long lastBlueBlink = 0;

bool redBlinkState = false;
bool blueBlinkState = false;

const int BLINK_INTERVAL = 400;


// ================= PACKET =================

typedef struct {
  uint8_t type;
  uint32_t t1;
  uint32_t t2;
} Packet;

Packet pkt;


// ================= SEND =================

void sendPacket(uint8_t type, uint32_t t1, uint32_t t2) {
  pkt.type = type;
  pkt.t1 = t1;
  pkt.t2 = t2;
  esp_now_send(peerMac, (uint8_t*)&pkt, sizeof(pkt));
}


// ================= RECEIVE =================

void onDataRecv(const esp_now_recv_info_t *info,
                const uint8_t *data,
                int len) {

  if (len != sizeof(Packet)) return;

  Packet incoming;
  memcpy(&incoming, data, sizeof(incoming));

  lastSyncReceived = millis();
  synced = true;

  uint32_t now = millis();

  switch (incoming.type) {

    // ---------- SYNC RESPONSE ----------
    case 2: {

      uint32_t t1 = incoming.t1;
      uint32_t t2 = incoming.t2;
      uint32_t t3 = now;

      long rtt = t3 - t1;

      // ---- reject bad samples ----
      if (rtt > 15) {
        if (state == ARMED){
          SerialBT.print("[SYNC REJECT] RTT=");
          SerialBT.println(rtt);
        }
        
        break;
      }

      long newOffset = (long)t2 + rtt / 2 - (long)t3;

      // ---- smoothing filter ----
      clockOffset = clockOffset * 0.7 + newOffset * 0.3;

      sendPacket(3, 0, 0);

      if (state == ARMED){
        SerialBT.print("[SYNC] RTT=");
        SerialBT.print(rtt);
        SerialBT.print(" offset=");
        SerialBT.println(clockOffset);
      }

      break;
    }

    // ---------- START EVENT ----------
    case 4:
      startTimeRemote = incoming.t1;

      SerialBT.print("[START RX] ");
      SerialBT.println(startTimeRemote);
      break;


    // ---------- ARM COMMAND ----------
    case 5: {
      if (incoming.t1 == 1) {
        state = ARMED;
        SerialBT.println("[ARM RX] ARMED");
      } else {
        state = IDLE;
        SerialBT.println("[ARM RX] IDLE");
      }
      break;
    }
  }
}


// ================= BUTTON =================

bool buttonPressed() {

  static bool lastState = HIGH;
  bool current = digitalRead(BUTTON_PIN);

  if (lastState == HIGH && current == LOW) {
    delay(20);
    lastState = current;
    SerialBT.println("[BUTTON] pressed");
    return true;
  }

  lastState = current;
  return false;
}


// ================= LED =================

void updateLEDs() {

  unsigned long now = millis();

  // ---------- BLUE ----------
  if (!synced) {

    if (now - lastBlueBlink > BLINK_INTERVAL) {
      lastBlueBlink = now;
      blueBlinkState = !blueBlinkState;
      digitalWrite(BLUE_LED, blueBlinkState);
    }

  } else {

    digitalWrite(BLUE_LED, HIGH);
  }


  // ---------- RED ----------
  if (state == ARMED) {

    if (now - lastRedBlink > BLINK_INTERVAL) {
      lastRedBlink = now;
      redBlinkState = !redBlinkState;
      digitalWrite(RED_LED, redBlinkState);
    }

  } else {

    digitalWrite(RED_LED, HIGH);
  }
}


// ================= ARM TX =================

void sendArmCommand(bool armState) {

  uint32_t v = armState ? 1 : 0;

  for (int i = 0; i < 5; i++) {
    sendPacket(5, v, 0);
    delay(10);
  }

  SerialBT.print("[ARM TX] state=");
  SerialBT.println(v);
}


// ================= SETUP =================

void setup() {

  pinMode(RED_LED, OUTPUT);
  pinMode(BLUE_LED, OUTPUT);
  pinMode(PROX_PIN, INPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_19_5dBm);
  WiFi.disconnect();

  SerialBT.begin("FinishTimer");
  SerialBT.println("FINISH MODULE BOOT");

  if (esp_now_init() != ESP_OK) {
    SerialBT.println("ESP-NOW FAIL");
    return;
  }

  esp_now_register_recv_cb(onDataRecv);

  esp_now_peer_info_t peerInfo = {};
  memcpy(peerInfo.peer_addr, peerMac, 6);
  esp_now_add_peer(&peerInfo);
}


// ================= LOOP =================

void loop() {

  updateLEDs();


  // ---------- SYNC TIMEOUT ----------
  if (synced && millis() - lastSyncReceived > SYNC_TIMEOUT) {
    synced = false;
    SerialBT.println("[SYNC LOST]");
  }


  // ---------- PERIODIC SYNC ----------
  if (millis() - lastSyncSend > 500) {
    lastSyncSend = millis();
    sendPacket(1, millis(), 0);  // t1 = finish time
  }


  // ---------- BUTTON ----------
  if (buttonPressed()) {

    if (state == IDLE && synced) {
      state = ARMED;
      SerialBT.println("[STATE] ARMED");
      sendArmCommand(true);
    }
    else if (state == ARMED) {
      state = IDLE;
      SerialBT.println("[STATE] IDLE");
      sendArmCommand(false);
    }
  }


  // ---------- FINISH TRIGGER ----------
  if (state == ARMED && startTimeRemote != 0) {

    if (digitalRead(PROX_PIN) == LOW) {

      uint32_t finishLocal = millis();

      // convert start timestamp into finish clock domain
      uint32_t startLocal = startTimeRemote - clockOffset;

      uint32_t elapsed = finishLocal - startLocal;

      SerialBT.print("TIME(ms): ");
      SerialBT.println(elapsed);

      state = IDLE;
      startTimeRemote = 0;

      delay(1000);
    }
  }
}