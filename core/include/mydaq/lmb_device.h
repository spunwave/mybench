// mydaq::Device over libmybench's facets: the myDAQ as the mybench-ni plugin (lmb-mybench-ni)
// offers it, real or simulated. The app has no other way to a myDAQ: no driver code, no libusb.
//
// Facets used: AnalogInput, AnalogOutput, DigitalIO, Counter, FrequencyOutput, Dmm, Maintenance
// (libmybench/facets.h). Channel numbers follow the family: AI 0, AI 1, Audio In Left, Audio In
// Right are input channels 0..3, AO 0, AO 1, Audio Out Left, Audio Out Right output channels 0..3.
// A facet holds one task; this class adds the Device contract on top of it: one AI, one AO and one
// counter task at a time (ResourceBusy otherwise), blocking reads and writes with timeouts, and the
// optional features (unsupportedFeatures) read from what the facets report.
//
// Ids: the app keeps its own stable ids, independent of the family's: "usb:<serial>" for
// "mydaq:<serial>" (stored selections and documentation use them), "sim:0" for the simulator.
#pragma once

#include "mydaq/device.h"

#include <memory>
#include <optional>

namespace bench::lmb {
class Device;
}

namespace mydaq {

namespace lmbdev {
struct State;
}

class LmbDevice : public Device {
public:
    // Wraps an open device of the "mydaq" family. `id` / `name` replace the app id and display name
    // derived from the family's (appIdOf()).
    explicit LmbDevice(std::shared_ptr<bench::lmb::Device> device, const QString& id = {}, const QString& name = {});
    ~LmbDevice() override;

    // "mydaq:036CD1C6" -> "usb:036CD1C6", "mydaq:@1-2" -> "usb:1-2", "sim:mydaq" -> "sim:0".
    static QString appIdOf(const QString& familyId);

    DeviceInfo info() const override;
    bool isConnected() const override;

    double maxAiRate() const override;
    double maxAoRate() const override;
    double coerceAiRate(double requested) const override;
    double coerceAoRate(double requested) const override;

    std::unique_ptr<AiTask> createAiTask(const AiConfig& config) override;
    std::unique_ptr<AoTask> createAoTask(const AoConfig& config) override;
    double aiReadStatic(AiChannel channel, double range) override;
    void aoWriteStatic(AoChannel channel, double volts) override;

    std::vector<DmmRange> dmmRanges(DmmFunction function) const override;
    DmmReading dmmRead(DmmFunction function, double rangeMax) override;

    void dioSetDirection(uint8_t mask, bool output) override;
    uint8_t dioDirection() const override;
    void dioWrite(uint8_t value, uint8_t mask = 0xFF) override;
    uint8_t dioRead() override;

    std::unique_ptr<CounterInputTask> createCounterInputTask(const CounterInputConfig& config) override;
    std::unique_ptr<CounterOutputTask> createCounterOutputTask(const PulseOutputConfig& config) override;
    double coerceCounterFrequency(double requested) const override;
    double coerceFrequencyOutput(double requested) const override;
    double frequencyOutputStart(double frequency) override;
    void frequencyOutputStop() override;
    bool frequencyOutputRunning() const override;

    void reset() override;
    QStringList unsupportedFeatures() const override;
    SelfTestResult selfTest() override;   // the family's checks, then Device::selfTest()
    CalibrationInfo calibrationInfo() const override;

    // The libmybench device (its SimControl facet for a simulator).
    std::shared_ptr<bench::lmb::Device> lmbDevice() const;

protected:
    std::shared_ptr<lmbdev::State> m_state;
};

}  // namespace mydaq
