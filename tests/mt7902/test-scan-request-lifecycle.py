"""Execute actual state callbacks around initial WCL MAC-restart churn.
--baseline checks that the retained 0010 source fails the new regression.
Generated artifacts are retained; this test deletes no files.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
baseline = '--baseline' in sys.argv
source = (root / ('research/0011-base/SimpleMtkWlan/hal_mwx/MtkMwx.cpp' if baseline
                  else 'SimpleMtkWlan/hal_mwx/MtkMwx.cpp')).read_text()
def fn(name, typ):
    start = source.index('\n' + name + '(') + 1
    return typ + '\n' + source[start:source.index('\n}', start) + 2]
pre = r'''
#include <cstdint>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#define MWX_HW_MT7902 7902
#define MWX_FLAG_SCANNING 1
#define IEEE80211_F_ASCAN 1
#define IEEE80211_M_STA 1
#define IEEE80211_M_MONITOR 2
#define IEEE80211_NODE_HT 1
#define IEEE80211_NODE_VHT 2
#define CMD_CBW_20MHZ 0
#define CMD_CBW_80MHZ 2
#define CMD_CBW_160MHZ 3
#define MCU_EXT_CMD_CHANNEL_SWITCH 0x8ed
#define DPRINTF(...) ((void)0)
#define MWX_DEV_LOG(...) ((void)0)
enum ieee80211_state {IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH, IEEE80211_S_ASSOC, IEEE80211_S_RUN};
struct ieee80211_channel {int ic_center_freq1;};
struct ieee80211_node {int ni_flags,ni_chw,ni_vht_chanwidth,ni_vht_chan1,ni_htcaps,ni_vhtcaps;ieee80211_channel *ni_chan;};
struct ieee80211com {void*ic_softc;ieee80211_state ic_state;int ic_opmode,ic_flags;ieee80211_node*ic_bss;bool ic_wcl_scan_requested,ic_wcl_join_requested,ic_wcl_mac_reconfig;};
struct mwx_softc {ieee80211com sc_ic;int sc_hwtype;ieee80211_state sc_ns_state;int sc_ns_arg;void*sc_nswq;int sc_newstate_task;unsigned sc_flags;int sc_sta_added;int(*sc_newstate)(ieee80211com*,ieee80211_state,int);};
static int lock_depth, scheduled, hardware_scans, callbacks, host_probes, resets, scan_error;
int splnet(){return ++lock_depth;}void splx(int){assert(lock_depth>0);--lock_depth;}
void task_add(void*,int*){++scheduled;}
int mwx_mcu_set_deep_sleep(mwx_softc*,int){return 0;}
int mt7921_mcu_set_associated_bss(mwx_softc*,int){return 0;}
int mt7921_mac_sta_update(mwx_softc*,ieee80211_node*,int,int){return 0;}
struct mwx_diag24_channel { uint8_t control, center, bw, band; };
uint64_t mwx_diag24_select(mwx_softc*, ieee80211_node*){return 0;}
void mwx_diag24_switch(mwx_softc*, uint64_t, mwx_diag24_channel, int){}
int mt7921_set_channel(mwx_softc*, mwx_diag24_channel* = nullptr, uint64_t = 0){return 0;}
int mt7921_mcu_hw_scan_cancel(mwx_softc*){return 0;}
int mt7921_mcu_set_chan_info(mwx_softc*,int){return 0;}
void mt7921_mac_set_timing(mwx_softc*){}
int mt7921_mcu_set_associated_peer(mwx_softc*){return 0;}
int mt7921_mcu_set_rts_thresh(mwx_softc*,int,int){return 0;}
void mwx_node_chan_width(ieee80211_node*,uint8_t*b,uint8_t*c){*b=0;*c=1;}
void mwx_reset(mwx_softc*){++resets;}
enum {MWX_DIAG17_SCAN_DEFERRED};
void mwx_diag17_checkpoint(mwx_softc*,int){}
int mwx_scan(mwx_softc*sc){
 ++hardware_scans;if(scan_error)return scan_error;
 sc->sc_flags|=MWX_FLAG_SCANNING;sc->sc_ic.ic_state=IEEE80211_S_SCAN;return 0;
}
int stack_state(ieee80211com*ic,ieee80211_state state,int){
 ++callbacks;ic->ic_state=state;
 if(state==IEEE80211_S_SCAN && (ic->ic_flags&IEEE80211_F_ASCAN))++host_probes;
 return 0;
}
'''
post = r'''
void check(bool ok,const char*msg){if(!ok){fprintf(stderr,"FAIL: %s\n",msg);exit(1);}}
int main(){
 mwx_softc sc{};sc.sc_hwtype=MWX_HW_MT7902;sc.sc_ic.ic_softc=&sc;
 sc.sc_ic.ic_state=IEEE80211_S_INIT;sc.sc_ic.ic_flags=IEEE80211_F_ASCAN;
 sc.sc_newstate=stack_state;
 // init has prepared the cursor and queued its unsolicited initial SCAN task.
 mwx_newstate(&sc.sc_ic,IEEE80211_S_SCAN,-1);mwx_newstate_task(&sc);
#ifdef AIRPORT_WCL
 check(hardware_scans==0,"initial enable must not submit hardware scan before WCL request");
 check(callbacks==0 && sc.sc_ic.ic_state==IEEE80211_S_INIT && sc.sc_flags==0,"defer preserves S_INIT without SCANNING or stack callback");
 // WCL applies a private MAC, restarts the HAL, and init queues SCAN again.
 sc.sc_ic.ic_wcl_mac_reconfig=true;
 mwx_newstate(&sc.sc_ic,IEEE80211_S_SCAN,-1);mwx_newstate_task(&sc);
 check(hardware_scans==0 && callbacks==0 && scheduled==2,"MAC restart must still have no firmware scan to cancel");
 // A later WCL request must not be suppressed by the earlier pending state.
 sc.sc_ic.ic_wcl_mac_reconfig=false;sc.sc_ic.ic_wcl_scan_requested=true;
 mwx_newstate(&sc.sc_ic,IEEE80211_S_SCAN,-1);mwx_newstate_task(&sc);
 check(hardware_scans==1 && scheduled==3 && callbacks==1,"real WCL scan resumes exactly once");
 check(host_probes==0 && (sc.sc_ic.ic_flags&IEEE80211_F_ASCAN),"0007 still suppresses host probe and restores active flag");
 mwx_newstate_task(&sc);
 check(hardware_scans==1,"duplicate SCAN while hardware scan runs stays suppressed");
 // Join discovery from INIT remains permitted without a standalone scan request.
 sc.sc_flags=0;sc.sc_ic.ic_state=IEEE80211_S_INIT;
 sc.sc_ic.ic_wcl_scan_requested=false;sc.sc_ic.ic_wcl_join_requested=true;
 mwx_newstate(&sc.sc_ic,IEEE80211_S_SCAN,-1);mwx_newstate_task(&sc);
 check(hardware_scans==2,"join discovery may scan");
 // Failed real scan dispatch still schedules recovery.
 sc.sc_flags=0;sc.sc_ic.ic_state=IEEE80211_S_INIT;scan_error=EIO;
 mwx_newstate(&sc.sc_ic,IEEE80211_S_SCAN,-1);mwx_newstate_task(&sc);
 check(resets==1 && hardware_scans==3,"scan submission failure retains reset handling");
 // MT7921 retains its historical automatic initial scan.
 scan_error=0;sc.sc_hwtype=7921;sc.sc_flags=0;sc.sc_ic.ic_state=IEEE80211_S_INIT;
 sc.sc_ic.ic_wcl_scan_requested=false;sc.sc_ic.ic_wcl_join_requested=false;
 mwx_newstate(&sc.sc_ic,IEEE80211_S_SCAN,-1);mwx_newstate_task(&sc);
 check(hardware_scans==4,"other chips retain initial-scan behavior");
 puts("PASS WCL enable/MAC restart, requested scan, duplicate suppression, join scan, failure recovery, other chip");
#else
 check(hardware_scans==1 && callbacks==1,"non-WCL MT7902 retains automatic initial scan");
 puts("PASS non-WCL MT7902 automatic scan remains enabled");
#endif
 check(lock_depth==0,"every early return releases splnet");
}
'''
parent = root / 'build/mt7902-scan-lifecycle'
parent.mkdir(parents=True, exist_ok=True)
out = Path(tempfile.mkdtemp(prefix='0010-baseline-' if baseline else '0017-', dir=parent))
cpp = out / 'scan-lifecycle.cpp';cpp.write_text(pre + fn('mwx_newstate','int')+'\n'+fn('mwx_newstate_task','void')+'\n'+post)
for mode in (['wcl'] if baseline else ['wcl','standalone']):
    binary = out / ('scan-lifecycle-'+mode)
    cmd=['clang++','-std=c++14','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all']
    if mode=='wcl':cmd+=['-DAIRPORT_WCL']
    subprocess.run(cmd+[str(cpp),'-o',str(binary)],check=True)
    result=subprocess.run([str(binary)],text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    (out/(mode+'.log')).write_text(result.stdout)
    if baseline:
        assert result.returncode != 0 and 'initial enable must not submit' in result.stdout,result.stdout
        print('REPRODUCED 0010: '+result.stdout.strip())
    else:
        assert result.returncode==0,result.stdout
        print(result.stdout.strip())
