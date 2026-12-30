// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/CoreTest/AudioTest.h>

#include <tlRender/Core/AudioResample.h>

#include <ftk/Core/Assert.h>
#include <ftk/Core/Context.h>
#include <ftk/Core/Format.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <strstream>

namespace tl
{
    namespace core_tests
    {
        AudioTest::AudioTest(const std::shared_ptr<ftk::Context>& context) :
            ITest(context, "core_tests::AudioTest")
        {}

        std::shared_ptr<AudioTest> AudioTest::create(const std::shared_ptr<ftk::Context>& context)
        {
            return std::shared_ptr<AudioTest>(new AudioTest(context));
        }

        void AudioTest::run()
        {
            _enums();
            _types();
            _audio();
            _combine();
            _mix();
            _peak();
            _reverse();
            _convert();
            _move();
            _resample();
        }

        void AudioTest::_enums()
        {
            FTK_TEST_ENUM(AudioType);
        }

        void AudioTest::_types()
        {
            for (auto i : getAudioTypeEnums())
            {
                std::stringstream ss;
                ss << i << " byte count: " << getByteCount(i);
                _print(ss.str());
            }
            for (auto i : { 0, 1, 2, 3, 4, 5, 6, 7, 8 })
            {
                std::stringstream ss;
                ss << i << " bytes int type: " << getIntAudioType(i);
                _print(ss.str());
            }
            for (auto i : { 0, 1, 2, 3, 4, 5, 6, 7, 8 })
            {
                std::stringstream ss;
                ss << i << " bytes float type: " << getFloatAudioType(i);
                _print(ss.str());
            }
        }

        void AudioTest::_audio()
        {
            {
                const AudioInfo info(2, AudioType::S16, 44100);
                FTK_CHECK(info == info);
                FTK_CHECK(info != AudioInfo());
                auto audio = Audio::create(info, 1000);
                audio->zero();
                FTK_CHECK(audio->getInfo() == info);
                FTK_CHECK(audio->getChannelCount() == info.channelCount);
                FTK_CHECK(audio->getType() == info.type);
                FTK_CHECK(audio->getSampleRate() == info.sampleRate);
                FTK_CHECK(audio->getSampleCount() == 1000);
                FTK_CHECK(audio->isValid());
                FTK_CHECK(audio->getData());
                FTK_CHECK(static_cast<const Audio*>(audio.get())->getData());
            }
        }

        void AudioTest::_combine()
        {
            std::list<std::shared_ptr<Audio> > list;
            auto audio = Audio::create(AudioInfo(1, AudioType::S8, 41000), 1);
            audio->getData()[0] = 1;
            list.push_back(audio);
            audio = Audio::create(AudioInfo(1, AudioType::S8, 41000), 1);
            audio->getData()[0] = 2;
            list.push_back(audio);
            audio = Audio::create(AudioInfo(1, AudioType::S8, 41000), 1);
            audio->getData()[0] = 3;
            list.push_back(audio);
            auto combined = combineAudio(list);
            FTK_CHECK(3 == combined->getSampleCount());
            FTK_CHECK(1 == combined->getData()[0]);
            FTK_CHECK(2 == combined->getData()[1]);
            FTK_CHECK(3 == combined->getData()[2]);
        }

        template<AudioType DT, typename T>
        void AudioTest::_mixI()
        {
            const AudioInfo info(1, DT, 48000);

            auto audio0 = Audio::create(info, 5);
            T* p0 = reinterpret_cast<T*>(audio0->getData());
            p0[0] = 0;
            p0[1] = std::numeric_limits<T>::max();
            p0[2] = std::numeric_limits<T>::min();
            p0[3] = std::numeric_limits<T>::max();
            p0[4] = std::numeric_limits<T>::min();

            auto audio1 = Audio::create(info, 5);
            T* p1 = reinterpret_cast<T*>(audio1->getData());
            p1[0] = 0;
            p1[1] = std::numeric_limits<T>::max();
            p1[2] = std::numeric_limits<T>::min();
            p1[3] = std::numeric_limits<T>::min();
            p1[4] = std::numeric_limits<T>::max();

            auto out = mixAudio({ audio0, audio1 }, 1.0);
            const T* outP = reinterpret_cast<T*>(out->getData());
            FTK_CHECK(0 == outP[0]);
            FTK_CHECK(std::numeric_limits<T>::max() == outP[1]);
            FTK_CHECK(std::numeric_limits<T>::min() == outP[2]);
            FTK_CHECK(std::numeric_limits<T>::max() + std::numeric_limits<T>::min() == outP[3]);
            FTK_CHECK(std::numeric_limits<T>::max() + std::numeric_limits<T>::min() == outP[4]);
        }

        template<AudioType DT, typename T>
        void AudioTest::_mixF()
        {
            const AudioInfo info(1, DT, 48000);

            auto audio0 = Audio::create(info, 5);
            T* p0 = reinterpret_cast<T*>(audio0->getData());
            p0[0] = 0;
            p0[1] = 1;
            p0[2] = -1;
            p0[3] = 1;
            p0[4] = -1;

            auto audio1 = Audio::create(info, 5);
            T* p1 = reinterpret_cast<T*>(audio1->getData());
            p1[0] = 0;
            p1[1] = 1;
            p1[2] = -1;
            p1[3] = -1;
            p1[4] = 1;

            auto out = mixAudio({ audio0, audio1 }, 1.0);
            const T* outP = reinterpret_cast<T*>(out->getData());
            FTK_CHECK(0 == outP[0]);
            FTK_CHECK(2 == outP[1]);
            FTK_CHECK(-2 == outP[2]);
            FTK_CHECK(0 == outP[3]);
            FTK_CHECK(0 == outP[4]);
        }

        void AudioTest::_mix()
        {
            _mixI<AudioType::S8, int8_t>();
            _mixI<AudioType::S16, int16_t>();
            _mixI<AudioType::S32, int32_t>();
            _mixF<AudioType::F32, float>();
            _mixF<AudioType::F64, double>();
            {
                const AudioInfo info(2, AudioType::F32, 48000);

                auto audio0 = Audio::create(info, 5);
                float* p0 = reinterpret_cast<float*>(audio0->getData());
                p0[0] = 1; p0[1] = 1;
                p0[2] = 1; p0[3] = 1;
                p0[4] = 1; p0[5] = 1;
                p0[6] = 1; p0[7] = 1;
                p0[8] = 1; p0[9] = 1;

                auto audio1 = Audio::create(info, 5);
                float* p1 = reinterpret_cast<float*>(audio1->getData());
                p1[0] = 1; p1[1] = 1;
                p1[2] = 1; p1[3] = 1;
                p1[4] = 1; p1[5] = 1;
                p1[6] = 1; p1[7] = 1;
                p1[8] = 1; p1[9] = 1;

                auto out = mixAudio({ audio0, audio1 }, 1.0, { false, false });
                const float* outP = reinterpret_cast<float*>(out->getData());
                FTK_CHECK(2 == outP[0]); FTK_CHECK(2 == outP[1]);
                FTK_CHECK(2 == outP[2]); FTK_CHECK(2 == outP[3]);
                FTK_CHECK(2 == outP[4]); FTK_CHECK(2 == outP[5]);
                FTK_CHECK(2 == outP[6]); FTK_CHECK(2 == outP[7]);
                FTK_CHECK(2 == outP[8]); FTK_CHECK(2 == outP[9]);

                out = mixAudio({ audio0, audio1 }, 1.0, { true, false });
                outP = reinterpret_cast<float*>(out->getData());
                FTK_CHECK(0 == outP[0]); FTK_CHECK(2 == outP[1]);
                FTK_CHECK(0 == outP[2]); FTK_CHECK(2 == outP[3]);
                FTK_CHECK(0 == outP[4]); FTK_CHECK(2 == outP[5]);
                FTK_CHECK(0 == outP[6]); FTK_CHECK(2 == outP[7]);
                FTK_CHECK(0 == outP[8]); FTK_CHECK(2 == outP[9]);

                out = mixAudio({ audio0, audio1 }, 1.0, { false, true });
                outP = reinterpret_cast<float*>(out->getData());
                FTK_CHECK(2 == outP[0]); FTK_CHECK(0 == outP[1]);
                FTK_CHECK(2 == outP[2]); FTK_CHECK(0 == outP[3]);
                FTK_CHECK(2 == outP[4]); FTK_CHECK(0 == outP[5]);
                FTK_CHECK(2 == outP[6]); FTK_CHECK(0 == outP[7]);
                FTK_CHECK(2 == outP[8]); FTK_CHECK(0 == outP[9]);

                out = mixAudio({ audio0, audio1 }, 1.0, { true, true });
                outP = reinterpret_cast<float*>(out->getData());
                FTK_CHECK(0 == outP[0]); FTK_CHECK(0 == outP[1]);
                FTK_CHECK(0 == outP[2]); FTK_CHECK(0 == outP[3]);
                FTK_CHECK(0 == outP[4]); FTK_CHECK(0 == outP[5]);
                FTK_CHECK(0 == outP[6]); FTK_CHECK(0 == outP[7]);
                FTK_CHECK(0 == outP[8]); FTK_CHECK(0 == outP[9]);
            }
            {
                // The volume moves from its start to its end value across
                // the samples, each channel on its own, and lands on the end
                // value at the last sample.
                const AudioInfo info(2, AudioType::F32, 48000);
                std::vector<float> in(8, 1.F);
                const uint8_t* inP[] = { reinterpret_cast<const uint8_t*>(in.data()) };
                std::vector<float> out(8, 0.F);
                const float start[] = { 0.F, 1.F };
                const float end[] = { 1.F, 1.F };
                mixAudio(inP, 1, reinterpret_cast<uint8_t*>(out.data()), start, end, info, 4);
                FTK_CHECK(0.25F == out[0]); FTK_CHECK(1.F == out[1]);
                FTK_CHECK(0.5F == out[2]); FTK_CHECK(1.F == out[3]);
                FTK_CHECK(0.75F == out[4]); FTK_CHECK(1.F == out[5]);
                FTK_CHECK(1.F == out[6]); FTK_CHECK(1.F == out[7]);

                std::vector<int16_t> inI(4, 1000);
                const uint8_t* inIP[] = { reinterpret_cast<const uint8_t*>(inI.data()) };
                std::vector<int16_t> outI(4, 0);
                const float startI[] = { 1.F };
                const float endI[] = { 0.F };
                mixAudio(
                    inIP,
                    1,
                    reinterpret_cast<uint8_t*>(outI.data()),
                    startI,
                    endI,
                    AudioInfo(1, AudioType::S16, 48000),
                    4);
                FTK_CHECK(750 == outI[0]);
                FTK_CHECK(500 == outI[1]);
                FTK_CHECK(250 == outI[2]);
                FTK_CHECK(0 == outI[3]);
            }
        }

        void AudioTest::_peak()
        {
            // The largest sample of each channel either side of zero, as a
            // fraction of full scale, whatever the type.
            {
                const AudioInfo info(2, AudioType::S16, 48000);
                const std::vector<int16_t> in =
                {
                    0, 100,
                    -16384, 200,
                    8000, -32768,
                    -1, 32767
                };
                std::vector<float> peaks(2, 0.F);
                peakAudio(reinterpret_cast<const uint8_t*>(in.data()), info, 4, peaks.data());
                FTK_CHECK(std::abs(peaks[0] - 16384.F / 32767.F) < .0001F);
                // The lowest value is one more than full scale.
                FTK_CHECK(peaks[1] >= 1.F);

                // A peak keeps the greater of what it holds and what is
                // found: a quieter buffer leaves it, a louder one raises it.
                const std::vector<int16_t> quiet = { 10, 10, -10, 10 };
                peakAudio(reinterpret_cast<const uint8_t*>(quiet.data()), info, 2, peaks.data());
                FTK_CHECK(std::abs(peaks[0] - 16384.F / 32767.F) < .0001F);
                const std::vector<int16_t> loud = { 32767, 0 };
                peakAudio(reinterpret_cast<const uint8_t*>(loud.data()), info, 1, peaks.data());
                FTK_CHECK(1.F == peaks[0]);
            }
            {
                const AudioInfo info(1, AudioType::S8, 48000);
                const std::vector<int8_t> in = { 0, -64, 32 };
                std::vector<float> peaks(1, 0.F);
                peakAudio(reinterpret_cast<const uint8_t*>(in.data()), info, 3, peaks.data());
                FTK_CHECK(std::abs(peaks[0] - 64.F / 127.F) < .0001F);
            }
            {
                const AudioInfo info(1, AudioType::S32, 48000);
                const std::vector<int32_t> in = { 0, std::numeric_limits<int32_t>::min(), 5 };
                std::vector<float> peaks(1, 0.F);
                peakAudio(reinterpret_cast<const uint8_t*>(in.data()), info, 3, peaks.data());
                FTK_CHECK(peaks[0] >= 1.F);
            }
            {
                // Floating point goes past full scale, which is where it
                // clips.
                const AudioInfo info(3, AudioType::F32, 48000);
                const std::vector<float> in =
                {
                    0.F, -.5F, 1.5F,
                    .25F, .1F, -.2F
                };
                std::vector<float> peaks(3, 0.F);
                peakAudio(reinterpret_cast<const uint8_t*>(in.data()), info, 2, peaks.data());
                FTK_CHECK(.25F == peaks[0]);
                FTK_CHECK(.5F == peaks[1]);
                FTK_CHECK(1.5F == peaks[2]);
            }
            {
                const AudioInfo info(1, AudioType::F64, 48000);
                const std::vector<double> in = { .125, -.75 };
                std::vector<float> peaks(1, 0.F);
                peakAudio(reinterpret_cast<const uint8_t*>(in.data()), info, 2, peaks.data());
                FTK_CHECK(.75F == peaks[0]);
            }
        }

        void AudioTest::_reverse()
        {
            auto audio = Audio::create(AudioInfo(1, AudioType::S8, 41000), 3);
            audio->getData()[0] = 1;
            audio->getData()[1] = 2;
            audio->getData()[2] = 3;
            auto reversed = reverseAudio(audio);
            FTK_CHECK(3 == reversed->getData()[0]);
            FTK_CHECK(2 == reversed->getData()[1]);
            FTK_CHECK(1 == reversed->getData()[2]);
        }

        void AudioTest::_convert()
        {
            for (auto i : getAudioTypeEnums())
            {
                const auto in = Audio::create(AudioInfo(1, i, 44100), 1);
                in->zero();
                for (auto j : getAudioTypeEnums())
                {
                    const auto out = convertAudio(in, j);
                    FTK_CHECK(out->getChannelCount() == in->getChannelCount());
                    FTK_CHECK(out->getType() == j);
                    FTK_CHECK(out->getSampleRate() == in->getSampleRate());
                    FTK_CHECK(out->getSampleCount() == in->getSampleCount());
                }
            }
        }

        void AudioTest::_move()
        {
            {
                const AudioInfo info(2, AudioType::S16, 10);

                std::vector<uint8_t> data(10 * info.getByteCount(), 0);

                std::list<std::shared_ptr<Audio> > list;
                for (size_t i = 0; i < 10; ++i)
                {
                    auto item = Audio::create(info, 1);
                    reinterpret_cast<uint16_t*>(item->getData())[0] = i;
                    reinterpret_cast<uint16_t*>(item->getData())[1] = i;
                    list.push_back(item);
                }

                moveAudio(list, data.data(), 10);

                FTK_CHECK(list.empty());
                FTK_CHECK(0 == getSampleCount(list));
                uint16_t* p = reinterpret_cast<uint16_t*>(data.data());
                for (size_t i = 0; i < 10; ++i)
                {
                    FTK_CHECK(i == p[i * 2]);
                    FTK_CHECK(i == p[i * 2 + 1]);
                }
            }
            {
                const AudioInfo info(2, AudioType::S16, 10);

                std::vector<uint8_t> data(10 * info.getByteCount(), 0);

                std::list<std::shared_ptr<Audio> > list;
                for (size_t i = 0; i < 5; ++i)
                {
                    auto item = Audio::create(info, 1);
                    reinterpret_cast<uint16_t*>(item->getData())[0] = i;
                    reinterpret_cast<uint16_t*>(item->getData())[1] = i;
                    list.push_back(item);
                }

                moveAudio(list, data.data(), 10);

                FTK_CHECK(list.empty());
                uint16_t* p = reinterpret_cast<uint16_t*>(data.data());
                size_t i = 0;
                for (; i < 5; ++i)
                {
                    FTK_CHECK(i == p[i * 2]);
                    FTK_CHECK(i == p[i * 2 + 1]);
                }
                for (; i < 10; ++i)
                {
                    FTK_CHECK(0 == p[i * 2]);
                    FTK_CHECK(0 == p[i * 2 + 1]);
                }
            }
            {
                const AudioInfo info(2, AudioType::S16, 10);

                std::vector<uint8_t> data(10 * info.getByteCount(), 0);

                std::list<std::shared_ptr<Audio> > list;
                for (size_t i = 0; i < 15; ++i)
                {
                    auto item = Audio::create(info, 1);
                    reinterpret_cast<uint16_t*>(item->getData())[0] = i;
                    reinterpret_cast<uint16_t*>(item->getData())[1] = i;
                    list.push_back(item);
                }

                moveAudio(list, data.data(), 10);

                FTK_CHECK(5 == list.size());
                FTK_CHECK(5 == getSampleCount(list));
                uint16_t* p = reinterpret_cast<uint16_t*>(data.data());
                for (size_t i = 0; i < 10; ++i)
                {
                    FTK_CHECK(i == p[i * 2]);
                    FTK_CHECK(i == p[i * 2 + 1]);
                }
            }
            {
                const AudioInfo info(2, AudioType::S16, 10);

                std::vector<uint8_t> data(10 * info.getByteCount(), 0);

                std::list<std::shared_ptr<Audio> > list;
                for (size_t i = 0; i < 4; ++i)
                {
                    auto item = Audio::create(info, 4);
                    for (size_t j = 0; j < 4; ++j)
                    {
                        reinterpret_cast<uint16_t*>(item->getData())[j * 2] = i * 4 + j;
                        reinterpret_cast<uint16_t*>(item->getData())[j * 2 + 1] = i * 4 + j;
                    }
                    list.push_back(item);
                }

                moveAudio(list, data.data(), 10);

                FTK_CHECK(2 == list.size());
                FTK_CHECK(6 == getSampleCount(list));
                FTK_CHECK(2 == list.front()->getSampleCount());
                FTK_CHECK(10 == reinterpret_cast<uint16_t*>(list.front()->getData())[0]);
                FTK_CHECK(11 == reinterpret_cast<uint16_t*>(list.front()->getData())[2]);
                uint16_t* p = reinterpret_cast<uint16_t*>(data.data());
                for (size_t i = 0; i < 10; ++i)
                {
                    FTK_CHECK(i == p[i * 2]);
                    FTK_CHECK(i == p[i * 2 + 1]);
                }
            }
        }

        void AudioTest::_resample()
        {
            for (auto audioType :
                {
                    AudioType::S16,
                    AudioType::S32,
                    AudioType::F32,
                    AudioType::F64,
                    AudioType::None
                })
            {
                const AudioInfo a(2, audioType, 44100);
                const AudioInfo b(1, audioType, 44100);
                auto r = AudioResample::create(a, b);
                FTK_CHECK(a == r->getInputInfo());
                FTK_CHECK(b == r->getOutputInfo());
                auto in = Audio::create(a, 44100);
                auto out = r->process(in);
#if defined(TLRENDER_FFMPEG)
                if (audioType != AudioType::None)
                {
                    FTK_CHECK(b == out->getInfo());
                    FTK_CHECK(44100 == out->getSampleCount());
                }
#endif // TLRENDER_FFMPEG
                r->flush();
            }
        }
    }
}
