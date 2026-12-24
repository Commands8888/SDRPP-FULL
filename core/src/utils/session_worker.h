#pragma once

#include <condition_variable>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include <utils/flog.h>

// Serial worker with one replaceable waiting job. Active jobs own their
// captures and must observe their own cancellation; replacing a queued job
// never blocks the UI or module teardown.
class SessionWorker {
public:
    SessionWorker() {
        std::thread([state = m_state] { state->run(); }).detach();
    }

    ~SessionWorker() {
        std::function<void()> abandoned;
        {
            std::lock_guard<std::mutex> lock(m_state->mutex);
            m_state->stopping = true;
            abandoned.swap(m_state->next);
        }
        m_state->ready.notify_one();
    }

    SessionWorker(const SessionWorker&) = delete;
    SessionWorker& operator=(const SessionWorker&) = delete;

    void submit(std::function<void()> job) {
        {
            std::lock_guard<std::mutex> lock(m_state->mutex);
            if (m_state->stopping) { return; }
            m_state->next.swap(job);
        }
        m_state->ready.notify_one();
    }

    // Shutdown only: callers cancel active network I/O before waiting.
    void waitIdle() {
        std::unique_lock<std::mutex> lock(m_state->mutex);
        m_state->idle.wait(lock, [this] { return !m_state->active && !m_state->next; });
    }

private:
    struct State {
        void run() {
            for (;;) {
                std::function<void()> job;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    ready.wait(lock, [this] { return stopping || bool(next); });
                    if (stopping) { return; }
                    job.swap(next);
                    active = true;
                }

                try {
                    job();
                }
                catch (const std::exception& e) {
                    flog::error("Network session worker job failed: {0}", e.what());
                }
                catch (...) {
                    flog::error("Network session worker job failed with an unknown exception");
                }
                job = nullptr;

                {
                    std::lock_guard<std::mutex> lock(mutex);
                    active = false;
                }
                idle.notify_all();
            }
        }

        std::mutex mutex;
        std::condition_variable ready;
        std::condition_variable idle;
        std::function<void()> next;
        bool active = false;
        bool stopping = false;
    };

    const std::shared_ptr<State> m_state = std::make_shared<State>();
};
