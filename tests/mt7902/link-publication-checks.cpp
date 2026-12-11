// Checks for the link-down publication boundary. Included after the production
// definitions in the generated translation unit.
static const uint32_t kLink = IFF_UP | IFF_RUNNING;
static const uint32_t kOther = IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST;

struct Rig {
    AirportItlwm drv;
    AirportItlwmEthernetInterface bsd;
#ifdef AIRPORT_WCL
    AirportItlwmSkywalkInterface sky;
#else
    IO80211SkywalkInterface sky;
#endif
    Rig() { drv.fNetIf = &sky; drv.bsdInterface = &bsd; bsd.ifnet.flags = kLink | kOther; }
    IOReturn gated(IO80211LinkState s)
    { return AirportItlwm::setLinkStateGated(&drv, (void *)(uint64_t)s, (void *)0, nullptr, nullptr); }
};

int main()
{
    // P2: the helper clears exactly the link bits on down and preserves the rest.
    { Rig r; CHECK(r.bsd.setLinkState(kIO80211NetworkLinkDown));
      CHECK((r.bsd.ifnet.flags & kLink) == 0 && (r.bsd.ifnet.flags & kOther) == kOther); }
    // P6: down then up restores the flags exactly; up sets exactly the link bits.
    { Rig r; uint32_t before = r.bsd.ifnet.flags;
      CHECK(r.bsd.setLinkState(kIO80211NetworkLinkDown));
      CHECK(r.bsd.setLinkState(kIO80211NetworkLinkUp));
      CHECK(r.bsd.ifnet.flags == before);
      Rig u; u.bsd.ifnet.flags = kOther;
      CHECK(u.bsd.setLinkState(kIO80211NetworkLinkUp) && u.bsd.ifnet.flags == (kOther | kLink)); }
    // P3: an ifnet_set_flags error is reported (both directions) and flags are unchanged.
    for (IO80211LinkState s : {kIO80211NetworkLinkDown, kIO80211NetworkLinkUp}) {
      Rig r; if (s == kIO80211NetworkLinkUp) r.bsd.ifnet.flags = kOther;
      uint32_t before = r.bsd.ifnet.flags; r.bsd.ifnet.setFlagsError = 5;
      CHECK(!r.bsd.setLinkState(s) && r.bsd.ifnet.flags == before); }

    // P1: production type mapping. Success is exactly kIOReturnSuccess (0).
    { Rig r; IOReturn rc = r.gated(kIO80211NetworkLinkDown);
      CHECK(rc == kIOReturnSuccess);
      CHECK((r.bsd.ifnet.flags & kLink) == 0 && (r.bsd.ifnet.flags & kOther) == kOther);
#ifdef AIRPORT_WCL
      CHECK(r.sky.wclLinkCalls == 1 && r.sky.wclLastUp == 0);
#else
      CHECK(r.sky.setLinkStateCalls == 1 && r.sky.posted == 3 && r.sky.running == 0 && r.sky.linkStatusReports == 1);
#endif
    }
    // Up through the gated function sets the bits and succeeds.
    { Rig r; r.bsd.ifnet.flags = kOther; CHECK(r.gated(kIO80211NetworkLinkUp) == kIOReturnSuccess);
      CHECK(r.bsd.ifnet.flags == (kOther | kLink)); }
    // BSD error is honored in both variants; side effects still run.
    { Rig r; r.bsd.ifnet.setFlagsError = 5; uint32_t before = r.bsd.ifnet.flags;
      IOReturn rc = r.gated(kIO80211NetworkLinkDown);
      CHECK(rc != kIOReturnSuccess && r.bsd.ifnet.flags == before);
#ifdef AIRPORT_WCL
      CHECK(r.sky.wclLinkCalls == 1);
#else
      CHECK(r.sky.setLinkStateCalls == 1 && r.sky.posted == 3);
#endif
    }
#ifndef AIRPORT_WCL
    // P4: Skywalk setter returns false: the BSD half is still attempted (flags
    // converge to down), but the call reports an error and the other side effects ran.
    { Rig r; r.sky.setLinkStateResult = false; IOReturn rc = r.gated(kIO80211NetworkLinkDown);
      CHECK(rc != kIOReturnSuccess && (r.bsd.ifnet.flags & kLink) == 0 && r.bsd.ifnet.setFlagsCalls == 1);
      CHECK(r.sky.posted == 3 && r.sky.linkStatusReports == 1); }
    // The same numeric outcome must not depend on the stub's bool: true is 0, false is not.
    { Rig t; Rig f; f.sky.setLinkStateResult = false;
      CHECK(t.gated(kIO80211NetworkLinkDown) == 0 && f.gated(kIO80211NetworkLinkDown) != 0); }
#endif
    std::printf("%s: %d checks, %d failures\n", g_failures ? "FAIL" : "PASS", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
