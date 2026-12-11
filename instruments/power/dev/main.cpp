// mybench-power: the Power Profiler panel alone in a minimal shell (device selector, toasts, help).
// Options: see instruments/README.md ("Dev executable").
//
// MYBENCH_POWER_DEMO=1 (or a list: 1,log,window) gives the simulated PPK2 a duty-cycled load (sleep, wake-up, radio burst)
// and switches the DUT on, for screenshots: the simulator's constant 1 mA is a flat line.
#include "powercontroller.h"

#include <mybench/lmbhub.h>
#include <mybench/shell.h>

#include <libmybench/device.h>

#include <QElapsedTimer>
#include <QTimer>

namespace {

void startDemoLoad()
{
    auto* clock = new QElapsedTimer;
    clock->start();
    auto* timer = new QTimer;
    QObject::connect(timer, &QTimer::timeout, timer, [clock] {
        const auto device = mybench::LmbHub::instance()->device();
        if (!device)
            return;
        const double ms = double(clock->elapsed() % 200);
        double amps = 35e-6;                       // sleep
        if (ms >= 120 && ms < 135)
            amps = 11e-3;                          // wake-up and processing
        else if (ms >= 135 && ms < 142)
            amps = 27e-3;                          // radio burst
        else if (ms >= 142 && ms < 150)
            amps = 4e-3;                           // tail
        if (auto* sim = device->simControl())
            sim->setLoad(amps);
    });
    timer->start(2);
}

}  // namespace

int main(int argc, char* argv[])
{
    return mybench::runShell(argc, argv, {
        .instrumentId = QStringLiteral("power"),
        .registerInstruments = [](mybench::InstrumentRegistry& registry) {
            mybench::instruments::registerPower(registry);
        },
        .started = [] {
            const QString demo = qEnvironmentVariable("MYBENCH_POWER_DEMO");
            if (demo.isEmpty() || demo == QLatin1String("0"))
                return;
            startDemoLoad();
            QTimer::singleShot(0, [demo] {
                auto* power = mybench::InstrumentRegistry::instance()->controller(QStringLiteral("power"));
                if (!power)
                    return;
                power->setProperty("dutPower", true);
                if (demo.contains(QLatin1String("log")))
                    power->setProperty("logScale", true);
                if (demo.contains(QLatin1String("window")))
                    QTimer::singleShot(2500, power, [power] {
                        power->setProperty("statsBasis", 1);
                        QMetaObject::invokeMethod(power, "setSelection", Q_ARG(double, 1.0), Q_ARG(double, 1.5));
                    });
            });
        },
    });
}
