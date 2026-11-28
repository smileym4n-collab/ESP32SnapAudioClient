#pragma once

#include <string.h>

#include <Arduino.h>

#include "AudioTools.h"
#include "AudioTools/AudioCodecs/CodecFLACFoxen.h"
#include "AudioTools/AudioCodecs/CodecOpus.h"

// Snapcast announces its codec only in the codec header, and the Snapclient
// library takes a single decoder. This one holds an Opus and a FLAC decoder and
// picks per stream: the FLAC codec header (forwarded to the decoder by
// scripts/patch_snapclient_version.py) starts with the "fLaC" signature, while
// the Opus path sends no header and its first write is an Opus packet.
// Set the codec on Snapserver (codec = opus | flac in snapserver.conf).
class SnapStreamDecoder : public audio_tools::AudioDecoder {
 public:
  enum class Codec : uint8_t { Unknown, Opus, Flac };

  SnapStreamDecoder() {
    // A wire chunk can hold a whole FLAC block (4608 samples at the default
    // Snapserver settings); worst case it is stored verbatim (~18 KB). The
    // buffers are allocated in PSRAM (see PSRAM_ALLOC_THRESHOLD_BYTES).
    flac_.setInBufferSize(32 * 1024);
    flac_.setMaxBlockSize(8192);
    flac_.setMaxChannels(2);
  }

  using audio_tools::AudioDecoder::setOutput;
  void setOutput(Print &out) override {
    audio_tools::AudioDecoder::setOutput(out);
    opus_.setOutput(out);
    flac_.setOutput(out);
  }

  void addNotifyAudioChange(audio_tools::AudioInfoSupport &listener) override {
    audio_tools::AudioDecoder::addNotifyAudioChange(listener);
    opus_.addNotifyAudioChange(listener);
    flac_.addNotifyAudioChange(listener);
  }

  void setAudioInfo(audio_tools::AudioInfo info) override {
    audio_tools::AudioDecoder::setAudioInfo(info);
    opus_.setAudioInfo(info);
    flac_.setAudioInfo(info);
  }

  audio_tools::AudioInfo audioInfo() override {
    return codec_ == Codec::Flac ? flac_.audioInfo() : opus_.audioInfo();
  }

  bool begin() override {
    // Called for every new stream (codec header); decide again on first data.
    codec_ = Codec::Unknown;
    return true;
  }

  void end() override {
    if (codec_ == Codec::Opus) opus_.end();
    if (codec_ == Codec::Flac) flac_.end();
    codec_ = Codec::Unknown;
  }

  size_t write(const uint8_t *data, size_t len) override {
    if (codec_ == Codec::Unknown && len > 0) {
      const bool flac = len >= 4 && memcmp(data, "fLaC", 4) == 0;
      codec_ = flac ? Codec::Flac : Codec::Opus;
      const bool started = flac ? flac_.begin() : opus_.begin();
      Serial.printf("[snapclient] codec=%s decoder=%s%s\n", flac ? "flac" : "opus",
                    flac ? "FLACDecoderFoxen" : "OpusAudioDecoder",
                    started ? "" : " (begin FAILED)");
    }
    switch (codec_) {
      case Codec::Flac: return flac_.write(data, len);
      case Codec::Opus: return opus_.write(data, len);
      default: return len;
    }
  }

  operator bool() override {
    // Report ready before the codec is known so the stream accepts the header.
    if (codec_ == Codec::Flac) return static_cast<bool>(flac_);
    if (codec_ == Codec::Opus) return static_cast<bool>(opus_);
    return true;
  }

  Codec codec() const { return codec_; }

 private:
  audio_tools::OpusAudioDecoder opus_;
  audio_tools::FLACDecoderFoxen flac_;
  Codec codec_ = Codec::Unknown;
};
