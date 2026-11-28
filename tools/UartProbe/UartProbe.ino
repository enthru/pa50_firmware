// UartProbe — measures the board's UART line (J1.1, board TX) on the Nano's D8 input.
//
// A scope substitute: Timer1 in capture mode (ICP1 = D8 = PB0) catches every
// edge with 1/16 us resolution (F_CPU 16 MHz, no prescaler). The shortest
// pulse in a UART stream is one bit, so the distribution of durations shows
// both the speed (26.04 us at 38400) and the signal quality (durations
// should cluster at whole multiples of one bit).
//
// D8 is input only, no pull-up (the board's TX line has its own driver). The
// ISP pins (D10..D13) are not touched and stay inputs.
// Report once a second to the Nano's USB-UART, 115200 baud.

const uint16_t MAX_EDGES = 400;          // edges per window — enough for ~40 bytes
volatile uint16_t dur[MAX_EDGES];         // durations between edges, 62.5 ns ticks
volatile uint8_t  lvl[MAX_EDGES];         // the level that lasted dur[i]
volatile uint16_t n_edges;
volatile uint16_t last_icr;
volatile bool     armed;
volatile uint8_t  ovf;                    // Timer1 overflows since the last edge

ISR(TIMER1_CAPT_vect) {
  uint16_t icr = ICR1;
  uint8_t was_high = (TCCR1B & _BV(ICES1)) ? 0 : 1;  // caught a falling edge -> it was 1 before
  TCCR1B ^= _BV(ICES1);                               // the next edge is the opposite one
  if (armed && n_edges < MAX_EDGES) {
    // A pause longer than the timer period (4.1 ms) — mark it as "long".
    bool long_gap = ovf > 1 || (ovf == 1 && icr >= last_icr);
    dur[n_edges] = long_gap ? 0xFFFF : (uint16_t)(icr - last_icr);
    lvl[n_edges] = was_high;
    n_edges++;
  }
  last_icr = icr;
  ovf = 0;
  armed = true;
}

ISR(TIMER1_OVF_vect) {
  if (ovf < 255) ovf++;
}

void setup() {
  Serial.begin(115200);
  pinMode(8, INPUT);
  TCCR1A = 0;
  TCCR1B = _BV(ICNC1) | _BV(CS10);  // noise canceller (4 clocks), clk/1, catch falling edge
  TIMSK1 = _BV(ICIE1) | _BV(TOIE1);
}

void loop() {
  noInterrupts(); n_edges = 0; armed = false; interrupts();
  delay(1000);
  noInterrupts(); uint16_t n = n_edges; interrupts();

  Serial.print(F("edges=")); Serial.print(n);
  if (n < 20) {
    // Diagnostics: level on D8 without and with pull-up, and whether Timer1 ticks.
    uint16_t t0 = TCNT1; delayMicroseconds(100); uint16_t t1 = TCNT1;
    int nopull = digitalRead(8);
    pinMode(8, INPUT_PULLUP); delayMicroseconds(50); int pull = digitalRead(8);
    pinMode(8, INPUT);
    Serial.print(F("  D8 nopull=")); Serial.print(nopull);
    Serial.print(F(" pullup=")); Serial.print(pull);
    Serial.print(F(" timer_ticks_100us=")); Serial.println((uint16_t)(t1 - t0));
    return;
  }

  // Minimum duration (ignoring single spikes < 2 us).
  uint16_t mn = 0xFFFF;
  uint16_t spikes = 0;
  for (uint16_t i = 0; i < n; i++) {
    if (dur[i] < 32) { spikes++; continue; }
    if (dur[i] < mn) mn = dur[i];
  }
  // Average single-bit duration: pulses shorter than 1.5 * mn.
  uint32_t sum = 0; uint16_t cnt = 0;
  for (uint16_t i = 0; i < n; i++)
    if (dur[i] >= 32 && dur[i] < mn + mn / 2) { sum += dur[i]; cnt++; }
  float bit_us = cnt ? (sum / (float)cnt) / 16.0 : 0;
  // How well durations are multiples of a bit: mean error in fractions of a bit.
  float err = 0; uint16_t m = 0;
  for (uint16_t i = 0; i < n; i++) {
    if (dur[i] < 32 || bit_us == 0) continue;
    float k = (dur[i] / 16.0) / bit_us;
    float d = k - (long)(k + 0.5);
    err += d < 0 ? -d : d; m++;
  }
  Serial.print(F(" bit_us=")); Serial.print(bit_us, 2);
  Serial.print(F(" baud=")); Serial.print(bit_us > 0 ? 1e6 / bit_us : 0, 0);
  Serial.print(F(" single_bit_pulses=")); Serial.print(cnt);
  Serial.print(F(" spikes<2us=")); Serial.print(spikes);
  Serial.print(F(" mean_misalign=")); Serial.print(m ? err / m : 0, 3);
  Serial.print(F(" first:"));
  for (uint16_t i = 0; i < n && i < 16; i++) {
    Serial.print(' '); Serial.print(lvl[i] ? 'H' : 'L'); Serial.print(dur[i] / 16.0, 1);
  }
  Serial.println();
}
