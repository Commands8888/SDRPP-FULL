#pragma once
#include "../dsp/buffer/frame_buffer.h"
#include "../dsp/buffer/reshaper.h"
#include "../dsp/multirate/power_decimator.h"
#include "../dsp/correction/dc_blocker.h"
#include "../dsp/chain.h"
#include "../dsp/routing/splitter.h"
#include "../dsp/channel/rx_vfo.h"
#include "../dsp/sink/handler_sink.h"
#include "../dsp/math/conjugate.h"
#include <fftw3.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include "spectrum_provider.h"
#include "spectrum_frame.h"
#include <utils/event.h>

class IQFrontEnd {
public:
    ~IQFrontEnd();

    enum FFTWindow {
        RECTANGULAR,
        HAMMING,
        HANN,
        BLACKMAN,
        NUTTALL,
        BLACKMAN_HARRIS4,
        BLACKMAN_HARRIS7
    };

    void init(dsp::stream<dsp::complex_t>* in, double sampleRate, bool buffering, int decimRatio, bool dcBlocking, int fftSize, double fftRate, FFTWindow fftWindow, float* (*acquireFFTBuffer)(void* ctx), void (*releaseFFTBuffer)(void* ctx), void* fftCtx);

    void setInput(dsp::stream<dsp::complex_t>* in);
    void setSampleRate(double sampleRate);
    void setSampleRate(double sampleRate, bool discardQueuedIq);
    inline double getSampleRate() { return _sampleRate / _decimRatio; }

    void setBuffering(bool enabled);
    void setDecimation(int ratio);
    void setInvertIQ(bool enabled);
    bool getInvertIQ() const { return _invertIQ; }
    void setDCBlocking(bool enabled);

    // A remote server may provide its own waterfall spectrum. The local FFT
    // branch is stopped while a provider is active and restored on removal.
    void setSpectrumProvider(SpectrumProvider* provider);
    SpectrumProvider* spectrumProvider() const { return _spectrumProvider; }
    bool pushSpectrum(SpectrumFrame&& frame) { return _spectrumQueue.push(std::move(frame)); }
    bool pushSpectrum(SpectrumFrame&& frame, const std::atomic<bool>& accepting) {
        return _spectrumQueue.push(std::move(frame), &accepting);
    }
    bool popSpectrum(SpectrumFrame& out, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) {
        return _spectrumQueue.pop(out, now);
    }
    uint64_t droppedSpectrumFrames() const { return _spectrumQueue.dropped(); }
    void setDisplaySpanOverride(double spanHz) { _displaySpan = spanHz; }
    double displaySpanOverride() const { return _displaySpan; }
    void setNarrowIQ(bool narrow, double offset = 0.0, double width = 0.0);
    bool isIQNarrow() const { return _narrowIQ; }
    double narrowIQOffset() const { return _narrowIQOffset; }
    double narrowIQWidth() const { return _narrowIQWidth; }
    Event<bool> onNarrowIQChanged;


    // Runtime insertion of external blocks (e.g. wideband noise reduction)
    // into the pre-processing chain, ahead of the FFT and all VFOs.
    void addPreprocessor(dsp::Processor<dsp::complex_t, dsp::complex_t>* processor, bool enabled);
    void removePreprocessor(dsp::Processor<dsp::complex_t, dsp::complex_t>* processor);
    void togglePreprocessor(dsp::Processor<dsp::complex_t, dsp::complex_t>* processor, bool enabled);

    void bindIQStream(dsp::stream<dsp::complex_t>* stream);
    void unbindIQStream(dsp::stream<dsp::complex_t>* stream);

    dsp::channel::RxVFO* addVFO(std::string name, double sampleRate, double bandwidth, double offset);
    void removeVFO(std::string name);
    bool routeVFOInput(const std::string& name, dsp::stream<dsp::complex_t>* input, double sampleRate);
    bool isVFORouted(const std::string& name) const { return routedVFOs.count(name) != 0; }

    void setFFTSize(int size);
    void setFFTRate(double rate);
    void setFFTWindow(FFTWindow fftWindow);
    void setExternalFFTMode(bool enabled);
    inline bool getExternalFFTMode() { return _externalFFTMode; }
    void pushExternalFFT(const float* data, int count);
    void flushInputBuffer();

    void start();
    void stop();

    double getEffectiveSamplerate();

protected:
    static void handler(dsp::complex_t* data, int count, void* ctx);
    void updateFFTPath(bool updateWaterfall = false, int newFFTSize = -1);
    void genFFTWindow(float* buf, int size);

    static inline double genDCBlockRate(double sampleRate) {
        return 50.0 / sampleRate;
    }

    static inline void genReshapeParams(double sampleRate, int size, double rate, int& skip, int& nzSampCount) {
        int fftInterval = round(sampleRate / rate);
        nzSampCount = std::min<int>(fftInterval, size);
        skip = fftInterval - nzSampCount;
    }

    // Input buffer
    dsp::buffer::SampleFrameBuffer<dsp::complex_t> inBuf;

    // Pre-processing chain
    dsp::multirate::PowerDecimator<dsp::complex_t> decim;
    dsp::math::Conjugate conjugate;
    dsp::correction::DCBlocker<dsp::complex_t> dcBlock;
    dsp::chain<dsp::complex_t> preproc;

    // Splitting
    dsp::routing::Splitter<dsp::complex_t> split;

    // FFT
    dsp::stream<dsp::complex_t> fftIn;
    dsp::buffer::Reshaper<dsp::complex_t> reshape;
    dsp::sink::Handler<dsp::complex_t> fftSink;

    // VFOs
    std::map<std::string, dsp::stream<dsp::complex_t>*> vfoStreams;
    std::map<std::string, dsp::channel::RxVFO*> vfos;
    std::map<std::string, double> routedVFOs;

    // Parameters
    double _sampleRate;
    double _decimRatio;
    int _fftSize;
    double _fftRate;
    FFTWindow _fftWindow;
    float* (*_acquireFFTBuffer)(void* ctx);
    void (*_releaseFFTBuffer)(void* ctx);
    void* _fftCtx;
    bool _externalFFTMode = false;
    bool _invertIQ = false;
    SpectrumProvider* _spectrumProvider = nullptr;
    SpectrumQueue _spectrumQueue;
    double _displaySpan = 0.0;
    bool _narrowIQ = false;
    double _narrowIQOffset = 0.0;
    double _narrowIQWidth = 0.0;
    bool _running = false;
    int _pendingFFTSize = -1;


    // Processing data
    int _nzFFTSize;
    float* fftWindowBuf;
    fftwf_complex *fftInBuf, *fftOutBuf;
    fftwf_plan fftwPlan;
    float* fftDbOut;

    double effectiveSr;

    bool _init = false;

};
