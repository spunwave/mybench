// The myDAQs the app can use: devices of the "mydaq" family in the app's libmybench context
// (bench::lmb::Context::shared()), which the mybench-ni plugin provides. No plugin, no myDAQ.
#pragma once

#include "mydaq/device_manager.h"

#include <chrono>
#include <memory>

namespace mydaq {

// Simulators ("sim:mydaq" -> "sim:0") are opened on the first scan and kept for the whole run
// (listed while connected, so an unplugged simulator comes back as the same object). Real myDAQs
// are opened in a background thread once they have settled on the bus, retried after a failure,
// and dropped when they leave; open failures and the family's problems (lmb_list_problems) are the
// unavailable devices. MYBENCH_NO_USB=1: simulators only (tests never touch the hardware);
// MYBENCH_NO_SIM=1: no simulator.
std::unique_ptr<DeviceProvider> makeLmbProvider();

// UnavailableKind of a libmybench problem kind (bench::lmb::Problem::Kind), for this OS.
UnavailableKind unavailableKindOfProblem(int problemKind, Os os = currentOs());

}  // namespace mydaq
