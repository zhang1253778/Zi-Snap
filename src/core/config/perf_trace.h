#pragma once

#include <QByteArray>
#include <QCoreApplication>
#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QString>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>

#ifdef Q_OS_MACOS
#include <time.h>
#endif

namespace PerfTrace {

enum class TriggerSource : std::uint8_t
{
    Unknown = 0,
    GlobalHotkey = 1,
    PerfCommand = 2,
    TrayMenu = 3,
    DockMenu = 4,
    SettingsUi = 5,
    Other = 6,
};

inline const char* triggerSourceName(TriggerSource source) noexcept
{
    switch (source) {
    case TriggerSource::GlobalHotkey: return "global_hotkey";
    case TriggerSource::PerfCommand: return "perf_cmd";
    case TriggerSource::TrayMenu: return "tray_menu";
    case TriggerSource::DockMenu: return "dock_menu";
    case TriggerSource::SettingsUi: return "settings_ui";
    case TriggerSource::Other: return "other";
    case TriggerSource::Unknown: break;
    }
    return "unknown";
}

inline std::uint64_t monotonicNs() noexcept
{
#ifdef Q_OS_MACOS
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
#endif
}

struct State
{
    std::once_flag initFlag;
    std::atomic<bool> active{false};
    QString logPath;
    QMutex mutex;
    QFile file;
    std::atomic<std::uint64_t> activeCaptureRequest{0};
    std::atomic<std::uint64_t> pendingTriggerNs{0};
    std::atomic<std::uint8_t> pendingTriggerSource{0};

    static State& instance()
    {
        static State s;
        return s;
    }

    void ensureInit()
    {
        std::call_once(initFlag, [this] {
            logPath = qEnvironmentVariable("ZISNAP_PERF_LOG");
            if (!logPath.isEmpty()) {
                file.setFileName(logPath);
                // Unbuffered direct writes avoid double-buffering overhead while keeping
                // events immediately visible to external readers with zero background threads.
                if (file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Unbuffered)) {
                    active.store(true, std::memory_order_release);
                }
            }
        });
    }
};

inline bool enabled() noexcept
{
    static const bool on = !qEnvironmentVariable("ZISNAP_PERF_LOG").isEmpty();
    return on;
}

inline void setActiveCaptureRequest(std::uint64_t request) noexcept
{
    if (!enabled()) return;
    State::instance().activeCaptureRequest.store(request, std::memory_order_relaxed);
}

inline std::uint64_t activeCaptureRequest() noexcept
{
    if (!enabled()) return 0;
    return State::instance().activeCaptureRequest.load(std::memory_order_relaxed);
}

inline void recordAt(const char* eventName, std::uint64_t tsNs, std::uint64_t request = 0,
                     std::int64_t value = -1, const char* detail = nullptr)
{
    if (!enabled()) return;
    auto& s = State::instance();
    s.ensureInit();
    if (!s.active.load(std::memory_order_acquire)) return;

    const qint64 pid = QCoreApplication::applicationPid();
    QByteArray line;
    line.reserve(160);
    line.append("{\"ts_ns\":");
    line.append(QByteArray::number(static_cast<qulonglong>(tsNs)));
    line.append(",\"pid\":");
    line.append(QByteArray::number(pid));
    if (request != 0) {
        line.append(",\"req\":");
        line.append(QByteArray::number(static_cast<qulonglong>(request)));
    }
    line.append(",\"ev\":\"");
    line.append(eventName);
    line.append("\"");
    if (value >= 0) {
        line.append(",\"val\":");
        line.append(QByteArray::number(static_cast<qlonglong>(value)));
    }
    if (detail && detail[0] != '\0') {
        line.append(",\"detail\":\"");
        line.append(detail);
        line.append("\"");
    }
    line.append("}\n");

    const QMutexLocker lock(&s.mutex);
    s.file.write(line);
}

inline void record(const char* eventName, std::uint64_t request = 0, std::int64_t value = -1,
                   const char* detail = nullptr)
{
    if (!enabled()) return;
    recordAt(eventName, monotonicNs(), request, value, detail);
}

inline void stashTrigger(TriggerSource source) noexcept
{
    if (!enabled()) return;
    auto& s = State::instance();
    s.pendingTriggerSource.store(static_cast<std::uint8_t>(source), std::memory_order_relaxed);
    s.pendingTriggerNs.store(monotonicNs(), std::memory_order_release);
}

inline TriggerSource consumeTrigger(std::uint64_t request, TriggerSource fallback)
{
    if (!enabled()) return fallback;
    auto& s = State::instance();
    const std::uint64_t now = monotonicNs();
    const std::uint64_t stashedNs = s.pendingTriggerNs.exchange(0, std::memory_order_acq_rel);
    const auto stashedSrc = static_cast<TriggerSource>(
        s.pendingTriggerSource.exchange(0, std::memory_order_relaxed));
    // Accept stashed trigger only if it belongs to this immediate dispatch (< 200 ms).
    if (stashedNs != 0 && now >= stashedNs && (now - stashedNs) <= 200'000'000ULL) {
        recordAt("T0.trigger", stashedNs, request, static_cast<std::int64_t>(stashedSrc),
                 triggerSourceName(stashedSrc));
        return stashedSrc;
    }
    recordAt("T0.trigger", now, request, static_cast<std::int64_t>(fallback),
             triggerSourceName(fallback));
    return fallback;
}

struct Scope
{
    const char* name = nullptr;
    std::uint64_t req = 0;
    std::uint64_t startNs = 0;

    explicit Scope(const char* eventName, std::uint64_t request = 0) noexcept
        : name(enabled() ? eventName : nullptr),
          req(request),
          startNs(name ? monotonicNs() : 0)
    {
    }

    ~Scope()
    {
        if (!name) return;
        const std::uint64_t elapsedUs = (monotonicNs() - startNs) / 1000ULL;
        record(name, req, static_cast<std::int64_t>(elapsedUs));
    }

    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

} // namespace PerfTrace
