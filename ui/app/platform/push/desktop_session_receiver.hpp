/*!
 * @file ui/app/platform/push/desktop_session_receiver.hpp
 * @brief Early desktop notification receiver process entry point.
 * @details Keeps the native executable dispatch boundary separate from the GUI and account runtime.
 * @author Genyleap contributors
 * @since 01 Dec 2026
 * @copyright Copyright (c) 2026 Genyleap contributors
 * @license GPL-3.0-only (see LICENSE)
 */
#pragma once
namespace genycaster::push {
// Early process-mode entry; does not construct the account runtime or QML.
int runDesktopSessionReceiver(int argc, char** argv);
}
