#pragma once
#include "../block.h"
#include "../routing/stream_link.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <utility>
#include <atomic>
#include <functional>
#include <map>
#include <chrono>
#include <mutex>
#include <vector>

namespace dsp::buffer {
    template <class T>
    class Prebuffer : public block {
        using base_type = block;
        using Clock = std::chrono::steady_clock;

    public:
        Prebuffer() = default;
        Prebuffer(stream<T>* in) { init(in); }

        void init(stream<T>* in) {
            input = in;
            registerInput(input);
            registerOutput(&out);
            _block_init = true;
        }

        void setPrebufferMsec(int msec) {
            std::lock_guard lck(bufferMtx);
            prebufferMsec = std::max(0, msec);
            trimLocked();
            resizeRingLocked(maxBufferedSamplesLocked());
        }

        void setSampleRate(double sr) {
            std::lock_guard lck(bufferMtx);
            sampleRate = std::max(1.0, sr);
            clearLocked();
            resizeRingLocked(maxBufferedSamplesLocked());
        }

        void clear() {
            std::lock_guard lck(bufferMtx);
            clearLocked();
        }

        int getPercentFull() {
            std::lock_guard lck(bufferMtx);
            size_t target = targetSamplesLocked();
            if (target == 0) { return 100; }
            return (int)std::min<size_t>(100, (bufferedSamples * 100) / target);
        }

        size_t getBufferedSamples() {
            std::lock_guard lck(bufferMtx);
            return bufferedSamples;
        }

        int run() override {
            auto nextTick = Clock::now();

            while (!stopRequested.load()) {
                size_t target = 0;
                size_t slice = 0;
                size_t available = 0;
                bool primedNow = false;
                {
                    std::lock_guard lck(bufferMtx);
                    target = targetSamplesLocked();
                    slice = sliceSamplesLocked();
                    available = bufferedSamples;

                    if (target == 0) {
                        primed = available > 0;
                    }
                    else if (!primed && available >= target) {
                        primed = true;
                        nextTick = Clock::now();
                    }
                    primedNow = primed;
                }

                if (target == 0) {
                    int count = 0;
                    {
                        std::lock_guard lck(bufferMtx);
                        count = (int)popLocked(out.writeBuf, std::min(bufferedSamples, (size_t)STREAM_BUFFER_SIZE));
                    }
                    if (count > 0) {
                        if (!out.swap(count)) { return -1; }
                        continue;
                    }
                    if (waitForProducer(std::chrono::milliseconds(TICK_MS)) < 0) { return -1; }
                    continue;
                }

                if (!primedNow) {
                    if (waitForProducer(std::chrono::milliseconds(TICK_MS)) < 0) { return -1; }
                    continue;
                }

                auto now = Clock::now();
                if (now < nextTick) {
                    if (waitForProducer(std::chrono::duration_cast<std::chrono::milliseconds>(nextTick - now)) < 0) { return -1; }
                    continue;
                }

                int count = 0;
                double sampleRateSnapshot = 1.0;
                {
                    std::lock_guard lck(bufferMtx);
                    count = (int)popLocked(out.writeBuf, std::min({ bufferedSamples, slice, (size_t)STREAM_BUFFER_SIZE }));
                    sampleRateSnapshot = sampleRate;
                    if (bufferedSamples < slice) { primed = false; }
                }
                if (count <= 0) {
                    continue;
                }

                nextTick += sliceDuration(count, sampleRateSnapshot);
                if (!out.swap(count)) { return -1; }
            }

            return -1;
        }

        stream<T> out;

    private:
        void doStart() override {
            stopRequested = false;
            base_type::doStart();
        }

        void doStop() override {
            stopRequested = true;
            base_type::doStop();
            std::lock_guard lck(bufferMtx);
            stopRequested = false;
            clearLocked();
        }

        int waitForProducer(std::chrono::milliseconds timeout) {
            int count = input->read_for(timeout);
            if (count < 0) { return -1; }
            if (count > 0) {
                {
                    std::lock_guard lck(bufferMtx);
                    pushLocked(input->readBuf, (size_t)count);
                }
                input->flush();
            }
            return count;
        }

        static std::chrono::steady_clock::duration sliceDuration(size_t samples, double sampleRate) {
            return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(samples / sampleRate));
        }

        size_t targetSamplesLocked() const {
            return (size_t)((sampleRate * (double)prebufferMsec) / 1000.0);
        }

        size_t durationSamplesLocked(int msec) const {
            return std::max<size_t>(1, (size_t)((sampleRate * (double)msec) / 1000.0));
        }

        size_t sliceSamplesLocked() const {
            return durationSamplesLocked(TICK_MS);
        }

        size_t maxBufferedSamplesLocked() const {
            size_t target = targetSamplesLocked();
            size_t slice = sliceSamplesLocked();
            if (target == 0) {
                return std::max<size_t>(4096, slice * 4);
            }

            // Keep a bounded amount of backlog over the requested prebuffer.
            // The slack is expressed in time, not raw samples, so high-rate
            // streams do not silently reserve an extra quarter second.
            size_t burstSlack = std::max(durationSamplesLocked(MIN_SLACK_MS),
                std::min(target / 2, durationSamplesLocked(MAX_SLACK_MS)));
            return std::max<size_t>(slice * 8, target + burstSlack);
        }

        void clearLocked() {
            head = 0;
            bufferedSamples = 0;
            primed = false;
        }

        void resizeRingLocked(size_t capacity) {
            capacity = std::max<size_t>(1, capacity);
            if (ring.size() == capacity) { return; }

            std::vector<T> newRing(capacity);
            size_t copied = popLocked(newRing.data(), std::min(bufferedSamples, capacity), false);
            ring.swap(newRing);
            head = 0;
            bufferedSamples = copied;
        }

        void ensureCapacityLocked(size_t minCapacity) {
            if (ring.size() >= minCapacity) { return; }
            resizeRingLocked(minCapacity);
        }

        void dropOldestLocked(size_t count) {
            if (count >= bufferedSamples) {
                clearLocked();
                return;
            }
            head = (head + count) % ring.size();
            bufferedSamples -= count;
        }

        void trimLocked() {
            size_t maxBuffered = maxBufferedSamplesLocked();
            if (bufferedSamples > maxBuffered) {
                dropOldestLocked(bufferedSamples - maxBuffered);
            }
        }

        void pushLocked(const T* data, size_t count) {
            if (count == 0) { return; }

            size_t maxBuffered = maxBufferedSamplesLocked();
            if (count > maxBuffered) {
                data += count - maxBuffered;
                count = maxBuffered;
                clearLocked();
            }

            ensureCapacityLocked(std::max(maxBuffered, bufferedSamples + count));
            if (bufferedSamples + count > maxBuffered) {
                dropOldestLocked(bufferedSamples + count - maxBuffered);
            }

            size_t tail = (head + bufferedSamples) % ring.size();
            size_t first = std::min(count, ring.size() - tail);
            std::copy_n(data, first, ring.data() + tail);
            if (count > first) {
                std::copy_n(data + first, count - first, ring.data());
            }
            bufferedSamples += count;
        }

        size_t popLocked(T* outBuf, size_t count, bool consume = true) {
            if (count == 0 || bufferedSamples == 0 || ring.empty()) { return 0; }

            size_t actual = std::min(count, bufferedSamples);
            size_t first = std::min(actual, ring.size() - head);
            std::copy_n(ring.data() + head, first, outBuf);
            if (actual > first) {
                std::copy_n(ring.data(), actual - first, outBuf + first);
            }

            if (consume) {
                head = (head + actual) % ring.size();
                bufferedSamples -= actual;
                if (bufferedSamples == 0) { head = 0; }
            }
            return actual;
        }

        static constexpr int TICK_MS = 10;
        static constexpr int MIN_SLACK_MS = 40;
        static constexpr int MAX_SLACK_MS = 100;

        stream<T>* input = nullptr;
        int prebufferMsec = 100;
        double sampleRate = 1000000.0;
        std::atomic<bool> stopRequested{false};
        bool primed = false;

        std::vector<T> ring;
        size_t head = 0;
        size_t bufferedSamples = 0;
        std::mutex bufferMtx;
    };

    // A Prebuffer with a live bypass, feeding a StreamLink: `in` is routed
    // through the prebuffer when the target is nonzero, or straight into the
    // link when it is zero, so a zero-length prebuffer is a true live path
    // instead of a still-active buffering hop.
    //
    // Not thread-safe on its own: the caller serializes setPrebufferMsec()
    // against its own start()/stop() (see the KiwiSDR source's bufferModeMtx
    // and the SDR++ server client's pushedStateMtx). If `in` has a manual
    // writer that can sit blocked in swap(), the caller is responsible for
    // releasing it around a live mode switch (see the KiwiSDR source).
    template <class T>
    class PrebufferedLink {
        // Copies each output block while firing sample-indexed callbacks just
        // before the block containing the requested sample is published. The
        // sample counter is in the same stream domain whether the prebuffer is
        // active or bypassed, so callers can schedule seamless retunes without
        // depending on the internal ring-buffer implementation.
        class MarkerLink : public Sink<T> {
            using base_type = Sink<T>;
        public:
            void init(stream<T>* in, stream<T>* out) {
                _out = out;
                base_type::registerOutput(_out);
                base_type::init(in);
            }

            void scheduleMarker(uint64_t sampleIndex, std::function<void()> callback) {
                if (!callback) { return; }
                std::lock_guard lck(markerMtx);
                markers[sampleIndex].push_back(std::move(callback));
            }

            uint64_t samplesPublished() const { return samplesOut.load(std::memory_order_acquire); }

            void reset() {
                std::lock_guard lck(markerMtx);
                markers.clear();
                samplesOut.store(0, std::memory_order_release);
            }

            int run() override {
                const int count = this->_in->read();
                if (count < 0) { return -1; }

                const uint64_t blockStart = samplesOut.load(std::memory_order_acquire);
                const uint64_t blockEnd = blockStart + (uint64_t)count;
                std::vector<std::function<void()>> ready;
                {
                    std::lock_guard lck(markerMtx);
                    auto it = markers.begin();
                    while (it != markers.end() && it->first < blockEnd) {
                        for (auto& callback : it->second) { ready.push_back(std::move(callback)); }
                        it = markers.erase(it);
                    }
                }

                // A marker intentionally fires before its containing output
                // block, matching the existing VFO mute/offset transition
                // contract and avoiding partial-block state changes.
                for (auto& callback : ready) {
                    try { callback(); }
                    catch (...) { /* A marker must never terminate the DSP worker. */ }
                }

                std::memcpy(_out->writeBuf, this->_in->readBuf, (size_t)count * sizeof(T));
                this->_in->flush();
                if (!_out->swap(count)) { return -1; }
                samplesOut.store(blockEnd, std::memory_order_release);
                return count;
            }

        private:
            stream<T>* _out = nullptr;
            std::mutex markerMtx;
            std::map<uint64_t, std::vector<std::function<void()>>> markers;
            std::atomic<uint64_t> samplesOut{0};
        };

    public:
        void init(stream<T>* in, stream<T>* out) {
            input = in;
            output = out;
            prebuffer.init(in);
            link.init(in, out);
        }

        void setSampleRate(double sr) {
            sampleRate.store(std::max(1.0, sr), std::memory_order_release);
            prebuffer.setSampleRate(sr);
        }

        // Approximate the play-out instant of an absolute sample index using
        // the queued IQ backlog. This works in both prebuffer and bypass mode.
        std::chrono::steady_clock::time_point playoutTime(uint64_t sampleIndex) const {
            const uint64_t published = link.samplesPublished();
            const uint64_t pending = sampleIndex > published ? sampleIndex - published : 0;
            const double rate = sampleRate.load(std::memory_order_acquire);
            const auto delay = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>((double)pending / rate));
            return std::chrono::steady_clock::now() + delay;
        }

        bool prebuffering() const { return prebufferActive; }

        // Percent of the prebuffer target currently held, or -1 in bypass
        // mode (there is no buffer to fill).
        int getPercentFull() { return prebufferActive ? prebuffer.getPercentFull() : -1; }

        size_t bufferedSamples() { return prebufferActive ? prebuffer.getBufferedSamples() : 0; }

        // Schedule work against the absolute sample index in this stream's
        // session. The callback fires before the block that contains the
        // requested sample is published downstream.
        void scheduleMarker(uint64_t sampleIndex, std::function<void()> callback) {
            link.scheduleMarker(sampleIndex, std::move(callback));
        }

        // Discard data left on either side of a stopped segment and reset the
        // output sample domain. The caller must have stopped the segment and
        // stopped its writer first.
        void discardUnreadInput() {
            auto drain = [](stream<T>* target) {
                if (!target) { return; }
                while (target->read_for(std::chrono::milliseconds(0)) > 0) {
                    target->flush();
                }
            };
            drain(input);
            drain(output);
            if (prebufferActive) { prebuffer.clear(); }
            link.reset();
        }

        // Route through the prebuffer (msec > 0) or bypass it (msec == 0).
        // `chainLive` says whether the surrounding DSP chain is running, i.e.
        // whether the prebuffer worker must be started/stopped now or merely
        // re-plumbed for the next start().
        void setPrebufferMsec(int msec, bool resetBuffer, bool chainLive) {
            prebuffer.setPrebufferMsec(msec);
            if (msec > 0) {
                if (!prebufferActive) {
                    link.setInput(&prebuffer.out);
                    prebufferActive = true;
                }
                if (resetBuffer) { prebuffer.clear(); }
                if (chainLive) { prebuffer.start(); }
                return;
            }
            if (prebufferActive) {
                prebuffer.stop();
                link.setInput(input);
                prebufferActive = false;
            }
        }

        // Start/stop the whole segment (the prebuffer too when routed
        // through it). Both are idempotent, like the blocks they wrap.
        void start() {
            if (prebufferActive) { prebuffer.start(); }
            link.start();
        }

        void stop() {
            link.stop();
            prebuffer.stop();
        }

    private:
        stream<T>* input = nullptr;
        stream<T>* output = nullptr;
        Prebuffer<T> prebuffer;
        MarkerLink link;
        bool prebufferActive = false;
        std::atomic<double> sampleRate{1.0};
    };
}
