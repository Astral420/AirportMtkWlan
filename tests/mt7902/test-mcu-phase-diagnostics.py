"""Run the actual MCU diagnostic helpers/callers with a controlled transport.

Checks phase order, failed-query handling, positive Darwin errors, status errors,
reply ownership, activation WTBL order, BSS payload variation from retained
0011, and scan gating. Outputs are retained in a fresh directory on every run.
"""
from datetime import datetime
from pathlib import Path
import hashlib
import json
import subprocess

root = Path(__file__).resolve().parents[2]
source = (root / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
baseline_path = root / "tests/mt7902/fixtures/0011-mcu-add-dev.cpp"
baseline = baseline_path.read_text()
regs = (root / "SimpleMtkWlan/hal_mwx/if_mwxreg.h").read_text()


def function(text, name, result="int"):
    start = text.index("\n" + name + "(") + 1
    return result + "\n" + text[start:text.index("\n}", start) + 2]


init = function(source, "mwx_init_hw")
activation = init[init.index("\n\tmn = &sc->sc_vif.vif_mn;"):
                  init.index("\n\trv = mt7921_mcu_set_tx(")]
start = regs.index("struct mt76_connac_bss_basic_tlv {")
bss = regs[start:regs.index("} __packed;", start) + len("} __packed;")]
pre = r'''
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <cassert>
#include <cerrno>
#include <vector>
#include <string>
#include <initializer_list>
#include <tuple>
#define __packed __attribute__((packed))
#define IEEE80211_ADDR_LEN 6
#define ETHER_ADDR_LEN 6
#define IEEE80211_STA_ONLY 1
#define MWX_HW_MT7902 7902
#define IEEE80211_M_STA 1
#define IEEE80211_M_MONITOR 2
#define IEEE80211_S_SCAN 1
#define IEEE80211_MODE_AUTO 0
#define LINK_STATE_DOWN 0
#define IFF_RUNNING 0x40
#define IFF_DEBUG 4
#define MWX_FLAG_SCANNING 1
#define MWX_FLAG_BGSCAN 2
#define IFM_MODE(x) (x)
#define IFM_AUTO 0
#define STA_TYPE_STA (1U << 0)
#define STA_TYPE_AP (1U << 1)
#define NETWORK_INFRA (1U << 16)
#define DEV_INFO_ACTIVE 0
#define UNI_BSS_INFO_BASIC 0
#define EXT_BSSID_START 0x10
#define HW_BSSID_0 0
#define MCU_UNI_CMD_DEV_INFO_UPDATE 0x20001
#define MCU_UNI_CMD_BSS_INFO_UPDATE 0x20002
#define MCU_CE_CMD_GET_NIC_CAPAB 0x4008a
#define MCU_CE_QUERY_REG_READ 0x500c0
#define MT_HW_CHIPID 0x70010200
#define MT_DMA_CPU_IDX 8
#define MT_DMA_DMA_IDX 12
#define htole16(x) (x)
#define htole32(x) (x)
#define le32toh(x) (x)
#define mtod(m,t) reinterpret_cast<t>((m)->data)
#define IEEE80211_ADDR_EQ(a,b) (memcmp(a,b,6)==0)
#define DEVNAME(sc) "mwx-test"
#define IOLog(...) ((void)0)
static const uint8_t etheranyaddr[6]{};
static const char *ieee80211_state_name[] = {"INIT", "SCAN"};
struct mbuf { size_t length; uint32_t data[2]; };
struct mt7921_mcu_reg_event {uint32_t reg,val;};
struct mwx_queue {unsigned mq_prod,mq_regbase,mq_cons;};
struct ifnet {unsigned if_flags; char if_xname[16];};
struct media_entry {int ifm_media;};
struct ieee80211com {
    ifnet ic_if;int ic_opmode,ic_state;uint8_t ic_myaddr[6];
    struct {media_entry *ifm_cur;}ic_media;void *ic_bss;
};
struct mwx_node {uint16_t wcid;};
struct mwx_vif {uint8_t idx,omac_idx,band_idx,wmm_idx;mwx_node vif_mn;};
struct mwx_diag21_request {uint32_t setup,firmware;uint64_t ticket;};
struct mwx_softc {
    int sc_hwtype,sc_mcu_diag;unsigned sc_flags,sc_rx_pkt_event;
    mwx_queue sc_txmcuq,sc_rxfwdlq;ieee80211com sc_ic;uint8_t sc_lladdr[6];
    mwx_vif sc_vif;
};
struct packet {uint32_t cmd;std::vector<uint8_t>bytes;};
static std::vector<packet> packets;
static std::vector<std::string> logs;
static std::vector<std::string> phases;
using checkpoint = std::tuple<std::string, int, size_t>;
static std::vector<checkpoint> checkpoints;
static uint32_t fail_cmd,fw_fail_cmd;
static uint32_t bss_setup_seen;
static int error_value,probe_no,fail_probe,send_fail_probe,empty_probe;
static int frees,scans,legacy_calls,wait_calls,send_calls,mmio_reads;
static bool skip_cap, skip_reg;
static uint32_t skip_activation;
static uint32_t mmio_chipid=0x7902,reply_reg=MT_HW_CHIPID,reply_val=0x7902;
enum { WTBL_UPDATE = 1, MWX_DIAG17_BSS_RESULT = 2 };
static std::vector<uint32_t> activation_steps;
static mbuf reply{512};
void logger(mwx_softc*,const char*fmt,...) {
    char buf[2048];va_list ap;va_start(ap,fmt);vsnprintf(buf,sizeof(buf),fmt,ap);
    va_end(ap);logs.emplace_back(buf);
}
#define MWX_DEV_LOG(...) logger(__VA_ARGS__)
#define printf(...) ((void)0)
[[noreturn]] void panic(const char*,...){abort();}
uint32_t mwx_read(mwx_softc*,uint32_t reg){++mmio_reads;return reg==MT_HW_CHIPID?mmio_chipid:42;}
size_t mbuf_len(mbuf*m){return m->length;}
void m_freem(mbuf*m){assert(m==&reply);++frees;}
int mwx_mcu_cmd_skipped(mwx_softc*,uint32_t cmd){
    return (skip_cap&&cmd==MCU_CE_CMD_GET_NIC_CAPAB) ||
        (skip_reg&&cmd==MCU_CE_QUERY_REG_READ) || cmd==skip_activation;
}
static int mwx_mcu_diag_probe(mwx_softc*,const char*,bool activation=false);
static int mwx_mcu_diag_send_wait(mwx_softc*,const char*,uint32_t,void*,size_t,uint32_t=0);
int mt7921_mcu_uni_add_dev(mwx_softc*,mwx_vif*,mwx_node*,int,uint32_t=0);
static void mwx_mcu_diag_activation_sample(mwx_softc*,const char* phase,int rv){
    checkpoints.emplace_back(phase, rv, packets.size());
}
void record(mwx_softc*sc,uint32_t cmd,void*p,size_t n){
    packet item{cmd,{}};if(n)item.bytes.assign((uint8_t*)p,(uint8_t*)p+n);
    packets.push_back(item);++sc->sc_txmcuq.mq_prod;
    activation_steps.push_back(cmd);
}
int mwx_mcu_send_wait(mwx_softc*sc,uint32_t cmd,void*p,size_t n){
    ++legacy_calls;record(sc,cmd,p,n);return cmd==fail_cmd?error_value:0;
}
int mwx_mcu_send_msg(mwx_softc*sc,uint32_t cmd,void*p,size_t n,int*seq,const char*phase=nullptr,
    mwx_diag21_request *bss=nullptr){
    ++send_calls;record(sc,cmd,p,n);*seq=static_cast<int>(packets.size());
    if(bss){
        assert(cmd==MCU_UNI_CMD_BSS_INFO_UPDATE && !strcmp(phase,"bss-enable"));
        assert(sc->sc_hwtype==MWX_HW_MT7902 && sc->sc_mcu_diag==6 &&
            sc->sc_ic.ic_opmode==IEEE80211_M_STA);
        bss_setup_seen=bss->setup;
    }
    if(phase)phases.emplace_back(phase);
    if(cmd==MCU_CE_CMD_GET_NIC_CAPAB || cmd==MCU_CE_QUERY_REG_READ){
        ++probe_no;if(probe_no==send_fail_probe)return ENOMEM;
    }
    return 0;
}
void mwx_diag21_finish(mwx_softc*,const mwx_diag21_request&,unsigned,int){}
int mwx_mcu_wait_resp_int(mwx_softc*,uint32_t cmd,int,uint32_t*status){
    ++wait_calls;*status=cmd==fw_fail_cmd?1:0;return cmd==fail_cmd?error_value:0;
}
int mwx_mcu_wait_resp_msg(mwx_softc*,uint32_t cmd,int,mbuf**m){
    ++wait_calls;
    if(probe_no==fail_probe)return 35;
    if(probe_no!=empty_probe){
        if(cmd==MCU_CE_QUERY_REG_READ){reply.data[0]=reply_reg;reply.data[1]=reply_val;}
        *m=&reply;
    }
    return 0;
}
int mt7921_mcu_hw_scan_cancel(mwx_softc*){return 0;}
int mt7921_mcu_hw_scan(mwx_softc*,int){++scans;return 0;}
void ieee80211_setmode(ieee80211com*,int){}
void ieee80211_set_link_state(ieee80211com*,int){}
void ieee80211_node_cleanup(ieee80211com*,void*){}
int mwx_mac_wtbl_update(mwx_softc*, int wcid) {
    assert(wcid == 19);
    activation_steps.push_back(WTBL_UPDATE);
    return ETIMEDOUT; // Init historically ignores the WTBL poll return.
}
void mwx_diag17_checkpoint(mwx_softc*, int stage, uint32_t generation) {
    assert(stage == MWX_DIAG17_BSS_RESULT && generation == 81);
    activation_steps.push_back(stage);
}
void clear(){
    packets.clear();logs.clear();checkpoints.clear();phases.clear();
    activation_steps.clear();
    fail_cmd=fw_fail_cmd=skip_activation=bss_setup_seen=0;error_value=35;
    probe_no=fail_probe=send_fail_probe=empty_probe=0;
    frees=scans=legacy_calls=wait_calls=send_calls=mmio_reads=0;skip_cap=skip_reg=false;
    mmio_chipid=reply_val=0x7902;reply_reg=MT_HW_CHIPID;reply.length=512;
}
void sequence(std::initializer_list<uint32_t> expected){
    assert(packets.size()==expected.size());size_t i=0;
    for(auto cmd:expected)assert(packets[i++].cmd==cmd);
}
void samples(std::initializer_list<checkpoint> expected){
    assert(checkpoints==std::vector<checkpoint>(expected));
}
'''
old_function = function(baseline, "mt7921_mcu_uni_add_dev").replace(
    "mt7921_mcu_uni_add_dev(", "baseline_add_dev(", 1)
parts = [pre, bss, function(source, "mwx_mcu_diag_mmio_only", "static inline bool"),
         function(source, "mwx_mcu_diag_probe", "static int"),
         function(source, "mwx_mcu_diag_send_wait", "static int"),
         function(source, "mt7921_mcu_uni_add_dev"), old_function,
         function(source, "mwx_scan")]
parts.append(r'''
// Execute the activation block from mwx_init_hw with the real MCU builder.
static int activate(mwx_softc *sc) {
    mwx_node *mn;
    uint32_t diag_generation = 81;
    int rv;
''' + activation + r'''
    return 0;
}
''')
parts.append(r'''
int main(){
    static_assert(sizeof(mt76_connac_bss_basic_tlv)==32,"BSS wire layout");
    const uint32_t cap=MCU_CE_CMD_GET_NIC_CAPAB;
    const uint32_t dev=MCU_UNI_CMD_DEV_INFO_UPDATE,bss=MCU_UNI_CMD_BSS_INFO_UPDATE;
    mwx_softc sc{};sc.sc_hwtype=MWX_HW_MT7902;sc.sc_mcu_diag=1;
    sc.sc_ic.ic_opmode=IEEE80211_M_STA;sc.sc_lladdr[0]=0x50;
    mwx_vif vif{};mwx_node node{19};
    clear();assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==0);
    sequence({cap,dev,cap,bss,cap});assert(frees==3);
    assert(packets[1].bytes.size()==16 && packets[3].bytes.size()==36);
    clear();assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,0)==0);
    sequence({cap,bss,cap,dev,cap});assert(frees==3);
    // A failed checkpoint stops the actual caller at that phase.
    clear();fail_probe=1;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==35);
    sequence({cap});assert(frees==0);
    clear();fail_probe=2;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==35);
    sequence({cap,dev,cap});assert(frees==1);
    clear();fail_probe=3;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==35);
    sequence({cap,dev,cap,bss,cap});assert(frees==2);
    // Missing reply and send failure must not become successful liveness.
    clear();empty_probe=1;assert(mwx_mcu_diag_probe(&sc,"empty")==ENOENT);assert(frees==0);
    clear();reply.length=1;assert(mwx_mcu_diag_probe(&sc,"short")==EINVAL);assert(frees==1);reply.length=512;
    clear();send_fail_probe=1;assert(mwx_mcu_diag_probe(&sc,"send")==ENOMEM);assert(wait_calls==0);
    clear();skip_cap=true;assert(mwx_mcu_diag_probe(&sc,"skip")==EINVAL);assert(packets.empty());
    // Firmware status failure is distinct from a missing host reply.
    clear();fw_fail_cmd=dev;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==EIO);
    sequence({cap,dev});assert(frees==1);
    clear();fw_fail_cmd=bss;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==EIO);
    sequence({cap,dev,cap,bss});assert(frees==2);
    // Check the diagnosed Darwin error bug with probes disabled too.
    sc.sc_mcu_diag=0;
    clear();fail_cmd=bss;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,0)==35);
    sequence({bss});
    clear();fail_cmd=dev;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==35);
    sequence({dev});
    // Preserve the other chips' historical positive-error handling.
    sc.sc_hwtype=7921;sc.sc_mcu_diag=1;
    clear();fail_cmd=dev;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==0);
    sequence({dev,bss});assert(legacy_calls==2 && probe_no==0);
    // Only the initial MT7902 station BSS-enable indices differ on the wire.
    constexpr size_t bmc_offset = 4 + offsetof(mt76_connac_bss_basic_tlv, bmc_tx_wlan_idx);
    constexpr size_t sta_offset = 4 + offsetof(mt76_connac_bss_basic_tlv, sta_idx);
    int compared = 0;
    int zeroed = 0;
    for (int chip : {7902, 7921, 7922})
    for (int mode : {IEEE80211_M_STA, IEEE80211_M_MONITOR})
    for (int enabled : {0, 1})
    for (int diag : {0, 1, 2, 3, 4, 5, 6})
    for (int priv : {0, 1}) {
        sc.sc_hwtype = chip;
        sc.sc_ic.ic_opmode = mode;
        sc.sc_mcu_diag = diag;
        sc.sc_ic.ic_myaddr[0] = priv ? 0xaa : 0;
        clear();
        assert(baseline_add_dev(&sc, &vif, &node, enabled) == 0);
        auto reference = packets;
        clear();
        assert(mt7921_mcu_uni_add_dev(&sc, &vif, &node, enabled) == 0);

        std::vector<packet> actual;
        for (const auto &item : packets) {
            if (item.cmd != cap && item.cmd != MCU_CE_QUERY_REG_READ)
                actual.push_back(item);
        }
        assert(node.wcid == 19);
        assert(actual.size() == reference.size());
        for (size_t i = 0; i < actual.size(); ++i) {
            assert(actual[i].cmd == reference[i].cmd);
            if (chip == MWX_HW_MT7902 && mode == IEEE80211_M_STA &&
                enabled && actual[i].cmd == bss) {
                auto &bytes = reference[i].bytes;
                assert(bytes.at(bmc_offset) == 19 && bytes.at(bmc_offset + 1) == 0);
                assert(bytes.at(sta_offset) == 19 && bytes.at(sta_offset + 1) == 0);
                bytes.at(bmc_offset) = bytes.at(bmc_offset + 1) = 0;
                bytes.at(sta_offset) = bytes.at(sta_offset + 1) = 0;
                ++zeroed;
            }
            assert(actual[i].bytes == reference[i].bytes);
        }
        if (chip != MWX_HW_MT7902 || (diag < 4 && (diag != 3 || !enabled)))
            assert(checkpoints.empty());
        ++compared;
    }
    sc.sc_ic.ic_opmode = IEEE80211_M_STA;
    // Actual scan entry checks liveness before submitting/scanning state.
    media_entry media{};sc.sc_ic.ic_media.ifm_cur=&media;
    sc.sc_hwtype=7902;sc.sc_mcu_diag=1;sc.sc_ic.ic_if.if_flags=IFF_RUNNING;
    sc.sc_flags=0;sc.sc_ic.ic_state=0;
    clear();fail_probe=1;assert(mwx_scan(&sc)==35);assert(scans==0 && sc.sc_flags==0 && sc.sc_ic.ic_state==0);
    clear();assert(mwx_scan(&sc)==0);assert(scans==1 && sc.sc_flags==MWX_FLAG_SCANNING && sc.sc_ic.ic_state==IEEE80211_S_SCAN);
    sc.sc_flags=0;sc.sc_ic.ic_if.if_flags=0;
    clear();assert(mwx_scan(&sc)==0);assert(scans==0 && packets.empty());
    // Independent read-only probes validate a real response and its identity.
    const uint32_t reg=MCU_CE_QUERY_REG_READ;
    sc.sc_mcu_diag=2;
    clear();assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==0);
    sequence({reg,dev,reg,bss,reg});assert(frees==3);
    const uint8_t expected_reg[8]={0x00,0x02,0x01,0x70,0,0,0,0};
    assert(packets[0].bytes==std::vector<uint8_t>(expected_reg,expected_reg+8));
    assert((reg&0x10000)!=0); // QUERY bit: never the register-write command.
    clear();fail_probe=2;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==35);
    sequence({reg,dev,reg});assert(frees==1);
    clear();skip_reg=true;assert(mwx_mcu_diag_probe(&sc,"skip-reg")==EINVAL);
    assert(packets.empty() && frees==0);
    clear();skip_cap=true;assert(mwx_mcu_diag_probe(&sc,"skip-cap-only")==0);
    sequence({reg});assert(frees==1);
    clear();mmio_chipid=UINT32_MAX;assert(mwx_mcu_diag_probe(&sc,"gone")==EIO);
    assert(packets.empty() && frees==0);
    clear();mmio_chipid=0;assert(mwx_mcu_diag_probe(&sc,"wrong-chip")==EIO);
    assert(packets.empty());
    clear();reply_reg^=4;assert(mwx_mcu_diag_probe(&sc,"wrong-echo")==EIO);assert(frees==1);
    clear();reply_val^=1;assert(mwx_mcu_diag_probe(&sc,"wrong-value")==EIO);assert(frees==1);
    clear();reply.length=7;assert(mwx_mcu_diag_probe(&sc,"short-reg")==EINVAL);assert(frees==1);
    clear();empty_probe=1;assert(mwx_mcu_diag_probe(&sc,"empty-reg")==ENOENT);assert(frees==0);
    clear();send_fail_probe=1;assert(mwx_mcu_diag_probe(&sc,"send-reg")==ENOMEM);assert(wait_calls==0);
    sc.sc_ic.ic_if.if_flags=IFF_RUNNING;sc.sc_flags=0;sc.sc_ic.ic_state=0;
    clear();fail_probe=1;assert(mwx_scan(&sc)==35);assert(scans==0 && sc.sc_flags==0);
    clear();assert(mwx_scan(&sc)==0);assert(scans==1);
    // Mode 3 sends DEV and BSS consecutively and samples both results.
    sc.sc_mcu_diag=3;
    clear();assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==0);
    sequence({reg,dev,bss,reg});assert(frees==2);
    samples({{"pre-dev",0,1},{"dev-result",0,2},{"bss-result",0,3}});
    clear();fail_probe=1;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==35);
    sequence({reg});assert(checkpoints.empty());
    clear();fail_cmd=dev;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==35);
    sequence({reg,dev});samples({{"pre-dev",0,1},{"dev-result",35,2}});
    clear();fail_cmd=bss;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==35);
    sequence({reg,dev,bss});samples({{"pre-dev",0,1},{"dev-result",0,2},{"bss-result",35,3}});
    clear();fw_fail_cmd=bss;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==EIO);
    sequence({reg,dev,bss});samples({{"pre-dev",0,1},{"dev-result",0,2},{"bss-result",EIO,3}});
    clear();fail_probe=2;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==35);
    sequence({reg,dev,bss,reg});samples({{"pre-dev",0,1},{"dev-result",0,2},{"bss-result",0,3}});
    for(auto skip:{dev,bss}){
        clear();skip_activation=skip;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==EINVAL);
        assert(packets.empty() && checkpoints.empty());
    }
    clear();assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,0)==0);
    sequence({bss,dev});assert(checkpoints.empty());
    sc.sc_flags=0;sc.sc_ic.ic_state=0;
    clear();assert(mwx_mcu_diag_probe(&sc,"after-rx-setup")==0);
    assert(mwx_scan(&sc)==0 && scans==1 && packets.empty() && checkpoints.empty());
    // Modes 4 and 5 submit no probe at any normal phase, even in scan or stop.
    for(int mode:{4,5,6}){
    sc.sc_mcu_diag=mode;sc.sc_flags=0;sc.sc_ic.ic_state=0;
    clear();skip_cap=skip_reg=true;mmio_chipid=UINT32_MAX;fail_probe=1;
    for(auto phase:{"before-dev-enable","after-dev-enable","after-bss-enable",
                    "before-bss-disable","after-bss-disable","after-dev-disable",
                    "after-rx-setup","before-scan"}){
        assert(mwx_mcu_diag_probe(&sc,phase,false)==0);
        assert(mwx_mcu_diag_probe(&sc,phase,true)==0);
    }
    assert(mwx_scan(&sc)==0 && scans==1 && packets.empty());
    assert(wait_calls==0 && mmio_reads==0 && send_calls==0);
    clear();assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==0);
    sequence({dev,bss});samples({{"pre-dev",0,0},{"dev-result",0,1},{"bss-result",0,2}});
    assert(phases==std::vector<std::string>({"dev-enable","bss-enable"}));
    clear();assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,0)==0);
    sequence({bss,dev});samples({{"bss-disable-result",0,1},{"dev-disable-result",0,2}});
    assert(phases==std::vector<std::string>({"bss-disable","dev-disable"}));
    clear();fail_cmd=dev;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==35);
    sequence({dev});assert(probe_no==0);
    clear();fail_cmd=bss;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,0)==35);
    sequence({bss});assert(probe_no==0);
    clear();fw_fail_cmd=dev;assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,1)==0);
    sequence({dev,bss});assert(probe_no==0);
    assert(logs[1].find("dev-enable end rv=0 fw_status=0x00000001")!=std::string::npos);
    }
    // The activation checkpoint precedes the late WTBL update only on MT7902.
    sc.sc_vif.vif_mn.wcid = 19;
    sc.sc_mcu_diag = 6;
    for (int chip : {7902, 7921, 7922}) {
        sc.sc_hwtype = chip;
        const bool late_wtbl = chip == MWX_HW_MT7902;
        clear();assert(activate(&sc) == 0);
        sequence({dev, bss});
        if (late_wtbl)
            assert(activation_steps == std::vector<uint32_t>({dev, bss, MWX_DIAG17_BSS_RESULT, WTBL_UPDATE}));
        else
            assert(activation_steps == std::vector<uint32_t>({WTBL_UPDATE, dev, bss, MWX_DIAG17_BSS_RESULT}));

        for (uint32_t failed : {dev, bss}) {
            clear();fail_cmd = failed;error_value = late_wtbl ? 35 : -EIO;
            assert(activate(&sc) == error_value);
            std::vector<uint32_t> expected;
            if (!late_wtbl)
                expected.push_back(WTBL_UPDATE);
            expected.push_back(dev);
            if (failed == bss)
                expected.push_back(bss);
            assert(activation_steps == expected);
        }
    }
    puts("PASS: activation WTBL order and return handling on MT7902, MT7921 and MT7922");
    // Payload dump is bounded and rejects invalid null input.
    sc.sc_hwtype=7902;sc.sc_mcu_diag=1;uint8_t large[1000]{};
    clear();assert(mwx_mcu_diag_send_wait(&sc,"large",dev,large,sizeof(large))==0);
    assert(logs[0].substr(logs[0].find("payload=")+8).size()==129); // 128 hex chars + newline
    clear();assert(mwx_mcu_diag_send_wait(&sc,"bad",dev,nullptr,1)==EINVAL);assert(packets.empty());
    assert(compared == 168 && zeroed == 14);
    for(int mode:{0,1,2,3,4,5,6}) for(int chip:{7902,7921,7922})
        for(int opmode:{IEEE80211_M_STA,IEEE80211_M_MONITOR}) for(int enable:{0,1}){
            sc.sc_mcu_diag=mode;sc.sc_hwtype=chip;sc.sc_ic.ic_opmode=opmode;
            clear();
            assert(mt7921_mcu_uni_add_dev(&sc,&vif,&node,enable,81)==0);
            assert(bss_setup_seen==(mode==6 && chip==7902 && opmode==IEEE80211_M_STA &&
                enable ? 81U : 0U));
        }
    puts("PASS: original query modes, modes 4 through 6 with no diagnostic queries, activation and teardown order, 168 payload cases with 14 scoped BSS-enable variations, Darwin errors, scan gating and bounded dumps");
    puts("PASS: 84 chip, mode, station/monitor and enable/disable cases gate the BSS observation");
}
''')
out = root / "build/mt7902-mcu-phase-diagnostics" / datetime.now().strftime("%Y%m%d-%H%M%S-%f")
out.mkdir(parents=True, exist_ok=False)
cpp, obj, binary = (out / name for name in
                    ("mcu-phase-check.cpp", "mcu-phase-check.o", "mcu-phase-check"))
cpp.write_text("\n".join(parts))
commands = [
    ["clang++", "-std=c++14", "-Wno-macro-redefined", "-fsanitize=address,undefined",
     "-c", str(cpp), "-o", str(obj)],
    ["clang++", "-fsanitize=address,undefined", str(obj), "-o", str(binary)],
]
for label, cmd in zip(("compile", "link"), commands):
    result = subprocess.run(cmd, capture_output=True, text=True)
    (out / f"{label}.log").write_text(result.stdout + result.stderr)
    if result.returncode:
        raise SystemExit(result.stderr)
ran = subprocess.run([str(binary)], capture_output=True, text=True)
(out / "result.log").write_text(ran.stdout + ran.stderr)
(out / "inputs.json").write_text(json.dumps({
    "source_sha256": hashlib.sha256(source.encode()).hexdigest(),
    "baseline_file": str(baseline_path),
    "baseline_sha256": hashlib.sha256(baseline.encode()).hexdigest(),
    "build_commands": commands, "exit_code": ran.returncode,
}, indent=2) + "\n")
print(ran.stdout, end="")
print("Retained:", out)
if ran.returncode:
    raise SystemExit(ran.stderr or ran.returncode)
