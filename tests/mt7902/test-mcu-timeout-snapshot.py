"""Exercise actual MCU enqueue, DMA samples and timeout snapshots.

Only the normal enqueue code sees the MMIO write API. Generated sources,
object, executable and sanitizer logs remain in a fresh directory.
"""
from datetime import datetime
from pathlib import Path
import hashlib
import json
import re
import subprocess

root = Path(__file__).resolve().parents[2]
source_path = root / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp"
source = source_path.read_text()
registers = source_path.with_name("if_mwxreg.h").read_text()


def function(name, result):
    start = source.index("\n" + name + "(") + 1
    return result + "\n" + source[start:source.index("\n}", start) + 2]


def tx_definitions():
    prefixes = ("MCU_CMD_FIELD_", "MCU_Q_", "MCU_CMD_ACK", "MCU_CMD_UNI",
                "MCU_CMD_QUERY", "MCU_CMD_FW_SCATTER", "MCU_GET_EXT_CMD", "MCU_PQ_ID",
                "MCU_PKT_ID", "CMD_S2D_IDX_H2N", "MT_TXD0_TX_BYTES_MASK", "MT_TX_TYPE_CMD",
                "MT_TXD0_Q_IDX", "MT_TX_MCU_PORT_RX_Q0", "MT_TX_PORT_IDX_MCU",
                "MT_TXD1_LONG_FORMAT", "MT_HDR_FORMAT_CMD", "MT_DMA_CTL_SD_LEN",
                "MT_DMA_CTL_LAST_SEC", "MCU_CE_CMD_SET_EDCA_PARMS", "MCU_CE_CMD_START_HW_SCAN",
                "MCU_CE_CMD_CANCEL_HW_SCAN", "MCU_UNI_CMD_", "MCU_CE_QUERY_REG_READ",
                "MCU_CE_CMD_REG_READ", "MCU_CMD_PATCH_SEM_CONTROL", "MCU_CMD_PATCH_FINISH_REQ",
                "MCU_EXT_CMD_THERMAL_CTRL", "MCU_EXT_CMD_EFUSE_ACCESS", "MCU_EXT_CMD_SET_RX_PATH",
                "MCU_UNI_CMD_UNSOLICITED_EVENT", "MCU_UNI_EVENT_RESULT",
                "MCU_EVENT_", "MCU_EXT_EVENT_RATE_REPORT", "MCU_EXT_EVENT_ASSERT_DUMP")
    definitions = []
    lines = iter(registers.splitlines())
    for line in lines:
        match = re.match(r"#define\s+([A-Za-z_0-9]+)", line)
        if match and match[1].startswith(prefixes):
            definitions.append(line)
            while line.endswith("\\"):
                line = next(lines)
                definitions.append(line)
    for name in ("mwx_mcu_txd", "mwx_uni_txd"):
        start = registers.index("struct " + name + " {")
        end = registers.index("} __packed __aligned(4);", start)
        definitions.append(registers[start:end] + "} __attribute__((packed, aligned(4)));")
    for name in ("mwx_mcu_rxd", "mt7921_mcu_uni_event", "mt7921_mcu_reg_event"):
        start = registers.index("struct " + name + " {")
        end = registers.index("} __packed;", start)
        definitions.append(registers[start:end] + "} __packed;")
    return "\n".join(definitions) + "\n"


def scan_definitions():
    start = registers.index("struct mt76_connac_mcu_scan_ssid {")
    end = registers.index("struct mwx_patch_hdr {", start)
    return registers[start:end]


def trace_definitions():
    start = source.index("struct mwx_mcu_diag_scan_sample {")
    return source[start:source.index("int\tmwx_dma_tx_enqueue", start)]


def lifecycle_definitions():
    start = source.index("enum mwx_diag17_stage {")
    return source[start:source.index("struct mwx_softc {", start)]


def lifecycle_helpers():
    start = source.index("struct mwx_diag17_observation {")
    return source[start:source.index("\nint\nmwx_dma_tx_enqueue", start)]


# The snapshot must precede reset scheduling in both real timeout paths.
for name in ("mwx_mcu_wait_resp_int", "mwx_mcu_wait_resp_msg"):
    body = function(name, "int")
    assert body.index("mwx_mcu_diag_snapshot(sc,") < body.index("mwx_reset(sc);")

attach = function("mwx_attach", "bool")
assert attach.index('PE_parse_boot_argn("mtk7902mcudiag"') < attach.index("mwx_dma_alloc(sc)")
preinit = function("mwx_preinit", "int")
assert preinit.index("mwx_diag21_fw_advance(sc)") < preinit.index("mwx_init_hardware(sc)")
assert "__atomic_store_n(&sc->sc_mcu_diag_scan_epoch" in function("mwx_diag21_fw_advance", "static void")
assert "mwx_dma_enable(sc);" in function("mwx_dma_alloc", "int")
assert "mwx_dma_enable(sc);" in function("mwx_dma_reset", "int")
enable = function("mwx_dma_enable", "void")
assert enable.index("MT_WFDMA0_GLO_CFG_TX_DMA_EN") < enable.index("MT_WFDMA_DUMMY_CR")
assert enable.index("MT_WFDMA_DUMMY_CR") < enable.index('mwx_mcu_diag_activation_sample(sc, "dma-enable"')

for name, result, operation in (
    ("mwx_dma_disable", "int", "mwx_clear(sc, MT_WFDMA0_GLO_CFG"),
    ("mwx_pci_flr", "int", "dev->saveDeviceState()"),
    ("mwx_mcu_fw_pmctrl", "int", "mwx_write(sc, MT_CONN_ON_LPCTL"),
    ("mwx_mcu_drv_pmctrl", "int", "mwx_write(sc, MT_CONN_ON_LPCTL"),
    ("mwx_wfsys_reset", "int", "mwx_clear(sc, MT_WFSYS_SW_RST_B"),
    ("mt7921_mcu_init", "int", "mwx_write(sc, MT_TOP_LPCR_HOST_BAND0"),
    ("mwx_mcu_set_deep_sleep", "int", "mwx_mcu_send_msg(sc,"),
    ("MtkMwx::suspend", "void", "mwx_stop(ifp)"),
    ("MtkMwx::resume", "void", "mwx_mcu_fw_pmctrl(sc)"),
):
    body = function(name, result)
    assert body.index("mwx_mcu_diag_host_change(sc,") < body.index(operation)

init_hw = function("mwx_init_hw", "int")
assert init_hw.index("mwx_diag17_invalidate(sc)") < init_hw.index("mwx_preinit(sc)")
assert init_hw.index("mt7921_mcu_set_channel_domain(sc)") < init_hw.index("mwx_mt7902_start_rx_path")
assert re.search(r"rv = mwx_mt7902_start_rx_path\(sc, diag_generation\);\s+if \(rv\)\s+return rv;\s+"
                 r"rv = mt7921_mcu_set_rate_txpower\(sc\);", init_hw)
assert init_hw.count("mt7921_mcu_set_chan_info(sc, MCU_EXT_CMD_SET_RX_PATH)") == 1
assert init_hw.index("ifp->if_flags |= IFF_RUNNING") < init_hw.index("MWX_DIAG17_SETUP_END")
assert init_hw.index("MWX_DIAG17_SETUP_END") < init_hw.index("ieee80211_begin_scan(ifp)")
assert "MWX_DIAG17_SCAN_DEFERRED" in function("mwx_newstate_task", "void")
assert "MWX_DIAG17_SCAN_IDLE" in function("mwx_end_scan_task", "void")
for name, operation in (
    ("mwx_stop", "mwx_start(ifp)"),
    ("mwx_reset", "task_add(sc->sc_nswq"),
    ("MtkMwx::suspend", 'mwx_mcu_diag_host_change(sc, "suspend")'),
    ("MtkMwx::detach", "pci_intr_disestablish"),
):
    body = function(name, "void")
    assert body.index("mwx_diag17_invalidate(") < body.index(operation)
detach = function("MtkMwx::detach", "void")
assert detach.index("pci_intr_disestablish") < detach.index("mwx_diag17_fini(com)")
assert detach.index("mwx_diag17_fini(com)") < detach.index("mwx_dma_free(com)")
intr = function("mwx_intr", "int")
assert intr.index("irq.sample_time = mach_absolute_time()") < intr.index("MT_WFDMA0_HOST_INT_ENA")
assert intr.index("mwx_diag21_irq_enter(sc, irq)") < intr.index("/* ack interrupts */")
assert "mwx_dma_rx_done(sc, &sc->sc_rxfwdlq, irq)" in intr
rx_done = function("mwx_dma_rx_done", "void")
assert "mwx_dma_rx_process(sc, &ml, irq, q == &sc->sc_rxfwdlq)" in rx_done
assert "mwx_mcu_rx_event(sc, m, irq, shared_ring)" in function("mwx_dma_rx_process", "void")

pre = r'''
#include <cassert>
#include <cstdint>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <functional>
#include <string>
#include <vector>
#include <unordered_map>
using IOReturn = int;
#define MT_PACKET_ID_MASK 0x7f
#define MT_PACKET_ID_FIRST 3
#define KASSERT(x) assert(x)
#define nitems(x) (sizeof(x)/sizeof((x)[0]))
#define SEC_TO_NSEC(x) (x)
#define DEVNAME(sc) "mwx-test"
#define MWX_HW_MT7902 7902
#define AIRPORT_WCL 1
#define __packed __attribute__((packed))
#define IEEE80211_ADDR_LEN 6
#define ETHER_ADDR_LEN 6
#define IEEE80211_NWID_LEN 32
#define IEEE80211_CHAN_MAX 255
#define IEEE80211_M_STA 1
#define IEEE80211_CHAN_2GHZ 0x0080
#define IEEE80211_CHAN_5GHZ 0x0100
#define CMD_CBW_20MHZ 0
#define CH_SWITCH_NORMAL 0
#define MWX_FLAG_SCANNING 1
#define MWX_FLAG_BGSCAN 2
#define MT_WFDMA0_HOST_INT_STA 0xd4200
#define MT_WFDMA0_HOST_INT_ENA 0xd4204
#define MT_WFDMA0_GLO_CFG 0xd4208
#define MT_WFDMA0_GLO_CFG_TX_DMA_EN 1
#define MT_WFDMA0_GLO_CFG_RX_DMA_EN 4
#define MT_WFDMA_DUMMY_CR 0x54000120
#define MT_CONN_ON_LPCTL 0x7c060010
#define MT_MCU_CMD 0xd41f0
#define MT_DMA_CTL_DMA_DONE (1U << 31)
#define MT_DMA_CPU_IDX 8
#define MT_DMA_DMA_IDX 12
#define MT_INT_RX_DONE_WM (1U << 0)
#define MT_INT_RX_DONE_WM2 (1U << 22)
#define MT7921_MCU_RXD_SIZE (6 * sizeof(uint32_t))
#define le32toh(x) (x)
#define le16toh(x) (x)
struct mwx_desc {uint32_t buf0,ctrl,buf1,info;};
struct mbuf {alignas(4) uint8_t data[2048];int len;};
struct dma_map {
    int dm_nsegs,dm_mapsize;
    struct {uint64_t ds_addr;uint32_t ds_len;} dm_segs[3];
};
struct mwx_queue_data {void *md_mbuf,*md_txwi;dma_map *md_map;};
struct mwx_queue {
    unsigned mq_regbase,mq_prod,mq_cons,mq_count;
    mwx_desc *mq_desc;mwx_queue_data *mq_data;
    dma_map *mq_map;int mq_wakeme;
};
struct ieee80211_channel {unsigned ic_flags,ic_freq;};
struct ieee80211com {
    bool ic_wcl_scan_requested,ic_wcl_join_requested,ic_wcl_scan_active,ic_wcl_scan_restricted;
    unsigned ic_wcl_scan_ssid_length,ic_wcl_scan_channels;
    uint8_t ic_wcl_scan_ssid[IEEE80211_NWID_LEN];
    ieee80211_channel ic_channels[IEEE80211_CHAN_MAX+1];
    ieee80211_channel *ic_ibss_chan;
    int ic_opmode;
};
struct IOSimpleLock {bool held;};
IOSimpleLock *IOSimpleLockAlloc(){return new IOSimpleLock{};}
void IOSimpleLockLock(IOSimpleLock *lock){assert(!lock->held);lock->held=true;}
void IOSimpleLockUnlock(IOSimpleLock *lock){assert(lock->held);lock->held=false;}
void IOSimpleLockFree(IOSimpleLock *lock){assert(!lock->held);delete lock;}
using thread_call_param_t = void *;
using call_func = void (*)(thread_call_param_t,thread_call_param_t);
struct call_t {call_func fn;void *arg;uint64_t deadline;bool pending,running;};
using thread_call_t = call_t *;
#define THREAD_CALL_PRIORITY_KERNEL 0
#define THREAD_CALL_OPTIONS_ONCE 0
#define NSEC_PER_MSEC 1000000
static uint64_t simulated_time;
static bool fail_timer;
thread_call_t thread_call_allocate_with_options(call_func fn,void *arg,int,int){
    return fail_timer ? nullptr : new call_t{fn,arg,0,false,false};
}
bool thread_call_enter_delayed(thread_call_t call,uint64_t deadline){
    bool pending=call->pending;call->pending=true;call->deadline=deadline;return pending;
}
bool thread_call_cancel(thread_call_t call){
    bool pending=call->pending;call->pending=false;return pending;
}
void thread_call_free(thread_call_t call){assert(!call->pending && !call->running);delete call;}
void clock_interval_to_absolutetime_interval(unsigned count,unsigned scale,uint64_t *result){
    *result=static_cast<uint64_t>(count)*scale;
}
void absolutetime_to_nanoseconds(uint64_t value,uint64_t *result){*result=value;}
static thread_call_t dequeued_call;
void IOSleep(int){
    assert(dequeued_call && dequeued_call->running);
    auto *call=dequeued_call;dequeued_call=nullptr;
    call->fn(call->arg,nullptr);call->running=false;
}
static void expire(thread_call_t call,uint64_t at){
    assert(call->pending && !call->running && call->deadline<=at);
    simulated_time=at;call->pending=false;call->running=true;
    call->fn(call->arg,nullptr);call->running=false;
}
''' + lifecycle_definitions() + r'''
struct mwx_softc {
    int sc_hwtype,sc_mcu_diag,sc_suspended,sc_resetting,sc_log_evt;
    uint32_t sc_mcu_diag_snapshots,sc_mcu_diag_samples,sc_mcu_diag_host_changes;
    bool sc_mcu_diag_tx_armed;
    uint32_t sc_mcu_diag_phase_tx,sc_mcu_diag_ordinary_tx;
    uint32_t sc_mcu_diag_scan_epoch,sc_mcu_diag_glo_writes,sc_mcu_diag_glo_logs;
    mwx_diag17 sc_diag17;
    uint32_t sc_intr_mask,sc_rx_pkt_event,sc_scan_done_count,sc_scan_last_ieee80211_nodes;
    uint32_t sc_rx_pkt_normal,sc_rx_fill_fail;
    int sc_scan_task;
    mwx_queue sc_rxfwdlq,sc_txmcuq,sc_txfwdlq;
    uint32_t sc_mcu_seq,sc_log_mcu_tx,sc_skip_cmd[16];
    uint32_t sc_flags;
    uint8_t sc_scan_seq_num;
    int sc_dmat,sc_n_skip_cmd,sc_st,sc_memh;
    ieee80211com sc_ic;
    struct {bool has_2ghz,has_5ghz;uint8_t num_streams,antenna_mask;} sc_capa;
    struct {
        mbuf *mcu_m;
        uint32_t mcu_cmd,mcu_int;
        uint8_t mcu_done;
        mwx_rx_path_reply mcu_rx_path_reply;
    } sc_mcu_wait[16];
};
struct mwx_mcu_diag_tx;
static void mwx_mcu_diag_snapshot(mwx_softc*,const char*,uint32_t=0,int=0);
static void mwx_mcu_diag_activation_sample(mwx_softc*,const char*,int,const mwx_mcu_diag_tx* = nullptr);
static std::vector<std::string> logs;
static std::vector<uint32_t> reads;
static std::vector<std::pair<char,uint32_t>> actions;
static std::unordered_map<uint32_t,uint32_t> mmio;
static int resets,frees,sleeps;
static int wakeups;
static std::function<int()> mcu_wait_hook;
static mwx_queue *retry_queue;
static mwx_softc *retry_after_reload;
static void (*retry_hook)();
static mwx_softc *retry_after_reload_for_hook;
uint64_t mach_absolute_time(){return simulated_time ? simulated_time : actions.size();}
uint32_t mwx_reg_addr(mwx_softc*,uint32_t reg){return reg;}
uint32_t bus_space_read_4(int,int,uint32_t reg) {
    reads.push_back(reg);actions.emplace_back('r',reg);return mmio.at(reg);
}
void bus_space_write_4(int,int,uint32_t,uint32_t);
void logger(mwx_softc*,const char *fmt,...) {
    char line[2048];va_list ap;va_start(ap,fmt);
    vsnprintf(line,sizeof(line),fmt,ap);va_end(ap);logs.emplace_back(line);
    actions.emplace_back('l',0);
}
#define MWX_DEV_LOG(...) logger(__VA_ARGS__)
#define printf(...) ((void)0)
int tsleep_nsec(void *channel,int,const char*,int){
    ++sleeps;
    if(mcu_wait_hook)
        return mcu_wait_hook();
    if(retry_queue && retry_queue==channel){
        retry_queue->mq_cons=1;retry_queue->mq_prod=38;retry_queue=nullptr;
        if(retry_after_reload){
            retry_after_reload->sc_mcu_diag_scan_epoch+=2;
            retry_after_reload=nullptr;
        }
        if(retry_hook){auto hook=retry_hook;retry_hook=nullptr;hook();}
        return 0;
    }
    return 35;
}
void m_freem(mbuf*){++frees;}
void wakeup(void*){++wakeups;}
void mwx_reset(mwx_softc*){++resets;logs.emplace_back("RESET");}
void clear(){logs.clear();reads.clear();actions.clear();resets=frees=sleeps=0;}
'''
transport = r'''
#define htole16(x) (x)
#define htole32(x) (x)
#define mtod(m,t) reinterpret_cast<t>((m)->data)
#define MWX_LOG(...) ((void)0)
#define M_DONTWAIT 0
#define MSEC_TO_NSEC(x) (x)
#define BUS_DMA_WRITE 1
#define BUS_DMA_NOWAIT 2
#define BUS_DMASYNC_PREWRITE 1
#define BUS_DMASYNC_POSTWRITE 2
static int load_error;
static unsigned doorbells;
static uint32_t glo_after_doorbell;
static bool allocation_error;
static std::function<void()> tx_doorbell_hook;
static mbuf tx_frame;
void bus_space_write_4(int,int,uint32_t reg,uint32_t val){
    actions.emplace_back('w',reg);
    mmio[reg]=val;
    if(reg!=0x308 && reg!=0x408)return;
    ++doorbells;
    if(glo_after_doorbell)
        mmio[MT_WFDMA0_GLO_CFG]=glo_after_doorbell;
    else
        mmio[reg-MT_DMA_CPU_IDX+MT_DMA_DMA_IDX]=val;
    if(tx_doorbell_hook)
        tx_doorbell_hook();
}
int bus_dmamap_load_mbuf(int,dma_map*,mbuf*,int){return load_error;}
void bus_dmamap_sync(int,dma_map*,int,int,int){}
void bus_dmamap_unload(int,dma_map*){}
int splnet(){return 0;}
void splx(int){}
int m_defrag(mbuf*,int){return ENOMEM;}
int mbuf_pkthdr_len(mbuf*m){return m->len;}
int mbuf_len(mbuf*m){return m->len;}
int mwx_count_nodes(ieee80211com*){return 2;}
int systq, scheduled;
void task_add(int,int*){++scheduled;}
void mbuf_setlen(mbuf*m,int len){m->len=len;}
void mbuf_pkthdr_setlen(mbuf*m,int len){m->len=len;}
mbuf *m_pullup(mbuf *m,int len){return len<=m->len ? m : nullptr;}
void m_adj(mbuf *m,int len){
    assert(len>=0 && len<=m->len);
    m->len-=len;memmove(m->data,m->data+len,m->len);
}
size_t m_leadingspace(mbuf*){return 128;}
mbuf *m_prepend(mbuf*m,int length,int){
    memmove(m->data+length,m->data,m->len);m->len+=length;return m;
}
mbuf *MCLGETL(void*,int,int){return nullptr;}
int mbuf_copydata(mbuf*,int,int,void*){return ENOMEM;}
mbuf *mwx_mcu_alloc_msg(size_t len){
    if(allocation_error)return nullptr;
    tx_frame.len=static_cast<int>(len);return &tx_frame;
}
struct mwx_mcu_diag_scan;
int mwx_mcu_send_mbuf(mwx_softc*,uint32_t,mbuf*,int*,const char* = nullptr,
    const mwx_mcu_diag_scan* = nullptr, mwx_diag21_request* = nullptr, bool = false);
int mwx_mcu_send_msg(mwx_softc*,uint32_t,void*,size_t,int*,const char* = nullptr,
    mwx_diag21_request* = nullptr, bool = false);
void mt7921_mcu_scan_event(mwx_softc*,mbuf*);
void mt7921_mcu_low_power_event(mwx_softc*,mbuf*){}
void mt7921_mcu_tx_done_event(mwx_softc*,mbuf*){}
char nmx_wifi_band='2';
bool IEEE80211_IS_CHAN_2GHZ(ieee80211_channel*c){return c->ic_freq<5000;}
uint8_t ieee80211_mhz2ieee(unsigned freq,int){return (freq-2407)/5;}
unsigned ieee80211_ieee2mhz(unsigned channel,unsigned band){
    if(band==IEEE80211_CHAN_5GHZ)
        return 5000+5*channel;
    return channel==14 ? 2484 : 2407+5*channel;
}
static bool rx_path_arg_present;
static int rx_path_arg;
static unsigned rx_path_arg_reads;
void PE_parse_boot_argn(const char *key,void *value,size_t size){
    if(strcmp(key,"mtk7902rxpath")!=0)
        return;
    ++rx_path_arg_reads;
    assert(size==sizeof(rx_path_arg));
    if(rx_path_arg_present)
        memcpy(value,&rx_path_arg,size);
}
namespace AirportWCL {
bool scanUsesProbes(bool requested,bool active){return requested && active;}
bool scanChannelSelected(unsigned,bool,uint8_t){return true;}
}
'''
main = r'''
int main(){
    mwx_desc desc[2]{{1,2,3,4},{5,6,7,8}};
    mwx_queue_data data[2]{{desc},{nullptr}};
    mwx_softc sc{};sc.sc_hwtype=7902;sc.sc_mcu_diag=2;
    sc.sc_intr_mask=0x55;sc.sc_rx_pkt_event=13;
    sc.sc_rxfwdlq={0x500,12,1,2,desc,data};
    sc.sc_txmcuq={0x300,39,39,256,nullptr,nullptr};
    mmio={{MT_WFDMA0_HOST_INT_STA,1},{MT_WFDMA0_HOST_INT_ENA,0x55},
          {MT_WFDMA0_GLO_CFG,5},{MT_CONN_ON_LPCTL,0},{MT_MCU_CMD,0},
          {MT_WFDMA_DUMMY_CR,2},
          {0x508,12},{0x50c,13},{0x308,39},{0x30c,39}};
    clear();mwx_mcu_diag_snapshot(&sc,"first");
    assert(sc.sc_mcu_diag_snapshots==1 && reads.size()==9 && logs.size()==3);
    assert(logs[2].find("idx=1")!=std::string::npos);
    assert(logs[2].find("has-buffer=0")!=std::string::npos);
    auto first_reads=reads;
    // An untrusted hardware index never indexes a descriptor array.
    mmio[0x50c]=UINT32_MAX;sc.sc_rxfwdlq.mq_cons=UINT32_MAX;
    clear();mwx_mcu_diag_snapshot(&sc,"invalid-index");
    assert(reads==first_reads && logs.size()==2);
    sc.sc_rxfwdlq.mq_cons=0;sc.sc_rxfwdlq.mq_count=0;
    clear();mwx_mcu_diag_snapshot(&sc,"zero-count");assert(logs.size()==2);
    sc.sc_rxfwdlq.mq_count=2;sc.sc_rxfwdlq.mq_desc=nullptr;
    clear();mwx_mcu_diag_snapshot(&sc,"null-desc");assert(logs.size()==2);
    assert(sc.sc_mcu_diag_snapshots==4);
    clear();mwx_mcu_diag_snapshot(&sc,"budget");assert(reads.empty() && logs.empty());
    for(int chip:{7902,7921,7922})for(int mode:{0,1,2,3,4,5})for(int suspended:{0,1}){
        sc.sc_mcu_diag_snapshots=0;sc.sc_hwtype=chip;sc.sc_mcu_diag=mode;
        sc.sc_suspended=suspended;clear();mwx_mcu_diag_snapshot(&sc,"gates");
        bool enabled=chip==7902 && mode>=2 && !suspended;
        assert(reads.empty()!=enabled);
        clear();sc.sc_mcu_diag_samples=sc.sc_mcu_diag_host_changes=0;
        mwx_mcu_diag_host_change(&sc,"test-transition");
        assert(sc.sc_mcu_diag_host_changes==(chip==7902 && mode>=3));
        assert(reads.empty());
        clear();mwx_mcu_diag_activation_sample(&sc,"test-sample",0);
        assert(reads.empty()!=(chip==7902 && mode>=3 && !suspended));
    }
    sc.sc_hwtype=7902;sc.sc_mcu_diag=2;sc.sc_suspended=0;
    sc.sc_mcu_diag_snapshots=0;sc.sc_rxfwdlq.mq_desc=desc;
    sc.sc_rxfwdlq.mq_data=nullptr;sc.sc_rxfwdlq.mq_cons=0;
    clear();mwx_mcu_diag_snapshot(&sc,"null-data");assert(logs.size()==3);
    assert(logs[2].find("has-buffer=0")!=std::string::npos);
    // Execute both actual wait timeout paths. Snapshot logs precede reset.
    for(int which:{0,1}){
        sc.sc_mcu_diag_snapshots=0;clear();mbuf *response=nullptr;
        int rv=which?mwx_mcu_wait_resp_msg(&sc,0x500c0,1,&response):
            mwx_mcu_wait_resp_int(&sc,0x20001,1,nullptr);
        assert(rv==35 && resets==1 && sleeps==1 && frees==0);
        assert(reads.size()==11 && logs.size()==4 && logs.back()=="RESET");
        assert(logs[0].find("0013 timeout snapshot")!=std::string::npos);
        assert(response==nullptr);
    }
    sc.sc_mcu_diag=3;sc.sc_mcu_diag_samples=0;sc.sc_mcu_diag_host_changes=1;
    mmio[0x50c]=13;
    clear();mwx_mcu_diag_activation_sample(&sc,"dma-enable",0);
    const std::vector<uint32_t> expected_reads = {
        MT_WFDMA0_GLO_CFG, MT_CONN_ON_LPCTL, MT_WFDMA_DUMMY_CR,
        MT_WFDMA0_HOST_INT_STA, MT_WFDMA0_HOST_INT_ENA,
        0x308, 0x30c, 0x508, 0x50c,
    };
    assert(reads==expected_reads && logs.size()==1);
    assert(logs[0].find("host=1 glo=0x00000005 own=0x00000000 dummy=0x00000002")!=std::string::npos);
    assert(logs[0].find("tx=39/39 event=12/13 cons=0 events=13")!=std::string::npos);
    clear();mwx_mcu_diag_host_change(&sc,"dma-disable-force");
    assert(reads.empty() && logs[0].find("transition #2 dma-disable-force")!=std::string::npos);
    mmio[MT_WFDMA0_GLO_CFG]=0x5030b870;
    clear();mwx_mcu_diag_activation_sample(&sc,"dev-result",0);
    assert(logs[0].find("host=2 glo=0x5030b870")!=std::string::npos);
    sc.sc_mcu_diag_host_changes=32;sc.sc_mcu_diag_samples=16;
    clear();mwx_mcu_diag_host_change(&sc,"late-transition");
    mwx_mcu_diag_activation_sample(&sc,"bss-result",35);
    assert(sc.sc_mcu_diag_host_changes==33 && reads.empty() && logs.empty());
    for(int which:{0,1}){
        sc.sc_mcu_diag_snapshots=0;clear();
        int rv=which?mwx_mcu_wait_resp_msg(&sc,0x500c0,1,nullptr):
            mwx_mcu_wait_resp_int(&sc,0x20002,1,nullptr);
        assert(rv==35 && resets==1 && reads.size()==12 && logs.size()==5 && logs.back()=="RESET");
        assert(logs[0].find("glo=0x5030b870")!=std::string::npos);
        assert(logs[2].find("host=33 dummy=0x00000002")!=std::string::npos);
    }
    sc.sc_mcu_diag=4;sc.sc_mcu_diag_host_changes=7;
    const mwx_mcu_diag_tx ordinary{nullptr,0x40003,9,false,38,39};
    const mwx_mcu_diag_tx teardown{"bss-disable",0x20002,10,true,39,40};
    for(int i=0;i<8;i++){
        clear();mwx_mcu_diag_activation_sample(&sc,"ordinary",0,&ordinary);
        assert(reads==expected_reads && logs.size()==1);
        assert(logs[0].find("cmd=0x00040003 seq=9 wait=0 slot=38 next=39 host=7")!=std::string::npos);
    }
    clear();mwx_mcu_diag_activation_sample(&sc,"ordinary",0,&ordinary);
    assert(logs.empty() && reads.empty());
    clear();mwx_mcu_diag_activation_sample(&sc,"bss-disable",0,&teardown);
    assert(sc.sc_mcu_diag_tx_armed && reads==expected_reads && logs.size()==1);
    assert(logs[0].find("bss-disable #1 cmd=0x00020002 seq=10 wait=1 slot=39 next=40")!=std::string::npos);
    for(int which:{0,1}){
        sc.sc_mcu_diag_snapshots=0;clear();
        int rv=which?mwx_mcu_wait_resp_msg(&sc,0x4008a,11,nullptr):
            mwx_mcu_wait_resp_int(&sc,0x20002,10,nullptr);
        assert(rv==35 && resets==1 && logs.size()==5 && logs.back()=="RESET");
        assert(logs[0].find("glo=0x5030b870")!=std::string::npos);
        assert(logs[2].find(which?"wait-msg #1 cmd=0x0004008a seq=11":"wait-int #1 cmd=0x00020002 seq=10")!=std::string::npos);
        assert(logs[2].find("host=7 dummy=0x00000002")!=std::string::npos);
    }
    sc.sc_mcu_diag=2;
    // Normal replies and old mode do not acquire diagnostic state.
    mbuf reply;sc.sc_mcu_wait[1].mcu_done=1;sc.sc_mcu_wait[1].mcu_m=&reply;
    sc.sc_mcu_wait[1].mcu_int=123;uint32_t value=0;clear();
    assert(mwx_mcu_wait_resp_int(&sc,0x20001,1,&value)==0);
    assert(value==123 && frees==1 && reads.empty() && resets==0);
    sc.sc_mcu_wait[1].mcu_done=1;sc.sc_mcu_wait[1].mcu_m=&reply;
    mbuf *response=nullptr;clear();
    assert(mwx_mcu_wait_resp_msg(&sc,0x500c0,1,&response)==0);
    assert(response==&reply && frees==0 && reads.empty() && resets==0);
    sc.sc_mcu_diag=1;sc.sc_mcu_diag_snapshots=0;clear();
    assert(mwx_mcu_wait_resp_int(&sc,0x20001,1,nullptr)==35);
    assert(reads.size()==2 && logs.size()==1 && logs[0]=="RESET");

    // Execute the real send and DMA enqueue paths, including a busy retry.
    mwx_desc tx_desc[40]{};
    dma_map map{1,64,{{0x1000,16},{0x1100,16},{0x1200,16}}};
    mwx_queue_data tx_data[40]{};
    for(auto& entry:tx_data)entry.md_map=&map;
    sc.sc_txmcuq={0x300,36,36,40,tx_desc,tx_data,&map,0};
    sc.sc_txfwdlq={0x400,0,0,40,tx_desc,tx_data,&map,0};
    sc.sc_mcu_diag=4;sc.sc_mcu_diag_tx_armed=false;
    sc.sc_mcu_diag_phase_tx=sc.sc_mcu_diag_ordinary_tx=0;
    sc.sc_log_mcu_tx=96;sc.sc_mcu_seq=5;
    int seq=-1;
    uint8_t req[4]={0xaa,0xbb,0xcc,0xdd};
    clear();assert(mwx_mcu_send_msg(&sc,0x4000f,req,sizeof(req),nullptr)==0);
    assert(reads.empty() && logs.empty() && doorbells==1);
    assert(sc.sc_txmcuq.mq_prod==37 && sc.sc_mcu_seq==6);
    clear();assert(mwx_mcu_send_msg(&sc,0x20001,req,sizeof(req),&seq,"dev-enable")==0);
    assert(seq==7 && sc.sc_mcu_diag_tx_armed && doorbells==2);
    assert(logs[0].find("dev-enable #1 cmd=0x00020001 seq=7 wait=1 slot=37 next=38")!=std::string::npos);
    assert(memcmp(tx_frame.data+sizeof(mwx_uni_txd),req,sizeof(req))==0);
    assert(tx_desc[37].buf0==0x1000 && tx_data[37].md_mbuf==&tx_frame);
    clear();assert(mwx_mcu_send_msg(&sc,0x20002,req,sizeof(req),&seq,"bss-enable")==0);
    assert(seq==8 && doorbells==3);
    assert(logs[0].find("bss-enable #2 cmd=0x00020002 seq=8 wait=1 slot=38 next=39")!=std::string::npos);
    assert(logs[0].find("tx=39/39")!=std::string::npos);

    // Failed or skipped sends consume no trace rows or doorbells.
    sc.sc_n_skip_cmd=1;sc.sc_skip_cmd[0]=MCU_CE_CMD_SET_EDCA_PARMS;
    clear();assert(mwx_mcu_send_msg(&sc,MCU_CE_CMD_SET_EDCA_PARMS,req,sizeof(req),nullptr)==0);
    assert(reads.empty() && logs.size()==1 && doorbells==3 && sc.sc_txmcuq.mq_prod==39);
    load_error=ENOMEM;
    clear();assert(mwx_mcu_send_msg(&sc,0x4000a,req,sizeof(req),nullptr)==ENOMEM);
    assert(reads.empty() && logs.empty() && frees==1 && doorbells==3);
    load_error=0;

    // A real fire-and-forget scan writes two descriptors across wrap.
    // An earlier enqueue attempt sees no space and uses a different slot.
    sc.sc_txmcuq.mq_prod=37;sc.sc_txmcuq.mq_cons=38;
    retry_queue=&sc.sc_txmcuq;map.dm_nsegs=3;
    clear();assert(mwx_mcu_send_msg(&sc,MCU_CE_CMD_START_HW_SCAN,req,sizeof(req),nullptr)==0);
    assert(sleeps==1 && !retry_queue && sc.sc_txmcuq.mq_wakeme==1 && doorbells==4);
    assert(logs[0].find("ordinary #1 cmd=0x00040003 seq=11 wait=0 slot=38 next=0")!=std::string::npos);
    assert(tx_desc[38].buf0==0x1000 && tx_desc[39].buf0==0x1200);
    assert(memcmp(tx_frame.data+sizeof(mwx_mcu_txd),req,sizeof(req))==0);
    map.dm_nsegs=1;
    sc.sc_mcu_diag_ordinary_tx=8;sc.sc_txmcuq.mq_cons=39;
    clear();assert(mwx_mcu_send_msg(&sc,0x20002,req,sizeof(req),&seq,"bss-disable")==0);
    assert(logs[0].find("bss-disable #3 cmd=0x00020002 seq=12 wait=1 slot=0 next=1")!=std::string::npos);
    clear();assert(mwx_mcu_send_msg(&sc,MCU_CMD_FW_SCATTER,req,sizeof(req),nullptr)==0);
    assert(reads.empty() && logs.empty() && doorbells==6);
    for(int mode:{0,1,2,3}){
        sc.sc_mcu_diag=mode;clear();
        assert(mwx_mcu_send_msg(&sc,0x40003,req,sizeof(req),nullptr)==0);
        assert(reads.empty() && logs.empty());
    }
    puts("PASS: actual MCU enqueue and wrapped descriptors, skip and error paths, fire-and-forget, bounded read-only samples, teardown and both pre-recovery wait paths");

    // GLO_CFG writes preserve their original bus operations and return values.
    using action = std::pair<char,uint32_t>;
    const uint32_t glo=MT_WFDMA0_GLO_CFG;
    const std::vector<action> rmw_actions={{'r',glo},{'w',glo},{'l',0}};
    sc.sc_mcu_diag=5;mmio[glo]=0x5030b875;
    clear();assert(mwx_clear(&sc,glo,5)==0x5030b870);
    assert(actions==rmw_actions && mmio[glo]==0x5030b870);
    assert(logs[0].find("before=0x5030b875 requested=0x5030b870 value=0x00000000 mask=0x00000005 enable_delta=0x5")!=std::string::npos);
    clear();assert(mwx_set(&sc,glo,5)==0x5030b875);
    assert(actions==rmw_actions && mmio[glo]==0x5030b875);
    clear();assert(mwx_rmw(&sc,glo,1,5)==0x5030b871);
    assert(actions==rmw_actions && mmio[glo]==0x5030b871);
    clear();mwx_write(&sc,glo,0x5030b875);
    assert((actions==std::vector<action>{{'w',glo},{'l',0}}));
    assert(logs[0].find("kind=direct before_valid=0")!=std::string::npos);
    assert(logs[0].find("requested=0x5030b875")!=std::string::npos);
    for(unsigned i=4;i<20;i++){
        clear();mwx_set(&sc,glo,5);
        assert(logs.size()==(i<16?1:0) && reads.size()==1);
    }
    assert(sc.sc_mcu_diag_glo_writes==20);
    for(int chip:{7902,7921,7922})for(int mode:{0,1,2,3,4,5}){
        sc.sc_hwtype=chip;sc.sc_mcu_diag=mode;
        if(chip==7902 && mode==5)continue;
        clear();mwx_clear(&sc,glo,5);
        assert((actions==std::vector<action>{{'r',glo},{'w',glo}}));
        assert(sc.sc_mcu_diag_glo_writes==20);
    }

    // Compare the real scan payloads as mode 5 instruments the real doorbell.
    sc.sc_hwtype=7902;sc.sc_mcu_diag=4;
    sc.sc_ic.ic_wcl_scan_requested=true;sc.sc_ic.ic_wcl_scan_active=true;
    sc.sc_ic.ic_channels[1]={1,2412};
    sc.sc_txmcuq.mq_cons=1;sc.sc_txmcuq.mq_prod=38;
    sc.sc_scan_seq_num=0;sc.sc_mcu_seq=8;sc.sc_flags=0;
    sc.sc_mcu_diag_scan_epoch=2;
    sc.sc_mcu_diag_ordinary_tx=8;
    clear();assert(mt7921_mcu_hw_scan(&sc,0)==0);
    const std::vector<uint8_t> reference(tx_frame.data,tx_frame.data+tx_frame.len);
    assert(reads.empty() && logs.size()==1 && sc.sc_mcu_diag_scan_epoch==2);
    const unsigned original_doorbells=doorbells;
    sc.sc_mcu_diag=5;
    sc.sc_scan_seq_num=0;sc.sc_mcu_seq=8;sc.sc_flags=0;
    allocation_error=true;
    clear();assert(mt7921_mcu_hw_scan(&sc,0)==ENOMEM && reads.empty() && actions.empty());
    allocation_error=false;
    sc.sc_n_skip_cmd=1;sc.sc_skip_cmd[0]=MCU_CE_CMD_START_HW_SCAN;
    clear();assert(mt7921_mcu_hw_scan(&sc,0)==0);
    assert(reads.empty() && doorbells==original_doorbells && sc.sc_mcu_diag_scan_epoch==2);
    sc.sc_n_skip_cmd=0;
    load_error=ENOMEM;
    clear();assert(mt7921_mcu_hw_scan(&sc,0)==ENOMEM);
    assert(reads.size()==9 && logs.size()==1 && frees==1 && sc.sc_flags==0);
    assert(doorbells==original_doorbells && sc.sc_mcu_diag_scan_epoch==2);
    load_error=0;

    // The first successful scan wraps two descriptors after one EBUSY retry.
    sc.sc_scan_seq_num=0;sc.sc_mcu_seq=8;
    sc.sc_txmcuq.mq_prod=37;sc.sc_txmcuq.mq_cons=38;
    retry_queue=&sc.sc_txmcuq;map.dm_nsegs=3;
    sc.sc_mcu_diag_host_changes=7;
    mmio[glo]=0x5030b875;glo_after_doorbell=0x5030b870;
    mmio[0x308]=mmio[0x30c]=38;
    clear();assert(mt7921_mcu_hw_scan(&sc,0)==0);
    assert(reference==std::vector<uint8_t>(tx_frame.data,tx_frame.data+tx_frame.len));
    assert(sleeps==1 && doorbells==original_doorbells+1 && sc.sc_txmcuq.mq_prod==0);
    assert(sc.sc_mcu_diag_scan_epoch==3 && sc.sc_mcu_diag_glo_writes==20);
    assert(tx_desc[38].buf0==0x1000 && tx_desc[39].buf0==0x1200);
    assert(reads.size()==27 && logs.size()==4);
    size_t write_pos=0, writes=0;
    for(size_t i=0;i<actions.size();i++){
        if(actions[i].first=='w'){++writes;write_pos=i;}
    }
    assert(writes==1 && actions[write_pos]==action('w',0x308));
    assert(actions[write_pos-1]==action('r',glo) && actions[write_pos+1]==action('r',glo));
    for(size_t i=write_pos+1;i<write_pos+10;i++)assert(actions[i].first=='r');
    assert(actions[write_pos+10].first=='l');
    const std::string correlation="scan_seq=1 cmd=0x00040003 mcu_seq=9 slot=38 next=0 host=7 glo_writes=20";
    assert(logs[1].find("0016 scan request fw=1 ticks=0 source=scan bg=0")!=std::string::npos);
    assert(logs[2].find("0016 scan pre-doorbell fw=1 ticks="+std::to_string(write_pos-1))!=std::string::npos);
    assert(logs[3].find("0016 scan post-doorbell fw=1 ticks="+std::to_string(write_pos+1))!=std::string::npos);
    for(unsigned i=1;i<4;i++)assert(logs[i].find(correlation)!=std::string::npos);
    assert(logs[1].find("glo=0x5030b875")!=std::string::npos);
    assert(logs[2].find("glo=0x5030b875")!=std::string::npos);
    assert(logs[3].find("glo=0x5030b870")!=std::string::npos);
    assert(logs[2].find("tx=38/38")!=std::string::npos);
    assert(logs[3].find("tx=0/38")!=std::string::npos);
    map.dm_nsegs=1;sc.sc_txmcuq.mq_cons=39;
    clear();assert(mt7921_mcu_hw_scan(&sc,0)==0);
    assert(reads.empty() && logs.size()==1 && doorbells==original_doorbells+2);

    // Filter autonomous/suspended scans. An epoch switch while waiting cannot
    // attach the previous firmware instance's request sample to a new one.
    sc.sc_mcu_diag_scan_epoch=4;
    sc.sc_ic.ic_wcl_scan_requested=false;
    clear();assert(mt7921_mcu_hw_scan(&sc,0)==0 && reads.empty());
    sc.sc_ic.ic_wcl_join_requested=true;sc.sc_suspended=true;
    clear();assert(mt7921_mcu_hw_scan(&sc,1)==0 && reads.empty());
    sc.sc_suspended=false;
    sc.sc_txmcuq.mq_prod=37;sc.sc_txmcuq.mq_cons=38;
    retry_queue=&sc.sc_txmcuq;retry_after_reload=&sc;
    clear();assert(mt7921_mcu_hw_scan(&sc,1)==0);
    assert(sleeps==1 && reads.size()==9 && logs.size()==1);
    assert(sc.sc_mcu_diag_scan_epoch==6);
    sc.sc_txmcuq.mq_cons=1;sc.sc_txmcuq.mq_prod=38;
    clear();assert(mt7921_mcu_hw_scan(&sc,1)==0);
    assert(reads.size()==27 && sc.sc_mcu_diag_scan_epoch==7 && logs.size()==4);
    assert(logs[1].find("0016 scan request fw=3 ticks=0 source=join bg=1")!=std::string::npos);
    puts("PASS: requested-scan MMIO order and correlation, independent per-firmware budget, scan byte parity, retry/skip/failure paths, and no added MMIO writes");
    // Exercise mode 6 against the real START_HW_SCAN, CANCEL_HW_SCAN and
    // scan event paths with an independent clock and a controllable timer.
    auto ms=[](uint64_t elapsed){return elapsed*NSEC_PER_MSEC;};
    auto contains=[](const std::string &needle){
        for(const auto& log:logs)if(log.find(needle)!=std::string::npos)return true;
        return false;
    };
    auto count_writes=[](){
        unsigned count=0;
        for(auto action:actions)if(action.first=='w')++count;
        return count;
    };
    auto count_dummy_reads=[](){
        unsigned count=0;
        for(auto reg:reads)if(reg==MT_WFDMA_DUMMY_CR)++count;
        return count;
    };
    const std::vector<uint32_t> setup_reads{glo,MT_CONN_ON_LPCTL,MT_WFDMA_DUMMY_CR};
    auto setup=[](mwx_softc &device){
        auto generation=mwx_diag17_invalidate(&device);
        mwx_diag17_checkpoint(&device,MWX_DIAG17_BSS_RESULT,generation);
        mwx_diag17_checkpoint(&device,MWX_DIAG17_SETUP_END,generation);
        mwx_diag17_checkpoint(&device,MWX_DIAG17_SCAN_DEFERRED);
        return generation;
    };
    auto complete=[](mwx_softc &device,uint8_t seq,size_t length=sizeof(mt76_connac_hw_scan_done)){
        mbuf event{};event.len=length;
        auto *d=mtod(&event,mt76_connac_hw_scan_done*);
        d->seq_num=seq;d->complete_channel_num=41;
        mt7921_mcu_scan_event(&device,&event);
    };
    sc.sc_mcu_diag=6;sc.sc_mcu_diag_scan_epoch=2;
    sc.sc_mcu_diag_ordinary_tx=8;sc.sc_mcu_diag_snapshots=4;
    sc.sc_mcu_diag_host_changes=8;sc.sc_mcu_diag_glo_writes=5;
    sc.sc_ic.ic_wcl_scan_requested=sc.sc_ic.ic_wcl_scan_active=true;
    sc.sc_ic.ic_wcl_join_requested=false;
    sc.sc_scan_seq_num=0;sc.sc_mcu_seq=8;
    sc.sc_rxfwdlq.mq_desc=desc;sc.sc_rxfwdlq.mq_cons=1;
    sc.sc_txmcuq.mq_cons=sc.sc_txmcuq.mq_prod=38;
    glo_after_doorbell=0;mmio[glo]=0x5030b875;mmio[MT_WFDMA_DUMMY_CR]=2;
    simulated_time=ms(1000);
    fail_timer=true;clear();mwx_diag17_init(&sc);
    assert(!sc.sc_diag17.lock && reads.empty() && contains("diagnostics unavailable"));
    fail_timer=false;
    clear();mwx_diag17_init(&sc);
    assert(contains("0017 diagnostics ready") && reads.empty());
    auto &diag=sc.sc_diag17;
    auto call=diag.call;
    uint32_t first_setup=setup(sc);
    assert(call->pending && call->deadline==ms(1002));
    assert(contains("stage=bss-result") && contains("stage=setup-end") &&
        contains("stage=scan-deferred") && contains("dummy=0x00000002 dummy_status=valid") &&
        reads.size()==9 && count_dummy_reads()==3 && count_writes()==0);
    clear();mwx_diag17_checkpoint(&sc,MWX_DIAG17_SCAN_DEFERRED);
    assert(reads.empty());
    for(unsigned i=0;i<3;i++){
        clear();mwx_diag17_checkpoint(&sc,MWX_DIAG17_SCAN_IDLE);
        assert(i<2 ? reads==setup_reads && contains("stage=scan-idle") : reads.empty());
        assert(count_writes()==0);
    }
    clear();expire(call,ms(1002));
    assert(contains("target_ms=2 since_setup_ms=2") && reads==setup_reads &&
        diag.inflight==1 && count_writes()==0);
    mmio[MT_WFDMA_DUMMY_CR]=UINT32_MAX;
    clear();expire(call,ms(1027));
    assert(contains("target_ms=20 since_setup_ms=27") && reads==setup_reads &&
        contains("dummy=0xffffffff dummy_status=invalid") &&
        call->deadline==ms(1050) && diag.inflight==1);
    mmio[MT_WFDMA_DUMMY_CR]=2;
    clear();expire(call,ms(1252));
    assert(!call->pending && diag.inflight==0 && contains("target_ms=250 since_setup_ms=252"));

    allocation_error=true;clear();
    assert(mt7921_mcu_hw_scan(&sc,0)==ENOMEM && diag.serial==0 && actions.empty());
    allocation_error=false;
    sc.sc_n_skip_cmd=1;sc.sc_skip_cmd[0]=MCU_CE_CMD_START_HW_SCAN;clear();
    assert(mt7921_mcu_hw_scan(&sc,0)==0 && diag.serial==0 && count_writes()==0);
    sc.sc_n_skip_cmd=0;
    load_error=ENOMEM;clear();
    assert(mt7921_mcu_hw_scan(&sc,0)==ENOMEM && diag.serial==0 && count_writes()==0);
    load_error=0;
    sc.sc_scan_seq_num=0;sc.sc_mcu_seq=8;
    sc.sc_txmcuq.mq_prod=37;sc.sc_txmcuq.mq_cons=38;retry_queue=&sc.sc_txmcuq;
    for(unsigned i=0;i<6;i++){
        simulated_time=ms(1300+i*3000);
        clear();assert(mt7921_mcu_hw_scan(&sc,0)==0);
        assert(diag.serial==i+1 && count_writes()==1 && !diag.overdue);
        // Only the original first-scan triplet reads DUMMY at the doorbell.
        assert(count_dummy_reads()==(i==0 ? 3 : 0) &&
            contains("dummy=0x00000000 dummy_status=unsampled"));
        if(i==0){
            assert(sleeps==1 && diag.history[0].slot==38 && diag.history[0].next==39);
            assert(reference==std::vector<uint8_t>(tx_frame.data,tx_frame.data+tx_frame.len));
        }
        sc.sc_txmcuq.mq_cons=sc.sc_txmcuq.mq_prod;
        auto& r=diag.history[i];
        assert(r.generation==first_setup && r.browse && !r.join && r.seq==i+1 &&
            r.state==MWX_DIAG17_PENDING && r.tx.tx_cpu==r.tx.tx_dma);
        simulated_time+=ms(2600);
        if(i==0){
            complete(sc,r.seq+1);
            complete(sc,r.seq,1);
            assert(r.state==MWX_DIAG17_PENDING);
        }
        clear();complete(sc,r.seq);
        assert(contains("0017 scan done") && r.state==MWX_DIAG17_DONE &&
            r.finished==simulated_time && !call->pending && count_writes()==0);
    }
    assert(scheduled==8 && sc.sc_scan_done_count==8);
    mwx_diag17_invalidate(&sc); // MAC-change stop
    simulated_time+=ms(100);
    uint32_t second_setup=setup(sc);
    assert(second_setup>first_setup && diag.history[5].state==MWX_DIAG17_DONE);
    sc.sc_ic.ic_wcl_scan_requested=false;sc.sc_ic.ic_wcl_join_requested=true;
    simulated_time+=ms(1);
    clear();assert(mt7921_mcu_hw_scan(&sc,0)==0 && count_writes()==1 && sleeps==0);
    const auto &join=diag.history[6];
    assert(join.generation==second_setup && join.id==7 && join.seq==7 && !join.browse &&
        join.join && join.tx.tx_cpu==join.tx.tx_dma && join.state==MWX_DIAG17_PENDING);
    clear();expire(call,diag.start+ms(250));
    assert(contains("target_ms=250") && !contains("0017 overdue id="));
    desc[1].ctrl=MT_DMA_CTL_DMA_DONE;
    mmio[MT_WFDMA0_HOST_INT_STA]=5;mmio[MT_MCU_CMD]=0x40;
    clear();expire(call,join.submitted+ms(6004));
    assert(diag.overdue && !call->pending && count_writes()==0 && count_dummy_reads()==0 && resets==0);
    assert(contains("0017 overdue id=7") && contains("desc_valid=1 ctrl=0x80000000 done=1") &&
        contains("int_sta=0x00000005") && contains("mcu=0x00000040"));
    assert(contains("0017 scan history-done id=6") && contains("0017 scan history-submit id=7"));
    assert(!contains("0017 scan history-done id=7"));
    clear();complete(sc,join.seq);
    assert(join.state==MWX_DIAG17_DONE && !contains("0017 overdue id="));
    mwx_diag17_invalidate(&sc,true);mwx_diag17_fini(&sc);
    assert(!diag.lock && diag.inflight==0);

    // Second setup keeps sampling even if the first setup was invalidated.
    // Fix the firmware consumer at the prior index to model the reboot stall.
    sc.sc_diag17={};mwx_diag17_init(&sc);call=diag.call;
    simulated_time=ms(40000);mmio[glo]=0x5030b875;
    uint32_t stale_setup=setup(sc);
    call->pending=false;call->running=true; // callback dequeued, yet to run
    mwx_diag17_invalidate(&sc);
    clear();mwx_diag17_checkpoint(&sc,MWX_DIAG17_SETUP_END,stale_setup);
    assert(reads.empty() && !diag.active);
    simulated_time+=ms(25);
    second_setup=setup(sc);
    clear();call->fn(call->arg,nullptr);call->running=false;
    assert(reads.empty() && diag.inflight==1); // stale callback cannot read
    mmio[MT_WFDMA_DUMMY_CR]=0x80000002;
    clear();expire(call,diag.start+ms(151));
    assert(contains("target_ms=150 since_setup_ms=151") && reads==setup_reads);
    uint64_t last_enabled=diag.last_enabled.sample_time;
    mmio[glo]=glo_after_doorbell=0x5030b870;
    mmio[MT_WFDMA_DUMMY_CR]=0;
    clear();expire(call,diag.start+ms(201));
    assert(diag.first_disabled.sample_time==simulated_time &&
        diag.last_enabled.dummy==0x80000002 && diag.last_enabled.dummy_sampled &&
        diag.first_disabled.dummy==0 && diag.first_disabled.dummy_sampled &&
        contains("last_enabled_ticks="+std::to_string(last_enabled)) &&
        contains("host=8 glo_writes=5") &&
        contains("dummy=0x00000000 dummy_status=valid last_enabled_dummy=0x80000002 last_enabled_dummy_status=valid") &&
        reads==setup_reads && count_writes()==0);
    mmio[0x30c]=sc.sc_txmcuq.mq_prod;
    sc.sc_txmcuq.mq_cons=sc.sc_txmcuq.mq_prod;
    clear();assert(mt7921_mcu_hw_scan(&sc,0)==0 && count_writes()==1 && sleeps==0);
    assert(diag.history[0].tx.tx_cpu!=diag.history[0].tx.tx_dma &&
        diag.history[0].generation==second_setup);
    assert(!contains("first-disabled"));
    clear();
    sc.sc_rxfwdlq.mq_cons=UINT32_MAX;
    expire(call,diag.history[0].deadline);
    assert(contains("desc_valid=0") && !contains("overdue event-desc") && count_writes()==0);
    mwx_diag17_invalidate(&sc,true);mwx_diag17_fini(&sc);glo_after_doorbell=0;
    sc.sc_rxfwdlq.mq_cons=1;

    // Stale cancel tokens, sequence wrapping, completion at its deadline,
    // background threshold, and a detached callback already dequeued.
    sc.sc_diag17={};mwx_diag17_init(&sc);call=diag.call;
    simulated_time=ms(50000);mmio[glo]=0x5030b875;setup(sc);
    clear();expire(call,diag.start+ms(250));
    sc.sc_scan_seq_num=127;sc.sc_txmcuq.mq_cons=sc.sc_txmcuq.mq_prod;
    clear();assert(mt7921_mcu_hw_scan(&sc,1)==0);
    assert(diag.history[0].seq==0 && call->deadline==simulated_time+ms(15000));
    uint64_t cancel_id=mwx_diag17_cancel_id(&sc,0);
    load_error=ENOMEM;assert(mt7921_mcu_hw_scan_cancel(&sc)==ENOMEM);
    assert(diag.history[0].state==MWX_DIAG17_PENDING && call->pending);
    load_error=0;assert(mt7921_mcu_hw_scan_cancel(&sc)==0);
    assert(diag.history[0].state==MWX_DIAG17_CANCELED && !call->pending);
    sc.sc_scan_seq_num=127;sc.sc_txmcuq.mq_cons=sc.sc_txmcuq.mq_prod;
    assert(mt7921_mcu_hw_scan(&sc,0)==0);
    mwx_diag17_cancel(&sc,cancel_id);
    assert(diag.history[1].state==MWX_DIAG17_PENDING);
    clear();complete(sc,0);
    assert(contains("ambiguous completion") && diag.history[1].state==MWX_DIAG17_PENDING);
    simulated_time=diag.history[1].deadline;
    complete(sc,0);
    assert(diag.history[1].state==MWX_DIAG17_DONE && !call->pending && !diag.overdue);
    for(unsigned i=0;i<mwx_diag17_history_size+1;i++){
        sc.sc_txmcuq.mq_cons=sc.sc_txmcuq.mq_prod;
        clear();assert(mt7921_mcu_hw_scan(&sc,0)==0);
        complete(sc,sc.sc_scan_seq_num);
        assert(!contains("0017 scan submit") || diag.serial<=mwx_diag17_history_size);
        simulated_time+=ms(1);
    }
    assert(diag.serial==mwx_diag17_history_size+3 && diag.history[0].id==mwx_diag17_history_size+1);

    sc.sc_txmcuq.mq_prod=37;sc.sc_txmcuq.mq_cons=38;retry_queue=&sc.sc_txmcuq;
    retry_after_reload=&sc;
    retry_hook=[](){mwx_diag17_invalidate(retry_after_reload_for_hook);};
    retry_after_reload_for_hook=&sc;
    uint64_t before_retry=diag.serial;
    clear();assert(mt7921_mcu_hw_scan(&sc,0)==0);
    assert(sleeps==1 && count_writes()==1 && diag.serial==before_retry && !call->pending);
    simulated_time+=ms(1);setup(sc);
    call->pending=false;call->running=true;dequeued_call=call;
    clear();mwx_diag17_invalidate(&sc,true);mwx_diag17_fini(&sc);
    assert(reads.empty() && count_writes()==0 && !diag.lock && diag.inflight==0 && !dequeued_call);
    puts("PASS: actual mode 6 scan/MCU paths, bounded DUMMY reads, raw enabled-to-disabled pair and read validity, retained browse-to-join history, read-only overdue snapshot and stale timer/retry teardown");

    sc.sc_diag17={};
    sc.sc_log_evt=128;
    mwx_diag17_init(&sc);
    call=diag.call;
    const auto bss_cmd=MCU_UNI_CMD_BSS_INFO_UPDATE;
    auto new_bss=[&](){
        simulated_time+=ms(500);
        sc.sc_txmcuq.mq_cons=sc.sc_txmcuq.mq_prod;
        return mwx_diag21_request{mwx_diag17_invalidate(&sc),0,0};
    };
    auto send_bss=[&](mwx_diag21_request &req,int &seq){
        return mwx_mcu_send_msg(&sc,bss_cmd,nullptr,0,&seq,"bss-enable",&req);
    };
    auto event=[&](uint8_t eid,uint8_t seq,uint8_t option,uint8_t cid,
        const mwx_diag21_irq &irq,bool shared=true){
        mbuf message{};
        message.len=MT7921_MCU_RXD_SIZE+sizeof(mwx_mcu_rxd)+sizeof(mt7921_mcu_uni_event);
        auto *header=reinterpret_cast<mwx_mcu_rxd*>(message.data+MT7921_MCU_RXD_SIZE);
        header->len=sizeof(mwx_mcu_rxd)+sizeof(mt7921_mcu_uni_event);
        header->eid=eid;header->seq=seq;header->option=option;
        reinterpret_cast<mt7921_mcu_uni_event*>(header+1)->cid=cid;
        mwx_mcu_rx_event(&sc,&message,irq,shared);
        // The fake mbuf has automatic storage and m_freem is a counter.
        if(seq && sc.sc_mcu_wait[seq].mcu_m)
            sc.sc_mcu_wait[seq].mcu_m=nullptr;
    };
    auto irq=[&](uint32_t status){
        mwx_diag21_irq entry{simulated_time,status,status & sc.sc_intr_mask};
        mwx_diag21_irq_enter(&sc,entry);
        return entry;
    };
    auto bss_request=new_bss();
    int bss_seq=0;
    clear();
    assert(send_bss(bss_request,bss_seq)==0 && count_writes()==1);
    const auto submitted=diag.bss.submitted;
    assert(call->pending && call->deadline==submitted+ms(25));
    assert(!diag.active && diag.bss_pending && diag.bss.request.ticket==bss_request.ticket);
    clear();
    unsigned pending_wakeups=wakeups;
    mcu_wait_hook=[&](){
        simulated_time=submitted+ms(8);
        auto tx_irq=irq(0x100);
        event(MCU_UNI_EVENT_RESULT,0,MCU_UNI_CMD_UNSOLICITED_EVENT,2,tx_irq);
        assert(wakeups==pending_wakeups && diag.bss_pending);
        sc.sc_rxfwdlq.mq_cons=1;
        desc[0].ctrl=0x40000000;
        desc[1].ctrl=MT_DMA_CTL_DMA_DONE | 0x40000000;
        mmio[0x50c]=0;
        mmio[MT_WFDMA0_HOST_INT_STA]=MT_INT_RX_DONE_WM;
        mmio[MT_WFDMA0_HOST_INT_ENA]=sc.sc_intr_mask=MT_INT_RX_DONE_WM;
        expire(call,submitted+ms(29));
        assert(reads.size()==7 && count_writes()==0 && !call->pending);
        assert(contains("target_ms=25 elapsed_us=29000") && contains("desc_valid=1 cons=1"));
        assert(contains("ctrl=0xc0000000 done=1 next_desc=0 next_ctrl=0x40000000 next_done=0"));
        assert(contains("irq_entries=1 event_irq_entries=0") && contains("unsolicited=1"));
        assert(desc[1].ctrl==0xc0000000 && sc.sc_rxfwdlq.mq_cons==1);
        assert(mmio[MT_WFDMA0_HOST_INT_STA]==MT_INT_RX_DONE_WM);
        simulated_time=submitted+ms(118);
        auto event_irq=irq(MT_INT_RX_DONE_WM);
        simulated_time+=ms(1);
        event(MCU_UNI_EVENT_RESULT,bss_seq,MCU_UNI_CMD_EVENT,2,event_irq);
        assert(wakeups==pending_wakeups+1 && !diag.bss_pending && diag.bss.matched);
        return 0;
    };
    uint32_t bss_status=UINT32_MAX;
    assert(mwx_mcu_wait_resp_int(&sc,bss_cmd,bss_seq,&bss_status)==0 && bss_status==0);
    mcu_wait_hook=nullptr;
    mwx_diag21_finish(&sc,bss_request,bss_seq,0);
    assert(contains("dispatch_us=119000 rv=0 matched=1 shared_ring=1"));
    assert(contains("dispatch_irq_cause=0x00000001") && contains("event_irq_entries=1"));

    bss_request=new_bss();
    assert(send_bss(bss_request,bss_seq)==0);
    clear();simulated_time+=ms(13);
    auto fast_irq=irq(MT_INT_RX_DONE_WM);
    event(MCU_UNI_EVENT_RESULT,bss_seq,MCU_UNI_CMD_EVENT,2,fast_irq);
    assert(mwx_mcu_wait_resp_int(&sc,bss_cmd,bss_seq,&bss_status)==0 && sleeps==0);
    mwx_diag21_finish(&sc,bss_request,bss_seq,0);
    assert(!call->pending && reads.empty() && count_writes()==0);
    assert(contains("sample_ticks=0") && contains("dispatch_us=13000") && contains("matched=1"));

    for(unsigned mismatch=0;mismatch<4;mismatch++){
        bss_request=new_bss();
        assert(send_bss(bss_request,bss_seq)==0);
        clear();simulated_time+=ms(5);
        auto entry=irq(MT_INT_RX_DONE_WM);
        if(mismatch==0){
            event(MCU_UNI_EVENT_RESULT,(bss_seq%15)+1,MCU_UNI_CMD_EVENT,2,entry);
            assert(diag.bss_pending && diag.bss.dispatch==0);
        }else{
            event(MCU_UNI_EVENT_RESULT,bss_seq,mismatch==1 ? MCU_UNI_CMD_UNSOLICITED_EVENT :
                MCU_UNI_CMD_EVENT,mismatch==2 ? 1 : 2,entry,mismatch!=3);
            assert(!diag.bss_pending && !diag.bss.matched);
        }
        mwx_diag21_finish(&sc,bss_request,bss_seq,0);
        assert(!call->pending && reads.empty() && contains("matched=0"));
    }

    bss_request=new_bss();
    sc.sc_n_skip_cmd=1;sc.sc_skip_cmd[0]=bss_cmd;
    clear();
    assert(send_bss(bss_request,bss_seq)==0 && !call->pending && count_writes()==0 && reads.empty());
    sc.sc_n_skip_cmd=0;
    load_error=ENOMEM;
    bss_request=new_bss();clear();
    assert(send_bss(bss_request,bss_seq)==ENOMEM && !call->pending && count_writes()==0 && reads.empty());
    load_error=0;

    bss_request=new_bss();
    assert(send_bss(bss_request,bss_seq)==0 && call->pending);
    sc.sc_mcu_seq=bss_seq-1;
    sc.sc_n_skip_cmd=1;sc.sc_skip_cmd[0]=MCU_CE_CMD_SET_EDCA_PARMS;
    clear();
    assert(mwx_mcu_send_msg(&sc,sc.sc_skip_cmd[0],nullptr,0,nullptr)==0);
    mwx_diag21_finish(&sc,bss_request,bss_seq,0);
    assert(!call->pending && !diag.bss_pending && reads.empty() && !contains("0021 BSS"));
    sc.sc_n_skip_cmd=0;

    auto stale=new_bss();
    auto current=new_bss();
    clear();
    assert(send_bss(stale,bss_seq)==0 && !call->pending && count_writes()==1);
    sc.sc_txmcuq.mq_cons=sc.sc_txmcuq.mq_prod;
    assert(send_bss(current,bss_seq)==0 && call->pending);
    mwx_diag21_fw_advance(&sc);
    assert(!call->pending && !diag.bss_pending && !diag.bss.submitted);
    mwx_diag21_finish(&sc,current,bss_seq,0);
    assert(!contains("0021 BSS"));

    bss_request=new_bss();
    assert(send_bss(bss_request,bss_seq)==0 && call->pending);
    call->pending=false;call->running=true;
    current=new_bss();
    assert(send_bss(current,bss_seq)==0 && call->pending && diag.inflight==2);
    const auto new_deadline=call->deadline;
    clear();call->fn(call->arg,nullptr);call->running=false;
    assert(reads.empty() && call->pending && call->deadline==new_deadline && diag.inflight==1);
    sc.sc_rxfwdlq.mq_cons=UINT32_MAX;
    clear();expire(call,new_deadline);
    assert(count_writes()==0 && contains("desc_valid=0") && contains("elapsed_us=25000"));
    sc.sc_rxfwdlq.mq_cons=1;
    mwx_diag21_finish(&sc,current,bss_seq,0);

    bss_request=new_bss();
    assert(send_bss(bss_request,bss_seq)==0 && call->pending);
    sc.sc_suspended=1;
    clear();expire(call,diag.bss.deadline);
    assert(reads.empty() && !diag.bss_pending && !call->pending);
    sc.sc_suspended=0;

    bss_request=new_bss();
    assert(send_bss(bss_request,bss_seq)==0 && call->pending);
    call->pending=false;call->running=true;dequeued_call=call;
    clear();mwx_diag17_invalidate(&sc,true);mwx_diag17_fini(&sc);
    assert(reads.empty() && count_writes()==0 && !diag.lock && diag.inflight==0 && !dequeued_call);

    sc.sc_diag17={};mwx_diag17_init(&sc);call=diag.call;
    for(unsigned i=0;i<=mwx_diag21_limit;i++){
        bss_request=new_bss();
        clear();
        assert(send_bss(bss_request,bss_seq)==0 && count_writes()==1);
        assert(call->pending==(i<mwx_diag21_limit));
        mwx_diag21_finish(&sc,bss_request,bss_seq,0);
        assert(contains("0021 BSS result")==(i<mwx_diag21_limit));
    }
    mwx_diag17_invalidate(&sc,true);mwx_diag17_fini(&sc);
    puts("PASS: BSS slow/fast dispatch, one read-only MMIO sample with true elapsed time, IRQ and unsolicited correlation, strict reply matching, skips, errors, sequence reuse, stale setup, firmware rollover, suspend, detach and bounded output");

    mwx_softc rx{};
    rx.sc_hwtype=7902;rx.sc_ic.ic_opmode=IEEE80211_M_STA;
    rx.sc_capa={true,true,1,1};
    rx.sc_ic.ic_channels[1]={IEEE80211_CHAN_2GHZ,2412};
    rx.sc_ic.ic_channels[36]={IEEE80211_CHAN_5GHZ|0x4000,5180};
    rx.sc_ic.ic_ibss_chan=&rx.sc_ic.ic_channels[1];
    rx.sc_txmcuq={0x300,0,0,40,tx_desc,tx_data,&map,0};
    rx.sc_rxfwdlq={0x500,0,0,2,desc,data};
    const auto before_rx=doorbells;
    assert(mwx_mt7902_start_rx_path(&rx,10)==0 && rx_path_arg_reads==1);
    assert(contains("RX path disabled") && doorbells==before_rx);
    rx_path_arg_present=true;
    for(int disabled:{0,2,-1}){
        rx_path_arg=disabled;clear();
        assert(mwx_mt7902_start_rx_path(&rx,10)==0);
        assert(contains("RX path disabled") && doorbells==before_rx);
    }
    rx_path_arg=1;
    for(int chip:{7902,7921,7922})for(int mode:{1,2,3}){
        if(chip==7902 && mode==IEEE80211_M_STA)
            continue;
        rx.sc_hwtype=chip;rx.sc_ic.ic_opmode=mode;clear();
        const auto reads_before=rx_path_arg_reads;
        assert(mwx_mt7902_start_rx_path(&rx,10)==0 && doorbells==before_rx);
        assert(rx_path_arg_reads==reads_before && logs.empty());
    }
    rx.sc_hwtype=7902;rx.sc_ic.ic_opmode=IEEE80211_M_STA;
    ieee80211_channel foreign{IEEE80211_CHAN_2GHZ,2412};
    for(auto *invalid:{static_cast<ieee80211_channel *>(nullptr),&foreign,
        &rx.sc_ic.ic_channels[0],&rx.sc_ic.ic_channels[2]}){
        rx.sc_ic.ic_ibss_chan=invalid;clear();
        assert(mwx_mt7902_start_rx_path(&rx,11)==EINVAL);
        assert(contains("reason=initial-channel") && doorbells==before_rx);
    }
    auto &ch1=rx.sc_ic.ic_channels[1];
    rx.sc_ic.ic_ibss_chan=&ch1;
    ch1.ic_freq=2413;clear();
    assert(mwx_mt7902_start_rx_path(&rx,11)==EINVAL && contains("reason=initial-channel"));
    ch1.ic_freq=2412;ch1.ic_flags|=IEEE80211_CHAN_5GHZ;clear();
    assert(mwx_mt7902_start_rx_path(&rx,11)==EINVAL && contains("reason=initial-channel"));
    ch1.ic_flags=IEEE80211_CHAN_2GHZ;rx.sc_capa.has_2ghz=false;clear();
    assert(mwx_mt7902_start_rx_path(&rx,11)==EINVAL && contains("reason=initial-channel"));
    rx.sc_capa.has_2ghz=true;
    rx.sc_ic.ic_channels[37]={IEEE80211_CHAN_5GHZ,5185};
    rx.sc_ic.ic_ibss_chan=&rx.sc_ic.ic_channels[37];clear();
    assert(mwx_mt7902_start_rx_path(&rx,11)==EINVAL && contains("reason=initial-channel"));
    rx.sc_ic.ic_ibss_chan=&ch1;
    for(uint8_t mask:{0,3,255}){
        rx.sc_capa.antenna_mask=mask;clear();
        assert(mwx_mt7902_start_rx_path(&rx,11)==EINVAL);
        assert(contains("reason=stream-mask") && doorbells==before_rx);
    }
    rx.sc_capa.antenna_mask=1;
    rx.sc_n_skip_cmd=1;rx.sc_skip_cmd[0]=MCU_EXT_CMD_SET_RX_PATH;clear();
    assert(mwx_mt7902_start_rx_path(&rx,11)==EINVAL && contains("reason=mtk_skip"));
    rx.sc_n_skip_cmd=0;
    allocation_error=true;clear();
    assert(mwx_mt7902_start_rx_path(&rx,12)==ENOMEM && contains("stage=send"));
    allocation_error=false;load_error=EIO;clear();
    assert(mwx_mt7902_start_rx_path(&rx,12)==EIO && contains("stage=send"));
    load_error=0;
    assert(doorbells==before_rx && rx.sc_mcu_wait[rx.sc_mcu_seq].mcu_rx_path_reply==MWX_RX_PATH_NONE);
    rx.sc_mcu_diag=6;
    rx.sc_mcu_diag_tx_armed=true;

    mbuf valid_reply{};
    auto ext_result=[&](mbuf &message,uint8_t seq,uint8_t eid,uint8_t ext,
        uint8_t option,uint8_t cid,uint32_t status,bool shared,size_t size){
        message={};
        auto *hdr=reinterpret_cast<mwx_mcu_rxd *>(message.data+MT7921_MCU_RXD_SIZE);
        hdr->seq=seq;hdr->eid=eid;hdr->ext_eid=ext;hdr->option=option;
        const uint8_t bytes[]={cid,0,0,0,static_cast<uint8_t>(status),
            static_cast<uint8_t>(status>>8),static_cast<uint8_t>(status>>16),
            static_cast<uint8_t>(status>>24)};
        memcpy(hdr+1,bytes,size);
        hdr->len=sizeof(*hdr)+size;
        message.len=MT7921_MCU_RXD_SIZE+hdr->len;
        mwx_mcu_rx_event(&rx,&message,{},shared);
    };
    const uint8_t linux_2ghz[76]={1,1,0,1,1,0,0,0,0,0,0};
    const uint8_t linux_5ghz[76]={36,36,0,2,5,0,0,0,0,0,1};
    auto check_tx=[&](const uint8_t *expected){
        const auto *tx=reinterpret_cast<const mwx_mcu_txd *>(tx_frame.data);
        assert(sizeof(*tx)==64 && tx_frame.len==140 && tx->len==108);
        assert(tx->cid==0xed && tx->ext_cid==0x4e && tx->ext_cid_ack==1);
        assert(tx->set_query==MCU_Q_SET && tx->pkt_type==MCU_PKT_ID);
        assert(tx->s2d_index==CMD_S2D_IDX_H2N && tx->seq==(rx.sc_mcu_seq&15));
        assert(tx->pq_id==MCU_PQ_ID(MT_TX_PORT_IDX_MCU,MT_TX_MCU_PORT_RX_Q0));
        assert(memcmp(tx_frame.data+sizeof(*tx),expected,76)==0);
    };
    tx_doorbell_hook=[&](){
        check_tx(linux_2ghz);
        uint8_t seq=rx.sc_mcu_seq&15;
        ext_result(valid_reply,seq,0xed,0,0,0x4e,0,true,8);
        mbuf duplicate{};
        auto wakes=wakeups;
        ext_result(duplicate,seq,0xed,0,0,0x4e,1,true,8);
        assert(wakeups==wakes && rx.sc_mcu_wait[seq].mcu_m==&valid_reply);
    };
    clear();
    assert(mwx_mt7902_start_rx_path(&rx,13)==0 && sleeps==0 && doorbells==before_rx+1);
    assert(contains("stage=firmware rv=0 status=0x00000000") && frees==2);
    tx_doorbell_hook=nullptr;

    rx.sc_ic.ic_ibss_chan=&rx.sc_ic.ic_channels[36];
    rx.sc_capa.num_streams=2;rx.sc_capa.antenna_mask=5;
    clear();mcu_wait_hook=[&](){
        check_tx(linux_5ghz);
        uint8_t seq=rx.sc_mcu_seq&15;
        mbuf wrong{};
        auto wakes=wakeups;
        ext_result(wrong,seq-1,0xed,0,0,0x4e,0,true,8);
        ext_result(wrong,seq,0xed,0,0,0x46,0,true,8);
        ext_result(wrong,seq,0xed,0,0,0x4e,0,true,7);
        ext_result(wrong,seq,0xed,1,0,0x4e,0,true,8);
        ext_result(wrong,seq,0x01,0,0,0x4e,0,true,8);
        ext_result(wrong,seq,0xed,0,MCU_UNI_CMD_UNSOLICITED_EVENT,0x4e,0,true,8);
        ext_result(wrong,seq,0xed,0,0,0x4e,0,false,8);
        assert(wakeups==wakes && !rx.sc_mcu_wait[seq].mcu_m);
        ext_result(valid_reply,seq,0xed,0,0,0x4e,0x10203040,true,8);
        assert(wakeups==wakes+1);
        return 0;
    };
    assert(mwx_mt7902_start_rx_path(&rx,14)==EIO && sleeps==1 && resets==0);
    assert(contains("ignored reply") && contains("stage=firmware rv=5 status=0x10203040"));
    mcu_wait_hook=nullptr;
    clear();assert(mwx_mt7902_start_rx_path(&rx,15)==35 && resets==1);
    assert(contains("stage=wait rv=35") && !contains("stage=firmware") && doorbells==before_rx+3);
    auto wakes=wakeups;
    ext_result(valid_reply,rx.sc_mcu_seq&15,0xed,0,0,0x4e,0,true,8);
    assert(wakeups==wakes);
    assert(rx.sc_mcu_diag_phase_tx==0 && rx.sc_mcu_diag_ordinary_tx==0);
    rx.sc_mcu_diag=0;

    int legacy_seq=0;
    rx.sc_mcu_seq=(rx.sc_mcu_seq&15)+15;
    assert(mwx_mcu_send_msg(&rx,MCU_EXT_CMD_SET_RX_PATH,nullptr,0,&legacy_seq)==0);
    assert(rx.sc_mcu_wait[legacy_seq].mcu_rx_path_reply==MWX_RX_PATH_NONE);
    ext_result(valid_reply,legacy_seq,0xed,0,0,0x4e,1,true,8);
    uint32_t legacy=1;
    assert(mwx_mcu_wait_resp_int(&rx,MCU_EXT_CMD_SET_RX_PATH,legacy_seq,&legacy)==0 && legacy==0);
    puts("PASS: opt-in MT7902 startup, Linux legacy TX descriptor and 76-byte payload, guarded PHY channel and stream mask, matching ACK, and failure handling");
}
'''
out = root / "build/mt7902-timeout-snapshot" / datetime.now().strftime("%Y%m%d-%H%M%S-%f")
out.mkdir(parents=True, exist_ok=False)
cpp, obj, exe = out / "snapshot.cpp", out / "snapshot.o", out / "snapshot"
cpp.write_text(pre + trace_definitions() +
               function("mwx_read", "static inline uint32_t") +
               function("mwx_mcu_diag_mmio_only", "static inline bool") +
               function("mwx_mcu_diag_scan_mode", "static inline bool") +
               function("mwx_mcu_diag_glo_write", "static void") +
               function("mwx_write", "static inline void") +
               function("mwx_rmw", "static inline uint32_t") +
               function("mwx_set", "static inline uint32_t") +
               function("mwx_clear", "static inline uint32_t") +
               function("mwx_mcu_diag_host_change", "static void") +
               function("mwx_mcu_diag_activation_sample", "static void") +
               function("mwx_mcu_diag_snapshot", "static void") +
               function("mwx_mcu_wait_resp_int", "int") +
               function("mwx_mcu_wait_resp_msg", "int") + "\n" +
               tx_definitions() + scan_definitions() + transport +
               function("mwx_dma_free_slots", "static inline int") +
               function("mwx_mcu_diag_scan_glo", "static void") +
               function("mwx_mcu_diag_scan_context", "static void") +
               function("mwx_mcu_diag_scan_log", "static void") +
               lifecycle_helpers() +
               function("mwx_dma_tx_enqueue", "int") +
               function("mwx_mcu_cmd_skipped", "static int") +
               function("mwx_mcu_send_mbuf", "int") +
               function("mwx_mcu_send_msg", "int") +
               function("mwx_mcu_rx_event", "void") +
               "\n".join(re.findall(r"const uint8_t mwx_channels_[25]ghz\[\] = \{.*?\};",
                                    source, re.S)) + "\n" +
               function("mwx_mt7902_start_rx_path", "static int") +
               function("mt7921_mcu_hw_scan", "int") +
               function("mt7921_mcu_hw_scan_cancel", "int") +
               function("mt7921_mcu_scan_event", "void") + main)
commands = [
    ["clang++", "-std=c++14", "-O1", "-g", "-fsanitize=address,undefined",
     "-c", str(cpp), "-o", str(obj)],
    ["clang++", "-fsanitize=address,undefined", str(obj), "-o", str(exe)],
    [str(exe)],
]
for idx, cmd in enumerate(commands):
    result = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
    (out / f"step-{idx}.log").write_text(result.stdout + result.stderr)
    if result.returncode:
        raise SystemExit(result.stderr or result.returncode)
    if result.stdout:
        print(result.stdout, end="")
(out / "inputs.json").write_text(json.dumps({
    "source_sha256": hashlib.sha256(source_path.read_bytes()).hexdigest(),
    "commands": commands,
}, indent=2) + "\n")
print("Retained:", out)
