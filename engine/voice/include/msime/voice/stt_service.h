#pragma once
#include <atomic>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
namespace metasequoia::voice
{
inline constexpr int sample_rate = 16000;
inline constexpr std::size_t maximum_samples = sample_rate * 60;
// PCM is mono 16 kHz finite float data in [-1,1].
class VoiceError : public std::runtime_error
{
  public:
    using std::runtime_error::runtime_error;
};
} // namespace metasequoia::voice
