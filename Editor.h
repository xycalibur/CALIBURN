#pragma once
#include <BinaryData.h>

// Shows the CALIBURN web interface and keeps it in step with the plugin.
class CaliburnEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit CaliburnEditor (Caliburn& p) : AudioProcessorEditor (p), proc (p), web (options())
    {
        addAndMakeVisible (web);
        web.goToURL (juce::WebBrowserComponent::getResourceProviderRoot());
        setResizable (true, true);
        getConstrainer()->setFixedAspectRatio (700.0 / 890.0);
        setResizeLimits (455, 579, 910, 1157);
        const int width = proc.uiWidth > 910 ? 620 : juce::jmax (455, proc.uiWidth);
        setSize (width, juce::roundToInt (width * 890.0 / 700.0));
        startTimerHz (30);
    }

    void resized() override { web.setBounds (getLocalBounds()); proc.uiWidth = getWidth(); }

private:
    using Web = juce::WebBrowserComponent;

    Web::Options options()
    {
        return Web::Options{}
            .withBackend (Web::Options::Backend::webview2)
            .withWinWebView2Options (Web::Options::WinWebView2{}.withUserDataFolder (
                juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("XY Calibur/CALIBURN")))
            .withNativeIntegrationEnabled()
            .withEventListener ("ready", [this] (juce::var) { sent.clear(); ready = true; })
            .withEventListener ("set", [this] (juce::var m) { set ((int) m["i"], (float) (double) m["v"]); })
            .withEventListener ("wt", [this] (juce::var m)
            {
                std::vector<float> t;
                if (auto* a = m["d"].getArray()) for (auto& v : *a) t.push_back ((float) (double) v);
                if (t.size() >= 2048 && t.size() <= 64 * 2048) proc.setWavetable (std::move (t));
            })
            .withResourceProvider ([] (const juce::String& url) -> std::optional<Web::Resource>
            {
                if (url != "/") return std::nullopt;
                const auto* bytes = reinterpret_cast<const std::byte*> (BinaryData::ui_html);
                return Web::Resource { std::vector<std::byte> (bytes, bytes + BinaryData::ui_htmlSize), "text/html" };
            });
    }

    juce::RangedAudioParameter& param (int i) const
    {
        return *static_cast<juce::RangedAudioParameter*> (proc.getParameters()[i]);
    }
    float value (int i) const { return param (i).convertFrom0to1 (param (i).getValue()); }

    void set (int i, float v)
    {
        if (i < 0 || i >= count || (int) sent.size() != count) return;
        auto& p = param (i);
        p.beginChangeGesture();
        p.setValueNotifyingHost (p.convertTo0to1 (v));
        p.endChangeGesture();
        sent[(size_t) i] = value (i);
    }

    void timerCallback() override
    {
        if (! ready) return;

        bool changed = (int) sent.size() != count;
        for (int i = 0; ! changed && i < count; ++i) changed = std::abs (sent[(size_t) i] - value (i)) > 1.0e-4f;
        if (changed)
        {
            sent.clear();
            juce::Array<juce::var> all;
            for (int i = 0; i < count; ++i) { sent.push_back (value (i)); all.add (sent.back()); }
            web.emitEventIfBrowserIsVisible ("state", all);
        }

        juce::Array<juce::var> bands;
        for (size_t i = 0; i < 14; ++i) bands.add (proc.bandLevel (i));
        auto* meter = new juce::DynamicObject();
        const float peak = proc.outPeak.load();
        proc.outPeak.store (peak * 0.8f);   // falls to zero even if the DAW stops processing
        if (peak < 0.002f) for (auto& b : bands) b = 0.0f;
        meter->setProperty ("bands", bands);
        meter->setProperty ("peak", peak < 0.002f ? 0.0f : peak);
        const auto message = juce::var (meter);
        const auto text = juce::JSON::toString (message, true);
        if (text != lastMeter) { lastMeter = text; web.emitEventIfBrowserIsVisible ("meter", message); }
    }

    static constexpr int count = 28;
    Caliburn& proc;
    std::vector<float> sent;
    juce::String lastMeter;
    bool ready = false;
    Web web;
};
