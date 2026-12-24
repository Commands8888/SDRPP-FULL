#include <signal_path/spectrum_frame.h>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

namespace {
    void require(bool condition, const char* message) {
        if (!condition) {
            std::cerr << "FAILED: " << message << '\n';
            std::exit(1);
        }
    }

    void testPlacementAndInversion() {
        SpectrumFrame frame;
        frame.bins = { 1.0f, 2.0f, 3.0f };
        frame.spanHz = 300.0;
        placeSpectrumFrame(frame, 800.0, 100.0, 1000.0, false);
        require(std::fabs(frame.startHz - 700.0) < 1e-9, "display-domain placement");

        placeSpectrumFrame(frame, 800.0, 100.0, 1000.0, true);
        require(std::fabs(frame.startHz - 1000.0) < 1e-9, "inverted spectrum start");
        require(frame.bins.front() == 3.0f && frame.bins.back() == 1.0f, "inverted spectrum order");
    }

    void testExactMapping() {
        SpectrumFrame frame;
        frame.bins = { -90.0f, -70.0f, -50.0f, -30.0f };
        frame.startHz = 1000.0;
        frame.spanHz = 400.0;
        float out[4] = {};
        require(mapSpectrumFrame(frame, 1000.0, 400.0, out, 4), "exact map accepted");
        for (int i = 0; i < 4; ++i) {
            require(out[i] == frame.bins[(size_t)i], "exact map preserves bins");
        }
    }

    void testPeakReduction() {
        SpectrumFrame frame;
        frame.bins = { -90.0f, -40.0f, -80.0f, -20.0f };
        frame.startHz = 0.0;
        frame.spanHz = 400.0;
        float out[2] = {};
        require(mapSpectrumFrame(frame, 0.0, 400.0, out, 2), "reduced map accepted");
        require(out[0] == -40.0f && out[1] == -20.0f, "reduction keeps peak bins");
    }

    void testOverlapAndUncoveredBins() {
        SpectrumFrame frame;
        frame.bins = { -60.0f, -50.0f };
        frame.startHz = 100.0;
        frame.spanHz = 200.0;
        float out[4] = { 7.0f, 7.0f, 7.0f, 7.0f };
        require(mapSpectrumFrame(frame, 0.0, 400.0, out, 4), "half-overlap map accepted");
        require(out[0] == kUncoveredDb && out[1] == -60.0f
                && out[2] == -50.0f && out[3] == kUncoveredDb, "uncovered bins marked");
        float untouched[4] = { 1.0f, 2.0f, 3.0f, 4.0f };
        require(!mapSpectrumFrame(frame, -101.0, 400.0, untouched, 4), "poor overlap rejected");
        require(untouched[0] == 1.0f && untouched[3] == 4.0f, "rejected map leaves output untouched");
    }

    void testQueueBoundAndDueTime() {
        SpectrumQueue queue;
        const auto now = std::chrono::steady_clock::now();
        for (size_t i = 0; i < SpectrumQueue::kSlots + 6; ++i) {
            SpectrumFrame frame;
            frame.bins = { (float)i };
            frame.startHz = (double)i;
            frame.spanHz = 1.0;
            require(queue.push(std::move(frame)), "queue accepts frame");
        }
        require(queue.dropped() == 6, "full queue drops oldest frames");

        SpectrumFrame out;
        require(queue.pop(out, now), "oldest queued frame available");
        require(out.startHz == 6.0, "queue retained newest bounded window");

        SpectrumFrame future;
        future.bins = { 999.0f };
        future.startHz = 999.0;
        future.spanHz = 1.0;
        future.presentAt = now + std::chrono::seconds(1);
        require(queue.push(std::move(future)), "queue accepts delayed frame");
        while (queue.pop(out, now)) {}
        require(!queue.pop(out, now), "future frame is not exposed early");
        require(queue.pop(out, now + std::chrono::seconds(2)), "future frame becomes available");
        require(out.startHz == 999.0, "future frame order preserved");
    }
}

int main() {
    testPlacementAndInversion();
    testExactMapping();
    testPeakReduction();
    testOverlapAndUncoveredBins();
    testQueueBoundAndDueTime();
    std::cout << "SpectrumFrame tests passed\n";
    return 0;
}
