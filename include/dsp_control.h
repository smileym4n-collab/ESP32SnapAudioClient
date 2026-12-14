#pragma once
#include <Arduino.h>
#include "audio_dsp.h"

namespace dsp_control {
void begin(bool bluetooth);
void service();
void command(char *line);
// Same, but the replies also go to `copy` (used by the web DSP console).
void command(char *line, Print &copy);
void format(unsigned rate, unsigned channels, unsigned bits);
void outputStarted(bool started);
void routing(unsigned mode);
void process(const int16_t *input, int16_t *output, size_t frames);
void stop();
// True once coefficients, I2S format and the PCM5122 soft-unmute are all valid.
bool outputReady();
// Gate the master level to zero (closed) or the configured level (open).
void setOutputGate(bool open);
}  // namespace dsp_control
