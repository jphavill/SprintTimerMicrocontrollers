#include <WiFi.h>
#include <esp_now.h>

#define RED_LED 12
#define BLUE_LED 14
#define PROX_PIN 13
#define BUTTON_PIN 21

uint8_t peerMac[] = {0x80,0xF3,0xDA,0xAD,0x4B,0x04};


// ================= SYSTEM STATE =================

enum SystemState {
  IDLE,
  ARMED
};

SystemState state = IDLE;

bool synced = false;
unsigned long lastSyncReceived = 0;
const unsigned long SYNC_TIMEOUT = 2000;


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

    // ---------- SYNC REQUEST ----------
    case 1: {
      // incoming.t1 = finish send time
      uint32_t finishTime = incoming.t1;

      // respond with start time
      sendPacket(2, finishTime, now);

      break;
    }

    // ---------- SYNC CONFIRM ----------
    case 3:
      // nothing needed
      break;

    // ---------- ARM COMMAND ----------
    case 5: {
      if (incoming.t1 == 1) {
        state = ARMED;
        Serial.println("[ARM RX] ARMED");
      } else {
        state = IDLE;
        Serial.println("[ARM RX] IDLE");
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
    Serial.println("[BUTTON] pressed");
    return true;
  }

  lastState = current;
  return false;
}


// ================= LED UPDATE =================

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

  Serial.print("[ARM TX] state=");
  Serial.println(v);
}


// ================= SETUP =================

void setup() {

  pinMode(RED_LED, OUTPUT);
  pinMode(BLUE_LED, OUTPUT);
  pinMode(PROX_PIN, INPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  Serial.begin(115200);
  Serial.println("START MODULE BOOT");

  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_19_5dBm);
  WiFi.disconnect();

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW FAIL");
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
    Serial.println("[SYNC LOST]");
  }


  // ---------- BUTTON ----------
  if (buttonPressed()) {

    if (state == IDLE && synced) {
      state = ARMED;
      Serial.println("[STATE] ARMED");
      sendArmCommand(true);
    }
    else if (state == ARMED) {
      state = IDLE;
      Serial.println("[STATE] IDLE");
      sendArmCommand(false);
    }
  }


  // ---------- START TRIGGER ----------
  if (state == ARMED) {

    if (digitalRead(PROX_PIN) == LOW) {

      Serial.println("[TRIGGER] START");

      uint32_t t = millis();

      // redundancy burst
      for (int i = 0; i < 10; i++) {
        sendPacket(4, t, 0);
        delay(5);
      }

      state = IDLE;
      delay(1000);
    }
  }
}