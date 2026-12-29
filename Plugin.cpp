#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <emmintrin.h>

class Caliburn : public juce::AudioProcessor
{
public:
    Caliburn() : AudioProcessor (BusesProperties()
        .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
        .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
    {
        add (forge, "FORGE", 0, 100, 50);      add (pitch, "PITCH", -24, 24, 0);
        add (harm, "HARM", 0.8f, 1.3f, 1);     add (oddEven, "ODD/EVEN", -100, 100, 0);
        add (noise, "NOISE", 0, 100, 0);      add (decay, "NOISE DECAY", 0, 500, 0);
        add (burn, "BURN", 0, 100, 0);         add (chr, "CHAR", 30, 12000, 30);
        add (drive, "DRIVE", 0, 100, 50);      add (mix, "MIX", 0, 100, 50);
        add (gain, "Master gain", -24, 12, 0);
        addParameter (type = new juce::AudioParameterChoice (juce::ParameterID { "type", 1 },
            "Distortion", juce::StringArray { "Tube", "Waveshape", "Sine", "FM" }, 0));
        addParameter (frozen = new juce::AudioParameterBool (juce::ParameterID { "freeze", 1 }, "Freeze", false));
        add (uniOn, "uniOn", 0, 1, 0, 1);     add (uniMode, "Unison mode", 0, 5, 0, 1);
        add (uni, "Unison", 0, 100, 0);       add (det, "Detune", 0, 100, 25);
        add (vc, "Voices", 2, 5, 3, 1);       add (fb, "Feedback", 0, 100, 0);
        add (fbNeg, "Feedback minus", 0, 1, 0, 1); add (lockOn, "Key lock", 0, 1, 0, 1);
        add (key, "Key", 0, 11, 0, 1);        add (scale, "Scale", 0, 3, 1, 1);
        add (glide, "Glide", 1, 400, 1);      add (fm, "FM amount", 0, 100, 30);
        add (wtPos, "WT position", 0, 100, 0); add (carrier, "Carrier", 0, 2, 0, 1);
        add (fzMix, "Freeze mix", 0, 100, 0);
    }

    void prepareToPlay (double sampleRate, int) override
    {
        sr = (float) sampleRate;
        for (int i = 0; i <= tableSize; ++i)
            table[(size_t) i] = std::sin (juce::MathConstants<float>::twoPi * (float) i / tableSize);
        ring.fill (0); amp.fill (0); step.fill (0); phase.fill (0); inc.fill (0); weight.fill (1);
        pos = count = tick = 0; f0 = 220; env = noisePrev = burnPhase = dcIn = dcOut = 0;
        dryPow = wetPow = 0;
        delay.fill (0); fzPhase.fill (0); fzOut.fill (0); fzAmp.fill (0); theta.fill (0); wasFrozen = false; voiced = false; lastHarm = -1; match = 1;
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
        float blockPeak = 0;

        for (int n = 0; n < buffer.getNumSamples(); ++n)
        {
            if (--tick < 0) { tick = control - 1; update(); }

            const float in = right != nullptr ? 0.5f * (left[n] + right[n]) : left[n];
            ring[(size_t) pos] = in;
            const float dry = ring[(size_t) ((pos + N / 2) & (N - 1))];
            pos = (pos + 1) & (N - 1);
            if (++count >= hop) { count = 0; analyse(); }

            float wet = 0;
            const bool holding = fzNow > 0.001f;
            for (size_t k = 0; k < top; k += 4)
            {
                const __m128 a = _mm_add_ps (_mm_loadu_ps (&amp[k]), _mm_loadu_ps (&step[k]));
                _mm_storeu_ps (&amp[k], a);
                _mm_storeu_ps (&live[k], _mm_mul_ps (a, _mm_loadu_ps (&weight[k])));
            }
            wet += run (phase.data(), inc.data(), live.data(), top);
            if (holding) wet += run (fzPhase.data(), fzInc.data(), fzOut.data(), H);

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
            float voices = 0, total = 0;
            if (unison > 0.001f)
            {
                const bool trail = juce::roundToInt (params[UNIMODE]->get()) == 4;
                for (size_t v = 0; v < 4; ++v)
                {
                    theta[v] += thetaStep[v]; theta[v] = frac (theta[v]);
                    if (voiceWeight[v] < 0.001f) continue;
                    total += voiceWeight[v];
                    const auto& past = history[(size_t) ((head - (int) (v + 1) * 80) & 255)];
                    voices += voiceWeight[v] * voice (phase.data(), inc.data(), trail ? past.data() : live.data(),
                                                      theta[v], ratioV[v], trail ? (size_t) H : top);
                    if (holding)
                        voices += voiceWeight[v] * voice (fzPhase.data(), fzInc.data(), fzOut.data(), theta[v], ratioV[v], H);
                }
                voices *= unison;
                lfo += 0.3f / sr; if (lfo >= 1.0f) lfo -= 1.0f;
                const float read = (float) write - sr * (0.007f + 0.002f * sine (lfo));
                const int i0 = (int) (read + 65536.0f) - 65536;
                const float tap = delay[(size_t) (i0 & 4095)] + (delay[(size_t) ((i0 + 1) & 4095)] - delay[(size_t) (i0 & 4095)]) * (read - (float) i0);
                voices = voices * (1.0f - std::abs (fbNow) * 0.4f) + fbNow * tap;
                delay[(size_t) write] = voices; write = (write + 1) & 4095;
            }
            const float m = (dry + (wet - dry) * forgeNow + voices) / std::sqrt (1.0f + total * unison * unison);
            float d;
            if (shape == 0)
                d = juce::dsp::FastMathApproximations::tanh (juce::jlimit (-5.0f, 5.0f, g * (m + 0.2f))) - offset;
            else if (shape == 1)
            {
                float u = (m * g + 1.0f) * 0.25f; u = frac (u);
                d = (1.0f - 4.0f * std::abs (u - 0.5f)) * 0.7f;
            }
            else if (shape == 3)
            {
                subF += (subT - subF) * 0.002f; q += subF / sr; q = frac (q);
                subEnv += (subEnvT - subEnv) * 0.004f;
                float qm = q + smooth[FM] * 0.04f * m; qm = frac (qm);
                const int car = juce::roundToInt (params[CARRIER]->get());
                float wave = car == 1 ? (qm < 0.5f ? 0.7f : -0.7f) : 2.0f * qm - 1.0f;
                const juce::SpinLock::ScopedTryLockType hold (tableLock);
                if (car == 2 && hold.isLocked() && table2.size() >= 2048)
                {
                    const int frames = (int) table2.size() / 2048;
                    const float pos2 = smooth[WTPOS] * 0.01f * (float) (frames - 1);
                    const int a = (int) pos2, b = juce::jmin (a + 1, frames - 1), i0 = (int) (qm * 2048) & 2047, i1 = (i0 + 1) & 2047;
                    const float x = qm * 2048 - std::floor (qm * 2048);
                    auto read = [&] (int f) { return table2[(size_t) (f * 2048 + i0)] * (1 - x) + table2[(size_t) (f * 2048 + i1)] * x; };
                    wave = read (a) + (read (b) - read (a)) * (pos2 - (float) a);
                }
                lp += (subEnv * wave - lp) * 0.8f;
                d = m + lp * smooth[DRIVE] * 0.02f;
            }
            else
            {
                float u = m * g * 0.5f; u = frac (u);
                d = sine (u) * 0.7f;
            }
            dcOut = d - dcIn + 0.997f * dcOut; dcIn = d;
            dryPow += (m * m - dryPow) * 0.0005f;
            wetPow += (dcOut * dcOut - wetPow) * 0.0005f;

            const float out = juce::jlimit (-1.0f, 1.0f, (m + (dcOut * match - m) * mixNow) * gainNow);
            left[n] = out;
            if (std::abs (out) > blockPeak) blockPeak = std::abs (out);
            if (right != nullptr) right[n] = out;
        }
        outPeak.store (blockPeak);
    }

    juce::AudioProcessorEditor* createEditor() override;
    int uiWidth = 1100;
    std::atomic<float> outPeak { 0 };
    void setWavetable (std::vector<float> next)
    {
        const juce::SpinLock::ScopedLockType hold (tableLock);
        table2.swap (next);
    }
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
        out.writeInt (uiWidth);
        const juce::SpinLock::ScopedLockType hold (tableLock);
        out.writeInt ((int) table2.size());
        for (float v : table2) out.writeFloat (v);
    }
    void setStateInformation (const void* data, int size) override
    {
        juce::MemoryInputStream in (data, (size_t) size, false);
        if (size < (int) (params.size() + 1) * 4) return;
        for (auto* p : params) *p = in.readFloat();
        *type = in.readInt();
        if (in.getNumBytesRemaining() >= 4) uiWidth = in.readInt();
        const int n = in.getNumBytesRemaining() >= 4 ? in.readInt() : 0;
        if (n > 0 && n <= 64 * 2048 && in.getNumBytesRemaining() >= n * 4)
        {
            std::vector<float> loaded ((size_t) n);
            for (auto& v : loaded) v = in.readFloat();
            setWavetable (std::move (loaded));
        }
    }

private:
    static constexpr int order = 11, N = 1 << order, hop = 512, H = 32, control = 32, tableSize = 2048;
    enum { FORGE, PITCH, HARM, ODDEVEN, NOISE, DECAY, BURN, CHAR, DRIVE, MIX, GAIN, UNION, UNIMODE, UNI, DET, VC, FB, FBNEG, LOCK, KEY, SCALE, GLIDE, FM, WTPOS, CARRIER, FZMIX };

    void add (juce::AudioParameterFloat*& p, const char* name, float lo, float hi, float initial, float interval = 0)
    {
        addParameter (p = new juce::AudioParameterFloat (juce::ParameterID { name, 1 }, name,
                          juce::NormalisableRange<float> (lo, hi, interval), initial));
        params[used++] = p;
    }
    // Much cheaper than std::floor on Windows
    static float frac (float x) { const float f = x - (float) (int) x; return f < 0.0f ? f + 1.0f : f; }

    // Four sine waves at once. p runs from 0 up; only its fraction matters.
    static __m128 sine4 (__m128 p)
    {
        const __m128 sign = _mm_set1_ps (-0.0f);
        p = _mm_sub_ps (p, _mm_cvtepi32_ps (_mm_cvttps_epi32 (p)));
        const __m128 x = _mm_sub_ps (p, _mm_set1_ps (0.5f));
        const __m128 y = _mm_sub_ps (_mm_mul_ps (_mm_set1_ps (16.0f), _mm_mul_ps (x, _mm_andnot_ps (sign, x))),
                                     _mm_mul_ps (_mm_set1_ps (8.0f), x));
        return _mm_mul_ps (y, _mm_add_ps (_mm_set1_ps (0.775f), _mm_mul_ps (_mm_set1_ps (0.225f), _mm_andnot_ps (sign, y))));
    }
    static float total4 (__m128 v)
    {
        v = _mm_add_ps (v, _mm_movehl_ps (v, v));
        return _mm_cvtss_f32 (_mm_add_ss (v, _mm_shuffle_ps (v, v, 1)));
    }
    // Moves each harmonic on by one sample and returns their sum
    static float run (float* phase, const float* inc, const float* amp, size_t n)
    {
        __m128 sum = _mm_setzero_ps();
        const __m128 one = _mm_set1_ps (1.0f);
        for (size_t k = 0; k < n; k += 4)
        {
            __m128 p = _mm_add_ps (_mm_loadu_ps (phase + k), _mm_loadu_ps (inc + k));
            p = _mm_sub_ps (p, _mm_and_ps (_mm_cmpge_ps (p, one), one));
            _mm_storeu_ps (phase + k, p);
            sum = _mm_add_ps (sum, _mm_mul_ps (_mm_loadu_ps (amp + k), sine4 (p)));
        }
        return total4 (sum);
    }
    // One unison voice: the same harmonics, offset and kept below Nyquist
    static float voice (const float* phase, const float* inc, const float* amp, float theta, float ratio, size_t n)
    {
        __m128 sum = _mm_setzero_ps(), number = _mm_setr_ps (1, 2, 3, 4);
        for (size_t k = 0; k < n; k += 4)
        {
            const __m128 p = _mm_add_ps (_mm_loadu_ps (phase + k), _mm_mul_ps (number, _mm_set1_ps (theta)));
            const __m128 ok = _mm_cmplt_ps (_mm_mul_ps (_mm_loadu_ps (inc + k), _mm_set1_ps (ratio)), _mm_set1_ps (0.47f));
            sum = _mm_add_ps (sum, _mm_and_ps (ok, _mm_mul_ps (_mm_loadu_ps (amp + k), sine4 (_mm_add_ps (p, _mm_set1_ps (8.0f))))));
            number = _mm_add_ps (number, _mm_set1_ps (4.0f));
        }
        return total4 (sum);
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
        auto choice = [this] (int i) { return juce::roundToInt (params[(size_t) i]->get()); };
        const float ratio = std::exp2 (smooth[PITCH] / 12.0f), oe = smooth[ODDEVEN] * 0.01f;
        const float z = choice (LOCK) == 1 ? smooth[FORGE] * 0.01f : 0.0f;
        const float slide = z > 0.001f ? 1.0f - std::exp (-32000.0f / (sr * smooth[GLIDE])) : 1.0f;
        auto locked = [&] (float f)
        {
            static const int masks[] = { 0x5ad, 0xab5, 0x4a9, 0x081 };   // minor, major, pentatonic, fifths
            if (z < 0.001f || f < 20.0f) return f;
            const float note = 69.0f + 12.0f * std::log2 (f / 440.0f);
            float best = note, distance = 99;
            for (int c = (int) note - 6; c <= (int) note + 7; ++c)
                if ((masks[choice (SCALE) & 3] >> (((c - choice (KEY)) % 12 + 12) % 12) & 1) && std::abs ((float) c - note) < distance)
                    { distance = std::abs ((float) c - note); best = (float) c; }
            return f * std::exp2 ((best - note) * z / 12.0f);
        };

        const bool isFrozen = frozen->get();
        if (isFrozen && ! wasFrozen) { fzAmp = amp; fzF0 = f0; fzRatio = ratio; }
        wasFrozen = isFrozen;
        fzNow += ((isFrozen ? smooth[FZMIX] * 0.01f : 0.0f) - fzNow) * 0.05f;

        for (size_t k = 0; k < H; ++k)
        {
            const float balance = (k % 2) ? 1.0f + juce::jmin (oe, 0.0f) : 1.0f - juce::jmax (oe, 0.0f);
            const float next = locked (f0 * ratio * series[k]) / sr;
            const float held = locked (fzF0 * fzRatio * series[k]) / sr;
            inc[k] += (juce::jmin (next, 0.47f) - inc[k]) * slide;
            fzInc[k] = juce::jmin (held, 0.47f);
            weight[k] = next < 0.47f ? balance * (1.0f - fzNow) : 0.0f;
            fzOut[k] = held < 0.47f ? fzAmp[k] * balance * fzNow : 0.0f;
        }

        // Unison: four extra voices detuned around the main one
        const int mode = choice (UNIMODE);
        unison += ((choice (UNION) == 1 ? smooth[UNI] * 0.01f : 0.0f) - unison) * 0.1f;
        top = 0;
        for (size_t k = 0; k < H; ++k) if (amp[k] > 1.0e-5f || step[k] > 0.0f) top = (k / 4 + 1) * 4;
        head = (head + 1) & 255;
        for (size_t k = 0; k < H; ++k) history[(size_t) head][k] = amp[k] * weight[k];
        const float spread[] = { 1.0f, -1.0f, 0.5f, -0.5f };
        const float steps[] = { -12, -7, -5, 0, 3, 7, 12 };
        for (size_t v = 0; v < 4; ++v)
        {
            if (onset) { if (mode == 3) theta[v] = 0; semi[v] = steps[random.nextInt (7)]; }
            const float r = random.nextFloat() * 2.0f - 1.0f;
            jitter[v] = mode == 2 ? r : jitter[v] + (r - jitter[v]) * 0.015f;
            const float d = smooth[DET];
            float cents = spread[v] * d;
            if (mode == 1) cents += jitter[v] * d * 5.0f;
            if (mode == 2) cents += jitter[v] * d * 6.0f;
            if (mode == 5) cents = semi[v] * 100.0f + spread[v] * d * 0.2f;
            ratioV[v] = std::exp2 (cents / 1200.0f);
            thetaStep[v] = f0 * ratio * (ratioV[v] - 1.0f) / sr;
            voiceWeight[v] = juce::jlimit (0.0f, 1.0f, smooth[VC] - 1.0f - (float) v);
        }
        onset = false;
        fbNow += ((choice (FBNEG) == 1 ? -1.0f : 1.0f) * smooth[FB] * 0.0092f - fbNow) * 0.1f;
        subT = locked (fzNow > 0.5f ? fzF0 * fzRatio : f0 * ratio);
        subEnvT = voiced ? juce::jmin (0.5f, currentRms * 1.5f) : 0.0f;
        release = 1.0f - std::exp (-1000.0f / (sr * juce::jmax (5.0f, smooth[DECAY])));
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
                float energy = 0;
        for (int i = 0; i < N; ++i)
        {
            const float x = ring[(size_t) ((pos + i) % N)];
            frame[(size_t) i] = x;
            fftData[(size_t) i] = x * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / N));
            energy += x * x;
        }
        const float rms = std::sqrt (energy / N);
        sinceOnset += hop;
        if (rms > 0.02f && rms > prevRms * 1.25f && sinceOnset > (int) (sr * 0.12f)) { onset = true; sinceOnset = 0; }
        prevRms = currentRms = rms;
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
    std::array<juce::AudioParameterFloat*, 26> params {};
    juce::AudioParameterFloat *uniOn, *uniMode, *uni, *det, *vc, *fb, *fbNeg, *lockOn, *key, *scale, *glide, *fm, *wtPos, *carrier, *fzMix;
    std::array<float, H> fzAmp {}, fzOut {}, fzPhase {}, fzInc {};
    std::array<std::array<float, H>, 256> history {};
    std::array<float, 4096> delay {};
    std::array<float, 4> theta {}, thetaStep {}, voiceWeight {}, ratioV {}, jitter {}, semi {};
    std::vector<float> table2;
    juce::SpinLock tableLock;
    float unison = 0, fzNow = 0, fzF0 = 220, fzRatio = 1, fbNow = 0, lfo = 0, q = 0, subF = 0, subT = 0,
          subEnv = 0, subEnvT = 0, lp = 0, prevRms = 0;
    int head = 0, write = 0, sinceOnset = 0;
    size_t top = H;
    std::array<float, H> live {};
    float currentRms = 0;
    bool wasFrozen = false, onset = false;
    std::array<float, 26> smooth {};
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
