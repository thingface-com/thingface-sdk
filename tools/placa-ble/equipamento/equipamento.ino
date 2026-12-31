// The Bluetooth equipment of tools/placa-ble (README.md): what a page of ThingFace reaches by tf.phone.ble, on a bare ESP32
// board (ESP32, S3, C3 or C6), with no sensor and no Wi-Fi. It does not use the SDK: it plays the scale, the lock or the
// meter that is near the phone. Arduino core 3.3.12, with the BLE library that comes in it.
//
// The service the product declares:
//   VALUE    read, write     what was written, up to 512 bytes, is what is read
//   COUNT    read, notify    uint32, little endian: 1, 2, 3..., at the pace CONTROL gives
//   CONTROL  write           01 n: n notifications a second (0 to 200; 0 stops) and the count starts again
//                            02:   the board ends the connection
// And another one, which the product does NOT declare: the app has to refuse it.
//
// On the serial (115200), one line for each thing that happens, with "@ " in front.
#include <BLE2902.h>
#include <BLEDevice.h>
#include <esp_mac.h>

static const char *SERVICE = "7f0a0001-5b1d-4c0e-9a53-2f6d1c7e8b10";
static const char *VALUE = "7f0a0002-5b1d-4c0e-9a53-2f6d1c7e8b10";
static const char *COUNT = "7f0a0003-5b1d-4c0e-9a53-2f6d1c7e8b10";
static const char *CONTROL = "7f0a0004-5b1d-4c0e-9a53-2f6d1c7e8b10";
static const char *OTHER = "7f0a0101-5b1d-4c0e-9a53-2f6d1c7e8b10";
static const char *OTHER_VALUE = "7f0a0102-5b1d-4c0e-9a53-2f6d1c7e8b10";
static const uint8_t MAX_RATE = 200;

static BLEServer *server;
static BLECharacteristic *counter;
// the callbacks run in the task of the Bluetooth: they only keep, and loop() does
static volatile bool connected, drop, restart;
static volatile int newRate = -1;
static volatile int wrote = -1;

class Link : public BLEServerCallbacks {
  void onConnect(BLEServer *) override { connected = true; }
  void onDisconnect(BLEServer *) override {
    connected = false;
    restart = true;
  }
};

class Value : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override { wrote = (int)c->getLength(); }
};

class Control : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    const uint8_t *d = c->getData();
    if (c->getLength() == 2 && d[0] == 1) newRate = d[1] < MAX_RATE ? d[1] : MAX_RATE;
    if (c->getLength() == 1 && d[0] == 2) drop = true;
  }
};

void setup() {
  Serial.begin(115200);
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_BT);
  char name[16];
  snprintf(name, sizeof name, "TF-Prova-%02X%02X", mac[4], mac[5]);
  BLEDevice::init(name);
  BLEDevice::setMTU(517);

  server = BLEDevice::createServer();
  server->setCallbacks(new Link());
  BLEService *s = server->createService(SERVICE);
  BLECharacteristic *value = s->createCharacteristic(VALUE, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE);
  value->setCallbacks(new Value());
  value->setValue("ThingFace");
  counter = s->createCharacteristic(COUNT, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
#if defined(CONFIG_BLUEDROID_ENABLED)
  counter->addDescriptor(new BLE2902());  // NimBLE adds it by itself
#endif
  counter->setValue((uint32_t)0);
  BLECharacteristic *control = s->createCharacteristic(CONTROL, BLECharacteristic::PROPERTY_WRITE);
  control->setCallbacks(new Control());
  s->start();
  BLEService *o = server->createService(OTHER);
  o->createCharacteristic(OTHER_VALUE, BLECharacteristic::PROPERTY_READ)->setValue("outro");
  o->start();

  // the UUID goes in the advertisement itself, which the app filters by; the name does not fit beside it, and goes in the answer
  BLEAdvertisementData adv, answer;
  adv.setFlags(0x06);  // general discoverable, no classic Bluetooth
  adv.setCompleteServices(BLEUUID(SERVICE));
  answer.setName(name);
  BLEAdvertising *a = BLEDevice::getAdvertising();
  a->setAdvertisementData(adv);
  a->setScanResponseData(answer);
  BLEDevice::startAdvertising();
  Serial.printf("@ pronto %s\n", name);
}

void loop() {
  static bool was;
  static uint8_t rate;
  static uint32_t count, last, told;
  if (connected != was) {
    was = connected;
    rate = 0;
    Serial.println(was ? "@ conectado" : "@ desconectado");
  }
  if (restart) {
    restart = false;
    delay(200);  // the stack finishes the connection that ended
    BLEDevice::startAdvertising();
  }
  if (wrote >= 0) {
    Serial.printf("@ escrita %d\n", wrote);
    wrote = -1;
  }
  if (newRate >= 0) {
    rate = (uint8_t)newRate;
    newRate = -1;
    count = 0;
    last = micros();
    Serial.printf("@ ritmo %u\n", rate);
  }
  if (rate && connected && micros() - last >= 1000000u / rate) {
    last += 1000000u / rate;
    counter->setValue(++count);
    counter->notify();
  }
  if (rate && millis() - told >= 1000) {
    told = millis();
    Serial.printf("@ contador %lu\n", (unsigned long)count);
  }
  if (drop) {
    drop = false;
    delay(100);  // the answer to the write goes first
    server->disconnect(server->getConnId());
  }
  delay(1);
}
