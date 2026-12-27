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
        addParameter (frozen = new juce::AudioParameterBool (juce::ParameterID { "freeze", 1 }, "Freeze", false));
    }

    void prepareToPlay (double sampleRate, int) override
    {
        sr = (float) sampleRate;
        for (int i = 0; i <= tableSize; ++i)
            table[(size_t) i] = std::sin (juce::MathConstants<float>::twoPi * (float) i / tableSize);
        ring.fill (0); amp.fill (0); step.fill (0); phase.fill (0); inc.fill (0); weight.fill (1);
        pos = count = tick = 0; f0 = 220; env = noisePrev = burnPhase = dcIn = dcOut = 0;
        dryPow = wetPow = 0; voiced = false; lastHarm = -1; match = 1;
        for (size_t i = 0; i < smooth.size(); ++i) smooth[i] = params[i]->get();
        forgeNow = smooth[FORGE] * 0.01f; mixNow = smooth[MIX] * 0.01f;
        gainNow = juce::Decibels::decibelsToGain (smooth[GAIN]);
        update();
        setLatencySamples (N / 2);
    }
    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;
        auto* left = buffer.getWritePointer (0);
        auto* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr;
        const int shape = type->getIndex();

        for (int n = 0; n < buffer.getNumSamples(); ++n)
        {
            if (--tick < 0) { tick = control - 1; update(); }

            const float in = right != nullptr ? 0.5f * (left[n] + right[n]) : left[n];
            ring[(size_t) pos] = in;
            const float dry = ring[(size_t) ((pos + N / 2) & (N - 1))];
            pos = (pos + 1) & (N - 1);
            if (++count >= hop) { count = 0; analyse(); }

            float wet = 0;
            for (size_t k = 0; k < H; ++k)
            {
                amp[k] += step[k];
                float p = phase[k] + inc[k];
                if (p >= 1.0f) p -= 1.0f;
                phase[k] = p;
                if (amp[k] > 1.0e-5f) wet += amp[k] * weight[k] * sine (p);
            }

            const float level = std::abs (dry);
            env += (level - env) * (level > env ? 0.01f : release);
            if (noiseGain > 0)
            {
                const float white = random.nextFloat() * 2.0f - 1.0f;
                float hiss = white;
                if (burnAmount > 0)
                {
                    burnPhase += burnInc; if (burnPhase >= 1.0f) burnPhase -= 1.0f;
                    hiss += burnAmount * ((white - noisePrev) * sine (burnPhase) * 2.5f - white);
                }
                noisePrev = white;
                wet += env * noiseGain * hiss;
            }

            forgeNow += forgeStep; mixNow += mixStep; gainNow += gainStep;
            const float m = dry + (wet - dry) * forgeNow;
            float d;
            if (shape == 0)
                d = juce::dsp::FastMathApproximations::tanh (juce::jlimit (-5.0f, 5.0f, g * (m + 0.2f))) - offset;
            else if (shape == 1)
            {
                float u = (m * g + 1.0f) * 0.25f; u -= std::floor (u);
                d = (1.0f - 4.0f * std::abs (u - 0.5f)) * 0.7f;
            }
            else
            {
                float u = m * g * 0.5f; u -= std::floor (u);
                d = sine (u) * 0.7f;
            }
            dcOut = d - dcIn + 0.997f * dcOut; dcIn = d;
            dryPow += (m * m - dryPow) * 0.0005f;
            wetPow += (dcOut * dcOut - wetPow) * 0.0005f;

            const float out = juce::jlimit (-1.0f, 1.0f, (m + (dcOut * match - m) * mixNow) * gainNow);
            left[n] = out;
            if (right != nullptr) right[n] = out;
        }
    }

    juce::AudioProcessorEditor* createEditor() override;
    float bandLevel (size_t i) const { return levels[i].load(); }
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
    static constexpr int order = 11, N = 1 << order, hop = 512, H = 32, control = 32, tableSize = 2048;
    enum { FORGE, PITCH, HARM, ODDEVEN, NOISE, DECAY, BURN, CHAR, DRIVE, MIX, GAIN };

    void add (juce::AudioParameterFloat*& p, const char* name, float lo, float hi, float initial)
    {
        addParameter (p = new juce::AudioParameterFloat (juce::ParameterID { name, 1 }, name, lo, hi, initial));
        params[used++] = p;
    }
    float sine (float p) const   // p runs from 0 to 1
    {
        const float x = p * tableSize;
        const int i = juce::jmin ((int) x, tableSize - 1);
        return table[(size_t) i] + (table[(size_t) i + 1] - table[(size_t) i]) * (x - (float) i);
    }

    // The slow maths runs once every 32 samples instead of on every sample.
    void update()
    {
        for (size_t i = 0; i < smooth.size(); ++i)
            smooth[i] += (params[i]->get() - smooth[i]) * 0.047f;

        if (std::abs (smooth[HARM] - lastHarm) > 1.0e-5f)
        {
            lastHarm = smooth[HARM];
            for (size_t k = 0; k < H; ++k) series[k] = std::pow ((float) k + 1.0f, lastHarm);
        }
        const float base = f0 * std::exp2 (smooth[PITCH] / 12.0f) / sr;
        const float oe = smooth[ODDEVEN] * 0.01f;
        for (size_t k = 0; k < H; ++k)
        {
            const float next = base * series[k];
            inc[k] = next < 0.47f ? next : 0.0f;
            weight[k] = next < 0.47f ? ((k % 2) ? 1.0f + juce::jmin (oe, 0.0f) : 1.0f - juce::jmax (oe, 0.0f)) : 0.0f;
        }
        release = 1.0f - std::exp (-1000.0f / (sr * smooth[DECAY]));
        noiseGain = smooth[NOISE] < 0.05f ? 0.0f : smooth[NOISE] * 0.01f * (voiced ? 0.4f : 1.6f);
        burnAmount = smooth[BURN] < 0.05f ? 0.0f : smooth[BURN] * 0.01f;
        burnInc = smooth[CHAR] / sr;
        g = 1.0f + smooth[DRIVE] * 0.14f;
        offset = std::tanh (g * 0.2f);
        match = juce::jmin (4.0f, std::sqrt ((dryPow + 1.0e-8f) / (wetPow + 1.0e-8f)));
        forgeStep = (smooth[FORGE] * 0.01f - forgeNow) / control;
        mixStep = (smooth[MIX] * 0.01f - mixNow) / control;
        gainStep = (juce::Decibels::decibelsToGain (smooth[GAIN]) - gainNow) / control;
    }

    // Every hop: track the pitch (YIN), then measure each harmonic with an FFT.
    void analyse()
    {
        for (size_t k = 0; k < levels.size(); ++k) levels[k].store (amp[k]);
        if (frozen->get()) { step.fill (0); return; }
        float energy = 0;
        for (int i = 0; i < N; ++i)
        {
            const float x = ring[(size_t) ((pos + i) % N)];
            frame[(size_t) i] = x;
            fftData[(size_t) i] = x * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / N));
            energy += x * x;
        }
        const float rms = std::sqrt (energy / N);
        voiced = false;
        if (rms < 1.0e-4f)   // silence: fade the partials out and do no more work
        {
            for (size_t k = 0; k < H; ++k) step[k] = -amp[k] / hop;
            return;
        }

        const float rate = sr / 4;
        for (int i = 0; i < N / 4; ++i)
            low[(size_t) i] = 0.25f * (frame[(size_t) (4 * i)] + frame[(size_t) (4 * i + 1)]
                                     + frame[(size_t) (4 * i + 2)] + frame[(size_t) (4 * i + 3)]);
        const int maxLag = juce::jmin (255, (int) (rate / 55)), minLag = juce::jmax (2, (int) (rate / 1000));
        float sum = 0;
        bool dipping = false;
        diff[0] = 1;
        for (int t = 1; t <= maxLag; ++t)
        {
            float q = 0;
            for (int i = 0; i < 256; ++i) { const float e = low[(size_t) i] - low[(size_t) (i + t)]; q += e * e; }
            sum += q;
            diff[(size_t) t] = sum > 0 ? q * (float) t / sum : 1.0f;
            if (dipping && diff[(size_t) t] >= diff[(size_t) t - 1])
            {
                const float a = diff[(size_t) t - 2], b = diff[(size_t) t - 1], c = diff[(size_t) t];
                const float den = a - 2 * b + c;
                f0 = rate / ((float) (t - 1) + (den != 0 ? 0.5f * (a - c) / den : 0.0f));
                voiced = true;
                break;
            }
            dipping = t >= minLag && diff[(size_t) t] < 0.2f;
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
    juce::AudioParameterBool* frozen = nullptr;
    std::array<std::atomic<float>, 14> levels {};
    std::array<float, tableSize + 1> table {};
    std::array<float, H> inc {}, weight {}, series {};
    float lastHarm = -1, release = 0, noiseGain = 0, burnAmount = 0, burnInc = 0, g = 1, offset = 0, match = 1,
          forgeNow = 0, mixNow = 0, gainNow = 1, forgeStep = 0, mixStep = 0, gainStep = 0;
    int tick = 0;
    std::array<float, N> ring {}, frame {};
    std::array<float, 2 * N> fftData {};
    std::array<float, N / 4> low {};
    std::array<float, 256> diff {};
    std::array<float, H> amp {}, step {}, phase {};
    float sr = 44100, f0 = 220, env = 0, noisePrev = 0, burnPhase = 0,
          dcIn = 0, dcOut = 0, dryPow = 0, wetPow = 0;
    int pos = 0, count = 0;
    bool voiced = false;
};

#include "Editor.h"
juce::AudioProcessorEditor* Caliburn::createEditor() { return new CaliburnEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Caliburn(); }
