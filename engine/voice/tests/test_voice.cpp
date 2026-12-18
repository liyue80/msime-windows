#include <msime/voice/vad.h>
#include <msime/voice/wav_writer.h>

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace metasequoia::voice;

namespace
{
void require(bool ok, const char *message)
{
    if (!ok)
        throw std::runtime_error(message);
}

template <class F> void fails(F action)
{
    bool failed = false;
    try
    {
        action();
    }
    catch (const VoiceError &)
    {
        failed = true;
    }
    require(failed, "Expected VoiceError");
}
} // namespace

int main()
{
    try
    {
        const auto wav = WavWriter::create_wav({0, 1, -1, 2});
        require(wav.size() == 52 && wav[0] == 'R' && wav[24] == 0x80 && wav[25] == 0x3e, "WAV header");
        require(wav[46] == 0xff && wav[47] == 0x7f && wav[48] == 1 && wav[49] == 0x80, "little-endian PCM");
        fails([] { WavWriter::create_wav({std::numeric_limits<float>::quiet_NaN()}); });
        require(WavWriter::create_wav(std::vector<float>(sample_rate, 0.0f)).size() > 44, "full-second WAV");
        fails([] { WavWriter::create_wav(std::vector<float>(maximum_samples + 1, 0.0f)); });

        VadSegmenter vad;
        std::vector<float> silence(sample_rate / 10, 0.0f);
        std::vector<float> speech(sample_rate / 10, 0.25f);
        require(!vad.process(silence.data(), silence.size()), "silence alone should not flush");
        (void)vad.process(speech.data(), speech.size());
        require(vad.process(silence.data(), silence.size()) || vad.should_flush(), "speech followed by silence flushes");
        require(!vad.take_audio().empty(), "flushed segment carries audio");
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "Voice contracts passed\n";
    return 0;
}
