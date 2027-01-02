#pragma once
#include <imgui.h>
#include <module.h>
#include <gui/gui.h>
#include <gui/style.h>
#include <gui/widgets/toggle_button_grid.h>
#include <signal_path/signal_path.h>
#include <config.h>
#include <dsp/chain.h>
#include <dsp/noise_reduction/noise_blanker.h>
#include <dsp/noise_reduction/fm_if.h>
#include <dsp/noise_reduction/power_squelch.h>
#include <dsp/noise_reduction/ctcss_squelch.h>
#include <dsp/multirate/rational_resampler.h>
#include <dsp/filter/deephasis.h>
#include <core.h>
#include <stdint.h>
#include <array>
#include <algorithm>
#include <utils/optionlist.h>
#include <radio_interface.h>
#include "demod.h"
#include "audio_equalizer.h"

ConfigManager config;

struct AudioNotchBandProfile {
    bool enabled = false;
    float frequency = 1000.0f;
    float bandwidth = 100.0f;
};

struct AudioNotchProfile {
    std::array<AudioNotchBandProfile, 2> filters {};
};

#define CONCAT(a, b) ((std::string(a) + b).c_str())

std::map<DeemphasisMode, double> deempTaus = {
    { DEEMP_MODE_22US, 22e-6 },
    { DEEMP_MODE_50US, 50e-6 },
    { DEEMP_MODE_75US, 75e-6 }
};

std::map<IFNRPreset, double> ifnrTaps = {
    { IFNR_PRESET_NOAA_APT, 9},
    { IFNR_PRESET_VOICE, 15 },
    { IFNR_PRESET_NARROW_BAND, 31 },
    { IFNR_PRESET_BROADCAST, 32 }
};

class RadioModule : public ModuleManager::Instance {
public:
    RadioModule(std::string name) {
        this->name = name;

        // Initialize option lists
        deempModes.define("None", DEEMP_MODE_NONE);
        deempModes.define("22us", DEEMP_MODE_22US);
        deempModes.define("50us", DEEMP_MODE_50US);
        deempModes.define("75us", DEEMP_MODE_75US);

        ifnrPresets.define("NOAA APT", IFNR_PRESET_NOAA_APT);
        ifnrPresets.define("Voice", IFNR_PRESET_VOICE);
        ifnrPresets.define("Narrow Band", IFNR_PRESET_NARROW_BAND);

        squelchModes.define("off", "Off", SQUELCH_MODE_OFF);
        squelchModes.define("power", "Power", SQUELCH_MODE_POWER);
        //squelchModes.define("snr", "SNR", SQUELCH_MODE_SNR);
        squelchModes.define("ctcss_mute", "CTCSS (Mute)", SQUELCH_MODE_CTCSS_MUTE);
        squelchModes.define("ctcss_decode", "CTCSS (Decode Only)", SQUELCH_MODE_CTCSS_DECODE);
        //squelchModes.define("dcs_mute", "DCS (Mute)", SQUELCH_MODE_DCS_MUTE);
        //squelchModes.define("dcs_decode", "DCS (Decode Only)", SQUELCH_MODE_DCS_DECODE);

        for (int i = 0; i < dsp::noise_reduction::_CTCSS_TONE_COUNT; i++) {
            float tone = dsp::noise_reduction::CTCSS_TONES[i];
            char buf[64];
            sprintf(buf, "%.1fHz", tone);
            ctcssTones.define((int)round(tone) * 10, buf, (dsp::noise_reduction::CTCSSTone)i);
        }
        ctcssTones.define(-1, "Any", dsp::noise_reduction::CTCSS_TONE_ANY);

        // Initialize the config if it doesn't exist
        bool created = false;
        config.acquire();
        if (!config.conf.contains(name)) {
            config.conf[name]["selectedDemodId"] = 1;
            created = true;
        }
        selectedDemodID = config.conf[name]["selectedDemodId"];
        config.release(created);
        loadAudioEqualizerSettings();
        loadAudioNotchSettings();

        // Initialize the VFO
        vfo = sigpath::vfoManager.createVFO(name, ImGui::WaterfallVFO::REF_CENTER, 0, 200000, 200000, 50000, 200000, false);
        onUserChangedBandwidthHandler.handler = vfoUserChangedBandwidthHandler;
        onUserChangedBandwidthHandler.ctx = this;
        vfo->wtfVFO->onUserChangedBandwidth.bindHandler(&onUserChangedBandwidthHandler);

        // Register independent FFT overlay/input hooks for the audio notch marker.
        notchFFTRedrawHandler.handler = audioNotchFFTRedrawHandler;
        notchFFTRedrawHandler.ctx = this;
        gui::waterfall.onFFTRedraw.bindHandler(&notchFFTRedrawHandler);
        notchInputHandler.handler = audioNotchInputHandler;
        notchInputHandler.ctx = this;
        gui::waterfall.onInputProcess.bindHandler(&notchInputHandler);

        // Initialize IF DSP chain
        ifChainOutputChanged.ctx = this;
        ifChainOutputChanged.handler = ifChainOutputChangeHandler;
        ifChain.init(vfo->output);

        nb.init(NULL, 500.0 / 24000.0, 10.0);
        fmnr.init(NULL, 32);
        powerSquelch.init(NULL, MIN_SQUELCH);

        ifChain.addBlock(&nb, false);
        ifChain.addBlock(&powerSquelch, false);
        ifChain.addBlock(&fmnr, false);

        // Initialize audio DSP chain
        afChain.init(&dummyAudioStream);

        ctcss.init(NULL, 50000.0);
        resamp.init(NULL, 250000.0, 48000.0);
        hpTaps = dsp::taps::highPass(300.0, 100.0, 48000.0);
        hpf.init(NULL, hpTaps);
        deemp.init(NULL, 50e-6, 48000.0);

        afChain.addBlock(&ctcss, false);
        afChain.addBlock(&resamp, true);
        afChain.addBlock(&hpf, false);
        afChain.addBlock(&deemp, false);

        // Keep the five-band EQ outside the AF chain so it is always the final
        // radio-audio processor, including audio from dynamically injected modules.
        audioEq.init(afChain.out, static_cast<float>(audioSampleRate));
        audioEq.setParameters(audioEqSettings);

        // Initialize the sink
        srChangeHandler.ctx = this;
        srChangeHandler.handler = sampleRateChangeHandler;
        stream.init(&audioEq.out, &srChangeHandler, audioSampleRate);
        sigpath::sinkManager.registerStream(name, &stream);

        // Select the demodulator
        selectDemodByID((DemodID)selectedDemodID);

        // Start IF chain
        ifChain.start();

        // Start AF chain
        afChain.start();
        audioEq.start();

        // Start stream, the rest was started when selecting the demodulator
        stream.start();

        // Register the menu
        gui::menu.registerEntry(name, menuHandler, this, this);

        // Register the module interface
        core::modComManager.registerInterface("radio", name, moduleInterfaceHandler, this);
    }

    ~RadioModule() {
        gui::waterfall.onFFTRedraw.unbindHandler(&notchFFTRedrawHandler);
        gui::waterfall.onInputProcess.unbindHandler(&notchInputHandler);
        core::modComManager.unregisterInterface(name);
        gui::menu.removeEntry(name);
        stream.stop();
        audioEq.stop();
        if (enabled) {
            disable();
        }
        delete selectedDemod;
        selectedDemod = nullptr;
        dsp::taps::free(hpTaps);
        sigpath::sinkManager.unregisterStream(name);
    }

    void postInit() {}

    void enable() {
        enabled = true;
        if (!vfo) {
            vfo = sigpath::vfoManager.createVFO(name, ImGui::WaterfallVFO::REF_CENTER, 0, 200000, 200000, 50000, 200000, false);
            vfo->wtfVFO->onUserChangedBandwidth.bindHandler(&onUserChangedBandwidthHandler);
        }
        ifChain.setInput(vfo->output, [=](dsp::stream<dsp::complex_t>* out){ ifChainOutputChangeHandler(out, this); });
        ifChain.start();
        selectDemodByID((DemodID)selectedDemodID);
        afChain.start();
    }

    void disable() {
        enabled = false;
        ifChain.stop();
        if (selectedDemod) { selectedDemod->stop(); }
        audioEq.setNotchModeAllowed(false);
        if (selectedDemod) { selectedDemod->setAMNotchModeAllowed(false); }
        notchDraggingFilter = -1;
        notchDragMode = NOTCH_DRAG_NONE;
        afChain.stop();
        if (vfo) { sigpath::vfoManager.deleteVFO(vfo); }
        vfo = NULL;
    }

    bool isEnabled() {
        return enabled;
    }

    std::string name;

    enum DemodID {
        RADIO_DEMOD_NFM,
        RADIO_DEMOD_WFM,
        RADIO_DEMOD_AM,
        RADIO_DEMOD_DSB,
        RADIO_DEMOD_USB,
        RADIO_DEMOD_CW,
        RADIO_DEMOD_LSB,
        RADIO_DEMOD_RAW,
        RADIO_DEMOD_CWR,
        _RADIO_DEMOD_COUNT,
#ifdef SDRPP_FULL_DSD
        RADIO_DEMOD_DSD = 0x1301,
        RADIO_DEMOD_OLDDSD = 0x1302,
#endif
    };

private:
    static void menuHandler(void* ctx) {
        RadioModule* _this = (RadioModule*)ctx;

        if (!_this->enabled) { style::beginDisabled(); }

        float menuWidth = ImGui::GetContentRegionAvail().x;
        ImGui::BeginGroup();

        // Display order differs from DemodID order: related modes grouped so
        // the default 5+4 wrap yields NFM WFM AM DSB RAW / LSB USB CW CW-R.
        static const std::vector<std::string> modeLabels = { "NFM", "WFM", "AM", "DSB", "RAW", "LSB", "USB", "CW", "CW-R"
#ifdef SDRPP_FULL_DSD
            , "DSD", "oldDSD"
#endif
        };
        static const std::vector<DemodID> modeIDs = {
            RADIO_DEMOD_NFM, RADIO_DEMOD_WFM, RADIO_DEMOD_AM, RADIO_DEMOD_DSB, RADIO_DEMOD_RAW,
            RADIO_DEMOD_LSB, RADIO_DEMOD_USB, RADIO_DEMOD_CW, RADIO_DEMOD_CWR
#ifdef SDRPP_FULL_DSD
            , RADIO_DEMOD_DSD, RADIO_DEMOD_OLDDSD
#endif
        };
        auto modeIt = std::find(modeIDs.begin(), modeIDs.end(), (DemodID)_this->selectedDemodID);
        int modeIdx = (modeIt != modeIDs.end()) ? (int)std::distance(modeIDs.begin(), modeIt) : 0;
        if (doToggleButtonGrid("##_radio_mode_" + _this->name, modeIdx, modeLabels)) {
            _this->selectDemodByID(modeIDs[modeIdx]);
        }

        ImGui::EndGroup();

        if (!_this->bandwidthLocked) {
            ImGui::LeftLabel("Bandwidth");
            bool changed = false;
            if (_this->selectedDemodID == RADIO_DEMOD_CW || _this->selectedDemodID == RADIO_DEMOD_CWR) {
                static constexpr std::array<int, 5> cwBandwidthPresets = { 100, 200, 250, 400, 500 };
                changed = demod::showHzPresetInput(("_radio_bw_" + _this->name).c_str(), _this->bandwidth, _this->minBandwidth, _this->maxBandwidth, cwBandwidthPresets, 1.0f, 100.0f);
            }
            else {
                ImGui::SetNextItemWidth(menuWidth - ImGui::GetCursorPosX());
                if (ImGui::SliderFloat(("##_radio_bw_" + _this->name).c_str(),
                                       &_this->bandwidth,
                                       _this->minBandwidth,
                                       _this->maxBandwidth,
                                       "%.0f Hz",
                                       ImGuiSliderFlags_Logarithmic)) {
                    _this->bandwidth = std::clamp<float>(_this->bandwidth, _this->minBandwidth, _this->maxBandwidth);
                    changed = true;
                }
            }
            if (changed) {
                _this->setBandwidth(_this->bandwidth);
            }
        }

        // VFO snap interval
        ImGui::LeftLabel("Snap Interval");
        ImGui::SetNextItemWidth(menuWidth - ImGui::GetCursorPosX());
        if (ImGui::InputInt(("##_radio_snap_" + _this->name).c_str(), &_this->snapInterval, 1, 100)) {
            if (_this->snapInterval < 1) { _this->snapInterval = 1; }
            _this->vfo->setSnapInterval(_this->snapInterval);
            config.acquire();
            config.conf[_this->name][_this->selectedDemod->getName()]["snapInterval"] = _this->snapInterval;
            config.release(true);
        }

        // Deemphasis mode
        if (_this->deempAllowed) {
            ImGui::LeftLabel("De-emphasis");
            ImGui::SetNextItemWidth(menuWidth - ImGui::GetCursorPosX());
            if (ImGui::Combo(("##_radio_wfm_deemp_" + _this->name).c_str(), &_this->deempId, _this->deempModes.txt)) {
                _this->setDeemphasisMode(_this->deempModes[_this->deempId]);
            }
        }

        // Squelch
        if (_this->squelchAllowed) {
            ImGui::LeftLabel("Squelch Mode");
            ImGui::FillWidth();
            if (ImGui::Combo(("##_radio_sqelch_mode_" + _this->name).c_str(), &_this->squelchModeId, _this->squelchModes.txt)) {
                _this->setSquelchMode(_this->squelchModes[_this->squelchModeId]);
            }
            switch (_this->squelchModes[_this->squelchModeId]) {
            case SQUELCH_MODE_POWER:
                ImGui::LeftLabel("Squelch Level");
                ImGui::FillWidth();
                if (ImGui::SliderFloat(("##_radio_sqelch_lvl_" + _this->name).c_str(), &_this->squelchLevel, _this->MIN_SQUELCH, _this->MAX_SQUELCH, "%.3fdB")) {
                    _this->setSquelchLevel(_this->squelchLevel);
                }
                break;

            case SQUELCH_MODE_CTCSS_MUTE:
                if (_this->squelchModes[_this->squelchModeId] == SQUELCH_MODE_CTCSS_MUTE) {
                    ImGui::LeftLabel("CTCSS Tone");
                    ImGui::FillWidth();
                    if (ImGui::Combo(("##_radio_ctcss_tone_" + _this->name).c_str(), &_this->ctcssToneId, _this->ctcssTones.txt)) {
                        _this->setCTCSSTone(_this->ctcssTones[_this->ctcssToneId]);
                    }
                }
            }
        }

        // Noise blanker
        if (_this->nbAllowed) {
            if (ImGui::Checkbox(("Noise blanker (W.I.P.)##_radio_nb_ena_" + _this->name).c_str(), &_this->nbEnabled)) {
                _this->setNBEnabled(_this->nbEnabled);
            }
            if (!_this->nbEnabled && _this->enabled) { style::beginDisabled(); }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(menuWidth - ImGui::GetCursorPosX());
            if (ImGui::SliderFloat(("##_radio_nb_lvl_" + _this->name).c_str(), &_this->nbLevel, _this->MIN_NB, _this->MAX_NB, "%.3fdB")) {
                _this->setNBLevel(_this->nbLevel);
            }
            if (!_this->nbEnabled && _this->enabled) { style::endDisabled(); }
        }

        // FM IF Noise Reduction
        if (_this->FMIFNRAllowed) {
            if (ImGui::Checkbox(("IF Noise Reduction##_radio_fmifnr_ena_" + _this->name).c_str(), &_this->FMIFNREnabled)) {
                _this->setFMIFNREnabled(_this->FMIFNREnabled);
            }
            if (_this->selectedDemodID == RADIO_DEMOD_NFM) {
                if (!_this->FMIFNREnabled && _this->enabled) { style::beginDisabled(); }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(menuWidth - ImGui::GetCursorPosX());
                if (ImGui::Combo(("##_radio_fmifnr_ena_" + _this->name).c_str(), &_this->fmIFPresetId, _this->ifnrPresets.txt)) {
                    _this->setIFNRPreset(_this->ifnrPresets[_this->fmIFPresetId]);
                }
                if (!_this->FMIFNREnabled && _this->enabled) { style::endDisabled(); }
            }
        }

        _this->drawAudioEqualizer();
        _this->drawAudioNotch();

        // High pass
        if (_this->highPassAllowed) {
            if (ImGui::Checkbox(("High Pass##_radio_hpf_" + _this->name).c_str(), &_this->highPass)) {
                _this->setHighPass(_this->highPass);
            }
        }

        // Demodulator specific menu
        _this->selectedDemod->showMenu();

        // Display the squelch diagnostics
        switch (_this->squelchModes[_this->squelchModeId]) {
        case SQUELCH_MODE_CTCSS_MUTE:
            ImGui::TextUnformatted("Received Tone:");
            ImGui::SameLine();
            {
                auto ctone = _this->ctcss.getCurrentTone();
                auto dtone = _this->ctcssTones[_this->ctcssToneId];
                if (ctone != dsp::noise_reduction::CTCSS_TONE_NONE) {
                    if (dtone == dsp::noise_reduction::CTCSS_TONE_ANY || ctone == dtone) {
                        ImGui::TextColored(ImVec4(0, 1, 0, 1), "%.1fHz", dsp::noise_reduction::CTCSS_TONES[_this->ctcss.getCurrentTone()]);
                    }
                    else {
                        ImGui::TextColored(ImVec4(1, 0, 0, 1), "%.1fHz", dsp::noise_reduction::CTCSS_TONES[_this->ctcss.getCurrentTone()]);
                    }
                }
                else {
                    ImGui::TextUnformatted("None");
                }
            }
            break;

        case SQUELCH_MODE_CTCSS_DECODE:
            ImGui::TextUnformatted("Received Tone:");
            ImGui::SameLine();
            {
                auto ctone = _this->ctcss.getCurrentTone();
                if (ctone != dsp::noise_reduction::CTCSS_TONE_NONE) {
                    ImGui::TextColored(ImVec4(0, 1, 0, 1), "%.1fHz", dsp::noise_reduction::CTCSS_TONES[_this->ctcss.getCurrentTone()]);
                }
                else {
                    ImGui::TextUnformatted("None");
                }
            }
            break;
        }

        if (!_this->enabled) { style::endDisabled(); }
    }

    void loadAudioEqualizerSettings() {
        config.acquire();
        auto radioIt = config.conf.find(name);
        if (radioIt != config.conf.end() && radioIt->is_object()) {
            auto eqIt = radioIt->find("audioEqualizer");
            if (eqIt != radioIt->end() && eqIt->is_object()) {
                auto enabledIt = eqIt->find("enabled");
                if (enabledIt != eqIt->end() && enabledIt->is_boolean()) {
                    audioEqSettings.enabled = enabledIt->get<bool>();
                }

                auto bandsIt = eqIt->find("bands");
                if (bandsIt != eqIt->end() && bandsIt->is_array()) {
                    for (std::size_t i = 0; i < audioEqSettings.bands.size() && i < bandsIt->size(); ++i) {
                        const auto& saved = (*bandsIt)[i];
                        if (!saved.is_object()) { continue; }
                        auto enabled = saved.find("enabled");
                        if (enabled != saved.end() && enabled->is_boolean()) {
                            audioEqSettings.bands[i].enabled = enabled->get<bool>();
                        }
                        auto frequency = saved.find("frequency");
                        if (frequency != saved.end() && frequency->is_number()) {
                            const float value = frequency->get<float>();
                            if (std::isfinite(value)) {
                                audioEqSettings.bands[i].frequency = std::clamp(value, 40.0f, 18000.0f);
                            }
                        }
                        auto gain = saved.find("gain");
                        if (gain != saved.end() && gain->is_number()) {
                            const float value = gain->get<float>();
                            if (std::isfinite(value)) {
                                audioEqSettings.bands[i].gain = std::clamp(value, -12.0f, 12.0f);
                            }
                        }
                        auto q = saved.find("q");
                        if (q != saved.end() && q->is_number()) {
                            const float value = q->get<float>();
                            if (std::isfinite(value)) {
                                audioEqSettings.bands[i].q = std::clamp(value, 0.3f, 5.0f);
                            }
                        }
                    }
                }
            }
        }
        config.release();
    }

    void saveAudioEqualizerSettings() {
        json saved;
        saved["enabled"] = audioEqSettings.enabled;
        saved["bands"] = json::array();
        for (const auto& band : audioEqSettings.bands) {
            saved["bands"].push_back({
                { "enabled", band.enabled },
                { "frequency", band.frequency },
                { "gain", band.gain },
                { "q", band.q }
            });
        }

        config.acquire();
        config.conf[name]["audioEqualizer"] = std::move(saved);
        config.release(true);
    }

    int audioNotchProfileIndex() const {
        if (selectedDemodID == RADIO_DEMOD_AM) { return 0; }
        if (selectedDemodID == RADIO_DEMOD_USB) { return 1; }
        if (selectedDemodID == RADIO_DEMOD_LSB) { return 2; }
        return -1;
    }

    const char* audioNotchProfileName(int index) const {
        static const char* names[] = { "AM", "USB", "LSB" };
        return (index >= 0 && index < 3) ? names[index] : "";
    }

    void loadAudioNotchSettings() {
        auto loadFilter = [](const json& saved, AudioNotchBandProfile& filter) {
            if (!saved.is_object()) { return; }
            auto enabled = saved.find("enabled");
            if (enabled != saved.end() && enabled->is_boolean()) {
                filter.enabled = enabled->get<bool>();
            }
            auto frequency = saved.find("frequency");
            if (frequency != saved.end() && frequency->is_number()) {
                const float value = frequency->get<float>();
                if (std::isfinite(value)) {
                    filter.frequency = std::clamp(value, 0.0f, 18000.0f);
                }
            }
            auto bandwidth = saved.find("bandwidth");
            if (bandwidth != saved.end() && bandwidth->is_number()) {
                const float value = bandwidth->get<float>();
                if (std::isfinite(value)) {
                    filter.bandwidth = std::clamp(value, 10.0f, 500.0f);
                }
            }
        };

        config.acquire();
        auto radioIt = config.conf.find(name);
        if (radioIt != config.conf.end() && radioIt->is_object()) {
            auto savedIt = radioIt->find("audioNotch");
            if (savedIt != radioIt->end() && savedIt->is_object()) {
                for (int mode = 0; mode < 3; ++mode) {
                    const auto profileIt = savedIt->find(audioNotchProfileName(mode));
                    if (profileIt == savedIt->end() || !profileIt->is_object()) { continue; }
                    const auto& saved = *profileIt;
                    auto filters = saved.find("filters");
                    if (filters != saved.end() && filters->is_array()) {
                        for (int filter = 0; filter < 2 && filter < static_cast<int>(filters->size()); ++filter) {
                            loadFilter((*filters)[filter], audioNotchProfiles[mode].filters[filter]);
                        }
                    }
                    else {
                        // Migrate the previous one-filter profile into Filter 1.
                        loadFilter(saved, audioNotchProfiles[mode].filters[0]);
                    }
                }
            }
        }
        config.release();
    }

    void saveAudioNotchSettings() {
        json saved = json::object();
        for (int mode = 0; mode < 3; ++mode) {
            json filters = json::array();
            for (int filter = 0; filter < 2; ++filter) {
                const auto& band = audioNotchProfiles[mode].filters[filter];
                filters.push_back({
                    { "enabled", band.enabled },
                    { "frequency", band.frequency },
                    { "bandwidth", band.bandwidth }
                });
            }
            saved[audioNotchProfileName(mode)] = { { "filters", std::move(filters) } };
        }
        config.acquire();
        config.conf[name]["audioNotch"] = std::move(saved);
        config.release(true);
    }

    static float audioNotchGuard(float width) {
        return std::max(10.0f, width * 0.25f);
    }
    static float minimumAudioNotchCenter(float width) {
        return width * 0.5f +
               std::max(40.0f, 2.0f * audioNotchGuard(width));
    }
    static float audioNotchStopbandLow(const AudioNotchBandProfile& band) {
        return std::max(0.0f, band.frequency - band.bandwidth * 0.5f);
    }
    float audioNotchMaximumEdgeFrequency() const {
        if (selectedDemod) {
            return static_cast<float>(selectedDemod->getIFSampleRate() * 0.5);
        }
        return 0.0f;
    }
    void setActiveAudioNotchEnabled(int filter, bool enabled) {
        if (selectedDemodID == RADIO_DEMOD_AM && selectedDemod) {
            selectedDemod->setAMNotchEnabled(filter, enabled);
        }
        else { audioEq.setNotchEnabled(filter, enabled); }
    }
    void setActiveAudioNotchFrequency(int filter, float frequencyHz) {
        if (selectedDemodID == RADIO_DEMOD_AM && selectedDemod) {
            selectedDemod->setAMNotchFrequency(filter, frequencyHz);
        }
        else { audioEq.setNotchFrequency(filter, frequencyHz); }
    }
    void setActiveAudioNotchBandwidth(int filter, float bandwidthHz) {
        if (selectedDemodID == RADIO_DEMOD_AM && selectedDemod) {
            selectedDemod->setAMNotchBandwidth(filter, bandwidthHz);
        }
        else { audioEq.setNotchBandwidth(filter, bandwidthHz); }
    }
    static float maximumAudioNotchCenter(float maximumEdgeFrequency, float width) {
        return std::max(minimumAudioNotchCenter(width),
                        maximumEdgeFrequency - width * 0.5f);
    }

    void applyAudioNotchProfile() {
        const int index = audioNotchProfileIndex();
        const bool modeAllowed = index >= 0;
        const bool isAM = selectedDemodID == RADIO_DEMOD_AM;
        if (!modeAllowed) {
            audioEq.setNotchModeAllowed(false);
            if (selectedDemod) { selectedDemod->setAMNotchModeAllowed(false); }
            notchDraggingFilter = -1;
            notchDragMode = 0;
            return;
        }

        const auto& profile = audioNotchProfiles[index];
        if (isAM) {
            audioEq.setNotchModeAllowed(false);
            selectedDemod->setAMNotchModeAllowed(true);
            for (int filter = 0; filter < 2; ++filter) {
                const auto& band = profile.filters[filter];
                selectedDemod->setAMNotchFrequency(filter, band.frequency);
                selectedDemod->setAMNotchBandwidth(filter, band.bandwidth);
                selectedDemod->setAMNotchEnabled(filter, band.enabled);
            }
            return;
        }

        if (selectedDemod) { selectedDemod->setAMNotchModeAllowed(false); }
        audioEq.setNotchModeAllowed(true);
        const float maximumEdgeFrequency = audioNotchMaximumEdgeFrequency();
        for (int filter = 0; filter < 2; ++filter) {
            const auto& band = profile.filters[filter];
            audioEq.setNotchMaximumEdgeFrequency(filter, maximumEdgeFrequency);
            setActiveAudioNotchFrequency(filter, band.frequency);
            setActiveAudioNotchBandwidth(filter, band.bandwidth);
            setActiveAudioNotchEnabled(filter, band.enabled);
        }
    }

    void updateAudioEqualizerMode() {
        bool allowed = selectedDemodID != RADIO_DEMOD_RAW;
#ifdef SDRPP_FULL_DSD
        allowed = allowed &&
                  selectedDemodID != RADIO_DEMOD_DSD &&
                  selectedDemodID != RADIO_DEMOD_OLDDSD;
#endif
        audioEq.setModeAllowed(allowed);
    }

    static double mapAudioNotchFrequencyToRF(const RadioModule* module,
                                                   double audioHz, int filter) {
        if (!module->vfo) { return 0.0; }
        const double dial = gui::waterfall.getCenterFrequency() + module->vfo->getOffset();
        if (module->selectedDemodID == RADIO_DEMOD_AM) {
            return (filter == 0) ? dial - audioHz : dial + audioHz;
        }
        if (module->selectedDemodID == RADIO_DEMOD_LSB) { return dial - audioHz; }
        return dial + audioHz;
    }
    static double mapRFToAudioNotchFrequency(const RadioModule* module,
                                              double rf, int filter) {
        const double dial = gui::waterfall.getCenterFrequency() + module->vfo->getOffset();
        if (module->selectedDemodID == RADIO_DEMOD_AM) {
            return (filter == 0) ? dial - rf : rf - dial;
        }
        if (module->selectedDemodID == RADIO_DEMOD_USB) { return rf - dial; }
        return dial - rf;
    }

    static void audioNotchFFTRedrawHandler(ImGui::WaterFall::FFTRedrawArgs args, void* ctx) {
        RadioModule* module = static_cast<RadioModule*>(ctx);
        const int mode = module->audioNotchProfileIndex();
        if (!module->enabled || !module->vfo || mode < 0) { return; }

        const auto& profile = module->audioNotchProfiles[mode];
        const ImU32 fillColors[2] = {
            IM_COL32(255, 45, 45, 48),
            IM_COL32(255, 165, 35, 48)
        };
        const ImU32 edgeColors[2] = {
            IM_COL32(255, 65, 65, 230),
            IM_COL32(255, 185, 55, 230)
        };

        for (int filter = 0; filter < 2; ++filter) {
            const auto& band = profile.filters[filter];
            if (!band.enabled) { continue; }

            const double lowAudio = audioNotchStopbandLow(band);
            const double highAudio = band.frequency + band.bandwidth * 0.5;
            const double lowRF = mapAudioNotchFrequencyToRF(module, lowAudio, filter);
            const double highRF = mapAudioNotchFrequencyToRF(module, highAudio, filter);
            const double leftRF = std::min(lowRF, highRF);
            const double rightRF = std::max(lowRF, highRF);
            if (rightRF < args.lowFreq || leftRF > args.highFreq) { continue; }

            const float leftX = static_cast<float>(args.min.x +
                (leftRF - args.lowFreq) * args.freqToPixelRatio);
            const float rightX = static_cast<float>(args.min.x +
                (rightRF - args.lowFreq) * args.freqToPixelRatio);
            const double centerRF = mapAudioNotchFrequencyToRF(module, band.frequency, filter);
            const float centerX = static_cast<float>(args.min.x +
                (centerRF - args.lowFreq) * args.freqToPixelRatio);
            const float clippedLeft = std::clamp(leftX, args.min.x, args.max.x);
            const float clippedRight = std::clamp(rightX, args.min.x, args.max.x);

            args.window->DrawList->AddRectFilled(
                ImVec2(clippedLeft, args.min.y),
                ImVec2(clippedRight, args.max.y), fillColors[filter]);
            args.window->DrawList->AddLine(
                ImVec2(clippedLeft, args.min.y), ImVec2(clippedLeft, args.max.y),
                edgeColors[filter], 2.0f);
            args.window->DrawList->AddLine(
                ImVec2(clippedRight, args.min.y), ImVec2(clippedRight, args.max.y),
                edgeColors[filter], 2.0f);
            args.window->DrawList->AddLine(
                ImVec2(centerX, args.min.y), ImVec2(centerX, args.max.y),
                edgeColors[filter], 2.0f);
        }
    }

    static constexpr int NOTCH_DRAG_NONE = 0;
    static constexpr int NOTCH_DRAG_CENTER = 1;
    static constexpr int NOTCH_DRAG_LOW_EDGE = 2;
    static constexpr int NOTCH_DRAG_HIGH_EDGE = 3;

    static void audioNotchInputHandler(ImGui::WaterFall::InputHandlerArgs args, void* ctx) {
        RadioModule* module = static_cast<RadioModule*>(ctx);
        const int mode = module->audioNotchProfileIndex();
        const ImVec2 mouse = ImGui::GetMousePos();
        const bool insideFFT =
            mouse.x >= args.fftRectMin.x && mouse.x <= args.fftRectMax.x &&
            mouse.y >= args.fftRectMin.y && mouse.y <= args.fftRectMax.y;

        if (!module->enabled || !module->vfo || mode < 0) {
            module->notchDraggingFilter = -1;
            module->notchDragMode = NOTCH_DRAG_NONE;
            return;
        }

        auto& profile = module->audioNotchProfiles[mode];
        if (module->notchDraggingFilter >= 0) {
            gui::waterfall.inputHandled = true;
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                module->notchDraggingFilter = -1;
                module->notchDragMode = NOTCH_DRAG_NONE;
                module->saveAudioNotchSettings();
                return;
            }
            if (!insideFFT) { return; }

            const int filter = module->notchDraggingFilter;
            if (filter >= 2 || !profile.filters[filter].enabled) {
                module->notchDraggingFilter = -1;
                module->notchDragMode = NOTCH_DRAG_NONE;
                return;
            }

            auto& band = profile.filters[filter];
            const double rf = args.lowFreq +
                (mouse.x - args.fftRectMin.x) * args.pixelToFreqRatio;
            const double audioHz = std::max(0.0,
                mapRFToAudioNotchFrequency(module, rf, filter));
            const float minimumWidth = 10.0f;
            const float maximumWidth = 500.0f;
            const float edgeLimit = module->audioNotchMaximumEdgeFrequency();

            if (module->notchDragMode == NOTCH_DRAG_CENTER) {
                band.frequency = std::clamp(
                    static_cast<float>(audioHz), minimumAudioNotchCenter(band.bandwidth),
                    maximumAudioNotchCenter(module->audioNotchMaximumEdgeFrequency(),
                                             band.bandwidth));
            }
            else if (module->notchDragMode == NOTCH_DRAG_LOW_EDGE) {
                const float fixedHigh = module->notchDragFixedEdge;
                const float low = std::clamp(static_cast<float>(audioHz),
                    std::max(0.0f, fixedHigh - maximumWidth),
                    std::max(0.0f, fixedHigh - minimumWidth));
                band.bandwidth = std::clamp(fixedHigh - low, minimumWidth, maximumWidth);
                band.frequency = fixedHigh - band.bandwidth * 0.5f;
            }
            else if (module->notchDragMode == NOTCH_DRAG_HIGH_EDGE) {
                const float fixedLow = module->notchDragFixedEdge;
                const float high = std::clamp(static_cast<float>(audioHz),
                    fixedLow + minimumWidth,
                    std::max(fixedLow + minimumWidth,
                             std::min(fixedLow + maximumWidth, edgeLimit)));
                band.bandwidth = std::clamp(high - fixedLow, minimumWidth, maximumWidth);
                band.frequency = fixedLow + band.bandwidth * 0.5f;
            }

            band.frequency = std::clamp(
                band.frequency, minimumAudioNotchCenter(band.bandwidth),
                maximumAudioNotchCenter(module->audioNotchMaximumEdgeFrequency(),
                                         band.bandwidth));
            module->setActiveAudioNotchFrequency(filter, band.frequency);
            module->setActiveAudioNotchBandwidth(filter, band.bandwidth);
            return;
        }

        if (!insideFFT) { return; }
        const bool mouseClicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);

        for (int filter = 0; filter < 2; ++filter) {
            const auto& band = profile.filters[filter];
            if (!band.enabled) { continue; }

            const double lowAudio = audioNotchStopbandLow(band);
            const double highAudio = band.frequency + band.bandwidth * 0.5;
            const double lowRF = mapAudioNotchFrequencyToRF(module, lowAudio, filter);
            const double highRF = mapAudioNotchFrequencyToRF(module, highAudio, filter);
            const double leftRF = std::min(lowRF, highRF);
            const double rightRF = std::max(lowRF, highRF);
            const float leftX = static_cast<float>(args.fftRectMin.x +
                (leftRF - args.lowFreq) * args.freqToPixelRatio);
            const float rightX = static_cast<float>(args.fftRectMin.x +
                (rightRF - args.lowFreq) * args.freqToPixelRatio);
            const double centerRF = mapAudioNotchFrequencyToRF(module, band.frequency, filter);
            const float centerX = static_cast<float>(args.fftRectMin.x +
                (centerRF - args.lowFreq) * args.freqToPixelRatio);

            if (mouse.x < leftX - 8.0f || mouse.x > rightX + 8.0f) { continue; }

            const float distanceLeft = std::fabs(mouse.x - leftX);
            const float distanceRight = std::fabs(mouse.x - rightX);
            const float barWidthPixels = std::fabs(rightX - leftX);
            const bool lowAudioEdgeOnLeft =
                (module->selectedDemodID == RADIO_DEMOD_AM)
                    ? (filter == 1)
                    : (module->selectedDemodID != RADIO_DEMOD_LSB);
            const bool nearLeftEdge = barWidthPixels > 16.0f && distanceLeft <= 8.0f;
            const bool nearRightEdge = barWidthPixels > 16.0f && distanceRight <= 8.0f;

            // Match the main VFO's horizontal-resize cursor on hover. Mark the
            // edge as handled so later VFO hit-testing cannot replace the cursor.
            if (!mouseClicked) {
                if (nearLeftEdge || nearRightEdge) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                    gui::waterfall.inputHandled = true;
                    return;
                }
                continue;
            }

            int dragMode = NOTCH_DRAG_CENTER;
            if (nearLeftEdge) {
                dragMode = lowAudioEdgeOnLeft
                    ? NOTCH_DRAG_LOW_EDGE : NOTCH_DRAG_HIGH_EDGE;
            }
            else if (nearRightEdge) {
                dragMode = lowAudioEdgeOnLeft
                    ? NOTCH_DRAG_HIGH_EDGE : NOTCH_DRAG_LOW_EDGE;
            }
            else if (mouse.x < leftX || mouse.x > rightX) {
                if (std::fabs(mouse.x - centerX) > 8.0f) { continue; }
            }

            module->notchDraggingFilter = filter;
            module->notchDragMode = dragMode;
            if (dragMode == NOTCH_DRAG_LOW_EDGE) {
                module->notchDragFixedEdge = band.frequency + band.bandwidth * 0.5f;
            }
            else if (dragMode == NOTCH_DRAG_HIGH_EDGE) {
                module->notchDragFixedEdge = audioNotchStopbandLow(band);
            }
            gui::waterfall.inputHandled = true;
            return;
        }
    }

    void drawAudioNotch() {
        const int profileIndex = audioNotchProfileIndex();
        const bool modeAllowed = profileIndex >= 0;
        const std::string treeLabel = "Audio Notch (2 filters)##audio_notch_" + name;
        if (!ImGui::TreeNode(treeLabel.c_str())) { return; }

        if (!modeAllowed) {
            ImGui::TextDisabled("Available only in AM, USB and LSB");
        }

        ImGui::BeginDisabled(!modeAllowed);
        if (modeAllowed) {
            auto& profile = audioNotchProfiles[profileIndex];
            bool changed = false;

            for (int filter = 0; filter < 2; ++filter) {
                auto& band = profile.filters[filter];
                ImGui::PushID(filter);
                ImGui::Separator();
                if (selectedDemodID == RADIO_DEMOD_AM) {
                    ImGui::Text("Filter %d: %s Sideband", filter + 1,
                                (filter == 0) ? "Lower" : "Upper");
                }
                else { ImGui::Text("Filter %d", filter + 1); }

                if (ImGui::Checkbox("Enable", &band.enabled)) {
                    setActiveAudioNotchEnabled(filter, band.enabled);
                    changed = true;
                }

                const float minFrequency = minimumAudioNotchCenter(band.bandwidth);
                const float maxFrequency = maximumAudioNotchCenter(
                    audioNotchMaximumEdgeFrequency(), band.bandwidth);
                const float oldFrequency = band.frequency;
                band.frequency = std::clamp(band.frequency, minFrequency, maxFrequency);
                if (band.frequency != oldFrequency) {
                    setActiveAudioNotchFrequency(filter, band.frequency);
                    changed = true;
                }

                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
                if (ImGui::SliderFloat("CF", &band.frequency, minFrequency,
                                       std::max(minFrequency + 1.0f, maxFrequency), "%.0f Hz")) {
                    setActiveAudioNotchFrequency(filter, band.frequency);
                    changed = true;
                }

                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
                if (ImGui::SliderFloat("Width", &band.bandwidth,
                                       10.0f, 500.0f, "%.0f Hz",
                                       ImGuiSliderFlags_Logarithmic)) {
                    band.frequency = std::clamp(
                        band.frequency, minimumAudioNotchCenter(band.bandwidth),
                        maximumAudioNotchCenter(audioNotchMaximumEdgeFrequency(),
                                                 band.bandwidth));
                    setActiveAudioNotchFrequency(filter, band.frequency);
                    setActiveAudioNotchBandwidth(filter, band.bandwidth);
                    changed = true;
                }
                ImGui::PopID();
            }

            ImGui::TextDisabled("Fixed depth target: -110 dB or better");
            if (changed) { saveAudioNotchSettings(); }
        }
        ImGui::EndDisabled();
        ImGui::TreePop();
    }

    void drawAudioEqualizer() {
        const std::string treeLabel = "Audio Equalizer (5 bands)##audio_eq_" + name;
        if (!ImGui::TreeNode(treeLabel.c_str())) { return; }

        bool changed = false;
        const std::string enableLabel = "Enable##audio_eq_enable_" + name;
        if (ImGui::Checkbox(enableLabel.c_str(), &audioEqSettings.enabled)) {
            changed = true;
        }
        ImGui::SameLine();
        const std::string resetLabel = "Reset##audio_eq_reset_" + name;
        if (ImGui::Button(resetLabel.c_str())) {
            audioEqSettings = radio::AudioEQSettings{};
            changed = true;
        }

        if (selectedDemodID == RADIO_DEMOD_RAW
#ifdef SDRPP_FULL_DSD
            || selectedDemodID == RADIO_DEMOD_DSD
            || selectedDemodID == RADIO_DEMOD_OLDDSD
#endif
        ) {
            ImGui::TextDisabled("EQ bypassed in RAW / DSD / oldDSD");
        }

        static const char* bandNames[] = { "Low", "Low-mid", "Mid", "High-mid", "High" };
        const float maxFrequency = std::max(40.0f,
            std::min(18000.0f, static_cast<float>(audioSampleRate) * 0.45f));

        for (std::size_t i = 0; i < audioEqSettings.bands.size(); ++i) {
            auto& band = audioEqSettings.bands[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::Separator();
            ImGui::Text("%s", bandNames[i]);
            ImGui::SameLine();
            if (ImGui::Checkbox("On", &band.enabled)) { changed = true; }
            if (ImGui::SliderFloat("Frequency", &band.frequency, 40.0f, maxFrequency,
                                   "%.0f Hz", ImGuiSliderFlags_Logarithmic)) {
                changed = true;
            }
            if (ImGui::SliderFloat("Gain", &band.gain, -12.0f, 12.0f, "%.1f dB")) {
                changed = true;
            }
            if (ImGui::SliderFloat("Q", &band.q, 0.3f, 5.0f, "%.2f")) {
                changed = true;
            }
            ImGui::PopID();
        }

        if (changed) {
            audioEq.setParameters(audioEqSettings);
            saveAudioEqualizerSettings();
        }
        ImGui::TreePop();
    }

    demod::Demodulator* instantiateDemod(DemodID id) {
        demod::Demodulator* demod = NULL;
        switch (id) {
            case DemodID::RADIO_DEMOD_NFM:  demod = new demod::NFM(); break;
            case DemodID::RADIO_DEMOD_WFM:  demod = new demod::WFM(); break;
            case DemodID::RADIO_DEMOD_AM:   demod = new demod::AM();  break;
            case DemodID::RADIO_DEMOD_DSB:  demod = new demod::DSB(); break;
            case DemodID::RADIO_DEMOD_USB:  demod = new demod::USB(); break;
            case DemodID::RADIO_DEMOD_CW:   demod = new demod::CW();  break;
            case DemodID::RADIO_DEMOD_LSB:  demod = new demod::LSB(); break;
            case DemodID::RADIO_DEMOD_RAW:  demod = new demod::RAW(); break;
            case DemodID::RADIO_DEMOD_CWR:  demod = new demod::CWR(); break;
#ifdef SDRPP_FULL_DSD
            case DemodID::RADIO_DEMOD_DSD:    demod = new demod::DSD(); break;
            case DemodID::RADIO_DEMOD_OLDDSD: demod = new demod::OldDSD(); break;
#endif
            default:                        demod = NULL; break;
        }
        if (!demod) { return NULL; }

        // Default config
        double bw = demod->getDefaultBandwidth();
        config.acquire();
        if (!config.conf[name].contains(demod->getName())) {
            config.conf[name][demod->getName()]["bandwidth"] = bw;
            config.conf[name][demod->getName()]["snapInterval"] = demod->getDefaultSnapInterval();
            config.conf[name][demod->getName()]["squelchLevel"] = MIN_SQUELCH;
            config.conf[name][demod->getName()]["squelchEnabled"] = false;
            config.release(true);
        }
        else {
            config.release();
        }
        bw = std::clamp<double>(bw, demod->getMinBandwidth(), demod->getMaxBandwidth());

        // Initialize
        demod->init(name, &config, ifChain.out, bw, stream.getSampleRate());

        return demod;
    }

    void selectDemodByID(DemodID id) {
        auto startTime = std::chrono::high_resolution_clock::now();
        demod::Demodulator* demod = instantiateDemod(id);
        if (!demod) {
            flog::error("Demodulator {0} not implemented", (int)id);
            return;
        }
        selectedDemodID = id;
        selectDemod(demod);

        // Save config
        config.acquire();
        config.conf[name]["selectedDemodId"] = id;
        config.release(true);
        auto endTime = std::chrono::high_resolution_clock::now();
        flog::warn("Demod switch took {0} us", (int64_t)((std::chrono::duration_cast<std::chrono::microseconds>(endTime - startTime)).count()));
    }

    void selectDemod(demod::Demodulator* demod) {
        // Stopcurrently selected demodulator and select new
        afChain.setInput(&dummyAudioStream, [=](dsp::stream<dsp::stereo_t>* out){ audioEq.setInput(out); });
        if (selectedDemod) {
            selectedDemod->stop();
            delete selectedDemod;
        }
        selectedDemod = demod;
        updateAudioEqualizerMode();
        audioEq.setNotchModeAllowed(false);
        selectedDemod->setAMNotchModeAllowed(false);
        notchDraggingFilter = -1;
        notchDragMode = NOTCH_DRAG_NONE;

        // Give the demodulator the most recent audio SR
        selectedDemod->AFSampRateChanged(audioSampleRate);

        // Set the demodulator's input
        selectedDemod->setInput(ifChain.out);

        // Set AF chain's input
        afChain.setInput(selectedDemod->getOutput(), [=](dsp::stream<dsp::stereo_t>* out){ audioEq.setInput(out); });

        // Load config
        bandwidth = selectedDemod->getDefaultBandwidth();
        minBandwidth = selectedDemod->getMinBandwidth();
        maxBandwidth = selectedDemod->getMaxBandwidth();
        bandwidthLocked = selectedDemod->getBandwidthLocked();
        snapInterval = selectedDemod->getDefaultSnapInterval();
        deempAllowed = selectedDemod->getDeempAllowed();
        deempId = deempModes.valueId((DeemphasisMode)selectedDemod->getDefaultDeemphasisMode());
        squelchModeId = squelchModes.valueId(SQUELCH_MODE_OFF);
        squelchLevel = MIN_SQUELCH;
        ctcssToneId = ctcssTones.valueId(dsp::noise_reduction::CTCSS_TONE_67Hz);
        highPass = false;

        postProcEnabled = selectedDemod->getPostProcEnabled();
        FMIFNRAllowed = selectedDemod->getFMIFNRAllowed();
        FMIFNREnabled = false;
        fmIFPresetId = ifnrPresets.valueId(IFNR_PRESET_VOICE);
        nbAllowed = selectedDemod->getNBAllowed();
        squelchAllowed = selectedDemod->getSquelchAllowed();
        highPassAllowed = selectedDemod->getHighPassAllowed();
        nbEnabled = false;
        nbLevel = 0.0f;
        double ifSamplerate = selectedDemod->getIFSampleRate();
        config.acquire();
        if (config.conf[name][selectedDemod->getName()].contains("bandwidth")) {
            bandwidth = config.conf[name][selectedDemod->getName()]["bandwidth"];
            bandwidth = std::clamp<double>(bandwidth, minBandwidth, maxBandwidth);
        }
        if (config.conf[name][selectedDemod->getName()].contains("snapInterval")) {
            snapInterval = config.conf[name][selectedDemod->getName()]["snapInterval"];
        }

        if (config.conf[name][selectedDemod->getName()].contains("squelchMode")) {
            std::string squelchModeStr = config.conf[name][selectedDemod->getName()]["squelchMode"];
            if (squelchModes.keyExists(squelchModeStr)) {
                squelchModeId = squelchModes.keyId(squelchModeStr);
            }
        }
        if (config.conf[name][selectedDemod->getName()].contains("squelchLevel")) {
            squelchLevel = config.conf[name][selectedDemod->getName()]["squelchLevel"];
        }
        if (config.conf[name][selectedDemod->getName()].contains("ctcssTone")) {
            int ctcssToneX10 = config.conf[name][selectedDemod->getName()]["ctcssTone"];
            if (ctcssTones.keyExists(ctcssToneX10)) {
                ctcssToneId = ctcssTones.keyId(ctcssToneX10);
            }
        }
        if (config.conf[name][selectedDemod->getName()].contains("highPass")) {
            highPass = config.conf[name][selectedDemod->getName()]["highPass"];
        }
        if (config.conf[name][selectedDemod->getName()].contains("deempMode")) {
            if (!config.conf[name][selectedDemod->getName()]["deempMode"].is_string()) {
                config.conf[name][selectedDemod->getName()]["deempMode"] = deempModes.key(deempId);
            }

            std::string deempOpt = config.conf[name][selectedDemod->getName()]["deempMode"];
            if (deempModes.keyExists(deempOpt)) {
                deempId = deempModes.keyId(deempOpt);
            }
        }
        if (config.conf[name][selectedDemod->getName()].contains("FMIFNREnabled")) {
            FMIFNREnabled = config.conf[name][selectedDemod->getName()]["FMIFNREnabled"];
        }
        if (config.conf[name][selectedDemod->getName()].contains("fmifnrPreset")) {
            std::string presetOpt = config.conf[name][selectedDemod->getName()]["fmifnrPreset"];
            if (ifnrPresets.keyExists(presetOpt)) {
                fmIFPresetId = ifnrPresets.keyId(presetOpt);
            }
        }
        if (config.conf[name][selectedDemod->getName()].contains("noiseBlankerEnabled")) {
            nbEnabled = config.conf[name][selectedDemod->getName()]["noiseBlankerEnabled"];
        }
        if (config.conf[name][selectedDemod->getName()].contains("noiseBlankerLevel")) {
            nbLevel = config.conf[name][selectedDemod->getName()]["noiseBlankerLevel"];
        }
        config.release();

        // Configure VFO
        if (vfo) {
            vfo->setBandwidthLimits(minBandwidth, maxBandwidth, selectedDemod->getBandwidthLocked());
            vfo->setReference(selectedDemod->getVFOReference());
            vfo->setSnapInterval(snapInterval);
            vfo->setSampleRate(ifSamplerate, bandwidth);
        }

        // Configure bandwidth. setBandwidth() also applies the active notch profile.
        setBandwidth(bandwidth);

        // Configure noise blanker
        nb.setRate(500.0 / ifSamplerate);
        setNBLevel(nbLevel);
        setNBEnabled(nbAllowed && nbEnabled);

        // Configure FM IF Noise Reduction
        setIFNRPreset((selectedDemodID == RADIO_DEMOD_NFM) ? ifnrPresets[fmIFPresetId] : IFNR_PRESET_BROADCAST);
        setFMIFNREnabled(FMIFNRAllowed ? FMIFNREnabled : false);

        // Configure squelch
        powerSquelch.setSamplerate(ifSamplerate);
        setSquelchMode(squelchAllowed ? squelchModes[squelchModeId] : SQUELCH_MODE_OFF);
        setSquelchLevel(squelchLevel);
        setCTCSSTone(ctcssTones[ctcssToneId]);

        // Configure AF chain
        if (postProcEnabled) {
            // Configure resampler
            afChain.stop();
            double afsr = selectedDemod->getAFSampleRate();
            ctcss.setSamplerate(afsr);
            afChain.enableBlock(&resamp, [=](dsp::stream<dsp::stereo_t>* out){ audioEq.setInput(out); });
            setAudioSampleRate(audioSampleRate);

            // Configure the HPF
            setHighPass(highPass && highPassAllowed);

            // Configure deemphasis
            setDeemphasisMode(deempModes[deempId]);
        }
        else {
            // Disable everything if post processing is disabled
            afChain.disableAllBlocks([=](dsp::stream<dsp::stereo_t>* out){ audioEq.setInput(out); });
        }

        // Start new demodulator
        selectedDemod->start();
    }


    void setBandwidth(double bw) {
        bw = std::clamp<double>(bw, minBandwidth, maxBandwidth);
        bandwidth = bw;
        if (!selectedDemod) { return; }
        vfo->setBandwidth(bandwidth);
        selectedDemod->setBandwidth(bandwidth);
        if (audioNotchProfileIndex() >= 0) { applyAudioNotchProfile(); }

        config.acquire();
        config.conf[name][selectedDemod->getName()]["bandwidth"] = bandwidth;
        config.release(true);
    }

    void setAudioSampleRate(double sr) {
        audioSampleRate = sr;
        audioEq.setSampleRate(static_cast<float>(audioSampleRate));
        if (!selectedDemod) { return; }
        selectedDemod->AFSampRateChanged(audioSampleRate);
        if (!postProcEnabled && vfo) {
            // If postproc is disabled, IF SR = AF SR
            minBandwidth = selectedDemod->getMinBandwidth();
            maxBandwidth = selectedDemod->getMaxBandwidth();
            bandwidth = selectedDemod->getIFSampleRate();
            vfo->setBandwidthLimits(minBandwidth, maxBandwidth, selectedDemod->getBandwidthLocked());
            vfo->setSampleRate(selectedDemod->getIFSampleRate(), bandwidth);
            return;
        }

        afChain.stop();

        // Configure resampler
        // Apply both rates once; selecting a mode used to design this filter
        // twice, first for the input rate and again for the unchanged output.
        resamp.setRates(selectedDemod->getAFSampleRate(), audioSampleRate);

        // Configure the HPF sample rate
        if (hpSampleRate != audioSampleRate) {
            auto previous = hpTaps;
            hpTaps = dsp::taps::highPass(300.0, 100.0, audioSampleRate);
            hpf.setTaps(hpTaps);
            dsp::taps::free(previous);
            hpSampleRate = audioSampleRate;
        }

        // Configure deemphasis sample rate
        deemp.setSamplerate(audioSampleRate);

        afChain.start();
    }

    void setHighPass(bool enabled) {
        // Update the state
        highPass = enabled;

        // Check if post-processing is enabled and that a demodulator is selected
        if (!postProcEnabled || !selectedDemod) { return; }

        // Set the state of the HPF in the AF chain
        afChain.setBlockEnabled(&hpf, enabled, [=](dsp::stream<dsp::stereo_t>* out){ audioEq.setInput(out); });

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["highPass"] = enabled;
        config.release(true);
    }

    void setDeemphasisMode(DeemphasisMode mode) {
        deempId = deempModes.valueId(mode);
        if (!postProcEnabled || !selectedDemod) { return; }
        bool deempEnabled = (mode != DEEMP_MODE_NONE);
        if (deempEnabled) { deemp.setTau(deempTaus[mode]); }
        afChain.setBlockEnabled(&deemp, deempEnabled, [=](dsp::stream<dsp::stereo_t>* out){ audioEq.setInput(out); });

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["deempMode"] = deempModes.key(deempId);
        config.release(true);
    }

    void setNBEnabled(bool enable) {
        nbEnabled = enable;
        if (!selectedDemod) { return; }
        ifChain.setBlockEnabled(&nb, nbEnabled, [=](dsp::stream<dsp::complex_t>* out){ selectedDemod->setInput(out); });

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["noiseBlankerEnabled"] = nbEnabled;
        config.release(true);
    }

    void setNBLevel(float level) {
        nbLevel = std::clamp<float>(level, MIN_NB, MAX_NB);
        nb.setLevel(nbLevel);
        if (!selectedDemod) { return; }

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["noiseBlankerLevel"] = nbLevel;
        config.release(true);
    }

    void setSquelchMode(SquelchMode mode) {
        squelchModeId = squelchModes.valueId(mode);
        if (!selectedDemod) { return; }

        // Disable all squelch blocks
        ifChain.disableBlock(&powerSquelch, [=](dsp::stream<dsp::complex_t>* out){ selectedDemod->setInput(out); });
        afChain.disableBlock(&ctcss, [=](dsp::stream<dsp::stereo_t>* out){ audioEq.setInput(out); });

        // Enable the block depending on the mode
        switch (mode) {
        case SQUELCH_MODE_OFF:
            break;

        case SQUELCH_MODE_POWER:
            // Enable the power squelch block
            ifChain.enableBlock(&powerSquelch, [=](dsp::stream<dsp::complex_t>* out){ selectedDemod->setInput(out); });
            break;

        case SQUELCH_MODE_SNR:
            // TODO
            break;

        case SQUELCH_MODE_CTCSS_MUTE:
            // Set the required tone and enable the CTCSS squelch block
            ctcss.setRequiredTone(ctcssTones[ctcssToneId]);
            afChain.enableBlock(&ctcss, [=](dsp::stream<dsp::stereo_t>* out){ audioEq.setInput(out); });
            break;

        case SQUELCH_MODE_CTCSS_DECODE:
            // Set the required tone to none and enable the CTCSS squelch block
            ctcss.setRequiredTone(dsp::noise_reduction::CTCSS_TONE_NONE);
            afChain.enableBlock(&ctcss, [=](dsp::stream<dsp::stereo_t>* out){ audioEq.setInput(out); });
            break;

        case SQUELCH_MODE_DCS_MUTE:
            // TODO
            break;

        case SQUELCH_MODE_DCS_DECODE:
            // TODO
            break;
        }

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["squelchMode"] = squelchModes.key(squelchModeId);
        config.release(true);
    }

    void setSquelchLevel(float level) {
        squelchLevel = std::clamp<float>(level, MIN_SQUELCH, MAX_SQUELCH);
        powerSquelch.setLevel(squelchLevel);
        if (!selectedDemod) { return; }

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["squelchLevel"] = squelchLevel;
        config.release(true);
    }

    void setCTCSSTone(dsp::noise_reduction::CTCSSTone tone) {
        // Check for an invalid value
        if (tone == dsp::noise_reduction::CTCSS_TONE_NONE) { return; }

        // If not in CTCSS mute mode, do nothing
        if (squelchModes[squelchModeId] != SQUELCH_MODE_CTCSS_MUTE) { return; }

        // Set the tone
        ctcssToneId = ctcssTones.valueId(tone);
        ctcss.setRequiredTone(tone);
        if (!selectedDemod) { return; }

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["ctcssTone"] = ctcssTones.key(ctcssToneId);
        config.release(true);
    }

    void setFMIFNREnabled(bool enabled) {
        FMIFNREnabled = enabled;
        if (!selectedDemod) { return; }
        ifChain.setBlockEnabled(&fmnr, FMIFNREnabled, [=](dsp::stream<dsp::complex_t>* out){ selectedDemod->setInput(out); });

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["FMIFNREnabled"] = FMIFNREnabled;
        config.release(true);
    }

    void setIFNRPreset(IFNRPreset preset) {
        // Don't save if in broadcast mode
        if (preset == IFNR_PRESET_BROADCAST) {
            if (!selectedDemod) { return; }
            fmnr.setBins(ifnrTaps[preset]);
            return;
        }

        fmIFPresetId = ifnrPresets.valueId(preset);
        if (!selectedDemod) { return; }
        fmnr.setBins(ifnrTaps[preset]);

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["fmifnrPreset"] = ifnrPresets.key(fmIFPresetId);
        config.release(true);
    }

    static void vfoUserChangedBandwidthHandler(double newBw, void* ctx) {
        RadioModule* _this = (RadioModule*)ctx;
        _this->setBandwidth(newBw);
    }

    static void sampleRateChangeHandler(float sampleRate, void* ctx) {
        RadioModule* _this = (RadioModule*)ctx;
        _this->setAudioSampleRate(sampleRate);
    }

    static void ifChainOutputChangeHandler(dsp::stream<dsp::complex_t>* output, void* ctx) {
        RadioModule* _this = (RadioModule*)ctx;
        if (!_this->selectedDemod) { return; }
        _this->selectedDemod->setInput(output);
    }

    static void moduleInterfaceHandler(int code, void* in, void* out, void* ctx) {
        RadioModule* _this = (RadioModule*)ctx;

        // AF chain injection commands don't require a selected demodulator.
        // Introduced in SDRPPBrown for baseband noise suppression.
        if (in) {
            switch (code) {
            case RADIO_IFACE_CMD_ADD_TO_AFCHAIN:
                _this->afChain.addBlock((dsp::Processor<dsp::stereo_t, dsp::stereo_t>*)in, false);
                return;
            case RADIO_IFACE_CMD_REMOVE_FROM_AFCHAIN:
                _this->afChain.removeBlock((dsp::Processor<dsp::stereo_t, dsp::stereo_t>*)in, [=](dsp::stream<dsp::stereo_t>* out) { _this->audioEq.setInput(out); });
                return;
            case RADIO_IFACE_CMD_ENABLE_IN_AFCHAIN:
                _this->afChain.setBlockEnabled((dsp::Processor<dsp::stereo_t, dsp::stereo_t>*)in, true, [=](dsp::stream<dsp::stereo_t>* out) { _this->audioEq.setInput(out); });
                return;
            case RADIO_IFACE_CMD_DISABLE_IN_AFCHAIN:
                _this->afChain.setBlockEnabled((dsp::Processor<dsp::stereo_t, dsp::stereo_t>*)in, false, [=](dsp::stream<dsp::stereo_t>* out) { _this->audioEq.setInput(out); });
                return;
            }
        }

        // If no demod is selected, reject the command
        if (!_this->selectedDemod) { return; }

        // Execute commands
        if (code == RADIO_IFACE_CMD_GET_MODE && out) {
            int* _out = (int*)out;
            *_out = _this->selectedDemodID;
        }
        else if (code == RADIO_IFACE_CMD_SET_MODE && in && _this->enabled) {
            int* _in = (int*)in;
            _this->selectDemodByID((DemodID)*_in);
        }
        else if (code == RADIO_IFACE_CMD_GET_BANDWIDTH && out) {
            float* _out = (float*)out;
            *_out = _this->bandwidth;
        }
        else if (code == RADIO_IFACE_CMD_SET_BANDWIDTH && in && _this->enabled) {
            float* _in = (float*)in;
            if (_this->bandwidthLocked) { return; }
            _this->setBandwidth(*_in);
        }
        else if (code == RADIO_IFACE_CMD_GET_SQUELCH_MODE && out) {
            SquelchMode* _out = (SquelchMode*)out;
            *_out = _this->squelchModes[_this->squelchModeId];
        }
        else if (code == RADIO_IFACE_CMD_SET_SQUELCH_MODE && in && _this->enabled) {
            SquelchMode* _in = (SquelchMode*)in;
            _this->setSquelchMode(*_in);
        }
        else if (code == RADIO_IFACE_CMD_GET_SQUELCH_LEVEL && out) {
            float* _out = (float*)out;
            *_out = _this->squelchLevel;
        }
        else if (code == RADIO_IFACE_CMD_SET_SQUELCH_LEVEL && in && _this->enabled) {
            float* _in = (float*)in;
            _this->setSquelchLevel(*_in);
        }
        else if (code == RADIO_IFACE_CMD_GET_CTCSS_TONE && out) {
            dsp::noise_reduction::CTCSSTone* _out = (dsp::noise_reduction::CTCSSTone*)out;
            *_out = _this->ctcssTones[_this->ctcssToneId];
        }
        else if (code == RADIO_IFACE_CMD_SET_CTCSS_TONE && in && _this->enabled) {
            dsp::noise_reduction::CTCSSTone* _in = (dsp::noise_reduction::CTCSSTone*)in;
            _this->setCTCSSTone(*_in);
        }
        else if (code == RADIO_IFACE_CMD_GET_HIGHPASS && out) {
            bool* _out = (bool*)out;
            *_out = _this->highPass;
        }
        else if (code == RADIO_IFACE_CMD_SET_HIGHPASS && in && _this->enabled) {
            bool* _in = (bool*)in;
            _this->setHighPass(*_in);
        }
        else {
            return;
        }

        // Success
        return;
    }

    // Handlers
    EventHandler<double> onUserChangedBandwidthHandler;
    EventHandler<ImGui::WaterFall::FFTRedrawArgs> notchFFTRedrawHandler;
    EventHandler<ImGui::WaterFall::InputHandlerArgs> notchInputHandler;
    EventHandler<float> srChangeHandler;
    EventHandler<dsp::stream<dsp::complex_t>*> ifChainOutputChanged;
    EventHandler<dsp::stream<dsp::stereo_t>*> afChainOutputChanged;

    VFOManager::VFO* vfo = NULL;

    // IF chain
    dsp::chain<dsp::complex_t> ifChain;
    dsp::noise_reduction::NoiseBlanker nb;
    dsp::noise_reduction::FMIF fmnr;
    dsp::noise_reduction::PowerSquelch powerSquelch;

    // Audio chain
    dsp::stream<dsp::stereo_t> dummyAudioStream;
    dsp::chain<dsp::stereo_t> afChain;
    dsp::noise_reduction::CTCSSSquelch ctcss;
    dsp::multirate::RationalResampler<dsp::stereo_t> resamp;
    dsp::tap<float> hpTaps;
    double hpSampleRate = 48000.0;
    dsp::filter::FIR<dsp::stereo_t, float> hpf;
    dsp::filter::Deemphasis<dsp::stereo_t> deemp;
    radio::AudioEqualizerProcessor audioEq;
    radio::AudioEQSettings audioEqSettings;
    std::array<AudioNotchProfile, 3> audioNotchProfiles {};
    int notchDraggingFilter = -1;
    int notchDragMode = NOTCH_DRAG_NONE;
    float notchDragFixedEdge = 0.0f;

    SinkManager::Stream stream;

    demod::Demodulator* selectedDemod = NULL;

    OptionList<std::string, DeemphasisMode> deempModes;
    OptionList<std::string, IFNRPreset> ifnrPresets;
    OptionList<std::string, SquelchMode> squelchModes;
    OptionList<int, dsp::noise_reduction::CTCSSTone> ctcssTones;

    double audioSampleRate = 48000.0;
    float minBandwidth;
    float maxBandwidth;
    float bandwidth;
    bool bandwidthLocked;
    int snapInterval;
    int selectedDemodID = 1;
    bool postProcEnabled;

    int squelchModeId = 0;
    float squelchLevel;
    int ctcssToneId = 0;
    bool squelchAllowed = false;

    bool highPass = false;
    bool highPassAllowed = false;

    int deempId = 0;
    bool deempAllowed;

    bool FMIFNRAllowed;
    bool FMIFNREnabled = false;
    int fmIFPresetId;

    bool nbAllowed;
    bool nbEnabled = false;
    float nbLevel = 10.0f;

    const double MIN_NB = 1.0;
    const double MAX_NB = 10.0;
    const double MIN_SQUELCH = -100.0;
    const double MAX_SQUELCH = 0.0;

    bool enabled = true;
};
