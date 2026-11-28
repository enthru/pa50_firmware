/*
 * lpf.h — LPF relay identifiers. Kept apart from pins.h so that the band
 * selection logic (band.c) does not depend on <avr/io.h> and can be tested on a PC.
 */
#ifndef LPF_H
#define LPF_H

/** LPF relay. The relays are DPDT (pins 4/13 common, 6/11 normally closed,
 *  8/9 normally open). The commons are the ends of the relay's own filter,
 *  8/9 of all four relays are the shared LPF_IN/LPF_OUT buses, 6/11 ground.
 *  So the filters are wired IN PARALLEL: an energised relay connects its
 *  filter between the buses, released relays ground the ends of theirs.
 *  LPF_NONE — no relay energised: the PA output is CONNECTED TO NOTHING
 *  (open load). That is why TX without a selected LPF is not allowed. */
typedef enum {
    LPF_NONE = 0,
    LPF_15_10M,   /* RELAY1 */
    LPF_30_17M,   /* RELAY2 */
    LPF_40M,      /* RELAY3 (also 60 m) */
    LPF_80M,      /* RELAY4 */
    LPF_COUNT
} lpf_t;

#endif
