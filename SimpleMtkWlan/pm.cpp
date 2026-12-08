//
//  pm.cpp
//  SimpleMtkWlan
//
//  Created by laobamac (王孝慈) on 2026/3/24.
//  Copyright © 2026 laobamac (王孝慈). All rights reserved.
//

/*
* Copyright (C) 2020  钟先耀
*
* This program is free software; you can redistribute it and/or modify
* it under the terms of the GNU General Public License as published by
* the Free Software Foundation; either version 2 of the License, or
* (at your option) any later version.
*
* This program is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
* GNU General Public License for more details.
*/

#include "SimpleMtkWlan.hpp"

static IOPMPowerState powerStateArray[kPowerStateCount] =
{
    {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {1, kIOPMDeviceUsable, kIOPMPowerOn, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0}
};

IOReturn SimpleMtkWlan::setPowerState(unsigned long ordinal, IOService *)
{
    if (ordinal >= kPowerStateCount)
        return kIOReturnBadArgument;

    MtkMwxFrontendCall frontendCall(this);
    if (frontendCall.status != kIOReturnSuccess)
        return frontendCall.status;

    // IOKit serializes these callbacks on its separate controlling-driver
    // thread. The return completes this request without an untagged async ack.
    if (frontendLifecycle.heldGate())
        return kIOReturnNotReady;
    if (pmPowerState == ordinal)
        return IOPMAckImplied;

    IOReturn status = ordinal == kPowerStateOff ? setPowerStateOff() : setPowerStateOn();
    pmPowerState = status == kIOReturnSuccess ? ordinal : kPowerStateCount;
    setProperty("MTKPMRequested", static_cast<uint64_t>(ordinal), 32);
    setProperty("MTKPMAchieved", static_cast<uint64_t>(pmPowerState), 32);
    setProperty("MTKPMStatus", static_cast<uint64_t>(status), 32);
    return status == kIOReturnSuccess ? IOPMAckImplied : status;
}

IOReturn SimpleMtkWlan::setWakeOnMagicPacket(bool active)
{
    magicPacketEnabled = active;
    return kIOReturnSuccess;
}

IOReturn SimpleMtkWlan::registerWithPolicyMaker(IOService *policyMaker)
{
    pmPowerState = kPowerStateOn;
    return policyMaker->registerPowerDriver(this, powerStateArray, kPowerStateCount);
}

IOReturn SimpleMtkWlan::setPowerStateOff()
{
    IOReturn status = kIOReturnNotAttached;
    if (auto *hal = OSDynamicCast(MtkMwx, fHalService))
        status = hal->legacyPower(true);
    else if (fHalService) { fHalService->suspend(); status = kIOReturnSuccess; }
    setProperty("MTKSleepSuspendStatus", static_cast<uint64_t>(status), 32);
    return status;
}

IOReturn SimpleMtkWlan::setPowerStateOn()
{
    IOReturn status = kIOReturnNotAttached;
    if (auto *hal = OSDynamicCast(MtkMwx, fHalService))
        status = hal->legacyPower(false);
    else if (fHalService) { fHalService->resume(); status = kIOReturnSuccess; }
    setProperty("MTKWakeResumeStatus", static_cast<uint64_t>(status), 32);
    return status;
}
