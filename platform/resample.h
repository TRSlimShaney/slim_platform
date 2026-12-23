/* resample.h - the sinc resampler both audio backends use (resample.c). */
#ifndef PORT_RESAMPLE_H
#define PORT_RESAMPLE_H

#include "port_audio.h"

/* Builds the kernel: call before the audio thread runs. */
void port_ResampleInit(void);

/* count frames of mono 16-bit PCM from *pos on, step source frames apart, as float (full scale 1).
   *pos moves on, wrapping if loop. *wrapped says whether what is before frame 0 is the loop's end
   (it has been round) or silence. Returns the frames written: fewer when a one-shot ends. */
int port_ResampleSample(const short *pcm, unsigned int frames, int loop, int *wrapped, double *pos,
                        double step, float *out, int count);

/* The same from float PCM (full scale 1). */
int port_ResampleSampleF(const float *pcm, unsigned int frames, int loop, int *wrapped, double *pos,
                         double step, float *out, int count);

/* The same for a DirectSound buffer, as interleaved stereo before volume and pan, from its play
   cursor. A one-shot that ends stops, its cursor back at the start. Call under the backend's lock. */
int port_ResampleBuffer(PortSndBuffer *b, double step, float *out, int count);

#endif
