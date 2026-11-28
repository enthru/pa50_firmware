// IspLineCheck — checks the Nano -> J3 wires of the Micro PA50 board without programming.
//
// The Nano drives nothing on MISO/MOSI/SCK (it only reads, at most with its
// internal ~35 kOhm pull-up), so there is no conflict with the board's outputs.
// D10 (RESET) is pulled low during the second phase — an ordinary board reset.
//
// What is known about the lines on the board side (schematic rev 2.7.5):
//   J3.5 RESET — R19 10k to +5V         -> a connected D10 without pull-up reads 1
//   J3.4 MOSI  — PB3, R31 4.7k to +5V   -> "discharge" (briefly 0, then input):
//                                          a connected wire quickly returns to 1
//   J3.1 MISO  — PB4, fan output in the factory firmware
//   J3.3 SCK   — PB5, Q3 output in the factory firmware
// "Discharge" is done only in the second phase (board held in reset). Output: 115200 baud.

const uint8_t P_RST = 10, P_MOSI = 11, P_MISO = 12, P_SCK = 13;

// Discharge: output 0 for 50 us, then input without pull-up, read after 20 us.
// A floating wire does not charge up in 20 us and reads 0;
// a wire with a 4.7–10 kOhm pull-up on the board reads 1.
static int dischargeTest(uint8_t pin) {
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
  delayMicroseconds(50);
  pinMode(pin, INPUT);
  delayMicroseconds(20);
  return digitalRead(pin);
}

// Share of ones over 200 ms in the given input mode, percent.
static int highPercent(uint8_t pin, uint8_t mode) {
  pinMode(pin, mode);
  delay(2);
  long hi = 0, n = 0;
  unsigned long t0 = millis();
  while (millis() - t0 < 200) {
    hi += digitalRead(pin);
    n++;
  }
  return (int)(hi * 100 / n);
}

// withDischarge — only while the board is in reset: then all its pins are Hi-Z
// and a brief 0 from the Nano conflicts with nothing. While the board runs,
// its output may be high, and on RESET such a pulse would reset the board.
static void report(const char *name, uint8_t pin, bool withDischarge) {
  Serial.print(name);
  Serial.print(": nopull=");  Serial.print(highPercent(pin, INPUT));
  Serial.print("% pullup="); Serial.print(highPercent(pin, INPUT_PULLUP));
  Serial.print("%");
  if (withDischarge) {
    Serial.print(" discharge="); Serial.print(dischargeTest(pin));
  }
  Serial.println();
}

void setup() {
  Serial.begin(115200);
  delay(300);
}

void loop() {
  Serial.println(F("=== RUN (target running) ==="));
  pinMode(P_RST, INPUT);
  delay(1500);                       // let the factory firmware start
  report("RST ", P_RST, false);
  report("MOSI", P_MOSI, false);
  report("MISO", P_MISO, false);
  report("SCK ", P_SCK, false);

  Serial.println(F("=== RESET (target held in reset) ==="));
  pinMode(P_RST, OUTPUT);
  digitalWrite(P_RST, LOW);
  delay(50);
  report("MOSI", P_MOSI, true);
  report("MISO", P_MISO, true);
  report("SCK ", P_SCK, true);
  pinMode(P_RST, INPUT);
  Serial.println(F("=== END ==="));
  delay(3000);
}
