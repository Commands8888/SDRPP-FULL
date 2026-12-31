#include <utils/flog.h>
#include <module.h>
#include <gui/gui.h>
#include <gui/menus/source.h>
#include "rtl_sdr_tuning_policy.h"
#include <signal_path/signal_path.h>
#include <core.h>
#include <gui/style.h>
#include <config.h>
#include <gui/smgui.h>
#include <rtl-sdr.h>
#include "rtl_iq_buffer.h"

#ifdef __ANDROID__
#include <android_backend.h>
#endif

#define CONCAT(a, b) ((std::string(a) + b).c_str())

SDRPP_MOD_INFO{
    /* Name:            */ "rtl_sdr_source",
    /* Description:     */ "RTL-SDR source module for SDR++",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 0, 1, 0,
    /* Max instances    */ 1
};

ConfigManager config;

const double sampleRates[] = {
    250000,
    1024000,
    1536000,
    1792000,
    1920000,
    2048000,
    2160000,
    2400000,
    2560000,
    2880000,
    3200000
};

const char* sampleRatesTxt[] = {
    "250KHz",
    "1.024MHz",
    "1.536MHz",
    "1.792MHz",
    "1.92MHz",
    "2.048MHz",
    "2.16MHz",
    "2.4MHz",
    "2.56MHz",
    "2.88MHz",
    "3.2MHz"
};

const char* directSamplingModesTxt = "Disabled\0I branch\0Q branch\0";

class RTLSDRSourceModule : public ModuleManager::Instance {
public:
    RTLSDRSourceModule(std::string name) {
        this->name = name;

        serverMode = (bool)core::args["server"];

        sampleRate = sampleRates[0];

        handler.ctx = this;
        handler.selectHandler = menuSelected;
        handler.deselectHandler = menuDeselected;
        handler.menuHandler = menuHandler;
        handler.startHandler = start;
        handler.stopHandler = stop;
        handler.tuneHandler = tune;
        handler.stream = &stream;

        strcpy(dbTxt, "--");

        for (int i = 0; i < 11; i++) {
            sampleRateListTxt += sampleRatesTxt[i];
            sampleRateListTxt += '\0';
        }

        refresh();

        config.acquire();
        if (!config.conf["device"].is_string()) {
            selectedDevName = "";
            config.conf["device"] = "";
        }
        else {
            selectedDevName = config.conf["device"];
        }
        config.release(true);
        selectByName(selectedDevName);

        sigpath::sourceManager.registerSource("RTL-SDR", &handler);
    }

    ~RTLSDRSourceModule() {
        stop(this);
        sigpath::sourceManager.unregisterSource("RTL-SDR");
    }

    void postInit() {}

    void enable() {
        enabled = true;
    }

    void disable() {
        enabled = false;
    }

    bool isEnabled() {
        return enabled;
    }

    void refresh() {
        devNames.clear();
        devListTxt = "";

#ifndef __ANDROID__
        devCount = rtlsdr_get_device_count();
        char buf[1024];
        char venBuf[256];
        char prodBuf[256];
        char snBuf[256];
        for (int i = 0; i < devCount; i++) {
            // Gather device info
            const char* devName = rtlsdr_get_device_name(i);
            int snErr = rtlsdr_get_device_usb_strings(i, venBuf, prodBuf, snBuf);

            // Build name
            if (venBuf[0] && prodBuf[0]) {
                sprintf(buf, "%s %s [%s]##%d", venBuf, prodBuf, (!snErr && snBuf[0]) ? snBuf : "No Serial", i);
            }
            else {
                sprintf(buf, "%s [%s]##%d", devName, (!snErr && snBuf[0]) ? snBuf : "No Serial", i);
            }

            // Add device to list
            devNames.push_back(buf);
            devListTxt += buf;
            devListTxt += '\0';
        }
#else
        // Check for device connection
        devCount = 0;
        if (!backend::hasUsbDeviceAvailable(backend::RTL_SDR_VIDPIDS)) { return; }

        // Generate fake device info
        devCount = 1;
        std::string fakeName = "RTL-SDR Dongle USB";
        devNames.push_back(fakeName);
        devListTxt += fakeName;
        devListTxt += '\0';
#endif
    }

    void selectFirst() {
        if (devCount > 0) {
            selectById(0);
            return;
        }
        selectedDevName.clear();
        devId = 0;
        directSamplingMode = rtl_sdr_tuning_policy::DIRECT_SAMPLING_DISABLED;
    }

    void selectByName(std::string name) {
        for (int i = 0; i < devCount; i++) {
            if (name == devNames[i]) {
                selectById(i);
                return;
            }
        }
        selectFirst();
    }

    void selectById(int id) {
        selectedDevName = devNames[id];

#ifdef __ANDROID__
        backend::UsbDeviceLease usbHandle(backend::RTL_SDR_VIDPIDS);
        if (!usbHandle.valid()) {
            selectedDevName.clear();
            return;
        }
#endif
#ifndef __ANDROID__
        int oret = rtlsdr_open(&openDev, id);
#else
        int oret = rtlsdr_open_sys_dev(&openDev, usbHandle.fd());
#endif
        
        if (oret < 0) {
            selectedDevName = "";
            flog::error("Could not open RTL-SDR: {0}", oret);
            return;
        }

        gainList.clear();
        int gains[256];
        int n = rtlsdr_get_tuner_gains(openDev, gains);
        gainList = std::vector<int>(gains, gains + n);
        std::sort(gainList.begin(), gainList.end());

        bool configChanged = false;
        config.acquire();
        if (!config.conf["devices"].contains(selectedDevName)) {
            configChanged = true;
            config.conf["devices"][selectedDevName]["sampleRate"] = 2400000.0;
            // A newly discovered RTL dongle must start in tuner mode; never
            // inherit Direct Sampling from the previously selected device.
            config.conf["devices"][selectedDevName]["directSampling"] =
                rtl_sdr_tuning_policy::DIRECT_SAMPLING_DISABLED;
            config.conf["devices"][selectedDevName]["ppm"] = 0;
            config.conf["devices"][selectedDevName]["biasT"] = biasT;
            config.conf["devices"][selectedDevName]["offsetTuning"] = offsetTuning;
            config.conf["devices"][selectedDevName]["rtlAgc"] = rtlAgc;
            config.conf["devices"][selectedDevName]["tunerAgc"] = tunerAgc;
            config.conf["devices"][selectedDevName]["gain"] = gainId;
        }

        // Load config
        if (config.conf["devices"][selectedDevName].contains("sampleRate")) {
            int selectedSr = config.conf["devices"][selectedDevName]["sampleRate"];
            for (int i = 0; i < 11; i++) {
                if (sampleRates[i] == selectedSr) {
                    srId = i;
                    sampleRate = selectedSr;
                    break;
                }
            }
        }

        if (config.conf["devices"][selectedDevName].contains("directSampling")) {
            const auto& savedMode = config.conf["devices"][selectedDevName]["directSampling"];
            const int requestedMode = savedMode.is_number_integer()
                ? savedMode.get<int>()
                : rtl_sdr_tuning_policy::DIRECT_SAMPLING_DISABLED;
            directSamplingMode = rtl_sdr_tuning_policy::normalizeDirectSamplingMode(requestedMode);
            if (!savedMode.is_number_integer() || requestedMode != directSamplingMode) {
                config.conf["devices"][selectedDevName]["directSampling"] = directSamplingMode;
                configChanged = true;
            }
        }
        else {
            // Older per-device entries may predate this option. Do not carry
            // the previous dongle's Direct Sampling state into this device.
            directSamplingMode = rtl_sdr_tuning_policy::DIRECT_SAMPLING_DISABLED;
            config.conf["devices"][selectedDevName]["directSampling"] = directSamplingMode;
            configChanged = true;
        }

        if (config.conf["devices"][selectedDevName].contains("ppm")) {
            ppm = config.conf["devices"][selectedDevName]["ppm"];
        }

        if (config.conf["devices"][selectedDevName].contains("biasT")) {
            biasT = config.conf["devices"][selectedDevName]["biasT"];
        }

        if (config.conf["devices"][selectedDevName].contains("offsetTuning")) {
            offsetTuning = config.conf["devices"][selectedDevName]["offsetTuning"];
        }

        if (config.conf["devices"][selectedDevName].contains("rtlAgc")) {
            rtlAgc = config.conf["devices"][selectedDevName]["rtlAgc"];
        }

        if (config.conf["devices"][selectedDevName].contains("tunerAgc")) {
            tunerAgc = config.conf["devices"][selectedDevName]["tunerAgc"];
        }

        if (config.conf["devices"][selectedDevName].contains("gain")) {
            gainId = config.conf["devices"][selectedDevName]["gain"];
        }

        if (gainId >= gainList.size()) { gainId = gainList.size() - 1; }
        updateGainTxt();

        config.release(configChanged);

        rtlsdr_close(openDev);
    }

private:
#ifdef __ANDROID__
    void refreshAndroidSelection() {
        refresh();
        selectByName(selectedDevName);
        core::setInputSampleRate(sampleRate);
        lastAndroidUsbHotplugGeneration = backend::usbHotplugGeneration.load(std::memory_order_relaxed);
    }

    void refreshAndroidSelectionIfNeeded() {
        if (running) {
            return;
        }

        int generation = backend::usbHotplugGeneration.load(std::memory_order_relaxed);
        if (generation == lastAndroidUsbHotplugGeneration) {
            return;
        }

        refreshAndroidSelection();
    }
#endif

    std::string getBandwdithScaled(double bw) {
        char buf[1024];
        if (bw >= 1000000.0) {
            sprintf(buf, "%.1lfMHz", bw / 1000000.0);
        }
        else if (bw >= 1000.0) {
            sprintf(buf, "%.1lfKHz", bw / 1000.0);
        }
        else {
            sprintf(buf, "%.1lfHz", bw);
        }
        return std::string(buf);
    }

    bool applyDirectSamplingMode(int requestedMode, bool configureHardware) {
        const int mode = rtl_sdr_tuning_policy::normalizeDirectSamplingMode(requestedMode);

        if (configureHardware) {
            const int result = rtlsdr_set_direct_sampling(openDev, mode);
            if (result < 0) {
                flog::error("Could not set RTL-SDR Direct Sampling mode {0}: {1}", mode, result);
                return false;
            }

            const bool enableOffsetTuning =
                rtl_sdr_tuning_policy::offsetTuningEnabled(mode, offsetTuning);
            const int offsetResult = rtlsdr_set_offset_tuning(openDev, enableOffsetTuning);
            if (offsetResult < 0) {
                flog::warn("Could not set RTL-SDR Offset Tuning to {0}: {1}",
                           enableOffsetTuning, offsetResult);
            }

            // Re-enable tuner controls only after leaving direct ADC sampling.
            if (mode == rtl_sdr_tuning_policy::DIRECT_SAMPLING_DISABLED && running) {
                rtlsdr_set_agc_mode(openDev, rtlAgc);
                if (tunerAgc) {
                    rtlsdr_set_tuner_gain_mode(openDev, 0);
                }
                else {
                    rtlsdr_set_tuner_gain_mode(openDev, 1);
                    if (!gainList.empty() && gainId >= 0 && gainId < (int)gainList.size()) {
                        rtlsdr_set_tuner_gain(openDev, gainList[gainId]);
                    }
                }
            }
        }

        directSamplingMode = mode;
        sourcemenu::setOffsetModeLocked(rtl_sdr_tuning_policy::usesDirectSampling(mode));

        // A mode switch changes the RTL2832U signal path. Re-apply the current
        // hardware frequency after the driver has reconfigured the ADC/tuner.
        if (configureHardware && running) {
            tune(freq, this);
        }
        return true;
    }

    static void menuSelected(void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        core::setInputSampleRate(_this->sampleRate);
        sourcemenu::setOffsetModeLocked(
            rtl_sdr_tuning_policy::usesDirectSampling(_this->directSamplingMode));
        // Keep the selector open down to 0 Hz so VLF frequencies can be entered.
        // The usable reception range still depends on the connected RTL-SDR frontend.
        sigpath::sourceManager.setTuningLimits(0.0, 1750000000.0); // 0 Hz - 1.75 GHz
        flog::info("RTLSDRSourceModule '{0}': Menu Select!", _this->name);
    }

    static void menuDeselected(void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        sourcemenu::setOffsetModeLocked(false);
        sigpath::sourceManager.clearTuningLimits();
        flog::info("RTLSDRSourceModule '{0}': Menu Deselect!", _this->name);
    }

    static void start(void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        if (_this->running) { return; }
#ifdef __ANDROID__
        _this->refreshAndroidSelectionIfNeeded();
#endif
        if (_this->selectedDevName == "") {
            flog::error("No device selected");
            return;
        }

#ifndef __ANDROID__
        int oret = rtlsdr_open(&_this->openDev, _this->devId);
#else
        if (!_this->androidUsbHandle.acquire(backend::RTL_SDR_VIDPIDS)) {
            flog::error("Tried to start RTL-SDR source without a valid USB handle");
            return;
        }
        int oret = rtlsdr_open_sys_dev(&_this->openDev, _this->androidUsbHandle.fd());
#endif

        if (oret < 0) {
            flog::error("Could not open RTL-SDR");
#ifdef __ANDROID__
            _this->androidUsbHandle.reset();
#endif
            return;
        }

        flog::info("RTL-SDR Sample Rate: {0}", _this->sampleRate);

        rtlsdr_set_sample_rate(_this->openDev, _this->sampleRate);
        rtlsdr_set_freq_correction(_this->openDev, _this->ppm);
        if (!_this->applyDirectSamplingMode(_this->directSamplingMode, true)) {
            flog::error("RTL-SDR startup aborted because Direct Sampling could not be configured");
            // A previous application session may have left GPIO0 asserted.
            rtlsdr_set_bias_tee(_this->openDev, 0);
            rtlsdr_close(_this->openDev);
            _this->openDev = nullptr;
#ifdef __ANDROID__
            _this->androidUsbHandle.reset();
#endif
            return;
        }
        rtlsdr_set_center_freq(_this->openDev, _this->freq);
        rtlsdr_set_tuner_bandwidth(_this->openDev, 0);
        rtlsdr_set_bias_tee(_this->openDev, _this->biasT);
        rtlsdr_set_agc_mode(_this->openDev, _this->rtlAgc);
        if (!rtl_sdr_tuning_policy::usesDirectSampling(_this->directSamplingMode)) {
            if (_this->tunerAgc) {
                rtlsdr_set_tuner_gain_mode(_this->openDev, 0);
            }
            else {
                rtlsdr_set_tuner_gain_mode(_this->openDev, 1);
                if (!_this->gainList.empty() && _this->gainId >= 0 &&
                    _this->gainId < (int)_this->gainList.size()) {
                    rtlsdr_set_tuner_gain(_this->openDev, _this->gainList[_this->gainId]);
                }
            }
        }

        _this->asyncCount = (int)roundf(_this->sampleRate / (200 * 512)) * 512;

        _this->iqBuffer.start(&_this->stream, _this->asyncCount);
        _this->workerThread = std::thread(&RTLSDRSourceModule::worker, _this);

        _this->running = true;
        flog::info("RTLSDRSourceModule '{0}': Start!", _this->name);
    }

    static void stop(void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        if (!_this->running) { return; }
        _this->running = false;
        _this->stream.stopWriter();
        _this->iqBuffer.stop();
        rtlsdr_cancel_async(_this->openDev);
        if (_this->workerThread.joinable()) { _this->workerThread.join(); }
        _this->stream.clearWriteStop();
        // The upstream close path deinitializes the tuner/baseband but does
        // not clear GPIO0. Always remove Bias-T power before releasing USB;
        // keep biasT as the user's per-device preference for the next start.
        if (rtlsdr_set_bias_tee(_this->openDev, 0) < 0) {
            flog::warn("RTL-SDR: failed to disable Bias-T before closing the device");
        }
        rtlsdr_close(_this->openDev);
        if (auto dropped = _this->iqBuffer.droppedPackets()) {
            flog::warn("RTL-SDR: {0} IQ packets could not be processed in time", dropped);
        }
#ifdef __ANDROID__
        _this->androidUsbHandle.reset();
#endif
        flog::info("RTLSDRSourceModule '{0}': Stop!", _this->name);
    }

    static void tune(double freq, void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        if (_this->running) {
            uint32_t newFreq = freq;
            int i;
            for (i = 0; i < 10; i++) {
                rtlsdr_set_center_freq(_this->openDev, freq);
                if (rtlsdr_get_center_freq(_this->openDev) == newFreq) { break; }
            }
            if (i > 1) {
                flog::warn("RTL-SDR took {0} attempts to tune...", i);
            }
        }
        _this->freq = freq;
        flog::info("RTLSDRSourceModule '{0}': Tune: {1}!", _this->name, freq);
    }

    static void menuHandler(void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        sourcemenu::setOffsetModeLocked(
            rtl_sdr_tuning_policy::usesDirectSampling(_this->directSamplingMode));

#ifdef __ANDROID__
        _this->refreshAndroidSelectionIfNeeded();
#endif
        if (_this->running) { SmGui::BeginDisabled(); }
        SmGui::FillWidth();
        SmGui::ForceSync();
        if (SmGui::Combo(CONCAT("##_rtlsdr_dev_sel_", _this->name), &_this->devId, _this->devListTxt.c_str())) {
            _this->selectById(_this->devId);
            sourcemenu::setOffsetModeLocked(
                rtl_sdr_tuning_policy::usesDirectSampling(_this->directSamplingMode));
            core::setInputSampleRate(_this->sampleRate);
            if (_this->selectedDevName != "") {
                config.acquire();
                config.conf["device"] = _this->selectedDevName;
                config.release(true);
            }
        }

        if (SmGui::Combo(CONCAT("##_rtlsdr_sr_sel_", _this->name), &_this->srId, _this->sampleRateListTxt.c_str())) {
            _this->sampleRate = sampleRates[_this->srId];
            core::setInputSampleRate(_this->sampleRate);
            if (_this->selectedDevName != "") {
                config.acquire();
                config.conf["devices"][_this->selectedDevName]["sampleRate"] = _this->sampleRate;
                config.release(true);
            }
        }

        SmGui::SameLine();
        SmGui::FillWidth();
        SmGui::ForceSync();
        if (SmGui::Button(CONCAT("Refresh##_rtlsdr_refr_", _this->name)/*, ImVec2(refreshBtnWdith, 0)*/)) {
#ifdef __ANDROID__
            _this->refreshAndroidSelection();
#else
            _this->refresh();
            _this->selectByName(_this->selectedDevName);
            sourcemenu::setOffsetModeLocked(
                rtl_sdr_tuning_policy::usesDirectSampling(_this->directSamplingMode));
            core::setInputSampleRate(_this->sampleRate);
#endif
        }

        if (_this->running) { SmGui::EndDisabled(); }

        // Rest of rtlsdr config here
        SmGui::LeftLabel("Direct Sampling");
        SmGui::FillWidth();
        const int previousDirectSamplingMode = _this->directSamplingMode;
        if (SmGui::Combo(CONCAT("##_rtlsdr_ds_", _this->name), &_this->directSamplingMode, directSamplingModesTxt)) {
            const int requestedMode =
                rtl_sdr_tuning_policy::normalizeDirectSamplingMode(_this->directSamplingMode);
            if (!_this->applyDirectSamplingMode(requestedMode, _this->running)) {
                _this->directSamplingMode = previousDirectSamplingMode;
            }
            else if (_this->selectedDevName != "") {
                config.acquire();
                config.conf["devices"][_this->selectedDevName]["directSampling"] =
                    _this->directSamplingMode;
                config.release(true);
            }
        }

        SmGui::LeftLabel("PPM Correction");
        SmGui::FillWidth();
        if (SmGui::InputInt(CONCAT("##_rtlsdr_ppm_", _this->name), &_this->ppm, 1, 10)) {
            _this->ppm = std::clamp<int>(_this->ppm, -1000000, 1000000);
            if (_this->running) {
                rtlsdr_set_freq_correction(_this->openDev, _this->ppm);
            }
            if (_this->selectedDevName != "") {
                config.acquire();
                config.conf["devices"][_this->selectedDevName]["ppm"] = _this->ppm;
                config.release(true);
            }
        }

        if (_this->tunerAgc || _this->gainList.size() == 0) { SmGui::BeginDisabled(); }

        SmGui::LeftLabel("Gain");
        SmGui::FillWidth();
        SmGui::ForceSync();
        // TODO: FIND ANOTHER WAY
        if (_this->serverMode) {
            if (SmGui::SliderInt(CONCAT("##_rtlsdr_gain_", _this->name), &_this->gainId, 0, _this->gainList.size() - 1, SmGui::FMT_STR_NONE)) {
                _this->updateGainTxt();
                if (_this->running) {
                    rtlsdr_set_tuner_gain(_this->openDev, _this->gainList[_this->gainId]);
                }
                if (_this->selectedDevName != "") {
                    config.acquire();
                    config.conf["devices"][_this->selectedDevName]["gain"] = _this->gainId;
                    config.release(true);
                }
            }
        }
        else {
            if (ImGui::SliderInt(CONCAT("##_rtlsdr_gain_", _this->name), &_this->gainId, 0, _this->gainList.size() - 1, _this->dbTxt)) {
                _this->updateGainTxt();
                if (_this->running) {
                    rtlsdr_set_tuner_gain(_this->openDev, _this->gainList[_this->gainId]);
                }
                if (_this->selectedDevName != "") {
                    config.acquire();
                    config.conf["devices"][_this->selectedDevName]["gain"] = _this->gainId;
                    config.release(true);
                }
            }
        }

        
        if (_this->tunerAgc || _this->gainList.size() == 0) { SmGui::EndDisabled(); }

        const bool previousBiasT = _this->biasT;
        if (SmGui::Checkbox(CONCAT("Bias T##_rtlsdr_rtl_biast_", _this->name), &_this->biasT)) {
            if (_this->running
                && rtlsdr_set_bias_tee(_this->openDev, _this->biasT ? 1 : 0) < 0) {
                _this->biasT = previousBiasT;
                flog::warn("RTL-SDR: failed to change Bias-T state");
            }
            else if (_this->selectedDevName != "") {
                config.acquire();
                config.conf["devices"][_this->selectedDevName]["biasT"] = _this->biasT;
                config.release(true);
            }
        }

        const bool directSamplingActive =
            rtl_sdr_tuning_policy::usesDirectSampling(_this->directSamplingMode);
        if (directSamplingActive) { SmGui::BeginDisabled(); }
        if (SmGui::Checkbox(CONCAT("Offset Tuning##_rtlsdr_rtl_ofs_", _this->name), &_this->offsetTuning)) {
            if (_this->running) {
                const bool hardwareOffsetTuning =
                    rtl_sdr_tuning_policy::offsetTuningEnabled(
                        _this->directSamplingMode, _this->offsetTuning);
                rtlsdr_set_offset_tuning(_this->openDev, hardwareOffsetTuning);
            }
            if (_this->selectedDevName != "") {
                config.acquire();
                config.conf["devices"][_this->selectedDevName]["offsetTuning"] = _this->offsetTuning;
                config.release(true);
            }
        }
        if (directSamplingActive) { SmGui::EndDisabled(); }

        if (SmGui::Checkbox(CONCAT("RTL AGC##_rtlsdr_rtl_agc_", _this->name), &_this->rtlAgc)) {
            if (_this->running) {
                rtlsdr_set_agc_mode(_this->openDev, _this->rtlAgc);
            }
            if (_this->selectedDevName != "") {
                config.acquire();
                config.conf["devices"][_this->selectedDevName]["rtlAgc"] = _this->rtlAgc;
                config.release(true);
            }
        }

        SmGui::ForceSync();
        if (SmGui::Checkbox(CONCAT("Tuner AGC##_rtlsdr_tuner_agc_", _this->name), &_this->tunerAgc)) {
            if (_this->running) {
                if (_this->tunerAgc) {
                    rtlsdr_set_tuner_gain_mode(_this->openDev, 0);
                }
                else {
                    rtlsdr_set_tuner_gain_mode(_this->openDev, 1);
                    rtlsdr_set_tuner_gain(_this->openDev, _this->gainList[_this->gainId]);
                }
            }
            if (_this->selectedDevName != "") {
                config.acquire();
                config.conf["devices"][_this->selectedDevName]["tunerAgc"] = _this->tunerAgc;
                config.release(true);
            }
        }
    }

    void worker() {
        rtlsdr_reset_buffer(openDev);
        rtlsdr_read_async(openDev, asyncHandler, this, 0, asyncCount);
    }

    static void asyncHandler(unsigned char* buf, uint32_t len, void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        _this->iqBuffer.push(buf, len);
    }

    void updateGainTxt() {
        sprintf(dbTxt, "%.1f dB", (float)gainList[gainId] / 10.0f);
    }

    std::string name;
    rtlsdr_dev_t* openDev;
    bool enabled = true;
    dsp::stream<dsp::complex_t> stream;
    RTLSDRIQBuffer iqBuffer;
    double sampleRate;
    SourceManager::SourceHandler handler;
    bool running = false;
    double freq;
    std::string selectedDevName = "";
    int devId = 0;
    int srId = 0;
    int devCount = 0;
    std::thread workerThread;
    bool serverMode = false;

#ifdef __ANDROID__
    backend::UsbDeviceLease androidUsbHandle;
    int lastAndroidUsbHotplugGeneration = 0;
#endif

    int ppm = 0;

    bool biasT = false;

    int gainId = 0;
    std::vector<int> gainList;

    bool rtlAgc = false;
    bool tunerAgc = false;
    bool offsetTuning = false;

    int directSamplingMode = rtl_sdr_tuning_policy::DIRECT_SAMPLING_DISABLED;

    // Handler stuff
    int asyncCount = 0;

    char dbTxt[128];

    std::vector<std::string> devNames;
    std::string devListTxt;
    std::string sampleRateListTxt;
};

MOD_EXPORT void _INIT_() {
    json def = json({});
    def["devices"] = json({});
    def["device"] = 0;
    config.setPath(core::args["root"].s() + "/rtl_sdr_config.json");
    config.load(def);
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new RTLSDRSourceModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(ModuleManager::Instance* instance) {
    delete (RTLSDRSourceModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
