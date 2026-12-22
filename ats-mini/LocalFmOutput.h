#pragma once

#ifdef ATS_LOCAL_FM_LAB
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <freertos/FreeRTOS.h>
#include <freertos/stream_buffer.h>

namespace ats::localfm {

class FmOutput {
public:
  enum class Result { Idle, Buffering, Ready, Playing, Finished, Stopped, Starved, Underrun, HardwareError };
  struct Summary {
    std::uint32_t bclkHz, blocks, sampled, nonzero, firstWord;
    std::uint64_t bytes, activeUs;
  };
  static bool supports(std::uint32_t hz);
  bool start(std::uint32_t hz, bool stream, unsigned deviation);
  std::size_t push(const std::int16_t* samples, std::size_t frames);
  void finish() { finished_ = true; }
  void allowOutput(std::uint32_t hz) { frequency_ = hz; permitted_ = true; }
  bool awaitingPermission() const { return result() == Result::Ready && !permitted_.load(); }
  void requestStop() { stop_ = true; }
  void release();
  Result result() const { return result_.load(); }
  bool done() const { return done_.load(); }
  std::uint32_t played() const { return played_.load(); }
  unsigned peakBufferMs() const { return peakBufferMs_.load(); }
  unsigned bufferMs() const { return bufferMs_.load(); }
  bool backlightReady() const { return backlightReady_.load(); }
  // Read only once the output task has finished.
  Summary summary() const;
#ifdef ATS_LOCAL_FM_DIAG
  static void resetDiagnostics();
  static void saveDiagnostics();
  static void printDiagnostics(unsigned session);
#endif

private:
  static void task(void* arg);
  Result output();

  std::atomic<Result> result_{Result::Idle};
  std::atomic<bool> done_{true}, stop_{false}, finished_{false}, permitted_{false}, backlightReady_{true};
  std::atomic<std::uint32_t> played_{0};
  std::atomic<unsigned> peakBufferMs_{0}, bufferMs_{0};
  std::atomic<std::uint32_t> frequency_{0};
  unsigned deviation_ = 25000;
  std::size_t prefillBytes_ = 0;
  std::uint32_t bclkHz_ = 0;
  std::uint64_t activeUs_ = 0;
  StreamBufferHandle_t queue_ = nullptr;
  StaticStreamBuffer_t queueControl_{};
  std::uint8_t* storage_ = nullptr;
};

} // namespace ats::localfm
#endif
