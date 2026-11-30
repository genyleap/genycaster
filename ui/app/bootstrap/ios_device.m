/*!
 * @file        ui/app/bootstrap/ios_device.m
 * @brief       UIKit device idiom adapter for adaptive iOS presentation.
 * @details     Exposes only the iPad idiom to the C++ bootstrap module.
 * @author      Genyleap
 * @since       30 Nov 2026
 * @copyright   Copyright (c) 2026 Genyleap.
 * @license     See LICENSE in repository root (GPL-3.0-only).
 */

#import <UIKit/UIKit.h>
#include <stdbool.h>

bool genycaster_ios_is_tablet(void);

bool genycaster_ios_is_tablet(void)
{
    return UIDevice.currentDevice.userInterfaceIdiom == UIUserInterfaceIdiomPad;
}
