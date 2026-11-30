#pragma once

namespace genycaster::push {
/** Apply the accessory policy on the receiver's main thread after Qt setup. */
[[nodiscard]] bool configureMacReceiverActivation() noexcept;
/** Report the receiver's current native activation policy. */
[[nodiscard]] bool macReceiverDockHidden() noexcept;
}
