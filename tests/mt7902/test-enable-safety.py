"""Exercise actual channel builder and scan diagnostics under ASan/UBSan.

--baseline reproduces the 0009 defects (expected sanitizer failures).
All generated sources, binaries and logs are retained; no files are deleted.
"""
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
baseline = '--baseline' in sys.argv
source = (subprocess.check_output(['git', 'show', '430c9a5:SimpleMtkWlan/hal_mwx/MtkMwx.cpp'], cwd=root).decode()
          if baseline else (root / 'SimpleMtkWlan/hal_mwx/MtkMwx.cpp').read_text())
regs = (root / 'SimpleMtkWlan/hal_mwx/if_mwxreg.h').read_text()
def function(text, name):
    start = text.index('\n' + name + '(') + 1
    end = text.index('\n}', start) + 2
    return text[start:end]
chan = ('int\n' + function(source, 'mt7921_mcu_set_chan_info')).replace('mwx_diag24_channel *observed)', 'mwx_diag24_channel *observed = nullptr)')
freq = 'unsigned int\n' + function((root / 'mtk80211/openbsd/net80211/ieee80211.c').read_text(), 'ieee80211_mhz2ieee')
start = regs.index('struct mt76_connac_hw_scan_done {')
event_struct = regs[start:regs.index('} __packed;', start) + len('} __packed;')]
start = source.index('\t\t\tchar chs[400];')
dump = source[start:source.index('\n\t\t}\n\t} else {', start)]
pre = r'''
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cassert>
#include <cerrno>
#include <cstdlib>
using u_int = unsigned int;
#define __packed __attribute__((packed))
#define MWX_HW_MT7902 7902
#define IEEE80211_M_STA 1
#define IEEE80211_S_INIT 0
#define IEEE80211_S_RUN 4
#define IEEE80211_CHAN_2GHZ 1
#define IEEE80211_CHAN_5GHZ 2
#define CMD_CBW_20MHZ 0
#define MCU_EXT_CMD_CHANNEL_SWITCH 0x100
#define CH_SWITCH_NORMAL 0
#define MT76_HW_SCAN_DONE_MAX_CHANNEL_NUM 64
#define IOLog(...) ((void)0)
static int log_calls;
#define MWX_DEV_LOG(...) (++log_calls)
struct mwx_diag24_channel { uint8_t control, center, bw, band; };
struct ieee80211_channel { unsigned int ic_freq, ic_flags; };
struct ieee80211_node { ieee80211_channel *ni_chan; };
struct ieee80211com { int ic_opmode, ic_state; ieee80211_node *ic_bss; ieee80211_channel *ic_ibss_chan; };
struct mwx_softc { int sc_hwtype; struct { uint8_t num_streams, antenna_mask; } sc_capa; ieee80211com sc_ic; };
struct mt76_connac_mcu_scan_channel { uint8_t band, channel_num; };
static int sends, width_calls;
static uint8_t payload[76];
int mwx_mcu_send_wait(mwx_softc *, int, const void *p, size_t n) {
 assert(n == sizeof(payload)); memcpy(payload,p,n); ++sends; return 0;
}
void mwx_node_chan_width(ieee80211_node *, uint8_t *bw, uint8_t *center) {
 ++width_calls; *bw=2; *center=42;
}
'''
main = r'''
void dump_event(mt76_connac_hw_scan_done *event) {
DUMP
}
int main(int argc, char **argv) {
 if (argc > 1 && strcmp(argv[1], "dump") == 0) {
  for (unsigned n=0; n<=255; ++n) {
   mt76_connac_hw_scan_done event{};
   memset(event.channel_num,255,sizeof(event.channel_num));
   memset(event.beacon_probe_num,255,sizeof(event.beacon_probe_num));
   memset(event.mdrdy_count,255,sizeof(event.mdrdy_count));
   event.complete_channel_num=n; log_calls=0; dump_event(&event);
   assert(log_calls <= 2);
  }
  puts("PASS scan dump counts 0..255, maximum byte values, bounded to 64 entries");
  return 0;
 }
 ieee80211_channel home{2412,IEEE80211_CHAN_2GHZ}, peer{5180,IEEE80211_CHAN_5GHZ}, invalid{};
 ieee80211_node node{nullptr};
 mwx_softc sc{MWX_HW_MT7902,{1,1},{IEEE80211_M_STA,IEEE80211_S_INIT,&node,&home}};
 // Off-at-boot first enable: a BSS exists, but ni_chan is CHAN_ANYC (NULL).
 assert(mt7921_mcu_set_chan_info(&sc,MCU_EXT_CMD_CHANNEL_SWITCH)==0);
 assert(sends==1 && payload[0]==1 && payload[1]==1 && payload[2]==CMD_CBW_20MHZ && width_calls==0);
 // A stale scan sentinel must also use the initial default, not channel zero.
 node.ni_chan=&invalid;
 assert(mt7921_mcu_set_chan_info(&sc,MCU_EXT_CMD_CHANNEL_SWITCH)==0);
 assert(payload[0]==1 && width_calls==0);
 // Missing or empty default channel: no command may reach firmware.
 sc.sc_ic.ic_ibss_chan=nullptr;
 assert(mt7921_mcu_set_chan_info(&sc,MCU_EXT_CMD_CHANNEL_SWITCH)==EINVAL);
 sc.sc_ic.ic_ibss_chan=&invalid;
 assert(mt7921_mcu_set_chan_info(&sc,MCU_EXT_CMD_CHANNEL_SWITCH)==EINVAL);
 assert(sends==2);
 // Associated operation still uses the negotiated BSS width and center.
 sc.sc_ic.ic_state=IEEE80211_S_RUN; node.ni_chan=&peer;
 assert(mt7921_mcu_set_chan_info(&sc,MCU_EXT_CMD_CHANNEL_SWITCH)==0);
 assert(payload[0]==36 && payload[1]==42 && payload[2]==2 && payload[10]==1 && width_calls==1);
 node.ni_chan=nullptr;
 assert(mt7921_mcu_set_chan_info(&sc,MCU_EXT_CMD_CHANNEL_SWITCH)==EINVAL);
 // Other chip's valid initial-state behavior is preserved.
 sc.sc_hwtype=7921; sc.sc_ic.ic_state=IEEE80211_S_INIT; node.ni_chan=&peer;
 assert(mt7921_mcu_set_chan_info(&sc,MCU_EXT_CMD_CHANNEL_SWITCH)==0);
 assert(payload[0]==36 && payload[1]==42 && width_calls==2);
 puts("PASS first enable with NULL BSS channel, invalid defaults, RUN channel/width, other-chip behavior");
}
'''.replace('DUMP', dump)
out = root / 'build/mt7902-host-safety' / ('0009-baseline' if baseline else '0010')
out.mkdir(parents=True, exist_ok=True)
cpp = out / 'enable-safety.cpp'
cpp.write_text(pre + freq + '\n' + chan + '\n' + event_struct + '\n' + main)
binary = out / 'enable-safety'
subprocess.run(['clang++', '-std=c++14', '-O1', '-g', '-fsanitize=address,undefined',
                '-fno-sanitize-recover=all', str(cpp), '-o', str(binary)], check=True)
for mode in ['channel', 'dump']:
    result = subprocess.run([str(binary), mode], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    (out / (mode + '.log')).write_text(result.stdout)
    if baseline:
        assert result.returncode != 0 and ('runtime error' in result.stdout or 'AddressSanitizer' in result.stdout), result.stdout
        print('REPRODUCED 0009 ' + mode + ': ' + '\n'.join(result.stdout.splitlines()[:2]))
    else:
        assert result.returncode == 0, result.stdout
        print(result.stdout.strip())
