#include "iq_frontend.h"
#include <cstring>
#include <exception>
#include <memory>
#include <new>
#include <stdexcept>
#include <vector>
#include "../dsp/window/rectangular.h"
#include "../dsp/window/hamming.h"
#include "../dsp/window/hann.h"
#include "../dsp/window/blackman.h"
#include "../dsp/window/nuttall.h"
#include "../dsp/window/blackman_harris.h"
#include "../dsp/window/blackman_harris7.h"
#include <utils/flog.h>
#include <gui/gui.h>
#include <core.h>

namespace {
    // Stop a set of DSP blocks as one transaction. If a stop fails, or the
    // protected reconfiguration throws, already-stopped workers are restarted
    // in reverse order. A destructor never propagates a worker-start exception.
    class TempStopGroup {
    public:
        explicit TempStopGroup(std::vector<dsp::block*> blocks) : _blocks(std::move(blocks)) {
            try {
                for (; _stopped < _blocks.size(); ++_stopped) { _blocks[_stopped]->tempStop(); }
            }
            catch (...) {
                restartStopped();
                throw;
            }
        }

        ~TempStopGroup() { restartStopped(); }
        TempStopGroup(const TempStopGroup&) = delete;
        TempStopGroup& operator=(const TempStopGroup&) = delete;

    private:
        void restartStopped() noexcept {
            while (_stopped > 0) {
                --_stopped;
                try { _blocks[_stopped]->tempStart(); }
                catch (const std::exception& e) {
                    flog::error("Failed to restart a DSP block after remote reconfiguration: {0}", e.what());
                }
                catch (...) {
                    flog::error("Failed to restart a DSP block after remote reconfiguration");
                }
            }
        }

        std::vector<dsp::block*> _blocks;
        size_t _stopped = 0;
    };
}

IQFrontEnd::~IQFrontEnd() {
    if (!_init) { return; }
    stop();
    dsp::buffer::free(fftWindowBuf);
    fftwf_destroy_plan(fftwPlan);
    fftwf_free(fftInBuf);
    fftwf_free(fftOutBuf);
}

void IQFrontEnd::init(dsp::stream<dsp::complex_t>* in, double sampleRate, bool buffering, int decimRatio, bool dcBlocking, int fftSize, double fftRate, FFTWindow fftWindow, float* (*acquireFFTBuffer)(void* ctx), void (*releaseFFTBuffer)(void* ctx), void* fftCtx) {
    _sampleRate = sampleRate;
    _decimRatio = decimRatio;
    _fftSize = fftSize;
    _fftRate = fftRate;
    _fftWindow = fftWindow;
    _acquireFFTBuffer = acquireFFTBuffer;
    _releaseFFTBuffer = releaseFFTBuffer;
    _fftCtx = fftCtx;

    effectiveSr = _sampleRate / _decimRatio;

    inBuf.init(in);
    inBuf.bypass = !buffering;

    decim.init(NULL, _decimRatio);
    dcBlock.init(NULL, genDCBlockRate(effectiveSr));
    conjugate.init(NULL);

    preproc.init(&inBuf.out);
    preproc.addBlock(&decim, _decimRatio > 1);
    preproc.addBlock(&dcBlock, dcBlocking);
    preproc.addBlock(&conjugate, false); // TODO: Replace by parameter

    split.init(preproc.out);

    // TODO: Do something to avoid basically repeating this code twice
    int skip;
    genReshapeParams(effectiveSr, _fftSize, _fftRate, skip, _nzFFTSize);
    reshape.init(&fftIn, fftSize, skip);
    fftSink.init(&reshape.out, handler, this);

    fftWindowBuf = dsp::buffer::alloc<float>(_nzFFTSize);
    genFFTWindow(fftWindowBuf, _nzFFTSize);

    fftInBuf = (fftwf_complex*)fftwf_malloc(_fftSize * sizeof(fftwf_complex));
    fftOutBuf = (fftwf_complex*)fftwf_malloc(_fftSize * sizeof(fftwf_complex));
    fftwPlan = fftwf_plan_dft_1d(_fftSize, fftInBuf, fftOutBuf, FFTW_FORWARD, FFTW_ESTIMATE);

    // Clear the rest of the FFT input buffer
    dsp::buffer::clear(fftInBuf, _fftSize - _nzFFTSize, _nzFFTSize);

    split.bindStream(&fftIn);

    _init = true;
}

void IQFrontEnd::setInput(dsp::stream<dsp::complex_t>* in) {
    inBuf.setInput(in);
}

void IQFrontEnd::setSampleRate(double sampleRate) {
    setSampleRate(sampleRate, false);
}

void IQFrontEnd::setSampleRate(double sampleRate, bool discardQueuedIq) {
    if (!std::isfinite(sampleRate) || sampleRate <= 0.0) { return; }

    std::vector<dsp::block*> blocks;
    blocks.reserve(vfos.size() + (discardQueuedIq ? 8 : 1));
    if (discardQueuedIq) {
        // Stop consumers before producers; restart order is reversed by the
        // group. A queued-rate transition must not mix old IQ with new-rate IQ.
        for (auto& [name, vfo] : vfos) { blocks.push_back(vfo); }
        blocks.push_back(&fftSink);
        blocks.push_back(&reshape);
        blocks.push_back(&split);
        blocks.push_back(&conjugate);
        blocks.push_back(&dcBlock);
        blocks.push_back(&decim);
        blocks.push_back(&inBuf);
    }
    else {
        blocks.push_back(&dcBlock);
        for (auto& [name, vfo] : vfos) { blocks.push_back(vfo); }
    }
    TempStopGroup guard(std::move(blocks));

    if (discardQueuedIq) {
        inBuf.flush();
        inBuf.out.flush();
        fftIn.flush();
        for (const auto& [name, input] : vfoStreams) {
            if (!isVFORouted(name)) { input->flush(); }
        }
    }

    _sampleRate = sampleRate;
    effectiveSr = _sampleRate / _decimRatio;
    dcBlock.setRate(genDCBlockRate(effectiveSr));
    for (auto& [name, vfo] : vfos) {
        if (!isVFORouted(name)) { vfo->setInSamplerate(effectiveSr); }
    }

    updateFFTPath();
}

void IQFrontEnd::setBuffering(bool enabled) {
    inBuf.setBypass(!enabled);
}

void IQFrontEnd::setDecimation(int ratio) {
    if (ratio < 1) { return; }
    {
        TempStopGroup guard({ &decim });
        _decimRatio = ratio;
        if (_decimRatio > 1) { decim.setRatio(_decimRatio); }
        setSampleRate(_sampleRate, true);
    }

    preproc.setBlockEnabled(&decim, _decimRatio > 1, [=](dsp::stream<dsp::complex_t>* out){ split.setInput(out); });
    core::setInputSampleRate(_sampleRate);
}

void IQFrontEnd::setDCBlocking(bool enabled) {
    preproc.setBlockEnabled(&dcBlock, enabled, [=](dsp::stream<dsp::complex_t>* out){ split.setInput(out); });
}

void IQFrontEnd::setInvertIQ(bool enabled) {
    _invertIQ = enabled;
    preproc.setBlockEnabled(&conjugate, enabled, [=](dsp::stream<dsp::complex_t>* out){ split.setInput(out); });
}

void IQFrontEnd::addPreprocessor(dsp::Processor<dsp::complex_t, dsp::complex_t>* processor, bool enabled) {
    preproc.addBlock(processor, enabled);
    split.setInput(preproc.out);
}

void IQFrontEnd::removePreprocessor(dsp::Processor<dsp::complex_t, dsp::complex_t>* processor) {
    preproc.removeBlock(processor, [=](dsp::stream<dsp::complex_t>* out) { split.setInput(out); });
}

void IQFrontEnd::togglePreprocessor(dsp::Processor<dsp::complex_t, dsp::complex_t>* processor, bool enabled) {
    if (enabled) {
        preproc.enableBlock(processor, [=](dsp::stream<dsp::complex_t>* out) { split.setInput(out); });
    }
    else {
        preproc.disableBlock(processor, [=](dsp::stream<dsp::complex_t>* out) { split.setInput(out); });
    }
}

void IQFrontEnd::bindIQStream(dsp::stream<dsp::complex_t>* stream) {
    split.bindStream(stream);
}

void IQFrontEnd::unbindIQStream(dsp::stream<dsp::complex_t>* stream) {
    split.unbindStream(stream);
}

dsp::channel::RxVFO* IQFrontEnd::addVFO(std::string name, double sampleRate, double bandwidth, double offset) {
    if (vfos.find(name) != vfos.end()) {
        flog::error("[IQFrontEnd] Tried to add VFO with existing name.");
        return nullptr;
    }

    auto vfoIn = std::make_unique<dsp::stream<dsp::complex_t>>();
    auto vfo = std::make_unique<dsp::channel::RxVFO>(vfoIn.get(), effectiveSr, sampleRate, bandwidth, offset);

    // Keep ownership local until both maps, the splitter binding and worker
    // startup have succeeded. A failed allocation/start must not leave a
    // dangling VFO that the next radio start will try to run.
    vfoStreams[name] = vfoIn.get();
    try {
        vfos[name] = vfo.get();
    }
    catch (...) {
        vfoStreams.erase(name);
        throw;
    }

    bool bound = false;
    try {
        bindIQStream(vfoIn.get());
        bound = true;
        vfo->start();
    }
    catch (...) {
        if (bound) {
            try { unbindIQStream(vfoIn.get()); }
            catch (...) { flog::error("[IQFrontEnd] Failed to unbind VFO stream while unwinding addVFO()"); }
        }
        vfos.erase(name);
        vfoStreams.erase(name);
        throw;
    }

    dsp::channel::RxVFO* result = vfo.get();
    vfoIn.release();
    vfo.release();
    return result;
}

void IQFrontEnd::removeVFO(std::string name) {
    // Make sure that a VFO with that name exists
    if (vfos.find(name) == vfos.end()) {
        flog::error("[IQFrontEnd] Tried to remove a VFO that doesn't exist.");
        return;
    }

    // Remove the VFO and stream from registry
    dsp::stream<dsp::complex_t>* vfoIn = vfoStreams[name];
    dsp::channel::RxVFO* vfo = vfos[name];

    // Stop the VFO
    vfo->stop();

    if (routedVFOs.erase(name) == 0) { unbindIQStream(vfoIn); }
    vfoStreams.erase(name);
    vfos.erase(name);

    // Delete the VFO and its input stream
    delete vfo;
    delete vfoIn;
}

void IQFrontEnd::setSpectrumProvider(SpectrumProvider* provider) {
    if (provider == _spectrumProvider) { return; }

    const bool wasLocal = (_spectrumProvider == nullptr);
    if (provider && wasLocal) {
        // Stop the FFT consumer before its producer, then detach the branch.
        fftSink.stop();
        reshape.stop();
        split.unbindStream(&fftIn);
        fftIn.flush();
    }
    else if (!provider && !wasLocal) {
        SpectrumProvider* previous = _spectrumProvider;
        _spectrumProvider = nullptr;
        try {
            updateFFTPath(true, _pendingFFTSize);
            split.bindStream(&fftIn);
        }
        catch (...) {
            _spectrumProvider = previous;
            throw;
        }
        _pendingFFTSize = -1;
        if (_running) {
            reshape.start();
            fftSink.start();
        }
    }

    _spectrumProvider = provider;
    _spectrumQueue.clear();
}

void IQFrontEnd::setNarrowIQ(bool narrow, double offset, double width) {
    _narrowIQOffset = narrow ? offset : 0.0;
    _narrowIQWidth = narrow ? width : 0.0;
    if (narrow == _narrowIQ) { return; }
    _narrowIQ = narrow;
    onNarrowIQChanged.emit(narrow);
}

bool IQFrontEnd::routeVFOInput(const std::string& name, dsp::stream<dsp::complex_t>* input, double sampleRate) {
    auto it = vfos.find(name);
    if (it == vfos.end()) { return false; }

    dsp::channel::RxVFO* vfo = it->second;
    dsp::stream<dsp::complex_t>* ownInput = vfoStreams[name];
    const bool routed = isVFORouted(name);

    if (input) {
        // Detach the normal splitter branch before replacing the VFO input:
        // an unconsumed branch would otherwise back-pressure the splitter.
        if (!routed) { unbindIQStream(ownInput); }
        vfo->setInput(input);
        vfo->setInSamplerate(sampleRate);
        routedVFOs[name] = sampleRate;
    }
    else {
        if (!routed) { return true; }
        vfo->setInput(ownInput);
        vfo->setInSamplerate(effectiveSr);
        routedVFOs.erase(name);
        bindIQStream(ownInput);
    }
    return true;
}

void IQFrontEnd::setFFTSize(int size) {
    if (size <= 0) { return; }
    updateFFTPath(true, size);
}

void IQFrontEnd::setFFTRate(double rate) {
    _fftRate = rate;
    updateFFTPath();
}

void IQFrontEnd::setFFTWindow(FFTWindow fftWindow) {
    _fftWindow = fftWindow;
    updateFFTPath();
}

void IQFrontEnd::flushInputBuffer() {
    inBuf.flush();
}

void IQFrontEnd::start() {
    _running = true;
    // Start input buffer
    inBuf.start();

    // Start pre-proc chain (automatically start all bound blocks)
    preproc.start();

    // Start IQ splitter
    split.start();

    // Start all VFOs
    for (auto& [name, vfo] : vfos) {
        vfo->start();
    }

    // Start local FFT only when no remote server spectrum is active.
    if (!_spectrumProvider) {
        reshape.start();
        fftSink.start();
    }
}

void IQFrontEnd::stop() {
    _running = false;
    // Stop input buffer
    inBuf.stop();

    // Stop pre-proc chain (automatically start all bound blocks)
    preproc.stop();

    // Stop IQ splitter
    split.stop();

    // Stop all VFOs
    for (auto& [name, vfo] : vfos) {
        vfo->stop();
    }

    // Stop FFT chain
    reshape.stop();
    fftSink.stop();
}

double IQFrontEnd::getEffectiveSamplerate() {
    return effectiveSr;
}
void IQFrontEnd::setExternalFFTMode(bool enabled) {
    _externalFFTMode = enabled;
}

void IQFrontEnd::pushExternalFFT(const float* data, int count) {
    if (!_externalFFTMode || !data || count <= 0) { return; }

    float* fftBuf = _acquireFFTBuffer(_fftCtx);
    if (fftBuf) {
        if (count == _fftSize) {
            memcpy(fftBuf, data, _fftSize * sizeof(float));
        }
        else {
            for (int i = 0; i < _fftSize; i++) {
                int srcIdx = (int)(((int64_t)i * count) / _fftSize);
                if (srcIdx >= count) { srcIdx = count - 1; }
                fftBuf[i] = data[srcIdx];
            }
        }
    }
    _releaseFFTBuffer(_fftCtx);
}

void IQFrontEnd::handler(dsp::complex_t* data, int count, void* ctx) {
    IQFrontEnd* _this = (IQFrontEnd*)ctx;
    if (_this->_externalFFTMode) { return; }
    
    // Apply window
    volk_32fc_32f_multiply_32fc((lv_32fc_t*)_this->fftInBuf, (lv_32fc_t*)data, _this->fftWindowBuf, _this->_nzFFTSize);

    // Execute FFT
    fftwf_execute(_this->fftwPlan);

    // Aquire buffer
    float* fftBuf = _this->_acquireFFTBuffer(_this->_fftCtx);

    // Convert the complex output of the FFT to dB amplitude. The window is
    // normalized to unity coherent gain, so no 1/N normalization here.
    if (fftBuf) {
        volk_32fc_s32f_power_spectrum_32f(fftBuf, (lv_32fc_t*)_this->fftOutBuf, 1.0f, _this->_fftSize);
    }

    // Release buffer
    _this->_releaseFFTBuffer(_this->_fftCtx);
}

void IQFrontEnd::genFFTWindow(float* buf, int size) {
    double sum = 0.0;
    for (int i = 0; i < size; i++) {
        double w = 1.0;
        switch (_fftWindow) {
            case FFTWindow::RECTANGULAR:      w = dsp::window::rectangular(i, size); break;
            case FFTWindow::HAMMING:          w = dsp::window::hamming(i, size); break;
            case FFTWindow::HANN:             w = dsp::window::hann(i, size); break;
            case FFTWindow::BLACKMAN:         w = dsp::window::blackman(i, size); break;
            case FFTWindow::NUTTALL:          w = dsp::window::nuttall(i, size); break;
            case FFTWindow::BLACKMAN_HARRIS4: w = dsp::window::blackmanHarris(i, size); break;
            case FFTWindow::BLACKMAN_HARRIS7: w = dsp::window::blackmanHarris7(i, size); break;
        }
        buf[i] = w;
        sum += w;
    }

    // Normalize to unity coherent gain (window sum = 1): a coherent sinusoid
    // then reads its true dBFS amplitude with any window and any FFT zero
    // padding. The (-1)^n factor rotating DC to the center of the FFT output
    // is folded into the window.
    float scale = (sum > 0.0) ? (float)(1.0 / sum) : 1.0f;
    for (int i = 0; i < size; i++) {
        buf[i] *= (i % 2) ? -scale : scale;
    }
}

void IQFrontEnd::updateFFTPath(bool updateWaterfall, int newFFTSize) {
    // A server spectrum provider owns the display. Defer local FFT geometry
    // changes until the provider is removed, so local DSP settings cannot
    // invalidate the server waterfall buffer while it is in use.
    if (_spectrumProvider) {
        if (newFFTSize > 0) { _pendingFFTSize = newFFTSize; }
        return;
    }

    const int targetFFTSize = (newFFTSize > 0) ? newFFTSize : _fftSize;
    if (targetFFTSize <= 0) { return; }

    int skip = 0;
    int nzFFTSize = 0;
    genReshapeParams(effectiveSr, targetFFTSize, _fftRate, skip, nzFFTSize);

    // Allocate the complete replacement before releasing the currently
    // working FFT resources. On allocation or planner failure the old plan,
    // buffers and waterfall geometry remain intact.
    float* newWindow = dsp::buffer::alloc<float>(nzFFTSize);
    fftwf_complex* newIn = nullptr;
    fftwf_complex* newOut = nullptr;
    fftwf_plan newPlan = nullptr;
    try {
        genFFTWindow(newWindow, nzFFTSize);
        newIn = (fftwf_complex*)fftwf_malloc(targetFFTSize * sizeof(fftwf_complex));
        newOut = (fftwf_complex*)fftwf_malloc(targetFFTSize * sizeof(fftwf_complex));
        if (!newIn || !newOut) { throw std::bad_alloc(); }
        newPlan = fftwf_plan_dft_1d(targetFFTSize, newIn, newOut, FFTW_FORWARD, FFTW_ESTIMATE);
        if (!newPlan) { throw std::runtime_error("FFTW plan creation failed"); }
        dsp::buffer::clear(newIn, targetFFTSize - nzFFTSize, nzFFTSize);

        // fftSink consumes reshape.out, so stop it before stopping reshape;
        // TempStopGroup restarts in reverse order and survives exceptions.
        TempStopGroup guard({ &fftSink, &reshape });
        reshape.setKeep(nzFFTSize);
        reshape.setSkip(skip);

        float* oldWindow = fftWindowBuf;
        fftwf_complex* oldIn = fftInBuf;
        fftwf_complex* oldOut = fftOutBuf;
        fftwf_plan oldPlan = fftwPlan;

        fftWindowBuf = newWindow;
        fftInBuf = newIn;
        fftOutBuf = newOut;
        fftwPlan = newPlan;
        _fftSize = targetFFTSize;
        _nzFFTSize = nzFFTSize;

        newWindow = nullptr;
        newIn = nullptr;
        newOut = nullptr;
        newPlan = nullptr;

        dsp::buffer::free(oldWindow);
        fftwf_destroy_plan(oldPlan);
        fftwf_free(oldIn);
        fftwf_free(oldOut);

        if (updateWaterfall) { gui::waterfall.setRawFFTSize(_fftSize); }
    }
    catch (...) {
        if (newWindow) { dsp::buffer::free(newWindow); }
        if (newPlan) { fftwf_destroy_plan(newPlan); }
        if (newIn) { fftwf_free(newIn); }
        if (newOut) { fftwf_free(newOut); }
        throw;
    }
}
