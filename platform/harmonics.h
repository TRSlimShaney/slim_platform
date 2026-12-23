/* harmonics.h - the harmonic enhancer (harmonics.c): --harmonics off|low|medium|high.
 *
 * Sounds recorded below 44.1 kHz (the game's 11,025 and 22,050 Hz samples and music, the arcade's
 * 31,250 Hz) have nothing above half their rate. The enhancer makes an octave above that edge
 * from the top octave below it, as an exciter does, and adds it at the level chosen. It runs where
 * the sound is already at 44.1 kHz or more: a sample once, as it is loaded at a multiple of its
 * rate (port_HarmonicsUp); a stream as it plays (port_HarmonicsRun, with its state kept).
 */
#ifndef PORT_HARMONICS_H
#define PORT_HARMONICS_H

/* 0 off (the default), 1 low, 2 medium, 3 high. Read when a sample loads and as a stream plays. */
extern int port_audioHarmonics;

/* --harmonics: "off", "low", "medium" or "high"; 0 if it is none of those */
int port_AudioHarmonics(const char *name);

/* The frames to make of each frame of a source at rate for the enhancer to have room above it
   (the smallest whole multiple reaching 44.1 kHz); 0 if it is off or the rate is 44.1 kHz or more. */
int port_HarmonicsUp(int rate);

typedef struct PortBiquad {
    float b0, b1, b2, a1, a2;
} PortBiquad;

#define PORT_HARM_STAGES 5   /* two to pick the top octave, two above the edge, one below the top */
#define PORT_HARM_CHANNELS 2

/* A stream's enhancer: its filters, for the rates it was set up for, and each channel's state. */
typedef struct PortHarmonics {
    double srcRate, runRate;
    int level;
    float gain;                      /* 0: passes the sound unchanged */
    PortBiquad f[PORT_HARM_STAGES];
    float z[PORT_HARM_CHANNELS][PORT_HARM_STAGES][2];
} PortHarmonics;

/* Set h up for a source at srcRate Hz heard at runRate Hz, at level (0-3). Unchanged rates and
   level leave it as it is; changed ones keep the state, so a stream's pitch can follow. */
void port_HarmonicsSetup(PortHarmonics *h, double srcRate, double runRate, int level);

/* Silence before what comes next: a stream started or moved. */
void port_HarmonicsReset(PortHarmonics *h);

/* frames of channels (1 or 2) interleaved from in, enhanced, to out (in itself is allowed; NULL:
   only the state moves on). */
void port_HarmonicsRun(PortHarmonics *h, const float *in, float *out, int frames, int channels);

/* A sample already at runRate (mono): enhanced in place at level. A loop is enhanced as it sounds
   going round: its end comes before its start. */
void port_HarmonicsSample(float *x, unsigned int frames, int loop, double srcRate, double runRate,
                          int level);

#endif
