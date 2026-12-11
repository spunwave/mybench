#include "lmb_provider.h"

#include "bench/lmb.h"
#include "mydaq/lmb_device.h"
#include "mydaq/sim_device.h"

#include <QLoggingCategory>
#include <QtGlobal>

#include <algorithm>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

Q_LOGGING_CATEGORY(lcMyDaqDevices, "mybench.devices")

using namespace Qt::StringLiterals;

namespace mydaq {

namespace {

const QString kFamily = u"mydaq"_s;

class LmbProvider final : public DeviceProvider {
public:
    struct Options {
        std::chrono::milliseconds pollInterval{1000};
        // A newly attached myDAQ is opened once it has been listed this long (lets enumeration
        // settle; avoids grabbing a device another program is about to open).
        std::chrono::milliseconds settleTime{1000};
        std::chrono::milliseconds retryBusy{5000};
        std::chrono::milliseconds retryErrorFirst{1500};   // then doubling up to retryError
        std::chrono::milliseconds retryError{10000};
    };

    LmbProvider(std::shared_ptr<bench::lmb::Context> context, bool real, bool simulated)
        : m_context(std::move(context)), m_real(real), m_simulated(simulated)
    {
    }

    ~LmbProvider() override
    {
        {
            std::lock_guard lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        if (m_thread.joinable())
            m_thread.join();
    }

    QString name() const override { return u"libmybench (mydaq)"_s; }

    QList<DevicePtr> scan() override
    {
        openSimulators();
        std::lock_guard lock(m_mutex);
        if (m_real && !m_thread.joinable() && !m_stop)
            m_thread = std::thread([this] { run(); });
        QList<DevicePtr> out;
        for (const auto& sim : m_simulators) {
            if (sim->isConnected())
                out << sim;
        }
        for (const auto& [id, device] : m_devices)
            out << device;
        return out;
    }

    QList<UnavailableDevice> unavailable() const override
    {
        std::lock_guard lock(m_mutex);
        QList<UnavailableDevice> out;
        for (const auto& [id, entry] : m_unavailable)
            out << entry;
        out << m_problems;
        return out;
    }

private:
    using Clock = std::chrono::steady_clock;
    struct Pending {
        Clock::time_point retryAt;
        bool reported = false;
        int failures = 0;
    };

    void openSimulators()
    {
        std::lock_guard lock(m_simMutex);
        if (!m_simulated || m_simulatorsOpened)
            return;
        m_simulatorsOpened = true;
        for (const bench::lmb::DeviceInfo& info : m_context->enumerate(bench::lmb::Listing::OnlySimulated)) {
            if (info.family != kFamily)
                continue;
            try {
                auto sim = std::make_shared<SimDevice>(m_context->open(info.id), LmbDevice::appIdOf(info.id), info.name);
                std::lock_guard listLock(m_mutex);
                m_simulators.push_back(std::move(sim));
            } catch (const std::exception& e) {
                qCWarning(lcMyDaqDevices, "Simulated myDAQ %s not available: %s", qPrintable(info.id), e.what());
            }
        }
    }

    void run()
    {
        std::unique_lock lock(m_mutex);
        while (!m_stop) {
            lock.unlock();
            try {
                poll();
            } catch (const std::exception& e) {
                qCWarning(lcMyDaqDevices, "myDAQ scan failed: %s", e.what());
            }
            lock.lock();
            m_wake.wait_for(lock, m_options.pollInterval, [this] { return m_stop; });
        }
    }

    void poll()
    {
        const auto now = Clock::now();
        std::map<QString, bench::lmb::DeviceInfo> present;
        for (const bench::lmb::DeviceInfo& info : m_context->enumerate(bench::lmb::Listing::NoSimulated)) {
            if (info.family == kFamily)
                present[info.id] = info;
        }

        // Devices that left, or went away while open.
        {
            std::lock_guard lock(m_mutex);
            for (auto it = m_devices.begin(); it != m_devices.end();) {
                if (!present.count(it->first) || !it->second->isConnected()) {
                    qCInfo(lcMyDaqDevices, "%s disconnected", qPrintable(it->second->info().name));
                    it = m_devices.erase(it);
                } else {
                    ++it;
                }
            }
            for (auto it = m_unavailable.begin(); it != m_unavailable.end();)
                it = present.count(it->first) ? std::next(it) : m_unavailable.erase(it);
        }
        for (auto it = m_pending.begin(); it != m_pending.end();)
            it = present.count(it->first) ? std::next(it) : m_pending.erase(it);

        // New ones: opened once they have settled, retried after a failure.
        for (const auto& [id, info] : present) {
            {
                std::lock_guard lock(m_mutex);
                if (m_devices.count(id) || m_stop)
                    continue;
            }
            const auto pending = m_pending.try_emplace(id, Pending{now + m_options.settleTime}).first;
            if (now < pending->second.retryAt)
                continue;
            try {
                auto device = std::make_shared<LmbDevice>(m_context->open(id));
                qCInfo(lcMyDaqDevices, "%s ready", qPrintable(device->info().name));
                m_pending.erase(pending);
                std::lock_guard lock(m_mutex);
                m_unavailable.erase(id);
                m_devices[id] = std::move(device);
            } catch (const std::exception& e) {
                failed(id, pending->second, e, now);
            }
        }

        // Attached but unusable (no driver, another driver...): the family says why.
        QList<UnavailableDevice> problems;
        for (const bench::lmb::Problem& p : m_context->problems()) {
            if (p.family != kFamily)
                continue;
            const UnavailableKind kind = unavailableKindOfProblem(p.kind);
            // Windows: no driver or another driver is the Windows lease provider's (it asks the
            // mybench-usb service to put the myDAQ on WinUSB and reports what it cannot do).
            if (currentOs() == Os::Windows
                && (p.kind == bench::lmb::Problem::NoDriver || p.kind == bench::lmb::Problem::VendorDriver
                    || p.kind == bench::lmb::Problem::OtherDriver))
                continue;
            problems.append({p.where, kind, p.detail});
        }
        std::lock_guard lock(m_mutex);
        m_problems = problems;
    }

    void failed(const QString& id, Pending& pending, const std::exception& e, Clock::time_point now)
    {
        const auto* de = dynamic_cast<const DeviceError*>(&e);
        const DeviceError::Code code = de ? de->code() : DeviceError::Generic;
        const UnavailableKind kind = classifyOpenError(code);
        // Windows: a myDAQ on another driver is the lease provider's (retried every second, so it
        // opens as soon as the service has put it on WinUSB).
        const bool otherBackend = kind == UnavailableKind::Driver && currentOs() == Os::Windows;
        if (!otherBackend) {
            std::lock_guard lock(m_mutex);
            m_unavailable[id] = {LmbDevice::appIdOf(id).section(u':', 1), kind, QString::fromUtf8(e.what())};
        }
        if (!pending.reported)
            qCInfo(lcMyDaqDevices, "%s not available: %s", qPrintable(id), e.what());
        else
            qCDebug(lcMyDaqDevices, "%s still not available: %s", qPrintable(id), e.what());
        pending.reported = true;
        std::chrono::milliseconds delay = m_options.retryBusy;
        if (otherBackend) {
            delay = std::chrono::milliseconds(1000);
        } else if (code != DeviceError::ResourceBusy) {
            delay = m_options.retryErrorFirst;
            for (int i = 0; i < pending.failures && delay < m_options.retryError; ++i)
                delay *= 2;
            delay = std::min(delay, m_options.retryError);
            ++pending.failures;
        }
        pending.retryAt = now + delay;
    }

    const std::shared_ptr<bench::lmb::Context> m_context;
    const bool m_real;
    const bool m_simulated;
    const Options m_options;

    std::mutex m_simMutex;   // serialises openSimulators()
    bool m_simulatorsOpened = false;

    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_stop = false;
    std::thread m_thread;
    std::vector<std::shared_ptr<SimDevice>> m_simulators;            // (m_mutex)
    std::map<QString, std::shared_ptr<LmbDevice>> m_devices;         // by family id (m_mutex)
    std::map<QString, UnavailableDevice> m_unavailable;              // open failures (m_mutex)
    QList<UnavailableDevice> m_problems;                             // (m_mutex)
    std::map<QString, Pending> m_pending;                            // poll thread only
};

}  // namespace

UnavailableKind unavailableKindOfProblem(int problemKind, Os os)
{
    switch (problemKind) {
    case bench::lmb::Problem::NoDriver: return os == Os::Windows ? UnavailableKind::NoDriver : UnavailableKind::Driver;
    case bench::lmb::Problem::VendorDriver:
    case bench::lmb::Problem::OtherDriver: return UnavailableKind::Driver;
    case bench::lmb::Problem::Access: return os == Os::Linux ? UnavailableKind::Permission : UnavailableKind::Busy;
    case bench::lmb::Problem::Busy: return UnavailableKind::Busy;
    default: return UnavailableKind::Other;
    }
}

std::unique_ptr<DeviceProvider> makeLmbProvider()
{
    const bool real = qEnvironmentVariableIntValue("MYBENCH_NO_USB") == 0;
    const bool simulated = qEnvironmentVariableIntValue("MYBENCH_NO_SIM") == 0;
    return std::make_unique<LmbProvider>(bench::lmb::Context::shared(), real, simulated);
}

}  // namespace mydaq
