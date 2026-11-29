#pragma once

#include "loop_watch.h"
#include "snapclient_config.h"
#include <atomic>
#include <vector>

#include <Arduino.h>

#include "api/SnapProcessorRTOS.h"

class ProjectSnapProcessorRTOS : public snap_arduino::SnapProcessorRTOS {
 public:
  ProjectSnapProcessorRTOS(snap_arduino::SnapOutput &output,
                           int bufferSizeBytes,
                           int activationAtPercent)
      : snap_arduino::SnapProcessorRTOS(output,
                                        bufferSizeBytes,
                                        activationAtPercent) {
    instance() = this;
  }

  ProjectSnapProcessorRTOS(int bufferSizeBytes, int activationAtPercent)
      : snap_arduino::SnapProcessorRTOS(bufferSizeBytes, activationAtPercent) {
    instance() = this;
  }

  void setPeriodicStatsEnabled(bool enabled) { periodicStatsEnabled_ = enabled; }
  void setRebufferEnabled(bool enabled) {
    rebufferEnabled_ = enabled;
    if (!rebufferEnabled_) {
      rebuffering_ = false;
    }
  }
  void setRebufferThresholds(uint32_t startMs, uint32_t resumeMs) {
    rebufferStartMs_ = startMs;
    rebufferResumeMs_ = resumeMs > startMs ? resumeMs : startMs;
  }
  void setActivationMs(uint32_t ms) { activationMs_ = ms; }

  // Audio queued, in ms. Snapcast sends fixed-length chunks (20 ms Opus,
  // 1152-sample frames for FLAC at the default settings), so the chunk count
  // measures time for any codec and any music; bytes do not, because FLAC's
  // rate drops to almost nothing in quiet passages.
  uint32_t queuedMs() const {
    return static_cast<uint32_t>(queuedChunks_.load(std::memory_order_relaxed) *
                                 chunkMs_.load(std::memory_order_relaxed));
  }

  ~ProjectSnapProcessorRTOS() {
    if (instance() == this) {
      instance() = nullptr;
    }
  }

  bool begin() override {
    instance() = this;
    resetQueueClock();
    const bool started = snap_arduino::SnapProcessorRTOS::begin();

    if (started) {
      // Reserve the consume-side scratch buffer up front so the first large
      // chunk does not trigger a malloc inside the audio copy task.
      chunkBuffer_.reserve(kChunkBufferReserveBytes);
      Serial.printf("[snapclient-buf] byte_queue=%lu start=%lu ms slots=%d\n",
                    static_cast<unsigned long>(buffer.size()),
                    static_cast<unsigned long>(activationMs_),
                    RTOS_MAX_QUEUE_ENTRY_COUNT);
      lastLogMs_ = millis();
      peakFillBytes_ = 0;
    }

    return started;
  }

  void end() override {
    if (instance() == this) {
      instance() = nullptr;
      // The library's end() suspends the output task wherever it is. Mid-chunk
      // it can hold the I2S driver lock (it waits inside i2s_write whenever the
      // DMA buffers are full), and the restart mute's own I2S write then blocks
      // forever: OTA uploads hung after "snap loop task stopped". Let the task
      // finish its current chunk and park first.
      const uint32_t startMs = millis();
      while (stepping().load(std::memory_order_acquire) &&
             millis() - startMs < 1000) {
        delay(1);
      }
    }
    snap_arduino::SnapProcessorRTOS::end();
    resetQueueClock();
  }

  void logRuntime() {
    maybeLogRuntime(nullptr);
  }

  void logRuntime(const char *reason, bool force) {
    maybeLogRuntime(reason, force);
  }

  bool isOutputTimedOut(uint32_t timeoutMs) const {
    return p_snap_output != nullptr && p_snap_output->isStarted() &&
           !p_snap_output->isActive(timeoutMs);
  }

  // No output writes are expected until the activation threshold is reached,
  // or while the consumer is deliberately waiting for the rebuffer-resume
  // threshold. Treating either state as a stalled decoder makes short/slow
  // stream starts (notably Spotify via Snapserver) reboot the ESP32.
  bool isWaitingForBuffer() const { return !task_started || rebuffering_; }

  bool hasBufferedAudio() { return buffer.available() > 0; }

  bool inputActiveRecently(uint32_t timeoutMs) const {
    return lastEnqueueActivityMs_ > 0 &&
           (millis() - lastEnqueueActivityMs_) < timeoutMs;
  }

 protected:
  void processExt() override {
    // The base SnapProcessor adds a 5 ms delay here. With Opus, decoding runs
    // in the output task, so keep the network loop responsive while still
    // yielding briefly to lower-priority work.
    delay(1);
  }

  size_t writeAudio(const uint8_t *data, size_t size) override {
    if (size > buffer.size()) {
      ++chunkTooLargeCount_;
      Serial.printf("[snapclient-buf] chunk-too-large bytes=%lu queue=%lu\n",
                    static_cast<unsigned long>(size),
                    static_cast<unsigned long>(buffer.size()));
      maybeLogRuntime("chunk-too-large", true);
      return 0;
    }

    if (!p_snap_output->isStarted() || size == 0) {
      ++notStartedDropCount_;
      if (size > 0) {
        Serial.printf("[snapclient-buf] drop-not-started bytes=%lu\n",
                      static_cast<unsigned long>(size));
      }
      maybeLogRuntime("not-started", true);
      return 0;
    }

    if (!p_snap_output->synchronizePlayback()) {
      ++syncWaitCount_;
      maybeLogSyncWait();
      return size;
    }

    // Keep size_queue and the byte buffer in lockstep: only commit a chunk if
    // the whole thing fits. A partial writeArray() would leave size_queue
    // claiming more bytes than were stored, desyncing every later chunk
    // boundary and feeding the Opus decoder garbage. Drop the chunk cleanly
    // instead - one lost packet is a brief glitch; a desync corrupts the
    // stream until restart.
    const int freeBytes = static_cast<int>(buffer.size()) - buffer.available();
    if (freeBytes <= static_cast<int>(size)) {
      ++bufferOverflowCount_;
      Serial.printf("[snapclient-buf] overflow-drop chunk=%lu free=%d fill=%d/%lu\n",
                    static_cast<unsigned long>(size),
                    freeBytes,
                    buffer.available(),
                    static_cast<unsigned long>(buffer.size()));
      maybeLogRuntime("overflow", true);
      return 0;
    }

    size_t queuedSize = size;
    if (!size_queue.enqueue(queuedSize)) {
      ++queueFullCount_;
      Serial.printf("[snapclient-buf] sizeq-full chunk=%lu fill=%d/%lu\n",
                    static_cast<unsigned long>(size),
                    buffer.available(),
                    static_cast<unsigned long>(buffer.size()));
      maybeLogRuntime("sizeq-full", true);
      return 0;
    }

    const size_t sizeWritten = buffer.writeArray(data, static_cast<int>(size));
    if (sizeWritten != size) {
      // Unreachable now that free space is checked up front, but keep the
      // counter so a regression in the buffer implementation stays visible.
      ++bufferOverflowCount_;
      Serial.printf("[snapclient-buf] overflow chunk=%lu wrote=%lu fill=%d/%lu\n",
                    static_cast<unsigned long>(size),
                    static_cast<unsigned long>(sizeWritten),
                    buffer.available(),
                    static_cast<unsigned long>(buffer.size()));
      maybeLogRuntime("overflow", true);
    }

    ++enqueuedChunkCount_;
    noteChunkArrival();
    queuedBytesTotal_ += static_cast<uint32_t>(sizeWritten);
    lastEnqueueActivityMs_ = millis();
    lastActivityMs_ = millis();

    if (!task_started && (queuedMs() >= activationMs_ || nearlyFull())) {
      Serial.printf("[snapclient-buf] output-task-start fill=%d/%lu\n",
                    buffer.available(),
                    static_cast<unsigned long>(buffer.size()));
      task_started = true;
      task.begin(taskCopy);
    }

    maybeLogRuntime(nullptr);
    return sizeWritten;
  }

 private:
  // Typical Opus wire chunks are well under this; sized to cover a few packets
  // so the consume task never reallocates mid-stream after warmup.
  static constexpr size_t kChunkBufferReserveBytes = 4096;

  std::vector<uint8_t> chunkBuffer_;
  uint32_t lastLogMs_ = 0;
  uint32_t lastActivityMs_ = 0;
  uint32_t peakFillBytes_ = 0;
  uint32_t queuedBytesTotal_ = 0;
  uint32_t playedBytesTotal_ = 0;
  uint32_t lastEnqueueActivityMs_ = 0;
  uint32_t lastPlayActivityMs_ = 0;
  uint32_t enqueuedChunkCount_ = 0;
  uint32_t playedChunkCount_ = 0;
  uint32_t queueFullCount_ = 0;
  uint32_t bufferOverflowCount_ = 0;
  uint32_t outputShortWriteCount_ = 0;
  uint32_t readShortCount_ = 0;
  uint32_t syncWaitCount_ = 0;
  uint32_t queueEmptyCount_ = 0;
  bool queueWasEmpty_ = false;
  uint32_t notStartedDropCount_ = 0;
  uint32_t chunkTooLargeCount_ = 0;
  uint32_t lastSyncWaitLogMs_ = 0;
  bool periodicStatsEnabled_ = true;
  bool rebufferEnabled_ = true;
  volatile bool rebuffering_ = false;
  std::atomic<uint32_t> queuedChunks_{0};
  std::atomic<float> chunkMs_{20.0f};
  uint32_t lastArrivalMs_ = 0;

  void resetQueueClock() {
    queuedChunks_.store(0, std::memory_order_relaxed);
    lastArrivalMs_ = 0;
  }
  // Chunk length from the arrival rate: Snapserver sends in real time, so the
  // mean gap between chunks is their duration. Gaps over 1 s (a paused or idle
  // stream) are ignored; a stall followed by a catch-up burst averages out.
  void noteChunkArrival() {
    queuedChunks_.fetch_add(1, std::memory_order_relaxed);
    const uint32_t now = millis();
    if (lastArrivalMs_ != 0) {
      const uint32_t gap = now - lastArrivalMs_;
      if (gap <= 1000) {
        const float previous = chunkMs_.load(std::memory_order_relaxed);
        float next = previous + (static_cast<float>(gap) - previous) / 128.0f;
        if (next < 5.0f) next = 5.0f;
        if (next > 200.0f) next = 200.0f;
        chunkMs_.store(next, std::memory_order_relaxed);
      }
    }
    lastArrivalMs_ = now;
  }
  bool nearlyFull() {
    return static_cast<uint32_t>(buffer.available()) > static_cast<uint32_t>(buffer.size()) * 3 / 4;
  }

  uint32_t rebufferStartMs_ = 220;
  uint32_t rebufferResumeMs_ = 870;
  uint32_t activationMs_ = 1100;

  static void taskCopy() {
    ProjectSnapProcessorRTOS *self = instance();
    if (self == nullptr) {
      // Stopped: park instead of returning straight to the Task wrapper, which
      // would call us again in a tight loop at priority 4.
      delay(1);
      return;
    }
    stepping().store(true, std::memory_order_release);
    if (instance() != nullptr) {
      self->copyTaskStep();
    }
    stepping().store(false, std::memory_order_release);
  }

  // True while the output task is inside copyTaskStep (possibly holding the
  // I2S or buffer locks); end() waits for it to clear before suspending.
  static std::atomic<bool> &stepping() {
    static std::atomic<bool> value{false};
    return value;
  }

  static ProjectSnapProcessorRTOS *&instance() {
    static ProjectSnapProcessorRTOS *self = nullptr;
    return self;
  }

  void copyTaskStep() {
    const uint32_t fillBytes = static_cast<uint32_t>(buffer.available());
    const uint32_t queueSize = static_cast<uint32_t>(buffer.size());
    (void)queueSize;
    const uint32_t queuedMsNow = queuedMs();

    if (rebufferEnabled_ && !rebuffering_ && fillBytes > 0 &&
        queuedMsNow < rebufferStartMs_) {
      rebuffering_ = true;
      {  // always logged: a refill pause is audible
        Serial.printf("[snapclient-buf] rebuffer-start queued=%lu ms fill=%lu/%lu\n",
                      static_cast<unsigned long>(queuedMsNow),
                      static_cast<unsigned long>(fillBytes),
                      static_cast<unsigned long>(buffer.size()));
        maybeLogRuntime("rebuffer-start", true);
      }
    }

    if (rebufferEnabled_ && rebuffering_) {
      if (queuedMsNow < rebufferResumeMs_ && !nearlyFull()) {
        delay(1);
        return;
      }

      rebuffering_ = false;
      {  // always logged: a refill pause is audible
        Serial.printf("[snapclient-buf] rebuffer-end queued=%lu ms fill=%lu/%lu\n",
                      static_cast<unsigned long>(queuedMsNow),
                      static_cast<unsigned long>(fillBytes),
                      static_cast<unsigned long>(buffer.size()));
        maybeLogRuntime("rebuffer-end", true);
      }
    }

    size_t chunkSize = 0;
    bool copiedChunk = false;
    if (size_queue.dequeue(chunkSize)) {
      if (queuedChunks_.load(std::memory_order_relaxed) > 0) {
        queuedChunks_.fetch_sub(1, std::memory_order_relaxed);
      }
      if (chunkBuffer_.size() < chunkSize) {
        chunkBuffer_.resize(chunkSize);
      }

      const int bytesRead =
          buffer.readArray(chunkBuffer_.data(), static_cast<int>(chunkSize));
      if (bytesRead != static_cast<int>(chunkSize)) {
        ++readShortCount_;
        Serial.printf("[snapclient-buf] read-short want=%lu got=%d fill=%d/%lu\n",
                      static_cast<unsigned long>(chunkSize),
                      bytesRead,
                      buffer.available(),
                      static_cast<unsigned long>(buffer.size()));
        maybeLogRuntime("read-short", true);
      }

      const size_t bytesToWrite =
          bytesRead > 0 ? static_cast<size_t>(bytesRead) : 0;
      const uint32_t writeStartUs = micros();
      const size_t bytesWritten =
          bytesToWrite > 0
              ? p_snap_output->audioWrite(chunkBuffer_.data(), bytesToWrite)
              : 0;
      loop_watch::addTime(loop_watch::kAudioWrite, micros() - writeStartUs);
      if (bytesWritten != bytesToWrite) {
        ++outputShortWriteCount_;
        Serial.printf(
            "[snapclient-buf] output-short want=%lu wrote=%lu fill=%d/%lu\n",
            static_cast<unsigned long>(bytesToWrite),
            static_cast<unsigned long>(bytesWritten),
            buffer.available(),
            static_cast<unsigned long>(buffer.size()));
        maybeLogRuntime("output-short", true);
      }

      ++playedChunkCount_;
      playedBytesTotal_ += static_cast<uint32_t>(bytesWritten);
      if (bytesWritten > 0) {
        lastPlayActivityMs_ = millis();
      }
      lastActivityMs_ = millis();
      maybeLogRuntime(nullptr);
      copiedChunk = bytesWritten > 0;
    }

    if (copiedChunk) {
      queueWasEmpty_ = false;
    } else if (!queueWasEmpty_ && size_queue.empty() && !rebuffering_ && playedChunkCount_ > 0) {
      // Playing, but no audio has arrived yet: the network is late and the
      // DAC will run dry if this lasts longer than the I2S DMA buffers.
      queueWasEmpty_ = true;
      ++queueEmptyCount_;
      Serial.printf("[snapclient-buf] queue empty while playing (network late), count=%lu\n",
                    static_cast<unsigned long>(queueEmptyCount_));
    }
    if (!copiedChunk) {
      delay(1);
    } else if (loop_watch::stalledMs() > 20) {
      // This task (priority 4) shares core 1 with the main loop (priority 1)
      // and only sleeps when I2S is full. If decode + DSP cannot keep up it
      // never sleeps, which freezes the pot, amplifier sequencing, serial and
      // the HTTP/OTA API. Give the loop a tick whenever it has been starved.
      delay(1);
    }
  }

  void maybeLogRuntime(const char *reason, bool force = false) {
    if (!force && !periodicStatsEnabled_) {
      return;
    }

    const uint32_t nowMs = millis();
    const uint32_t fillBytes = static_cast<uint32_t>(buffer.available());
    if (fillBytes > peakFillBytes_) {
      peakFillBytes_ = fillBytes;
    }

    if (!force && (nowMs - lastLogMs_) < 1000) {
      return;
    }

    Serial.printf(
        "[snapclient-buf] fill=%lu/%lu peak=%lu enq=%lu deq=%lu queued=%lu played=%lu qfull=%lu ovf=%lu outshort=%lu readshort=%lu syncwait=%lu drop=%lu toolarge=%lu reason=%s queued=%lu ms chunk=%.1f ms\n",
        static_cast<unsigned long>(fillBytes),
        static_cast<unsigned long>(buffer.size()),
        static_cast<unsigned long>(peakFillBytes_),
        static_cast<unsigned long>(enqueuedChunkCount_),
        static_cast<unsigned long>(playedChunkCount_),
        static_cast<unsigned long>(queuedBytesTotal_),
        static_cast<unsigned long>(playedBytesTotal_),
        static_cast<unsigned long>(queueFullCount_),
        static_cast<unsigned long>(bufferOverflowCount_),
        static_cast<unsigned long>(outputShortWriteCount_),
        static_cast<unsigned long>(readShortCount_),
        static_cast<unsigned long>(syncWaitCount_),
        static_cast<unsigned long>(notStartedDropCount_),
        static_cast<unsigned long>(chunkTooLargeCount_),
        reason != nullptr ? reason : "-",
        static_cast<unsigned long>(queuedMs()),
        static_cast<double>(chunkMs_.load(std::memory_order_relaxed)));
    lastLogMs_ = nowMs;
  }

  void maybeLogSyncWait() {
    const uint32_t nowMs = millis();
    if (periodicStatsEnabled_ || syncWaitCount_ == 1 ||
        (nowMs - lastSyncWaitLogMs_) >= 250) {
      maybeLogRuntime("sync-wait", true);
      lastSyncWaitLogMs_ = nowMs;
    }
  }
};
