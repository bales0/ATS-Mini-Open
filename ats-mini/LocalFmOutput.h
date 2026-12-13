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
  enum class Result { Idle, Buffering, Ready, Playing, Finished, Stopped, Underrun, HardwareError };
  static constexpr std::uint32_t minimumHz = 87500000;
  static constexpr std::uint32_t maximumHz = 99900000;
  static constexpr std::uint32_t stepHz = 200000;
  static bool supports(std::uint32_t hz);
  bool start(std::uint32_t hz);
  std::size_t push(const std::int16_t* samples, std::size_t frames);
  void finish() { finished_ = true; }
  void allowOutput() { permitted_ = true; }
  void requestStop() { stop_ = true; }
  void release();
  Result result() const { return result_.load(); }
  bool done() const { return done_.load(); }
  std::uint32_t played() const { return played_.load(); }
  bool backlightReady() const { return backlightReady_.load(); }
#ifdef ATS_LOCAL_FM_DIAG
  static void resetDiagnostics();
  static void printDiagnostics(unsigned session);
#endif

private:
  static void task(void* arg);
  Result output();

  std::atomic<Result> result_{Result::Idle};
  std::atomic<bool> done_{true}, stop_{false}, finished_{false}, permitted_{false}, backlightReady_{true};
  std::atomic<std::uint32_t> played_{0};
  std::uint32_t frequency_ = 0;
  StreamBufferHandle_t queue_ = nullptr;
  StaticStreamBuffer_t queueControl_{};
  std::uint8_t* storage_ = nullptr;
};

} // namespace ats::localfm
#endif
