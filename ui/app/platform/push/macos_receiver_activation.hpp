#pragma once
#include <functional>

namespace genycaster::push {
/** Apply the accessory policy on the receiver's main thread after Qt setup. */
[[nodiscard]] bool configureMacReceiverActivation() noexcept;
/** Report the receiver's current native activation policy. */
[[nodiscard]] bool macReceiverDockHidden() noexcept;
/** Forward a Finder/Dock reopen delivered to this accessory process. */
void installMacReceiverReopen(std::function<void()> reopen);
/** Unregister before destroying the receiver callback target. */
void removeMacReceiverReopen() noexcept;
}
