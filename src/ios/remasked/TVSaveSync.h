// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
extern "C" {
void ReMaskedTVCloudConfigure(const char* saves, bool european);
void ReMaskedTVCloudTick(bool startup);
void ReMaskedTVCloudRequest();
bool ReMaskedTVCloudBusy();
void ReMaskedTVCloudCommitted();
bool ReMaskedTVCloudEnabled();
void ReMaskedTVCloudSetEnabled(bool enabled);
void ReMaskedTVCloudStatus(char* text, unsigned long size);
bool ReMaskedTVCloudConflict();
void ReMaskedTVCloudResolve(bool useCloud);
}
