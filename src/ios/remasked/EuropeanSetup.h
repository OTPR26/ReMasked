// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#import <Foundation/Foundation.h>

// Returns the cartridge program ID from the container header, or zero.
uint64_t CartridgeProgramID(NSURL* input);

// Returns a user-facing diagnostic error string if the cartridge is invalid,
// encrypted, wrong region, or Rev 0; returns nil if header checks pass.
NSString* DiagnoseAppleROM(NSURL* input);

// Returns an error message or nil after installing the verified ROM and HUD.
NSString* PrepareAppleROM(NSURL* input, NSURL* dataRoot, NSURL* inputRoot, NSURL* destination,
                          bool european);

// Refreshes only recognized ReMasked HUD artwork before the core loads it.
void RefreshInstalledHudButtons(NSURL* dataRoot, NSURL* resources);
NSData* ReMaskedTrackerPixels(NSURL* cartridge);
