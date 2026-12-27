#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

class Caliburn : public juce::AudioProcessor
{
public:
    Caliburn() : AudioProcessor (BusesProperties()
        .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
        .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
    {
        add (forge, "FORGE", 0, 100, 70);      add (pitch, "PITCH", -24, 24, 0);
        add (harm, "HARM", 0.8f, 1.3f, 1);     add (oddEven, "ODD/EVEN", -100, 100, 0);
        add (noise, "NOISE", 0, 100, 20);      add (decay, "NOISE DECAY", 5, 500, 60);
        add (burn, "BURN", 0, 100, 0);         add (chr, "CHAR", 30, 12000, 30);
        add (drive, "DRIVE", 0, 100, 50);      add (mix, "MIX", 0, 100, 50);
        add (gain, "Master gain", -24, 12, 0);
        addParameter (type = new juce::AudioParameterChoice (juce::ParameterID { "type", 1 },
            "Distortion", juce::StringArray { "Tube", "Waveshape", "Sine" }, 0));
    }

    void prepareToPlay (double sampleRate, int) override
    {
        sr = (float) sampleRate;
        ring.fill (0); amp.fill (0); step.fill (0); phase.fill (0);
        pos = count = 0; f0 = 220; rms = env = noisePrev = burnPhase = dcIn = dcOut = 0;
        dryPow = wetPow = 0; voiced = false;
        for (size_t i = 0; i < smooth.size(); ++i) smooth[i] = params[i]->get();
        setLatencySamples (N / 2);
    }
    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;
        auto* left = buffer.getWritePointer (0);
        auto* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr;

        for (int n = 0; n < buffer.getNumSamples(); ++n)
        {
            for (size_t i = 0; i < smooth.size(); ++i)
                smooth[i] += (params[i]->get() - smooth[i]) * 0.0015f;

            const float in = right != nullptr ? 0.5f * (left[n] + right[n]) : left[n];
            ring[(size_t) pos] = in;
            const float dry = ring[(size_t) ((pos + N - N / 2) % N)];
            pos = (pos + 1) % N;
            if (++count >= hop) { count = 0; analyse(); }

            float wet = 0;
            for (int k = 0; k < H; ++k)
            {
                const float h = (float) (k + 1);
                const float f = f0 * std::pow (2.0f, value (pitch) / 12.0f) * std::pow (h, value (harm));
                amp[(size_t) k] += step[(size_t) k];
                auto& p = phase[(size_t) k];
                p += f / sr; p -= std::floor (p);
                if (f < sr * 0.47f)
                {
                    const float oe = value (oddEven) * 0.01f;
                    const float weight = (k % 2) ? 1.0f + juce::jmin (oe, 0.0f) : 1.0f - juce::jmax (oe, 0.0f);
                    wet += amp[(size_t) k] * weight * std::sin (juce::MathConstants<float>::twoPi * p);
                }
            }

            const float level = std::abs (dry);
            env += (level - env) * (level > env ? 0.01f
                     : 1.0f - std::exp (-1000.0f / (sr * value (decay))));
            const float white = random.nextFloat() * 2.0f - 1.0f;
            const float high = white - noisePrev; noisePrev = white;
            burnPhase += value (chr) / sr; burnPhase -= std::floor (burnPhase);
            const float b = value (burn) * 0.01f;
            const float sizzle = high * std::sin (juce::MathConstants<float>::twoPi * burnPhase) * 2.5f;
            wet += env * value (noise) * 0.01f * (voiced ? 0.4f : 1.6f) * (white * (1 - b) + sizzle * b);

            const float f = value (forge) * 0.01f;
            const float m = dry * (1 - f) + wet * f;
            const float g = 1 + value (drive) * 0.14f;
            float d = std::tanh (g * (m + 0.2f)) - std::tanh (g * 0.2f);
            if (type->getIndex() == 1) d = std::asin (std::sin (m * g * 1.5708f)) * 0.446f;
            if (type->getIndex() == 2) d = std::sin (m * g * 3.14159f) * 0.7f;
            dcOut = d - dcIn + 0.997f * dcOut; dcIn = d;

            dryPow += (m * m - dryPow) * 0.0005f;
            wetPow += (dcOut * dcOut - wetPow) * 0.0005f;
            const float match = juce::jmin (4.0f, std::sqrt ((dryPow + 1e-8f) / (wetPow + 1e-8f)));
            const float amount = value (mix) * 0.01f;
            const float out = juce::jlimit (-1.0f, 1.0f, (m * (1 - amount) + dcOut * match * amount)
                                  * juce::Decibels::decibelsToGain (value (gain)));
            left[n] = out;
            if (right != nullptr) right[n] = out;
        }
    }

    juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor (*this); }
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "CALIBURN"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& data) override
    {
        juce::MemoryOutputStream out (data, false);
        for (auto* p : params) out.writeFloat (p->get());
        out.writeInt (type->getIndex());
    }
    void setStateInformation (const void* data, int size) override
    {
        juce::MemoryInputStream in (data, (size_t) size, false);
        if (size < (int) (params.size() + 1) * 4) return;
        for (auto* p : params) *p = in.readFloat();
        *type = in.readInt();
    }

private:
    static constexpr int order = 11, N = 1 << order, hop = 512, H = 32;

    void add (juce::AudioParameterFloat*& p, const char* name, float lo, float hi, float initial)
    {
        addParameter (p = new juce::AudioParameterFloat (juce::ParameterID { name, 1 }, name, lo, hi, initial));
        params[used++] = p;
    }
    float value (juce::AudioParameterFloat* p) const
    {
        for (size_t i = 0; i < params.size(); ++i) if (params[i] == p) return smooth[i];
        return 0;
    }

    // Every hop: track the pitch (YIN), then measure each harmonic with an FFT.
    void analyse()
    {
        float energy = 0;
        for (int i = 0; i < N; ++i)
        {
            const float x = ring[(size_t) ((pos + i) % N)];
            frame[(size_t) i] = x;
            fftData[(size_t) i] = x * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / N));
            energy += x * x;
        }
        rms = std::sqrt (energy / N);

        const float rate = sr / 4;
        for (int i = 0; i < N / 4; ++i)
            low[(size_t) i] = 0.25f * (frame[(size_t) (4 * i)] + frame[(size_t) (4 * i + 1)]
                                     + frame[(size_t) (4 * i + 2)] + frame[(size_t) (4 * i + 3)]);
        const int maxLag = juce::jmin (255, (int) (rate / 55)), minLag = juce::jmax (2, (int) (rate / 1000));
        float sum = 0;
        diff[0] = 1;
        for (int t = 1; t <= maxLag; ++t)
        {
            float q = 0;
            for (int i = 0; i < 256; ++i) { const float e = low[(size_t) i] - low[(size_t) (i + t)]; q += e * e; }
            sum += q;
            diff[(size_t) t] = sum > 0 ? q * (float) t / sum : 1.0f;
        }
        voiced = false;
        for (int t = minLag; t < maxLag; ++t)
            if (diff[(size_t) t] < 0.2f)
            {
                while (t + 1 < maxLag && diff[(size_t) (t + 1)] < diff[(size_t) t]) ++t;
                const float a = diff[(size_t) (t - 1)], c = diff[(size_t) (t + 1)];
                const float den = a - 2 * diff[(size_t) t] + c;
                f0 = rate / ((float) t + (den != 0 ? 0.5f * (a - c) / den : 0.0f));
                voiced = rms > 0.001f;
                break;
            }

        std::fill (fftData.begin() + N, fftData.end(), 0.0f);
        fft.performFrequencyOnlyForwardTransform (fftData.data());
        for (int k = 0; k < H; ++k)
        {
            const int bin = juce::roundToInt ((float) (k + 1) * f0 * N / sr);
            float peak = 0;
            if (bin > 0 && bin < N / 2 - 1)
                peak = juce::jmax (fftData[(size_t) (bin - 1)], fftData[(size_t) bin], fftData[(size_t) (bin + 1)]);
            const float target = 4 * peak / N * (voiced ? 1.0f : 0.25f);
            step[(size_t) k] = (target - amp[(size_t) k]) / hop;
        }
    }

    juce::AudioParameterFloat *forge, *pitch, *harm, *oddEven, *noise, *decay, *burn, *chr, *drive, *mix, *gain;
    juce::AudioParameterChoice* type;
    std::array<juce::AudioParameterFloat*, 11> params {};
    std::array<float, 11> smooth {};
    size_t used = 0;
    juce::dsp::FFT fft { order };
    juce::Random random;
    std::array<float, N> ring {}, frame {};
    std::array<float, 2 * N> fftData {};
    std::array<float, N / 4> low {};
    std::array<float, 256> diff {};
    std::array<float, H> amp {}, step {}, phase {};
    float sr = 44100, f0 = 220, rms = 0, env = 0, noisePrev = 0, burnPhase = 0,
          dcIn = 0, dcOut = 0, dryPow = 0, wetPow = 0;
    int pos = 0, count = 0;
    bool voiced = false;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Caliburn(); }
