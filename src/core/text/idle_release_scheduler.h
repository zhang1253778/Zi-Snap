#pragma once

#include <QCoreApplication>
#include <QMetaObject>
#include <QThreadPool>
#include <QTimer>

#include <functional>
#include <memory>
#include <mutex>
#include <utility>

class IdleReleaseScheduler final
{
    struct State;

public:
    explicit IdleReleaseScheduler(int defaultTimeoutMs, std::function<void(quint64)> releaseIfIdle)
        : state_(std::make_shared<State>(qMax(0, defaultTimeoutMs), std::move(releaseIfIdle)))
    {}

    ~IdleReleaseScheduler()
    {
        std::function<void(quint64)> discarded;
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            state_->alive = false;
            ++state_->generation;
            discarded = std::move(state_->releaseIfIdle);
        }
    }

    IdleReleaseScheduler(const IdleReleaseScheduler&) = delete;
    IdleReleaseScheduler& operator=(const IdleReleaseScheduler&) = delete;

    class ActiveGuard final
    {
    public:
        explicit ActiveGuard(IdleReleaseScheduler& owner) : state_(owner.state_)
        {
            beginUse(*state_);
        }
        ~ActiveGuard()
        {
            if (state_) endUse(state_);
        }
        ActiveGuard(const ActiveGuard&) = delete;
        ActiveGuard& operator=(const ActiveGuard&) = delete;

    private:
        std::shared_ptr<State> state_;
    };

    void setTimeoutMs(int ms)
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->timeoutMs = qMax(0, ms);
    }

    int timeoutMs() const
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->timeoutMs;
    }

    void cancel()
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        ++state_->generation;
    }

    bool isIdleAt(quint64 expectedGeneration) const
    {
        return isIdleAtState(*state_, expectedGeneration);
    }

private:
    struct State
    {
        State(int timeout, std::function<void(quint64)> release)
            : timeoutMs(timeout), releaseIfIdle(std::move(release))
        {}

        mutable std::mutex mutex;
        quint64 generation = 0;
        int activeCount = 0;
        int timeoutMs = 0;
        bool alive = true;
        std::function<void(quint64)> releaseIfIdle;
    };

    static bool isIdleAtState(const State& state, quint64 expectedGeneration)
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        return state.alive && state.activeCount == 0 && state.generation == expectedGeneration;
    }

    static void beginUse(State& state)
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        ++state.activeCount;
        ++state.generation;
    }

    static void endUse(const std::shared_ptr<State>& state)
    {
        quint64 expectedGeneration = 0;
        int delayMs = 0;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->activeCount > 0) --state->activeCount;
            if (state->activeCount != 0 || !state->alive || state->timeoutMs <= 0 || !state->releaseIfIdle) {
                return;
            }
            expectedGeneration = ++state->generation;
            delayMs = state->timeoutMs;
        }

        auto* app = QCoreApplication::instance();
        if (!app || QCoreApplication::closingDown()) return;
        std::weak_ptr<State> weak(state);
        QMetaObject::invokeMethod(app, [weak, app, expectedGeneration, delayMs] {
            auto locked = weak.lock();
            if (!locked || QCoreApplication::closingDown() || !isIdleAtState(*locked, expectedGeneration)) return;
            QTimer::singleShot(delayMs, app, [weak, expectedGeneration] {
                auto timerLocked = weak.lock();
                if (!timerLocked || QCoreApplication::closingDown() || !isIdleAtState(*timerLocked, expectedGeneration)) return;
                QThreadPool::globalInstance()->start([weak, expectedGeneration] {
                    auto workerLocked = weak.lock();
                    if (!workerLocked || QCoreApplication::closingDown()) return;
                    std::function<void(quint64)> releaseFn;
                    {
                        std::lock_guard<std::mutex> lock(workerLocked->mutex);
                        if (!workerLocked->alive || workerLocked->activeCount != 0
                            || workerLocked->generation != expectedGeneration || !workerLocked->releaseIfIdle) {
                            return;
                        }
                        releaseFn = workerLocked->releaseIfIdle;
                    }
                    releaseFn(expectedGeneration);
                });
            });
        }, Qt::QueuedConnection);
    }

    std::shared_ptr<State> state_;
};
