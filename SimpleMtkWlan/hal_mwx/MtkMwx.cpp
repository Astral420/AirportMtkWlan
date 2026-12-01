//
//  MtkMwx.cpp
//  SimpleMtkWlan
//
//  Created by laobamac (王孝慈) on 2026/5/5.
//  Copyright © 2026 laobamac (王孝慈). All rights reserved.
//

/*	$OpenBSD: if_mwx.c,v 1.9 2026/05/09 12:13:15 claudio Exp $ */
/*
 * Copyright (c) 2022 Claudio Jeker <claudio@openbsd.org>
 * Copyright (c) 2021 MediaTek Inc.
 * Copyright (c) 2021 Lorenzo Bianconi <lorenzo.bianconi83@gmail.com>
 * Copyright (c) 2017 Stefan Sperling <stsp@openbsd.org>
 * Copyright (c) 2016 Felix Fietkau <nbd@nbd.name>
 * Copyright (c) 2007-2010 Damien Bergamini <damien.bergamini@free.fr>
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include "MtkMwx.hpp"
#include <IOKit/IODeviceTreeSupport.h>

char nmx_wifi_band;	/* NVRAM nullmoth-wifi-band, read at preinit: '5', '2' or 0 (prefer 5 GHz) */

/* Prefer-5 GHz mode: a 2.4 GHz node is a twin to hide when the same SSID is on 5 GHz within 15 RSSI points. */
bool
nmx_hide_24ghz_twin(struct ieee80211com *ic, const struct ieee80211_node *node)
{
	struct ieee80211_node *o;

	if (nmx_wifi_band == '2' || nmx_wifi_band == '5' || node->ni_esslen == 0 ||
	    node->ni_chan == NULL || node->ni_chan == IEEE80211_CHAN_ANYC || !IEEE80211_IS_CHAN_2GHZ(node->ni_chan))
		return false;
	RB_FOREACH(o, ieee80211_tree, &ic->ic_tree) {
		if (o == node || o->ni_chan == NULL || o->ni_chan == IEEE80211_CHAN_ANYC ||
		    !IEEE80211_IS_CHAN_5GHZ(o->ni_chan) || o->ni_esslen != node->ni_esslen ||
		    memcmp(o->ni_essid, node->ni_essid, node->ni_esslen) != 0)
			continue;
		if (o->ni_rssi + 15 >= node->ni_rssi)
			return true;
	}
	return false;
}
#ifdef AIRPORT_WCL
#include "WCL/WCL.hpp"
#endif

#include <kern/thread_call.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/bitfield.h>
#include <sys/kpi_mbuf.h>
#include <sys/_if_ether.h>
#include <sys/_if_media.h>
#include <sys/_malloc.h>
#include <sys/_mbuf.h>
#include <sys/_task.h>
#include <net/ethernet.h>
#include <net80211/ieee80211_proto.h>
#include <net80211/ieee80211_radiotap.h>
#include <FwData.h>

#include "if_mwxreg.h"

OSDefineMetaClassAndStructors(MtkMwx, MtkHalService)

#ifndef NBPFILTER
#define NBPFILTER 0
#endif

#define PCI_VENDOR_MEDIATEK            0x14c3
#define PCI_PRODUCT_MEDIATEK_MT7921    0x7961
#define PCI_PRODUCT_MEDIATEK_MT7921K   0x0608
#define PCI_PRODUCT_MEDIATEK_MT7922    0x7922
#define PCI_PRODUCT_MEDIATEK_MT7922K   0x0616
#define PCI_PRODUCT_MEDIATEK_MT7902    0x7902

/*
 * RX rate histogram from the P-RXV (RXD group 3) of unicast frames, to see
 * which rates the AP actually uses. Field layout from Linux mt76_connac2_mac.h.
 */
#define MWX_PRXV_TX_RATE(v)	((v) & 0x7f)
#define MWX_PRXV_NSTS(v)	(((v) >> 7) & 0x7)
#define MWX_PRXV_LDPC(v)	(((v) >> 11) & 0x1)
#define MWX_PRXV_FRAME_MODE(v)	(((v) >> 12) & 0x7)
#define MWX_PRXV_SGI(v)		(((v) >> 15) & 0x3)
#define MWX_PRXV_STBC(v)	(((v) >> 22) & 0x3)
#define MWX_PRXV_TX_MODE(v)	(((v) >> 24) & 0xf)
static uint32_t mwx_rxr_mode[16], mwx_rxr_bw[4], mwx_rxr_nss[4], mwx_rxr_mcs[16];
static uint32_t mwx_rxr_sgi, mwx_rxr_stbc, mwx_rxr_ldpc, mwx_rxr_total;
/* Last unicast RX rate: the firmware does TX rate control and reports none. */
static int mwx_rxr_last_mcs = -1;
static uint32_t mwx_rxr_last_kbps;

/* HT/VHT 1SS long GI data rates in 100 kbit/s, by bandwidth (20/40/80/160) and MCS 0-9. */
static const uint16_t mwx_vht_rate[4][10] = {
	{ 65, 130, 195, 260, 390, 520, 585, 650, 780, 867 },
	{ 135, 270, 405, 540, 810, 1080, 1215, 1350, 1620, 1800 },
	{ 293, 585, 878, 1170, 1755, 2340, 2633, 2925, 3510, 3900 },
	{ 585, 1170, 1755, 2340, 3510, 4680, 5265, 5850, 7020, 7800 },
};

/* HE (802.11ax) 1SS 0.8us GI data rates in 100 kbit/s, by bandwidth (20/40/80/160) and MCS 0-11. */
static const uint16_t mwx_he_rate[4][12] = {
	{ 86, 172, 258, 344, 516, 688, 774, 860, 1032, 1147, 1290, 1434 },
	{ 172, 344, 516, 688, 1032, 1376, 1549, 1721, 2065, 2294, 2581, 2868 },
	{ 360, 721, 1081, 1441, 2162, 2882, 3243, 3603, 4324, 4804, 5404, 6005 },
	{ 721, 1441, 2162, 2882, 4324, 5765, 6485, 7206, 8647, 9608, 10809, 12010 },
};

static void
mwx_rx_rate_account(uint32_t v0)
{
	uint32_t mode = MWX_PRXV_TX_MODE(v0), idx = MWX_PRXV_TX_RATE(v0);
	uint32_t nss = MWX_PRXV_NSTS(v0) + 1;
	uint32_t bw = MWX_PRXV_FRAME_MODE(v0) & 3;

	mwx_rxr_total++;
	mwx_rxr_mode[mode & 0xf]++;
	mwx_rxr_bw[bw]++;
	if (mode == 2 || mode == 3) {		/* HT: idx = MCS 0-15 */
		nss = (idx >> 3) + 1;
		idx &= 7;
	}
	mwx_rxr_nss[(nss - 1) & 3]++;
	mwx_rxr_mcs[idx & 0xf]++;
	if (MWX_PRXV_SGI(v0))
		mwx_rxr_sgi++;
	if (MWX_PRXV_STBC(v0))
		mwx_rxr_stbc++;
	if (MWX_PRXV_LDPC(v0))
		mwx_rxr_ldpc++;

	if (mode >= MT_PHY_TYPE_HE_SU && mode <= MT_PHY_TYPE_HE_MU && (idx & 0xf) <= 11) {
		uint32_t he_mcs = idx & 0xf;
		uint32_t kbps = mwx_he_rate[bw][he_mcs] * 100 * nss;
		mwx_rxr_last_kbps = kbps;
		mwx_rxr_last_mcs = (int)he_mcs;
	} else if (mode >= 2 && mode <= 4 && idx <= 9) {
		uint32_t kbps = mwx_vht_rate[bw][idx] * 100 * nss;
		if (MWX_PRXV_SGI(v0))
			kbps = kbps * 10 / 9;
		mwx_rxr_last_kbps = kbps;
		mwx_rxr_last_mcs = mode == 4 ? (int)idx : (int)(idx + 8 * (nss - 1));
	}
}

extern uint32_t ieee80211_bar_rx_count;

/* RX decrypt path counters, reported by MtkMwx::debugPoll(). */
static uint32_t mwx_rx_hwdec_cnt, mwx_rx_swdec_cnt;
static uint32_t mwx_rx_ctl_cnt, mwx_rx_bar_cnt;	/* control frames reaching the driver */

/* RX drop reason counters, reported by MtkMwx::debugPoll(). */
#define MWX_RX_DROP_REASONS	12
static const char *mwx_rx_drop_name[MWX_RX_DROP_REASONS];
static uint32_t mwx_rx_drop_cnt[MWX_RX_DROP_REASONS];

static void
mwx_rx_drop_count(const char *reason)
{
	int i;

	for (i = 0; i < MWX_RX_DROP_REASONS; i++) {
		if (mwx_rx_drop_name[i] == NULL)
			mwx_rx_drop_name[i] = reason;
		if (mwx_rx_drop_name[i] == reason) {
			mwx_rx_drop_cnt[i]++;
			return;
		}
	}
}

/* Route every HAL printf through the persistent debug log. */
#undef printf
#define printf(x...) mtk_dbg_log(x)

/*
 * mwx_mcu_alloc_msg() reserves room for the MCU TXD in front of the payload.
 * Keep payload + TXD within one 4K cluster: a 4096-byte chunk needs a 16K
 * jumbo cluster, which is often unavailable during early boot (ENOMEM).
 */
#define MWX_FW_CHUNK_SIZE	(4096 - sizeof(struct mwx_mcu_txd))

#define MWX_LOG(x...) printf("SimpleMtkWlan-mwx: " x)
#define MWX_DEV_LOG(sc, fmt, args...) \
	printf("SimpleMtkWlan-mwx: %s: " fmt, DEVNAME(sc), ##args)

#define ifnet _ifnet
#define mbuf __mbuf

#undef KASSERT
#define KASSERT(exp, ...) do { if (!(exp)) panic("mwx assertion failed: %s", #exp); } while (0)
#ifndef __unused
#define __unused __attribute__((unused))
#endif
#ifndef ISSET
#define ISSET(t, f) (((t) & (f)) != 0)
#endif
#ifndef IEEE80211_CHAN_40MHZ
#define IEEE80211_CHAN_40MHZ IEEE80211_CHAN_HT40
#endif
#ifndef IEEE80211_CHAN_6GHZ
#define IEEE80211_CHAN_6GHZ 0
#endif
#ifndef IEEE80211_IS_CHAN_6GHZ
#define IEEE80211_IS_CHAN_6GHZ(_c) false
#endif

#ifndef M_DEVBUF
#define M_DEVBUF 0
#endif
#ifndef M_NOWAIT
#define M_NOWAIT 0
#endif
#ifndef M_WAITOK
#define M_WAITOK 0
#endif
#ifndef M_ZERO
#define M_ZERO 0
#endif

static MtkMwx *gMwxHal;

static inline void *
mallocarray(size_t n, size_t size, int type, int flags)
{
	if (size != 0 && n > SIZE_MAX / size)
		return NULL;
	return malloc(n * size, type, flags);
}

static inline void
mwx_free_mem(void *addr)
{
	free(addr);
}

#define free(addr, type, size) mwx_free_mem(addr)

static inline int
loadfirmware(const char *name, u_char **buf, size_t *len)
{
	MWX_LOG("firmware lookup start name=%s\n", name);
	OSData *data = getFWDescByName(name);
	if (data == NULL) {
		MWX_LOG("firmware lookup failed name=%s error=%d\n", name, ENOENT);
		return ENOENT;
	}
	*len = data->getLength();
	*buf = (u_char *)malloc(*len, M_DEVBUF, M_WAITOK);
	if (*buf == NULL) {
		data->release();
		MWX_LOG("firmware copy allocation failed name=%s size=%zu error=%d\n",
		    name, *len, ENOMEM);
		return ENOMEM;
	}
	memcpy(*buf, data->getBytesNoCopy(), *len);
	data->release();
	MWX_LOG("firmware lookup ok name=%s size=%zu\n", name, *len);
	return 0;
}

static inline int
tsleep_nsec(void *ident, int priority, const char *wmesg, uint64_t timo)
{
	if (gMwxHal == NULL)
		return EWOULDBLOCK;
	return gMwxHal->mwxSleepNsec(ident, priority, wmesg, timo);
}

static inline void
config_mountroot(struct device *self, void (*fn)(struct device *))
{
	fn(self);
}

static inline void delay(int usec) {
    if (usec <= 0) return;
    if (usec < 1000) IODelay(usec);
    else IOSleep((usec + 999) / 1000);
}

static inline struct mbuf *
m_pullup(struct mbuf *m, size_t len)
{
	struct mbuf *n = NULL;
	size_t pktlen;
	u_int32_t chunks = 1;
	static uint32_t pullup_rebuild_log_count;

	if (m == NULL)
		return NULL;
	if (mbuf_len(m) >= len)
		return m;

	pktlen = mbuf_pkthdr_len(m);
	if (len > pktlen) {
		m_freem(m);
		return NULL;
	}

	if (pullup_rebuild_log_count < 32) {
		MWX_LOG("m_pullup rebuild len=%zu first_len=%zu pktlen=%zu\n",
		    len, mbuf_len(m), pktlen);
		pullup_rebuild_log_count++;
	}
	if (mbuf_allocpacket(M_DONTWAIT, pktlen, &chunks, &n) != 0) {
		m_freem(m);
		return NULL;
	}
	mbuf_setlen(n, pktlen);
	mbuf_pkthdr_setlen(n, pktlen);
	if (mbuf_copydata(m, 0, pktlen, mtod(n, void *)) != 0) {
		m_freem(n);
		m_freem(m);
		return NULL;
	}
	m_freem(m);
	return n;
}

static inline void
m_adj(struct mbuf *m, int len)
{
	mbuf_adj(m, len);
}

static inline struct mbuf *
m_prepend(struct mbuf *m, size_t len, int how)
{
	return mbuf_prepend(&m, len, how) == 0 ? m : NULL;
}

static inline size_t
m_leadingspace(struct mbuf *m)
{
	return mbuf_leadingspace(m);
}

static inline size_t
m_trailingspace(struct mbuf *m)
{
	return mbuf_trailingspace(m);
}

static inline struct mbuf *
m_gethdr(int how, int type)
{
	struct mbuf *m = NULL;
	mbuf_gethdr(how, type, &m);
	return m;
}

static inline struct mbuf *
MCLGETL(struct mbuf *m, int how, size_t len)
{
	u_int32_t chunks = 1;
	if (m == NULL) {
		if (mbuf_allocpacket(how, len, &chunks, &m) != 0)
			return NULL;
	} else if (mbuf_getcluster(how, mbuf_type(m), len, &m) != 0) {
		return NULL;
	}
	return m;
}

static const struct pci_matchid mwx_devices[] = {
	{ PCI_VENDOR_MEDIATEK, PCI_PRODUCT_MEDIATEK_MT7921 },
	{ PCI_VENDOR_MEDIATEK, PCI_PRODUCT_MEDIATEK_MT7921K },
	{ PCI_VENDOR_MEDIATEK, PCI_PRODUCT_MEDIATEK_MT7922 },
	{ PCI_VENDOR_MEDIATEK, PCI_PRODUCT_MEDIATEK_MT7922K },
	{ PCI_VENDOR_MEDIATEK, PCI_PRODUCT_MEDIATEK_MT7902 },
};

/* Keep the OpenBSD DPRINTF path available, but do not enable it by default.
 * The PCIe interrupt and MCU paths can otherwise flood the kernel log. */
/* #define MWX_DEBUG	1 */

#define	MT7921_ROM_PATCH	"mwx-mt7961_patch_mcu_1_2_hdr"
#define	MT7921_FIRMWARE_WM	"mwx-mt7961_ram_code_1"
#define	MT7922_ROM_PATCH	"mwx-mt7922_patch_mcu_1_1_hdr"
#define	MT7922_FIRMWARE_WM	"mwx-mt7922_ram_code_1"
#define	MT7902_ROM_PATCH	"mwx-mt7902_patch_mcu_1_1_hdr"
#define	MT7902_FIRMWARE_WM	"mwx-mt7902_ram_code_1"

#if NBPFILTER > 0
struct mwx_rx_radiotap_header {
	struct ieee80211_radiotap_header	wr_ihdr;
	uint64_t				wr_tsft;
	uint8_t					wr_flags;
	uint8_t					wr_rate;
	uint16_t				wr_chan_freq;
	uint16_t				wr_chan_flags;
	int8_t					wr_dbm_antsignal;
	int8_t					wr_dbm_antnoise;
} __packed;

#define	MWX_RX_RADIOTAP_PRESENT				\
	((1 << IEEE80211_RADIOTAP_TSFT) |		\
	(1 << IEEE80211_RADIOTAP_FLAGS) |		\
	(1 << IEEE80211_RADIOTAP_RATE) |		\
	(1 << IEEE80211_RADIOTAP_CHANNEL) |		\
	(1 << IEEE80211_RADIOTAP_DBM_ANTSIGNAL) |	\
	(1 << IEEE80211_RADIOTAP_DBM_ANTNOISE))

struct mwx_tx_radiotap_header {
	struct ieee80211_radiotap_header	wt_ihdr;
	uint8_t					wt_flags;
	uint8_t					wt_rate;
	uint16_t				wt_chan_freq;
	uint16_t				wt_chan_flags;
} __packed;

#define	MWX_TX_RADIOTAP_PRESENT			\
	((1 << IEEE80211_RADIOTAP_FLAGS) |	\
	(1 << IEEE80211_RADIOTAP_RATE) |	\
	(1 << IEEE80211_RADIOTAP_CHANNEL))

#endif

struct mwx_txwi {
	struct mt76_txwi		*mt_desc;
	struct mbuf			*mt_mbuf;
	bus_dmamap_t			mt_map;
	LIST_ENTRY(mwx_txwi)		mt_entry;
	u_int32_t			mt_addr;
	u_int				mt_idx;
	int				mt_busy;
#ifdef AIRPORT_WCL
	uint64_t			mt_diag25_auth_id, mt_diag25_auth_serial;
#endif
};

struct mwx_txwi_desc {
	struct mt76_txwi		*mt_desc;
	struct mwx_txwi			*mt_data;

	u_int				mt_count;
	u_int				mt_nfree;	/* entries on mt_freelist */
	bus_dmamap_t			mt_map;
	bus_dma_segment_t		mt_seg;
	LIST_HEAD(, mwx_txwi)		mt_freelist;
};

struct mwx_queue_data {
	struct mbuf			*md_mbuf;
	struct mwx_txwi			*md_txwi;
	bus_dmamap_t			md_map;
};

struct mwx_queue {
	uint32_t			mq_regbase;
	u_int				mq_count;
	u_int				mq_prod;
	u_int				mq_cons;

	struct mwx_desc		*mq_desc;
	struct mwx_queue_data		*mq_data;

	bus_dmamap_t			mq_map;
	bus_dma_segment_t		mq_seg;
	int				mq_wakeme;
};

struct mwx_hw_capa {
	int8_t		has_2ghz;
	int8_t		has_5ghz;
	int8_t		has_6ghz;
	uint8_t		antenna_mask;
	uint8_t		num_streams;
};

struct mwx_node {
	struct ieee80211_node	ni;
	uint16_t		wcid;
	uint16_t		flags;
};
#define	MWX_NODE_FLAG_HAVE_PAIRWISE_KEY		0x1
#define	MWX_NODE_FLAG_HAVE_GROUP_KEY		0x2

struct mwx_vif {
	struct mwx_node		vif_mn;
	uint8_t			idx;
	uint8_t			omac_idx;
	uint8_t			band_idx;
	uint8_t			wmm_idx;
	uint8_t			scan_seq_num;
};

enum mwx_hw_type {
	MWX_HW_MT7921,
	MWX_HW_MT7922,
	MWX_HW_MT7902,
};

static inline const char *
mwx_hw_name(enum mwx_hw_type hwtype)
{
	switch (hwtype) {
	case MWX_HW_MT7902:
		return "MT7902";
	case MWX_HW_MT7922:
		return "MT7922";
	default:
		return "MT7921";
	}
}

struct mwx_setkey_task_arg {
	struct ieee80211_node	*ni;
	struct ieee80211_key	*k;
};

enum mwx_diag17_stage {
	MWX_DIAG17_BSS_RESULT,
	MWX_DIAG17_SETUP_END,
	MWX_DIAG17_SCAN_DEFERRED,
	MWX_DIAG17_SCAN_IDLE,
	MWX_DIAG17_ASYNC,
	MWX_DIAG17_SCAN_PRE,
	MWX_DIAG17_SCAN_POST,
	MWX_DIAG17_OVERDUE,
};

enum mwx_diag17_scan_state {
	MWX_DIAG17_PENDING,
	MWX_DIAG17_DONE,
	MWX_DIAG17_CANCELED,
};

struct mwx_diag17_dma {
	uint64_t sample_time;
	uint32_t glo, own, host, writes, dummy;
	enum mwx_diag17_stage stage;
	uint16_t target_ms;
	bool dummy_sampled;
};

struct mwx_diag17_rings {
	uint32_t tx_cpu, tx_dma, event_cpu, event_dma, event_cons, events;
};

struct mwx_diag17_scan_record {
	uint64_t id, submitted, deadline, finished;
	uint32_t generation, firmware;
	uint16_t slot, next;
	uint8_t seq, mcu_seq;
	bool browse, join, background;
	enum mwx_diag17_scan_state state;
	struct mwx_diag17_rings tx, done;
};

static const uint16_t mwx_diag17_targets_ms[] = { 2, 8, 20, 50, 100, 150, 200, 250 };
static const uint16_t mwx_diag17_fg_ms = 6000, mwx_diag17_bg_ms = 15000;
static const unsigned mwx_diag17_history_size = 16;
static const unsigned mwx_diag17_setup_limit = 8;

static const unsigned mwx_diag21_target_ms = 25;
static const unsigned mwx_diag21_limit = 32;

struct mwx_diag21_request {
	uint32_t setup, firmware;
	uint64_t ticket;
};

struct mwx_diag21_irq {
	uint64_t sample_time;
	uint32_t status, cause;
#ifdef AIRPORT_WCL
	uint64_t auth_epoch;
#endif
};

struct mwx_diag21_event {
	uint64_t sample_time;
	uint8_t eid, seq, option, ext_eid;
};

struct mwx_diag21_bss {
	struct mwx_diag21_request request;
	uint64_t submitted, deadline, sampled, dispatch;
	uint32_t seq, slot, next, irq_entries, irq_event_entries, unsolicited;
	struct mwx_diag21_irq first_irq, last_irq, reply_irq;
	struct mwx_diag21_event last_unsolicited, reply;
	uint32_t status;
	uint8_t cid;
	bool matched, shared_ring;
};

struct mwx_diag17 {
	IOSimpleLock *lock;
	thread_call_t call;
	unsigned inflight;
	bool detaching;
	uint32_t generation, setups;
	bool active, capture_setup, saw_deferred, overdue;
	unsigned sample, idle_samples;
	uint64_t start;
	uint64_t offsets[nitems(mwx_diag17_targets_ms)], fg_ticks, bg_ticks;
	struct mwx_diag17_dma last_enabled, first_disabled;
	uint64_t serial;
	struct mwx_diag17_scan_record history[mwx_diag17_history_size];
	/* A late event can carry the same seven-bit sequence after wrap. */
	uint32_t retired_firmware[128];
	uint64_t bss_ticks, bss_serial;
	uint64_t bss_tickets[16];
	unsigned bss_submissions;
	bool bss_pending;
	struct mwx_diag21_bss bss;
};

enum mwx_rx_path_reply : uint8_t {
	MWX_RX_PATH_NONE,
	MWX_RX_PATH_PENDING,
	MWX_RX_PATH_CLOSED,
};

struct mwx_rx_path_result {
	uint8_t ext_cid;
	uint8_t reserved[3];
	uint32_t status;
} __packed;

struct mwx_diag24_channel {
	uint8_t control, center, width, band;
};

#ifdef AIRPORT_WCL
struct mwx_diag24 {
	uint64_t serial;
	uint32_t join, peer, request_chanspec;
	bool active;
	uint8_t bssid[IEEE80211_ADDR_LEN];
	uint64_t started_ms;
	mwx_diag24_channel channel;
	uint32_t switches;
	int switch_result;
	bool arb_channel_sampled, arb_auth_sampled;

	uint32_t rx_beacons, rx_probes, accepted_beacons, accepted_probes, cached;
	uint64_t rx_beacon_ms, rx_beacon_tsf, cached_ms, cached_tsf;
	uint8_t rx_beacon_channel, first_subtype;
	uint32_t queries, query_success, query_repeated, query_length;
	IOReturn query_result;
	bool query_bss_valid;
	uint64_t query_ms, query_tsf;

	uint32_t auth_out, auth_out_valid, auth_submitted, auth_freed, auth_free_failed, auth_in;
	uint32_t auth_in_valid, auth_in_ok;
	int auth_submit_result, auth_token, auth_free_token;
	uint16_t auth_tx_algorithm, auth_tx_sequence;
	bool auth_rx_body_valid;
	uint8_t auth_free_status, auth_in_channel;
	uint16_t auth_free_count, auth_algorithm, auth_sequence, auth_status;
	uint64_t auth_submit_ms, auth_free_ms, auth_rx_ms;
};

static constexpr unsigned mwx_diag25_capacity = 32;

struct mwx_diag25_auth {
	uint64_t serial;
	uint32_t join, peer;
	bool valid;
	uint16_t algorithm, sequence;
	bool open_auth_request;
};

enum class mwx_diag25_outcome : uint8_t { pending, complete, reset, reclaimed };

struct mwx_diag25_entry {
	uint64_t id, epoch, submit_ms, end_ms;
	uint32_t join, peer;
	unsigned token;
	bool body_valid, origin_active;
	uint16_t algorithm, sequence, fw_count;
	uint8_t fw_status;
	mwx_diag25_outcome outcome;
};

struct mwx_diag25_history {
	mwx_diag25_entry entries[mwx_diag25_capacity];
	uint64_t issued, epoch, reset_floor, revision, published_revision;
	bool resetting;
};

/*
 * 0027: bounded per-channel RX accounting across all peers, taken before
 * the selected-AP filter in mwx_diag24_rx().  The hardware reports the
 * channel in RXD3 bits 15:8. Keep the raw byte for all rows. Only channels
 * 1..180 present in the driver's 2.4/5 GHz table are classified as known.
 * Frame counters saturate and the table is a fixed 256 entries.
 */
static constexpr unsigned mwx_diag27_channels = 256;
static constexpr unsigned mwx_diag27_rows = 24;
static constexpr uint64_t mwx_diag27_late_ms = 2000;

struct mwx_diag27_chan {
	uint16_t frames, selected, scanning, late;
};

struct mwx_diag27_summary {
	uint32_t join, peer;
	bool active;
	uint64_t started_ms, ended_ms;
	uint8_t join_control;
	uint32_t frames, selected, scanning, pre_peer, late, off_channel, unknown;
	uint32_t fill_fail, late_fill_fail, retries;
	uint64_t first_auth_ms;
	uint32_t first_auth_peer, first_auth_frames;
};

/* TXS PIDs are independent of TXWI/MSDU tokens. Never recycle a PID
 * within this driver instance, including across DMA resets. */
struct mwx_diag28_entry {
	uint64_t epoch, start_ms, submit_ms, report_ms;
	uint32_t join, peer, token;
	uint32_t raw[8];
	uint16_t wcid;
	bool late;
};

struct mwx_diag28 {
	mwx_diag28_entry entries[MT_PACKET_ID_MASK - MT_PACKET_ID_FIRST + 1];
	unsigned issued, samples;
	uint32_t unmatched, malformed, skipped;
	uint64_t revision, published_revision;
	bool attempted;
};

/*
 * 0029: bounded observations of the MCU_EVENT_TX_DONE (eid 0x0f) payload.
 * This path records the outer completion and any usable embedded status
 * independently of the 0028 direct tracker. The txs[] array is 28 bytes (seven
 * dwords); only words 0..6 are read and rsv1 is never borrowed as an
 * eighth word.
 */
static constexpr unsigned mwx_diag29_capacity = 24;
static constexpr unsigned mwx_diag29_txs_words = 7;
static constexpr size_t mwx_diag29_event_size = 88;
static constexpr size_t mwx_diag29_txs_offset = 28;
static constexpr size_t mwx_diag29_prefix_size = mwx_diag29_txs_offset +
    mwx_diag29_txs_words * sizeof(uint32_t);

struct mwx_diag29_wire {
	uint8_t		pid;
	uint8_t		status;
	uint16_t	seq;
	uint8_t		wlan_idx;
	uint8_t		tx_cnt;
	uint16_t	tx_rate;
	uint8_t		flag;
	uint8_t		tid;
	uint8_t		rsp_rate;
	uint8_t		mcs;
	uint8_t		bw;
	uint8_t		tx_pwr;
	uint8_t		reason;
	uint8_t		rsv0[1];
	uint32_t	delay;
	uint32_t	timestamp;
	uint32_t	applied_flag;
	uint8_t		txs[28];
	uint8_t		rsv1[32];
} __packed;

static_assert(sizeof(mwx_diag29_wire) == mwx_diag29_event_size,
    "MT7902 MCU TX_DONE event size must match the pinned Linux layout");
static_assert(__builtin_offsetof(mwx_diag29_wire, txs) ==
    mwx_diag29_txs_offset, "MT7902 MCU TX_DONE embedded txs offset");
static_assert(sizeof(((mwx_diag29_wire *)0)->txs) ==
    mwx_diag29_txs_words * sizeof(uint32_t),
    "MT7902 MCU TX_DONE embedded txs is seven dwords");

enum class mwx_diag29_state : uint8_t {
	matched, short_payload, all_zero, unissued, wrong_wcid, stale, duplicate
};

enum class mwx_diag29_inner : uint8_t {
	truncated, all_zero, unsupported, conflict, valid
};

struct mwx_diag29_entry {
	uint64_t at_ms, submit_ms, start_ms, epoch;
	uint32_t join, peer, token;
	int32_t outer_pid, outer_wcid, outer_status, outer_seq, tx_rate, tx_cnt;
	int32_t tid, bw, tx_pwr, outer_reason;
	uint32_t delay, timestamp, applied_flag;
	uint32_t len, avail, inner_words;
	int32_t inner_format, inner_pid, inner_wcid;
	uint32_t raw[mwx_diag29_txs_words];
	mwx_diag29_state state;
	mwx_diag29_inner inner;
	bool late;
};

struct mwx_diag29 {
	/* Latest relevant observations form a ring so post-leave events win. */
	mwx_diag29_entry entries[mwx_diag29_capacity];
	bool seen[MT_PACKET_ID_MASK + 1];
	unsigned used, next, samples;
	uint32_t events, matched, late, duplicate, conflict, stale, unissued;
	uint32_t wrong_wcid, unsupported, inner_empty, short_payload, empty;
	uint32_t ignored, wrapped;
	uint64_t revision, published_revision;
};

struct mwx_diag27 : mwx_diag27_summary {
	uint64_t revision, published_revision;
	struct mwx_diag27_chan chan[mwx_diag27_channels];
};
#endif

struct mwx_softc {
	struct device		sc_dev;
	struct ieee80211com	sc_ic;

	enum mwx_hw_type	sc_hwtype;

	struct mwx_queue	sc_txq;
	struct mwx_queue	sc_txmcuq;
	struct mwx_queue	sc_txfwdlq;

	struct mwx_queue	sc_rxq;
	struct mwx_queue	sc_rxmcuq;
	struct mwx_queue	sc_rxfwdlq;

	struct mwx_txwi_desc	sc_txwi;

	bus_space_tag_t		sc_st;
	bus_space_handle_t	sc_memh;
	bus_size_t		sc_mems;
	bus_dma_tag_t		sc_dmat;
	pcitag_t		sc_tag;
	pci_chipset_tag_t	sc_pc;
	void			*sc_ih;

	int			(*sc_newstate)(struct ieee80211com *,
				    enum ieee80211_state, int);

	struct taskq		*sc_nswq;
	struct task		sc_newstate_task;
	struct task		sc_bgscan_done_task;
	struct task		sc_setkey_task;
	struct task		sc_scan_task;
	struct task		sc_reset_task;
	CTimeout		*sc_reset_to;
	u_int			sc_flags;
#define MWX_FLAG_SCANNING		0x01
#define MWX_FLAG_BGSCAN			0x02
	int			sc_coredump_cnt;
	int8_t			sc_resetting;
	int8_t			sc_hard_reset;	/* reload firmware on reset */
	int8_t			sc_tx_amsdu;	/* hardware TX A-MSDU (-mtknoamsdu: off) */
	volatile int8_t		sc_suspended;	/* system sleep: leave the hardware alone */
	uint32_t		sc_tx_full_cnt;	/* output paused: no TXWI / ring slot */
	int8_t			sc_sta_added;	/* peer STA record exists in fw */
	bool sc_detaching, sc_net_attached;
	int8_t			sc_fw_loaded;

	enum ieee80211_state	sc_ns_state;
	int			sc_ns_arg;

	struct ieee80211_node_switch_bss_arg	*sc_bgscan_arg;
	size_t			sc_bgscan_arg_size;

	struct mwx_setkey_task_arg	sc_setkey_arg[8];
	int			sc_setkey_cur;
	int			sc_setkey_tail;

#if NBPFILTER > 0
	caddr_t			sc_drvbpf;
	union {
		struct mwx_rx_radiotap_header th;
		uint8_t pad[IEEE80211_RADIOTAP_HDRLEN];
	}			sc_rxtapu;
	int			sc_rxtap_len;
	union {
		struct mwx_tx_radiotap_header th;
		uint8_t pad[IEEE80211_RADIOTAP_HDRLEN];
	}			sc_txtapu;
	int			sc_txtap_len;
#define	sc_rxtap	sc_rxtapu.th
#define	sc_txtap	sc_txtapu.th
#endif

	struct mwx_vif		sc_vif;
	uint32_t		sc_wcid_mask;
	uint32_t		sc_intr_mask;

	/* mcu */
	uint32_t		sc_mcu_seq;
	struct {
		struct mbuf	*mcu_m;
		uint32_t	 mcu_cmd;
		uint32_t	 mcu_int;
		uint8_t		 mcu_done;
		enum mwx_rx_path_reply mcu_rx_path_reply;
	}			sc_mcu_wait[16];
	uint8_t			sc_scan_seq_num;

	/* mtk_skip boot-arg: MCU commands to drop silently (bisection aid) */
#define	MWX_SKIP_CMD_MAX		16
	uint32_t		sc_skip_cmd[MWX_SKIP_CMD_MAX];
	int			sc_n_skip_cmd;
	int			sc_mcu_diag;	/* 1: capability, 2: register, 3: activation, 4: MMIO, 5/6: scan */
	uint32_t		sc_mcu_diag_snapshots;
	uint32_t		sc_mcu_diag_samples;
	uint32_t		sc_mcu_diag_host_changes;
	bool			sc_mcu_diag_tx_armed;
	uint32_t		sc_mcu_diag_phase_tx;
	uint32_t		sc_mcu_diag_ordinary_tx;
	uint32_t		sc_mcu_diag_scan_epoch;	/* low bit: scan captured */
	uint32_t		sc_mcu_diag_glo_writes;
	uint32_t		sc_mcu_diag_glo_logs;

	struct mwx_diag17	sc_diag17;
#ifdef AIRPORT_WCL
	struct mwx_diag24	sc_diag24;
	uint64_t		sc_diag24_published_inactive;
	struct mwx_diag25_history sc_diag25;
	struct mwx_diag27	sc_diag27;
	struct mwx_diag28	sc_diag28;
	struct mwx_diag29	sc_diag29;
#endif

	/* phy / hw */
	struct mwx_hw_capa	sc_capa;
	uint8_t			sc_lladdr[ETHER_ADDR_LEN];
	char			sc_alpha2[4]; /* regulatory-domain */

	int16_t			sc_coverage_class;
	uint8_t			sc_slottime;

	/* mac specific */
	uint32_t		sc_rxfilter;

	/* diagnostic counters, all rate-limited at print sites */
	uint32_t		sc_rx_process_events;
	uint32_t		sc_rx_pkt_event;
	uint32_t		sc_rx_pkt_txrx_notify;
	uint32_t		sc_rx_pkt_normal_mcu;
	uint32_t		sc_rx_pkt_normal;
	uint32_t		sc_rx_pkt_unknown;
	uint32_t		sc_rx_fill_fail;
	uint32_t		sc_rx_delivered;
	uint32_t		sc_scan_done_count;
	uint32_t		sc_scan_last_ieee80211_nodes;
	uint32_t		sc_log_evt;		/* per-boot evt forensics budget */
	uint32_t		sc_log_mcu_tx;		/* per-boot mcu tx log budget */
	uint32_t		sc_scan_intr_log;	/* per-boot scan-window intr budget */
	int			sc_scan_wd_ena;		/* mtk7902scanwd=1 arms the scan watchdog */
	uint32_t		sc_scan_wd_resets;	/* scan-watchdog resets this fw boot */

	/* RX A-MSDU: subframes split by hardware (MDP_DCR0_DAMSDU_EN) reassembly */
#define	MWX_AMSDU_MAX_SUB	16
	struct mbuf		*sc_amsdu_sub[MWX_AMSDU_MAX_SUB];
	uint16_t		 sc_amsdu_len[MWX_AMSDU_MAX_SUB];	/* subframe bytes (14 + payload) */
	int			 sc_amsdu_n;
	u_int			 sc_amsdu_hdrlen;
	uint16_t		 sc_amsdu_seq;
	uint8_t			 sc_amsdu_ta[IEEE80211_ADDR_LEN];
	struct ieee80211_rxinfo	 sc_amsdu_rxi;
	int			 sc_amsdu_idle;	/* RX batches / polls without a new subframe */

};

const uint8_t mwx_channels_2ghz[] = {
	1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14
};

#define MWX_NUM_2GHZ_CHANNELS   nitems(mwx_channels_2ghz)

const uint8_t mwx_channels_5ghz[] = {
	36, 40, 44, 48, 52, 56, 60, 64,
	100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
	149, 153, 157, 161, 165, 169, 173
};

#define MWX_NUM_5GHZ_CHANNELS   nitems(mwx_channels_5ghz)

const uint8_t mwx_channels_6ghz[] = {
	/* UNII-5 */
	1, 5, 9, 13, 17, 21, 25, 29, 33, 37, 41, 45, 49, 53, 57,
	61, 65, 69, 73, 77, 81, 85, 89, 93,
	/* UNII-6 */
	97, 101, 105, 109, 113, 117,
	/* UNII-7 */
	121, 125, 129, 133, 137, 141, 145, 149, 153, 157, 161, 165, 169,
	173, 177, 181, 185,
	/* UNII-8 */
	189, 193, 197, 201, 205, 209, 213, 217, 221, 225, 229, 233
};

const struct mwx_rate {
	uint16_t	rate;
	uint16_t	hw_value;
} mt76_rates[] = {
	{	2,	(MT_PHY_TYPE_CCK << 8) | 0 },
	{	4,	(MT_PHY_TYPE_CCK << 8) | 1 },
	{	11,	(MT_PHY_TYPE_CCK << 8) | 2 },
	{	22,	(MT_PHY_TYPE_CCK << 8) | 3 },
	{	12,	(MT_PHY_TYPE_OFDM << 8) | 11 },
	{	18,	(MT_PHY_TYPE_OFDM << 8) | 15 },
	{	24,	(MT_PHY_TYPE_OFDM << 8) | 10 },
	{	36,	(MT_PHY_TYPE_OFDM << 8) | 14 },
	{	48,	(MT_PHY_TYPE_OFDM << 8) | 9 },
	{	72,	(MT_PHY_TYPE_OFDM << 8) | 13 },
	{	96,	(MT_PHY_TYPE_OFDM << 8) | 8 },
	{	108,	(MT_PHY_TYPE_OFDM << 8) | 12 },
};


#define MWX_NUM_6GHZ_CHANNELS   nitems(mwx_channels_6ghz)

#define MWX_RATE_HT_SISO_MCS_INV_PLCP 0x20

#define	DEVNAME(s)	((s)->sc_dev.dv_xname)
#define	DEVDEBUG(x)	((x)->sc_ic.ic_if.if_flags & IFF_DEBUG)

#define MWX_RX_DROP_LOG(sc, reason, rv, rxd0, rxd1, rxd2, rxd3, rxd4) do { \
	mwx_rx_drop_count(reason); \
	if ((sc)->sc_rx_fill_fail < 64) { \
		MWX_DEV_LOG((sc), \
		    "rx drop reason=%s rv=%d rxd=%08x/%08x/%08x/%08x/%08x len=%zu\n", \
		    (reason), (rv), (rxd0), (rxd1), (rxd2), (rxd3), \
		    (rxd4), mbuf_len(m)); \
	} \
} while (0)

#ifdef MWX_DEBUG
#define	DPRINTF(x...)		MWX_LOG(x)
#else
#define	DPRINTF(x...)
#endif

#ifdef MWX_PACKET_HEXDUMP
static void
pkt_hex_dump(struct mbuf *m)
{
	int len, rowsize = 16;
	int i, l, linelen;
	uint8_t *data;

	printf("Packet hex dump:\n");
	data = mtod(m, uint8_t *);
	len = mbuf_len(m);

	for (i = 0; i < len; i += linelen) {
		printf("%04x\t", i);
		linelen = len - i;
		if (len - i > rowsize)
			linelen = rowsize;
		for (l = 0; l < linelen; l++)
			printf("%02X ", (uint32_t)data[l]);
		data += linelen;
		printf("\n");
	}
}
#endif

int	mwx_init(struct ifnet *);
int	mwx_init_hw(struct ifnet *);
void	mwx_stop(struct ifnet *);
void	mwx_watchdog(struct ifnet *);
void	mwx_start(struct ifnet *);
int	mwx_ioctl(struct ifnet *, u_long, caddr_t);

struct ieee80211_node *mwx_node_alloc(struct ieee80211com *);
int	mwx_media_change(struct ifnet *);
#if NBPFILTER > 0
void	mwx_radiotap_attach(struct mwx_softc *);
#endif

int	mwx_newstate(struct ieee80211com *, enum ieee80211_state, int);
void	mwx_newstate_task(void *);
int	mwx_scan(struct mwx_softc *);
int	mwx_bgscan(struct ieee80211com *);
void	mwx_bgscan_done(struct ieee80211com *,
	    struct ieee80211_node_switch_bss_arg *, size_t);
void	mwx_bgscan_done_task(void *);
int	mwx_set_key(struct ieee80211com *, struct ieee80211_node *,
	    struct ieee80211_key *);
void	mwx_delete_key(struct ieee80211com *, struct ieee80211_node *,
	    struct ieee80211_key *);
void	mwx_setkey_task(void *);

int	mwx_tx(struct mwx_softc *, struct mbuf *, struct ieee80211_node *);
void	mwx_rx(struct mwx_softc *, struct mbuf *, struct mbuf_list *);
int	mwx_count_nodes(struct ieee80211com *);
int	mwx_intr(void *);
int	mwx_preinit(struct mwx_softc *);
void	mwx_attach_hook(struct device *);
bool	mwx_attach(struct device *, struct device *, void *);
int	mwx_activate(struct device *, int);

void	mwx_reset(struct mwx_softc *);
void	mwx_reset_timeo(void *);
void	mwx_reset_task(void *);
int	mwx_txwi_alloc(struct mwx_softc *, int);
void	mwx_txwi_free(struct mwx_softc *);
struct mwx_txwi	*mwx_txwi_get(struct mwx_softc *);
void	mwx_txwi_put(struct mwx_softc *, struct mwx_txwi *);
int	mwx_txwi_enqueue(struct mwx_softc *, struct mwx_txwi *, struct mbuf *);
int	mwx_queue_alloc(struct mwx_softc *, struct mwx_queue *, int, uint32_t);
void	mwx_queue_free(struct mwx_softc *, struct mwx_queue *);
void	mwx_queue_reset(struct mwx_softc *, struct mwx_queue *);
int	mwx_buf_fill(struct mwx_softc *, struct mwx_queue_data *,
	    struct mwx_desc *);
int	mwx_queue_fill(struct mwx_softc *, struct mwx_queue *);
int	mwx_dma_alloc(struct mwx_softc *);
int	mwx_dma_reset(struct mwx_softc *, int);
void	mwx_dma_free(struct mwx_softc *);
struct mwx_mcu_diag_scan_sample {
	uint64_t sample_time;
	uint32_t glo, host, glo_writes, own, dummy, sta, ena, mask;
	uint32_t tx_cpu, tx_dma, tx_cons, event_cpu, event_dma, event_cons, events;
};
struct mwx_mcu_diag_scan {
	struct mwx_mcu_diag_scan_sample request;
	uint32_t epoch, generation;
	bool capture_request;
	bool browse;
	uint8_t scan_seq;
	bool join;
	bool background;
};
struct mwx_mcu_diag_tx {
	const char *phase;
	uint32_t cmd;
	int seq;
	bool waited;
	int slot;
	int next;
	const struct mwx_mcu_diag_scan *scan;
	const struct mwx_diag21_request *bss;
};
static void mwx_diag17_init(struct mwx_softc *);
static void mwx_diag17_fini(struct mwx_softc *);
static uint32_t mwx_diag17_invalidate(struct mwx_softc *, bool = false);
static void mwx_diag17_checkpoint(struct mwx_softc *, enum mwx_diag17_stage,
    uint32_t = 0);
static uint32_t mwx_diag17_scan_generation(struct mwx_softc *);
static void mwx_diag17_scan_submit(struct mwx_softc *, struct mwx_queue *,
    struct mwx_mcu_diag_tx *, struct mwx_mcu_diag_scan_sample *,
    struct mwx_mcu_diag_scan_sample *);
static void mwx_diag17_scan_done(struct mwx_softc *, uint8_t);
static uint64_t mwx_diag17_cancel_id(struct mwx_softc *, uint8_t);
static void mwx_diag17_cancel(struct mwx_softc *, uint64_t);
static void mwx_diag21_irq_enter(struct mwx_softc *, const struct mwx_diag21_irq &);
static void mwx_diag21_fw_advance(struct mwx_softc *);

int	mwx_dma_tx_enqueue(struct mwx_softc *, struct mwx_queue *,
	    struct mbuf *, struct mwx_mcu_diag_tx *);
int	mwx_dma_txwi_enqueue(struct mwx_softc *, struct mwx_queue *,
	    struct mwx_txwi *
#ifdef AIRPORT_WCL
	    , const struct mwx_diag25_auth &
#endif
	    );
void	mwx_dma_tx_cleanup(struct mwx_softc *, struct mwx_queue *);
void	mwx_dma_tx_done(struct mwx_softc *);
void	mwx_dma_rx_process(struct mwx_softc *, struct mbuf_list *,
	    const struct mwx_diag21_irq &, bool);
void	mwx_dma_rx_dequeue(struct mwx_softc *, struct mwx_queue *,
	    struct mbuf_list *);
void	mwx_dma_rx_done(struct mwx_softc *, struct mwx_queue *, const struct mwx_diag21_irq &);

struct mbuf	*mwx_mcu_alloc_msg(size_t);
void	mwx_mcu_set_len(struct mbuf *, void *);
int	mwx_mcu_send_mbuf(struct mwx_softc *, uint32_t, struct mbuf *, int *,
	    const char *phase = NULL, const struct mwx_mcu_diag_scan *scan = NULL,
	    struct mwx_diag21_request *bss = NULL, bool check_rx_path = false);
int	mwx_mcu_send_msg(struct mwx_softc *, uint32_t, void *, size_t, int *,
	    const char *phase = NULL, struct mwx_diag21_request *bss = NULL,
	    bool check_rx_path = false);
int	mwx_mcu_send_wait(struct mwx_softc *, uint32_t, void *, size_t);
int	mwx_mcu_send_mbuf_wait(struct mwx_softc *, uint32_t, struct mbuf *);
static int mwx_mcu_diag_probe(struct mwx_softc *, const char *,
	    bool activation = false);
static void mwx_mcu_diag_snapshot(struct mwx_softc *, const char *, uint32_t, int);
static void mwx_mcu_diag_activation_sample(struct mwx_softc *, const char *,
	    int, const struct mwx_mcu_diag_tx *tx = NULL);
static int mwx_mcu_diag_send_wait(struct mwx_softc *, const char *,
	    uint32_t, void *, size_t, uint32_t = 0);
void	mwx_mcu_rx_event(struct mwx_softc *, struct mbuf *, const struct mwx_diag21_irq &, bool);
int	mwx_mcu_wait_resp_int(struct mwx_softc *, uint32_t, int, uint32_t *);
int	mwx_mcu_wait_resp_msg(struct mwx_softc *, uint32_t, int,
	    struct mbuf **);

int		mwx_dma_disable(struct mwx_softc *sc, int force);
void		mwx_dma_enable(struct mwx_softc *sc);
int		mwx_pci_flr(struct mwx_softc *, IOPCIDevice *);
void		mwx_pci_disable_aspm(struct mwx_softc *);
static void	mwx_node_chan_width(struct ieee80211_node *, uint8_t *, uint8_t *);
int		mwx_ampdu_rx_start(struct ieee80211com *, struct ieee80211_node *,
		    uint8_t);
void		mwx_ampdu_rx_stop(struct ieee80211com *, struct ieee80211_node *,
		    uint8_t);
int		mwx_ampdu_tx_start(struct ieee80211com *, struct ieee80211_node *,
		    uint8_t);
void		mwx_ampdu_tx_stop(struct ieee80211com *, struct ieee80211_node *,
		    uint8_t);
int		mwx_mcu_fw_pmctrl(struct mwx_softc *);
int		mwx_mcu_drv_pmctrl(struct mwx_softc *);
int		mwx_wfsys_reset(struct mwx_softc *sc);
uint32_t	mwx_reg_addr(struct mwx_softc *, uint32_t);
int		mwx_init_hardware(struct mwx_softc *);
int		mt7921_mcu_init(struct mwx_softc *);
int		mwx_load_firmware(struct mwx_softc *);
int		mwx_mac_wtbl_update(struct mwx_softc *, int);
void		mwx_mac_init_band(struct mwx_softc *sc, uint32_t);
void		mwx_mac_init(struct mwx_softc *);
int		mwx_mcu_patch_sem_ctrl(struct mwx_softc *, int);
int		mwx_mcu_init_download(struct mwx_softc *, uint32_t,
		    uint32_t, uint32_t);
int		mwx_mcu_send_firmware(struct mwx_softc *, int,
		    u_char *, size_t, size_t);
int		mwx_mcu_start_patch(struct mwx_softc *);
int		mwx_mcu_start_firmware(struct mwx_softc *, uint32_t,
		    uint32_t);
int		mt7921_mcu_get_nic_capability(struct mwx_softc *);
int		mt7921_mcu_fw_log_2_host(struct mwx_softc *, uint8_t);
int		mt7921_mcu_set_eeprom(struct mwx_softc *);
int		mt7921_mcu_set_rts_thresh(struct mwx_softc *, uint32_t,
		    uint8_t);
int		mwx_mcu_set_deep_sleep(struct mwx_softc *, int);
void		mt7921_mcu_low_power_event(struct mwx_softc *, struct mbuf *);
void		mt7921_mcu_tx_done_event(struct mwx_softc *, struct mbuf *);
void		mwx_end_scan_task(void *);
void		mt7921_mcu_scan_event(struct mwx_softc *, struct mbuf *);
int		mt7921_mcu_hw_scan(struct mwx_softc *, int);
int		mt7921_mcu_set_rx_filter(struct mwx_softc *, uint32_t, uint8_t,
		    uint32_t);
int		mt7921_mcu_hw_scan_cancel(struct mwx_softc *);
int		mt7921_mcu_set_mac_enable(struct mwx_softc *, int, int);
int		mt7921_mcu_set_channel_domain(struct mwx_softc *);
uint8_t		mt7921_mcu_chan_bw(struct ieee80211_channel *channel);
int		mt7921_mcu_set_chan_info(struct mwx_softc *, int,
		    mwx_diag24_channel * = NULL);
static int	mwx_mt7902_start_rx_path(struct mwx_softc *, uint32_t);
void		mt7921_mcu_build_sku(struct mwx_softc *, int, int8_t *);
int		mt7921_mcu_rate_txpower_band(struct mwx_softc *, int,
		    const uint8_t *, int, int);
int		mt7921_mcu_set_rate_txpower(struct mwx_softc *);
void		mt7921_mac_reset_counters(struct mwx_softc *);
void		mt7921_mac_set_timing(struct mwx_softc *);
int		mt7921_mcu_uni_add_dev(struct mwx_softc *, struct mwx_vif *,
		    struct mwx_node *, int, uint32_t = 0);
int		mt7921_mcu_set_sniffer(struct mwx_softc *, int);
int		mt7921_mcu_set_beacon_filter(struct mwx_softc *, int);
int		mt7921_mcu_set_bss_pm(struct mwx_softc *, int);
int		mt7921_mcu_set_tx(struct mwx_softc *, struct mwx_vif *);
int		mt7921_mac_fill_rx(struct mwx_softc *, struct mbuf *,
		    struct ieee80211_rxinfo *);
uint32_t	mt7921_mac_tx_rate_val(struct mwx_softc *);
void		mt7921_mac_write_txwi_80211(struct mwx_softc *, struct mbuf *,
		    struct ieee80211_node *, struct mt76_txwi *);
void		mt7921_mac_write_txwi(struct mwx_softc *, struct mbuf *,
		    struct ieee80211_node *, struct mt76_txwi *);
void		mwx_mac_tx_free(struct mwx_softc *, struct mbuf *, const struct mwx_diag21_irq &);
int		mt7921_set_channel(struct mwx_softc *, mwx_diag24_channel * = NULL,
		    uint64_t join_serial = 0);
int mt7921_mcu_set_associated_bss(struct mwx_softc *, int);
int mt7921_mcu_set_associated_peer(struct mwx_softc *);

uint8_t		 mt7921_get_phy_mode_v2(struct mwx_softc *,
		    struct ieee80211_node *);
struct mbuf	*mwx_alloc_sta_req_tlv(int);
void		*mwx_append_len(struct mbuf *, int);
void		*mwx_append_tlv(struct mbuf *, uint16_t *, int, int);
struct mbuf	*mwx_fill_sta_req_hdr(struct mbuf *, struct mwx_vif *,
		    uint8_t, uint16_t, uint16_t);
void		 mt7921_mcu_add_basic_tlv(struct mbuf *, uint16_t *,
		    struct mwx_softc *, struct ieee80211_node *, int, int);
void		 mt7921_mcu_add_sta_tlv(struct mbuf *, uint16_t *,
		    struct mwx_softc *, struct ieee80211_node *, int, int);
static void	 mwx_yy_sta_he_tlv(struct mbuf *, uint16_t *, struct ieee80211com *,
		    struct ieee80211_node *);
int		 mt7921_mcu_wtbl_generic_tlv(struct mbuf *, uint16_t *,
		    struct mwx_softc *, struct ieee80211_node *);
int		 mt7921_mcu_wtbl_hdr_trans_tlv(struct mbuf *, uint16_t *,
		    struct mwx_softc *, struct ieee80211_node *);
int		 mt7921_mcu_wtbl_ht_tlv(struct mbuf *, uint16_t *,
		    struct mwx_softc *, struct ieee80211_node *);
int		 mt7921_mac_sta_update(struct mwx_softc *,
		    struct ieee80211_node *, int, int);
void		 mt7921_mcu_add_key_tlv(struct mbuf *, uint16_t *,
		    struct ieee80211_key *, int);
int		 mt7921_mcu_sta_key_update(struct mwx_softc *,
		    struct ieee80211_node *, struct ieee80211_key *);
void		 mt7921_mcu_sta_key_delete(struct mwx_softc *,
			    struct ieee80211_node *, struct ieee80211_key *);

static inline int
mwx_dbm_to_rssi(int dbm)
{
	if (dbm <= -100)
		return 0;
	if (dbm >= 0)
		return 100;
	return dbm + 100;
}

static inline uint32_t
mwx_read(struct mwx_softc *sc, uint32_t reg)
{
	reg = mwx_reg_addr(sc, reg);
	return bus_space_read_4(sc->sc_st, sc->sc_memh, reg);
}

static inline bool
mwx_mcu_diag_mmio_only(struct mwx_softc *sc)
{
	return sc->sc_mcu_diag == 4 || sc->sc_mcu_diag == 5 || sc->sc_mcu_diag == 6;
}

static inline bool
mwx_mcu_diag_scan_mode(struct mwx_softc *sc)
{
	return sc->sc_hwtype == MWX_HW_MT7902 &&
	    (sc->sc_mcu_diag == 5 || sc->sc_mcu_diag == 6);
}

/* Capture the existing RMW input and bus write intent without a readback. */
static void
mwx_mcu_diag_glo_write(struct mwx_softc *sc, uint32_t addr, uint32_t requested,
    bool rmw, uint32_t before, uint32_t value, uint32_t mask)
{
	uint32_t count = __atomic_add_fetch(&sc->sc_mcu_diag_glo_writes, 1,
	    __ATOMIC_RELAXED);
	bool log = __atomic_fetch_add(&sc->sc_mcu_diag_glo_logs, 1,
	    __ATOMIC_RELAXED) < 16;
	uint64_t write_time = log ? mach_absolute_time() : 0;

	bus_space_write_4(sc->sc_st, sc->sc_memh, addr, requested);
	if (log)
		MWX_DEV_LOG(sc,
		    "0016 GLO_CFG host write #%u ticks=%llu kind=%s before_valid=%d before=0x%08x requested=0x%08x value=0x%08x mask=0x%08x enable_delta=0x%x\n",
		    count, (unsigned long long)write_time, rmw ? "rmw" : "direct", rmw,
		    before, requested, value, mask,
		    rmw ? (before ^ requested) & (MT_WFDMA0_GLO_CFG_TX_DMA_EN |
		    MT_WFDMA0_GLO_CFG_RX_DMA_EN) : 0);
}

static inline void
mwx_write(struct mwx_softc *sc, uint32_t reg, uint32_t val)
{
	if (reg == MT_WFDMA0_GLO_CFG && mwx_mcu_diag_scan_mode(sc)) {
		mwx_mcu_diag_glo_write(sc, mwx_reg_addr(sc, reg), val, false, 0,
		    val, 0);
		return;
	}
	reg = mwx_reg_addr(sc, reg);
	bus_space_write_4(sc->sc_st, sc->sc_memh, reg, val);
}

static inline void
mwx_barrier(struct mwx_softc *sc)
{
	bus_space_barrier(sc->sc_st, sc->sc_memh, 0, sc->sc_mems,
	    BUS_SPACE_BARRIER_READ | BUS_SPACE_BARRIER_WRITE);
}

static inline uint32_t
mwx_rmw(struct mwx_softc *sc, uint32_t reg, uint32_t val, uint32_t mask)
{
	uint32_t addr = mwx_reg_addr(sc, reg);
	uint32_t before = bus_space_read_4(sc->sc_st, sc->sc_memh, addr);
	uint32_t requested = val | (before & ~mask);

	if (reg == MT_WFDMA0_GLO_CFG && mwx_mcu_diag_scan_mode(sc))
		mwx_mcu_diag_glo_write(sc, addr, requested, true, before, val, mask);
	else
		bus_space_write_4(sc->sc_st, sc->sc_memh, addr, requested);
	return requested;
}

static inline uint32_t
mwx_set(struct mwx_softc *sc, uint32_t reg, uint32_t bits)
{
	return mwx_rmw(sc, reg, bits, 0);
}

static inline uint32_t
mwx_clear(struct mwx_softc *sc, uint32_t reg, uint32_t bits)
{
	return mwx_rmw(sc, reg, 0, bits);
}

static inline uint32_t
mt7921_map_reg_l1(struct mwx_softc *sc, uint32_t reg)
{
	uint32_t offset = MWX_HIF_REG_OFFSET(reg);
	uint32_t base = MWX_HIF_REG_BASE(reg);

	mwx_rmw(sc, MT7921_HIF_REMAP_L1,
	    base << MT7921_HIF_REMAP_L1_SHIFT, MT7921_HIF_REMAP_L1_MASK);
	mwx_barrier(sc);

	return MT7921_HIF_REMAP_BASE_L1 + offset;
}

/*
 * Poll for timeout milliseconds or until register reg read the value val
 * after applying the mask to the value read. Returns 0 on success ETIMEDOUT
 * on failure.
 */
int
mwx_poll(struct mwx_softc *sc, uint32_t reg, uint32_t val, uint32_t mask,
    int timeout)
{
	uint32_t cur;

	reg = mwx_reg_addr(sc, reg);
	timeout *= 100;
	do {
		cur = bus_space_read_4(sc->sc_st, sc->sc_memh, reg) & mask;
		if (cur == val)
			return 0;
		delay(10);
	} while (timeout-- > 0);

	DPRINTF("%s: poll timeout reg %x val %x mask %x cur %x\n",
	    DEVNAME(sc), reg, val, mask, cur);
	return ETIMEDOUT;
}

/*
 * ifp specific functions
 */
int
mwx_init(struct ifnet *ifp)
{
#ifdef AIRPORT_WCL
	/*
	 * The native Wi-Fi interface (AirportMtkWlan) reports the adapter to
	 * macOS as resetting, then available or gone, from these events.
	 */
	struct mwx_softc *sc = (struct mwx_softc *)ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	int rv;

	if (ic->ic_event_handler)
		ic->ic_event_handler(ic, IEEE80211_EVT_DRIVER_RESET_BEGIN, NULL);
	rv = mwx_init_hw(ifp);
	if (ic->ic_event_handler)
		ic->ic_event_handler(ic, rv ? IEEE80211_EVT_DRIVER_STOPPED :
		    IEEE80211_EVT_DRIVER_READY, NULL);
	return rv;
#else
	return mwx_init_hw(ifp);
#endif
}

int
mwx_init_hw(struct ifnet *ifp)
{
	struct mwx_softc *sc = (struct mwx_softc *)ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	struct mwx_node *mn;
	const uint8_t *lladdr = ((struct arpcom *)ifp)->ac_enaddr;
	uint32_t diag_generation = mwx_diag17_invalidate(sc);
	int rv;

	if (!sc->sc_fw_loaded) {
		rv = mwx_preinit(sc);
		if (rv) {
			MWX_DEV_LOG(sc, "init preinit failed error=%d\n", rv);
			return rv;
		}
	}

	/*
	 * Use the address the upper layers set (macOS's private Wi-Fi address
	 * per network), like iwx_preinit(): net80211 sends with ic_myaddr and
	 * the firmware's vif (registered below) filters on it. Otherwise DHCP
	 * runs on the private address while the AP knows us by the factory one.
	 */
	if (!IEEE80211_ADDR_EQ(lladdr, etheranyaddr) &&
	    !IEEE80211_ADDR_EQ(lladdr, ic->ic_myaddr)) {
		IEEE80211_ADDR_COPY(ic->ic_myaddr, lladdr);
		MWX_DEV_LOG(sc, "init mac address now %s\n",
		    ether_sprintf(ic->ic_myaddr));
	}

	MWX_DEV_LOG(sc, "init start opmode=%d flags=0x%x ic_state=%d\n",
	    ic->ic_opmode, ifp->if_flags, ic->ic_state);
	rv = mwx_mcu_set_deep_sleep(sc, 0);
	if (rv)
		MWX_DEV_LOG(sc, "init disable deep sleep returned %d\n", rv);
	else
		MWX_DEV_LOG(sc, "init deep sleep disabled\n");

	rv = mt7921_mcu_set_mac_enable(sc, 0, 1);
	if (rv) {
		MWX_DEV_LOG(sc, "init mac enable failed error=%d\n", rv);
		return rv;
	}
	MWX_DEV_LOG(sc, "init mac enable ok\n");

	rv = mt7921_mcu_set_channel_domain(sc);
	if (rv) {
		MWX_DEV_LOG(sc, "init channel domain failed error=%d\n", rv);
		return rv;
	}
	MWX_DEV_LOG(sc, "init channel domain ok\n");

	rv = mwx_mt7902_start_rx_path(sc, diag_generation);
	if (rv)
		return rv;

	rv = mt7921_mcu_set_rate_txpower(sc);
	if (rv) {
		MWX_DEV_LOG(sc, "init rate txpower failed error=%d\n", rv);
		return rv;
	}
	MWX_DEV_LOG(sc, "init rate txpower ok\n");

	mt7921_mac_reset_counters(sc);
	MWX_DEV_LOG(sc, "init counters reset\n");

	mn = &sc->sc_vif.vif_mn;
	MWX_DEV_LOG(sc, "init vif node=%p wcid=%u\n", mn,
	    mn != NULL ? mn->wcid : 0);

	if (sc->sc_hwtype != MWX_HW_MT7902) {
		mwx_mac_wtbl_update(sc, mn->wcid);
		MWX_DEV_LOG(sc, "init wtbl updated wcid=%u\n", mn->wcid);
	}

	rv = mt7921_mcu_uni_add_dev(sc, &sc->sc_vif, mn, 1, diag_generation);
	if (rv) {
		MWX_DEV_LOG(sc, "init add dev failed error=%d\n", rv);
		return rv;
	}
	mwx_diag17_checkpoint(sc, MWX_DIAG17_BSS_RESULT, diag_generation);
	if (sc->sc_hwtype == MWX_HW_MT7902) {
		mwx_mac_wtbl_update(sc, mn->wcid);
		MWX_DEV_LOG(sc, "init wtbl updated wcid=%u\n", mn->wcid);
	}
	MWX_DEV_LOG(sc, "init add dev ok\n");

	rv = mt7921_mcu_set_tx(sc, &sc->sc_vif);
	if (rv) {
		MWX_DEV_LOG(sc, "init set tx failed error=%d\n", rv);
		return rv;
	}
	MWX_DEV_LOG(sc, "init set tx ok\n");

	if (ic->ic_opmode == IEEE80211_M_MONITOR) {
		rv = mt7921_mcu_set_chan_info(sc, MCU_EXT_CMD_SET_RX_PATH);
		if (rv)
			return rv;
		rv = mt7921_set_channel(sc);
		if (rv)
			return rv;

		rv = mt7921_mcu_set_sniffer(sc, 1);
		MWX_DEV_LOG(sc, "init monitor sniffer enable returned %d\n", rv);
		rv = mt7921_mcu_set_beacon_filter(sc, 0);
		MWX_DEV_LOG(sc, "init monitor beacon filter disable returned %d\n", rv);
		sc->sc_rxfilter = 0;
		mwx_set(sc, MT_DMA_DCR0(0), MT_DMA_DCR0_RXD_G5_EN);
	} else if (sc->sc_hwtype == MWX_HW_MT7902) {
		/*
		 * MT7902 (connac3-generation WM firmware) wedges its MCU TX queue
		 * when init sends MCU_UNI_CMD_SNIFFER (0x20024) with the MT7921-
		 * style 12-byte payload: the WM stops fetching descriptors behind
		 * it and every later command, incl. the first hw scan, times out.
		 * Linux mt76 never sends sniffer mode outside monitor mode (see
		 * __mt7925_start() vs mt7925_assign_vif_chanctx()), so skip it
		 * here as well.
		 */
		MWX_DEV_LOG(sc, "init sniffer disable skipped on MT7902\n");
		mwx_clear(sc, MT_DMA_DCR0(0), MT_DMA_DCR0_RXD_G5_EN);
	} else {
		rv = mt7921_mcu_set_sniffer(sc, 0);
		if (rv != 0) {
			/* fail fast: do not keep init going with a wedged MCU */
			MWX_DEV_LOG(sc, "init sniffer disable failed error=%d\n",
			    rv);
			return rv;
		}
		MWX_DEV_LOG(sc, "init sniffer disable ok\n");
		sc->sc_rxfilter |= MT_WF_RFCR_DROP_OTHER_UC;
		mwx_clear(sc, MT_DMA_DCR0(0), MT_DMA_DCR0_RXD_G5_EN);
	}
	if (sc->sc_hwtype == MWX_HW_MT7902) {
		/*
		 * The MT7902 WM firmware owns the RX filter: Linux mt76
		 * configures it exclusively through MCU_CE_CMD_SET_RX_FILTER
		 * (mt7921_configure_filter -> mt7921_mcu_set_rxfilter) and
		 * never writes MT_WF_RFCR directly. The register value the
		 * firmware programs at boot (0x001cef1a, read back by
		 * mwx_mac_init) drops other-BSS beacons, and with the MCU
		 * command never sent the WM delivers zero frames to the host:
		 * no beacons, no probe responses, ipkts stays 0, the RX data
		 * ring is never fetched and the hardware scan never completes.
		 * Send the exact steady-state config Linux runs scans with:
		 * filter enabled (fif BIT(31)), no extra drop bits; the
		 * firmware then reprograms the register itself.
		 */
		rv = mt7921_mcu_set_rx_filter(sc, 1U << 31, 0, 0);
		MWX_DEV_LOG(sc, "init rxfilter mcu enable rv=%d\n", rv);
		if (rv != 0) {
			MWX_DEV_LOG(sc, "init rxfilter mcu failed error=%d\n",
			    rv);
			return rv;
		}
	} else {
		mwx_write(sc, MT_WF_RFCR(0), sc->sc_rxfilter);
		MWX_DEV_LOG(sc, "init rxfilter set 0x%08x\n", sc->sc_rxfilter);
	}

	rv = mwx_mcu_diag_probe(sc, "after-rx-setup");
	if (rv != 0)
		return rv;

	if (sc->sc_hwtype == MWX_HW_MT7902) {
		/*
		 * Initial tuning is an experiment, not a proven scan-wedge fix.
		 * At S_INIT the BSS channel is still IEEE80211_CHAN_ANYC (NULL);
		 * set_chan_info must use the validated default channel instead.
		 * Allow this extra 0008 command to be bisected independently.
		 */
		/* Run H: this extra command times out before any scan is sent.
		 * Keep it disabled unless explicitly requested for diagnosis. */
		int nohome = 1;
		PE_parse_boot_argn("mtk7902nohome", &nohome, sizeof(nohome));
		if (nohome) {
			MWX_DEV_LOG(sc, "0011 init home channel skipped\n");
			IOLog("SimpleMtkWlan-mwx: 0010 init home channel skipped\n");
		} else {
			IOLog("SimpleMtkWlan-mwx: 0010 init home channel begin state=%d\n",
			    ic->ic_state);
			rv = mt7921_mcu_set_chan_info(sc, MCU_EXT_CMD_CHANNEL_SWITCH);
			MWX_DEV_LOG(sc, "init set home channel rv=%d\n", rv);
			IOLog("SimpleMtkWlan-mwx: 0010 init home channel done rv=%d\n", rv);
		}
	}

	ifp->if_flags |= IFF_RUNNING;
	mwx_diag17_checkpoint(sc, MWX_DIAG17_SETUP_END, diag_generation);
	ifq_clr_oactive(&ifp->if_snd);
	MWX_DEV_LOG(sc, "init interface running flags=0x%x\n", ifp->if_flags);

	if (ic->ic_opmode == IEEE80211_M_MONITOR) {
		ic->ic_bss->ni_chan = ic->ic_ibss_chan;
		ieee80211_new_state(ic, IEEE80211_S_RUN, -1);
		MWX_DEV_LOG(sc, "init monitor state run\n");
		return 0;
	}

	MWX_DEV_LOG(sc, "init begin scan\n");
	ieee80211_begin_scan(ifp);
	MWX_DEV_LOG(sc, "init begin scan returned state=%d flags=0x%x sc_flags=0x%x\n",
	    ic->ic_state, ifp->if_flags, sc->sc_flags);

	/*
	 * ieee80211_begin_scan() ends up scheduling mwx_newstate_task().
	 * Wait until the transition to SCAN state has completed.
	 */

	return 0;
}

void
mwx_stop(struct ifnet *ifp)
{
	struct mwx_softc *sc = (struct mwx_softc *)ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	int s = splnet();
	int was_running = (ifp->if_flags & IFF_RUNNING) != 0;

	mwx_diag17_invalidate(sc);
	DPRINTF("%s: stop\n", DEVNAME(sc));

	/*
	 * Tell the AP we are leaving (shutdown, interface down). Otherwise it
	 * keeps our session and ignores the first association after reboot.
	 */
	if (was_running && ic->ic_state == IEEE80211_S_RUN &&
	    ic->ic_opmode == IEEE80211_M_STA && ic->ic_bss != NULL) {
		int drv = IEEE80211_SEND_MGMT(ic, ic->ic_bss,
		    IEEE80211_FC0_SUBTYPE_DEAUTH, IEEE80211_REASON_AUTH_LEAVE);
		mwx_start(ifp);
		delay(30 * 1000);
		MWX_DEV_LOG(sc, "stop: deauth sent to AP rv=%d\n", drv);
	}

	/* Cancel scheduled tasks and let any stale tasks finish up. */
	if (sc->sc_nswq != NULL) {
		task_del(sc->sc_nswq, &sc->sc_newstate_task);
		task_del(sc->sc_nswq, &sc->sc_bgscan_done_task);
		task_del(sc->sc_nswq, &sc->sc_setkey_task);
		task_del(sc->sc_nswq, &sc->sc_reset_task);
	}
	task_del(systq, &sc->sc_scan_task);
	timeout_del(&sc->sc_reset_to);

	ifp->if_timer = 0;
	ifp->if_flags &= ~IFF_RUNNING;
	ifq_clr_oactive(&ifp->if_snd);

	if (was_running) {
		struct mwx_node *mn;

		free(sc->sc_bgscan_arg, M_DEVBUF, sc->sc_bgscan_arg_size);
		sc->sc_bgscan_arg = NULL;
		sc->sc_bgscan_arg_size = 0;
		if (sc->sc_flags & MWX_FLAG_SCANNING) {
			mt7921_mcu_hw_scan_cancel(sc);
			sc->sc_flags &= ~MWX_FLAG_SCANNING;
		}

		mn = &sc->sc_vif.vif_mn;
		mt7921_mcu_uni_add_dev(sc, &sc->sc_vif, mn, 0);
		if (sc->sc_hwtype != MWX_HW_MT7902)
			mwx_mcu_set_deep_sleep(sc, 1);
		mt7921_mcu_set_mac_enable(sc, 0, 0);
	}

	sc->sc_newstate(ic, IEEE80211_S_INIT, -1);
	sc->sc_ns_state = IEEE80211_S_INIT;
	ifp->if_timer = 0;

#ifdef AIRPORT_WCL
	/* A stopped firmware scan cannot deliver its completion event. */
	ic->ic_flags &= ~(IEEE80211_F_BGSCAN | IEEE80211_F_ASCAN);
	ic->ic_wcl_scan_requested = false;
	ic->ic_wcl_scan_active = false;
	ic->ic_wcl_scan_ssid_length = 0;
	ic->ic_wcl_scan_idle = false;
	if (ic->ic_event_handler)
		ic->ic_event_handler(ic, IEEE80211_EVT_DRIVER_STOPPED, NULL);
#endif

	splx(s);
}

void
mwx_watchdog(struct ifnet *ifp)
{
	ifp->if_timer = 0;
	ieee80211_watchdog(ifp);
}

static inline int mwx_dma_free_slots(struct mwx_queue *);

/* Free TXWIs and TX ring slots for at least `need` frames. */
static inline int
mwx_tx_has_room(struct mwx_softc *sc, u_int need)
{
	return sc->sc_txwi.mt_nfree >= need &&
	    mwx_dma_free_slots(&sc->sc_txq) >= (int)need;
}

/* Restart output after TX completions freed enough room. */
static void
mwx_tx_kick(struct mwx_softc *sc)
{
	struct ifnet *ifp = &sc->sc_ic.ic_if;

	if (!ifq_is_oactive(&ifp->if_snd) || !mwx_tx_has_room(sc, 32))
		return;
	ifq_clr_oactive(&ifp->if_snd);
	mwx_start(ifp);
#ifdef __PRIVATE_SPI__
	if (ifp->iface != NULL)
		ifp->iface->signalOutputThread();
#endif
}

void
mwx_start(struct ifnet *ifp)
{
	struct mwx_softc *sc = (struct mwx_softc *)ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni;
	struct ether_header *eh;
	struct mbuf *m;

	if (!(ifp->if_flags & IFF_RUNNING) || ifq_is_oactive(&ifp->if_snd))
		return;

	for (;;) {
		/*
		 * Stop pulling packets while the TXWI pool or the TX ring is
		 * full instead of dropping them (TCP saw that as loss); the TX
		 * free event restarts output (mwx_tx_kick).
		 */
		if (!mwx_tx_has_room(sc, 1)) {
			ifq_set_oactive(&ifp->if_snd);
			sc->sc_tx_full_cnt++;
			break;
		}

		/* need to send management frames even if we're not RUNning */
		m = mq_dequeue(&ic->ic_mgtq);
		if (m) {
			ni = (struct ieee80211_node *)mbuf_pkthdr_rcvif(m);
			goto sendit;
		}

		if (ic->ic_state != IEEE80211_S_RUN ||
		    (ic->ic_xflags & IEEE80211_F_TX_MGMT_ONLY))
			break;

		m = ifq_dequeue(&ifp->if_snd);
		if (!m)
			break;
		if (mbuf_len(m) < sizeof (*eh) &&
		    (m = m_pullup(m, sizeof (*eh))) == NULL) {
			ifp->if_oerrors++;
			continue;
		}
#if NBPFILTER > 0
		if (ifp->if_bpf != NULL)
			bpf_mtap(ifp->if_bpf, m, BPF_DIRECTION_OUT);
#endif
		if ((m = ieee80211_encap(ifp, m, &ni)) == NULL) {
			ifp->if_oerrors++;
			continue;
		}

 sendit:
#if NBPFILTER > 0
		if (ic->ic_rawbpf != NULL)
			bpf_mtap(ic->ic_rawbpf, m, BPF_DIRECTION_OUT);
#endif
		int rv = mwx_tx(sc, m, ni);
		/* mwx_tx copies node metadata into the descriptor; completion uses
		 * the packet/token only, so release the enqueue reference here. */
		ieee80211_release_node(ic, ni);
		if (rv != 0) {
			ifp->if_oerrors++;
			if (ifp->netStat)
				ifp->netStat->outputErrors++;
			continue;
		}
		if (ifp->netStat)
			ifp->netStat->outputPackets++;

		if (ifp->if_flags & IFF_UP)
			ifp->if_timer = 1;
	}
}

int
mwx_ioctl(struct ifnet *ifp, u_long cmd, caddr_t data)
{
	int s, err = 0;

	s = splnet();
	switch (cmd) {
	case SIOCSIFADDR:
		ifp->if_flags |= IFF_UP;
		/* FALLTHROUGH */
	case SIOCSIFFLAGS:
		if (ifp->if_flags & IFF_UP) {
			if (!(ifp->if_flags & IFF_RUNNING)) {
				mwx_stop(ifp);
				err = mwx_init(ifp);
			}
		} else {
			if (ifp->if_flags & IFF_RUNNING)
				mwx_stop(ifp);
		}
		break;
	default:
		err = ieee80211_ioctl(ifp, cmd, data);
		break;
	}

	if (err == ENETRESET) {
		err = 0;
		if ((ifp->if_flags & (IFF_UP | IFF_RUNNING)) ==
		    (IFF_UP | IFF_RUNNING)) {
			mwx_stop(ifp);
			err = mwx_init(ifp);
		}
	}
	splx(s);
	return err;
}

int
mwx_media_change(struct ifnet *ifp)
{
	struct mwx_softc *sc = (struct mwx_softc *)ifp->if_softc;
	struct ieee80211com *ic = &sc->sc_ic;
	int err;

	err = ieee80211_media_change(ifp);
	if (err != ENETRESET)
		return err;

	/* TODO lot more handling here */
	if (ic->ic_fixed_mcs != -1) {
		;
	} else if (ic->ic_fixed_rate != -1) {
		;
	}
	if ((ifp->if_flags & (IFF_UP | IFF_RUNNING)) ==
	    (IFF_UP | IFF_RUNNING)) {
		/* XXX could be a bit harsh */
		mwx_stop(ifp);
		err = mwx_init(ifp);
	}
	return err;
}

/*
 * net80211 specific functions.
 */

struct ieee80211_node *
mwx_node_alloc(struct ieee80211com *ic)
{
	/* XXX this is just wrong */
	static uint32_t wcid = 0;
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;
	struct mwx_node *mn;

	mn = (struct mwx_node *)malloc(sizeof(struct mwx_node), M_DEVBUF, M_NOWAIT | M_ZERO);
	if (mn == NULL)
		return NULL;
	mn->wcid = 1 + wcid++ % (MWX_WTBL_STA - 1);

	/* init WCID table entry */
	mwx_mac_wtbl_update(sc, mn->wcid);

	return &mn->ni;
}

void
mwx_newassoc(struct ieee80211com *ic, struct ieee80211_node *ni, int isnew)
{
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;
	struct mwx_node *mn = (struct mwx_node *)ni;
	uint16_t wcid = 0;

	if (isnew && ni->ni_associd != 0) {
		/* only interested in true associations */
		wcid = IEEE80211_AID(ni->ni_associd);

	}
	printf("%s: new assoc isnew=%d addr=%s WCID=%d\n", DEVNAME(sc),
	    isnew, ether_sprintf(ni->ni_macaddr), mn->wcid);

	/* XXX TODO rate handling here */
}

#ifndef IEEE80211_STA_ONLY
void
mwx_node_leave(struct ieee80211com *ic, struct ieee80211_node *ni)
{
#if 0
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;
	struct mwx_node *mn = (struct mwx_node *)ni;
	uint16_t wcid = mn->wcid;

	/* TODO clear WCID */
#endif
}
#endif

int
mwx_scan(struct mwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = &ic->ic_if;
	int rv;

	/*
	 * macOS re-randomizes the interface MAC between scans by stopping
	 * and restarting the interface. mwx_stop() cancels the running
	 * firmware scan, and that cancel clears MWX_FLAG_SCANNING, which
	 * unblocks the deferred SCAN -> SCAN newstate task: it would
	 * otherwise queue a new START_HW_SCAN right behind the
	 * delete-station commands while the interface is going away. The
	 * WM stops consuming MCU commands in that state and only the
	 * watchdog hard reset recovers it (observed in every run so far:
	 * command timeouts, mcu_stuck, full firmware reload). Never start
	 * a firmware scan for a stopped interface.
	 */
	if ((ifp->if_flags & IFF_RUNNING) == 0) {
		MWX_DEV_LOG(sc, "scan skipped: interface not running flags=0x%x "
		    "sc_flags=0x%x\n", ifp->if_flags, sc->sc_flags);
		return 0;
	}

	if (sc->sc_flags & MWX_FLAG_BGSCAN) {
		rv = mt7921_mcu_hw_scan_cancel(sc);
		if (rv) {
			printf("%s: could not abort background scan\n",
			    DEVNAME(sc));
			return rv;
		}
	}

	rv = mwx_mcu_diag_probe(sc, "before-scan");
	if (rv != 0)
		return rv;

	if (sc->sc_hwtype == MWX_HW_MT7902)
		IOLog("SimpleMtkWlan-mwx: 0010 scan submit begin state=%d\n",
		    ic->ic_state);
	rv = mt7921_mcu_hw_scan(sc, 0);
	if (sc->sc_hwtype == MWX_HW_MT7902)
		IOLog("SimpleMtkWlan-mwx: 0010 scan submit done rv=%d\n", rv);
	if (rv) {
		printf("%s: could not initiate scan\n", DEVNAME(sc));
		return rv;
	}

	/*
	 * The current mode might have been fixed during association.
	 * Ensure all channels get scanned.
	 */
	if (IFM_MODE(ic->ic_media.ifm_cur->ifm_media) != IFM_AUTO)
		ieee80211_setmode(ic, IEEE80211_MODE_AUTO);

	sc->sc_flags |= MWX_FLAG_SCANNING;
	if (ifp->if_flags & IFF_DEBUG)
		printf("%s: %s -> %s\n", ifp->if_xname,
		    ieee80211_state_name[ic->ic_state],
		    ieee80211_state_name[IEEE80211_S_SCAN]);
	if ((sc->sc_flags & MWX_FLAG_BGSCAN) == 0) {
		ieee80211_set_link_state(ic, LINK_STATE_DOWN);
		ieee80211_node_cleanup(ic, ic->ic_bss);
	}
	ic->ic_state = IEEE80211_S_SCAN;

	return 0;
}

#ifdef AIRPORT_WCL
static IOSimpleLock *
mwx_diag24_lock(struct mwx_softc *sc)
{
	/* This lock exists only on MT7902 with mtk7902mcudiag=6. */
	return sc && sc->sc_hwtype == MWX_HW_MT7902 ? sc->sc_diag17.lock : NULL;
}

static uint64_t
mwx_diag24_now_ms()
{
	uint64_t ns;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

static bool
mwx_diag24_peer(const mwx_diag24 &d, const struct ieee80211_frame *wh, bool tx)
{
	return d.active && d.peer != 0 &&
	    IEEE80211_ADDR_EQ(wh->i_addr3, d.bssid) &&
	    IEEE80211_ADDR_EQ(tx ? wh->i_addr1 : wh->i_addr2, d.bssid);
}

static inline void
mwx_diag27_bump(uint16_t &v)
{
	if (v != 0xffff)
		v++;
}

static inline void
mwx_diag27_bump(uint32_t &v)
{
	if (v != 0xffffffffU)
		v++;
}

/*
 * Sample the RX ring from the gated debug poll. Leave the caller's sentinel
 * in place when the firmware is stopped, resetting or suspended.
 */
static bool
mwx_diag27_ring(struct mwx_softc *sc, uint32_t *cons, uint32_t *dma)
{
	if (!sc->sc_fw_loaded || sc->sc_resetting || sc->sc_suspended)
		return false;
	*cons = sc->sc_rxq.mq_cons;
	*dma = mwx_read(sc, sc->sc_rxq.mq_regbase + MT_DMA_DMA_IDX);
	return true;
}

/* Called under the diagnostic lock. Late is host arrival time only. */
static bool
mwx_diag27_is_late(const mwx_diag27 &d)
{
	return d.ended_ms &&
	    mwx_diag24_now_ms() - d.ended_ms <= mwx_diag27_late_ms;
}

/* Count buffers accepted by RX fill before any peer filtering or reassembly. */
static void
mwx_diag27_rx(struct mwx_softc *sc, const struct ieee80211_frame *wh,
    size_t len, uint8_t channel)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || sc->sc_ic.ic_opmode != IEEE80211_M_STA)
		return;
	IOSimpleLockLock(lock);
	auto &d = sc->sc_diag27;
	auto &c = d.chan[channel];
	if (d.active) {
		const bool scanning = (sc->sc_flags &
		    (MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN)) != 0;
		bool selected = false;
		if (len >= sizeof(*wh) && d.peer) {
			const auto type = wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK;
			const auto &join = sc->sc_diag24;
			selected = type == IEEE80211_FC0_TYPE_MGT ?
			    mwx_diag24_peer(join, wh, false) :
			    type == IEEE80211_FC0_TYPE_DATA &&
			    IEEE80211_ADDR_EQ(wh->i_addr2, join.bssid);
		}
		const bool known = channel > 0 && channel <= 180 &&
		    sc->sc_ic.ic_channels[channel].ic_flags != 0;
		mwx_diag27_bump(d.frames);
		mwx_diag27_bump(c.frames);
		if (selected) {
			mwx_diag27_bump(d.selected);
			mwx_diag27_bump(c.selected);
		}
		if (scanning) {
			mwx_diag27_bump(d.scanning);
			mwx_diag27_bump(c.scanning);
		}
		if (!d.peer)
			mwx_diag27_bump(d.pre_peer);
		if (!known)
			mwx_diag27_bump(d.unknown);
		else if (!scanning && d.join_control && channel != d.join_control)
			mwx_diag27_bump(d.off_channel);
		d.revision++;
	} else if (mwx_diag27_is_late(d)) {
		mwx_diag27_bump(d.late);
		mwx_diag27_bump(c.late);
		d.revision++;
	}
	IOSimpleLockUnlock(lock);
}

static void
mwx_diag27_fill_fail(struct mwx_softc *sc)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || sc->sc_ic.ic_opmode != IEEE80211_M_STA)
		return;
	IOSimpleLockLock(lock);
	auto &d = sc->sc_diag27;
	if (d.active) {
		mwx_diag27_bump(d.fill_fail);
		d.revision++;
	} else if (mwx_diag27_is_late(d)) {
		mwx_diag27_bump(d.late_fill_fail);
		d.revision++;
	}
	IOSimpleLockUnlock(lock);
}

/* Count periodic management retry requests for the current selected BSS. */
static void
mwx_diag27_retry(struct mwx_softc *sc, const struct ieee80211_node *ni)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || !ni || sc->sc_ic.ic_opmode != IEEE80211_M_STA)
		return;
	IOSimpleLockLock(lock);
	auto &d = sc->sc_diag27;
	if (d.active && d.peer &&
	    IEEE80211_ADDR_EQ(ni->ni_bssid, sc->sc_diag24.bssid)) {
		mwx_diag27_bump(d.retries);
		d.revision++;
	}
	IOSimpleLockUnlock(lock);
}

static int
mwx_diag27_summary_text(char *text, size_t size, const mwx_diag27_summary &d,
    int state, const char *stage)
{
	return snprintf(text, size,
	    "0027 rxchan join=%u peer=%u stage=%s at_ms=%llu start_ms=%llu end_ms=%llu "
	    "active=%d state=%d frames=%u selected=%u scanning=%u pre_peer=%u "
	    "late=%u off_channel=%u unknown=%u fill_fail=%u late_fill_fail=%u retries=%u "
	    "first_auth_ms=%llu first_auth_peer=%u first_auth_frames=%u "
	    "join_chan=%u",
	    d.join, d.peer, stage, mwx_diag24_now_ms(), d.started_ms, d.ended_ms,
	    d.active, state, d.frames, d.selected, d.scanning, d.pre_peer,
	    d.late, d.off_channel, d.unknown, d.fill_fail, d.late_fill_fail, d.retries,
	    d.first_auth_ms, d.first_auth_peer, d.first_auth_frames,
	    d.join_control);
}

static bool
mwx_diag27_format(char *text, size_t size, const mwx_diag27 &d,
    int state, uint32_t rx_cons, uint32_t rx_dma, uint32_t delivered)
{
	int n = mwx_diag27_summary_text(text, size, d, state, "snapshot");
	if (n < 0 || (size_t)n >= size)
		return false;
	size_t off = (size_t)n;
	n = snprintf(text + off, size - off,
	    " rx_cons=%u rx_dma=%u delivered=%u\n", rx_cons, rx_dma, delivered);
	if (n < 0 || (size_t)n >= size - off)
		return false;
	off += (size_t)n;
	unsigned rows = 0, rest_rows = 0;
	uint32_t rest_frames = 0, rest_selected = 0, rest_scanning = 0, rest_late = 0;
	for (unsigned channel = 0; channel < mwx_diag27_channels; channel++) {
		const auto &c = d.chan[channel];
		if (!c.frames && !c.late)
			continue;
		if (rows == mwx_diag27_rows) {
			rest_rows++;
			rest_frames += c.frames;
			rest_selected += c.selected;
			rest_scanning += c.scanning;
			rest_late += c.late;
			continue;
		}
		n = snprintf(text + off, size - off,
		    "0027 rxchan join=%u chan=%u frames=%u selected=%u scanning=%u late=%u\n",
		    d.join, channel, c.frames, c.selected, c.scanning, c.late);
		if (n < 0 || (size_t)n >= size - off)
			return false;
		off += (size_t)n;
		rows++;
	}
	if (rest_rows) {
		n = snprintf(text + off, size - off,
		    "0027 rxchan join=%u rest rows=%u frames=%u selected=%u scanning=%u late=%u\n",
		    d.join, rest_rows, rest_frames, rest_selected, rest_scanning, rest_late);
		if (n < 0 || (size_t)n >= size - off)
			return false;
	}
	return true;
}

static void
mwx_diag27_log(struct mwx_softc *sc, const mwx_diag27_summary &d,
    int state, const char *stage)
{
	char line[480];
	const int n = mwx_diag27_summary_text(line, sizeof(line), d, state, stage);
	if (n >= 0 && (size_t)n < sizeof(line))
		MWX_DEV_LOG(sc, "%s\n", line);
}

static void
mwx_diag27_publish(struct mwx_softc *sc)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || !sc->sc_tag || sc->sc_ic.ic_opmode != IEEE80211_M_STA)
		return;
	IOSimpleLockLock(lock);
	const bool dirty = sc->sc_diag27.active ||
	    sc->sc_diag27.revision != sc->sc_diag27.published_revision;
	const bool have = sc->sc_diag27.join != 0;
	IOSimpleLockUnlock(lock);
	if (!dirty || !have)
		return;

	/* Keep the bounded snapshot and formatting buffer off the kernel stack. */
	struct snapshot {
		mwx_diag27 diag;
		char text[4096];
	};
	auto snap = static_cast<snapshot *>(malloc(sizeof(snapshot), M_DEVBUF, M_NOWAIT));
	if (!snap)
		return;
	IOSimpleLockLock(lock);
	snap->diag = sc->sc_diag27;
	const auto state = sc->sc_ic.ic_state;
	const auto revision = snap->diag.revision;
	IOSimpleLockUnlock(lock);
	uint32_t cons = 0xffffffffU, dma = 0xffffffffU;
	mwx_diag27_ring(sc, &cons, &dma);
	if (mwx_diag27_format(snap->text, sizeof(snap->text), snap->diag,
	    state, cons, dma,
	    sc->sc_rx_delivered) &&
	    sc->sc_tag->setProperty("Mtk7902RxChanDiag", snap->text)) {
		IOSimpleLockLock(lock);
		if (sc->sc_diag27.revision == revision)
			sc->sc_diag27.published_revision = revision;
		IOSimpleLockUnlock(lock);
	}
	free(snap, M_DEVBUF, sizeof(snapshot));
}

static void
mwx_diag24_format(char *out, size_t size, const mwx_diag24 &d, int state,
    const char *stage, IOReturn result, uint16_t reason)
{
	snprintf(out, size,
	    "0024 join=%u peer=%u stage=%s active=%d state=%d result=0x%08x reason=%u at_ms=%llu started_ms=%llu request_chanspec=0x%x\n"
	    "0024 join=%u peer=%u beacon rx=%u probe_rx=%u accepted=%u probe_accepted=%u cached=%u last_rx_ms=%llu last_rx_chan=%u last_rx_tsf=%llu last_cache_ms=%llu last_cache_tsf=%llu first_subtype=0x%02x\n"
	    "0024 join=%u peer=%u beacon_info reads=%u success=%u repeated=%u last_result=0x%08x bss_valid=%u last_read_ms=%llu returned_len=%u last_success_tsf=%llu\n"
	    "0024 join=%u peer=%u auth switches=%u control=%u center=%u bw=%u band=%u switch_result=%d tx_seen=%u tx_body_valid=%u tx_algorithm=%u tx_sequence=%u submitted=%u last_submit_result=%d token=%d submit_ms=%llu fw_free=%u fw_failed=%u fw_token=%d fw_status=%u fw_count=%u fw_ms=%llu\n"
	    "0024 join=%u peer=%u auth rx=%u body_valid=%u status_zero=%u last_body_valid=%u channel=%u algorithm=%u sequence=%u status=%u rx_ms=%llu\n",
	    d.join, d.peer, stage, d.active, state, (unsigned)result, reason,
	    mwx_diag24_now_ms(), d.started_ms, d.request_chanspec,
	    d.join, d.peer, d.rx_beacons, d.rx_probes, d.accepted_beacons,
	    d.accepted_probes, d.cached, d.rx_beacon_ms, d.rx_beacon_channel,
	    d.rx_beacon_tsf, d.cached_ms, d.cached_tsf, d.first_subtype,
	    d.join, d.peer, d.queries, d.query_success, d.query_repeated,
	    (unsigned)d.query_result, d.query_bss_valid, d.query_ms, d.query_length, d.query_tsf,
	    d.join, d.peer, d.switches, d.channel.control, d.channel.center,
	    d.channel.width, d.channel.band, d.switch_result, d.auth_out,
	    d.auth_out_valid, d.auth_tx_algorithm, d.auth_tx_sequence,
	    d.auth_submitted, d.auth_submit_result, d.auth_token, d.auth_submit_ms,
	    d.auth_freed, d.auth_free_failed, d.auth_free_token, d.auth_free_status, d.auth_free_count,
	    d.auth_free_ms, d.join, d.peer, d.auth_in, d.auth_in_valid,
	    d.auth_in_ok, d.auth_rx_body_valid, d.auth_in_channel, d.auth_algorithm, d.auth_sequence,
	    d.auth_status, d.auth_rx_ms);
}

static void
mwx_diag24_log(struct mwx_softc *sc, const mwx_diag24 &d, const char *stage,
    IOReturn result = 0, uint16_t reason = 0)
{
	char lines[1536];
	mwx_diag24_format(lines, sizeof(lines), d, sc->sc_ic.ic_state, stage, result, reason);
	char *line = lines;
	for (char *end = line; *end; end++) {
		if (*end != '\n')
			continue;
		*end = '\0';
		MWX_DEV_LOG(sc, "%s\n", line);
		line = end + 1;
	}
}

static void
mwx_diag24_publish(struct mwx_softc *sc)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || !sc->sc_tag)
		return;
	IOSimpleLockLock(lock);
	const auto d = sc->sc_diag24;
	IOSimpleLockUnlock(lock);
	if (!d.join || (!d.active && d.serial == sc->sc_diag24_published_inactive))
		return;
	char text[1536];
	mwx_diag24_format(text, sizeof(text), d, sc->sc_ic.ic_state, "snapshot", 0, 0);
	if (sc->sc_tag->setProperty("Mtk7902JoinDiag", text) && !d.active)
		sc->sc_diag24_published_inactive = d.serial;
}

void
mwx_diag24_wcl_begin(struct ieee80211com *ic, uint32_t chanspec)
{
	auto sc = static_cast<struct mwx_softc *>(ic->ic_softc);
	auto lock = mwx_diag24_lock(sc);
	if (!lock)
		return;
	IOSimpleLockLock(lock);
	const auto prior = sc->sc_diag24;
	auto &d = sc->sc_diag24;
	d = {};
	d.serial = prior.serial + 1;
	d.join = prior.join + 1;
	d.request_chanspec = chanspec;
	d.active = true;
	sc->sc_diag28.attempted = false;
	if (ic->ic_opmode == IEEE80211_M_STA)
		sc->sc_diag28.revision++;
	d.started_ms = mwx_diag24_now_ms();
	d.auth_token = -1;
	d.auth_free_token = -1;
	const auto started = d;
	auto &rx = sc->sc_diag27;
	const auto now = started.started_ms;
	mwx_diag27_summary replaced = rx;
	const auto state = ic->ic_state;
	const auto revision = rx.revision;
	const auto published = rx.published_revision;
	memset(&rx, 0, sizeof(rx));
	rx.revision = revision + 1;
	rx.published_revision = published;
	if (ic->ic_opmode == IEEE80211_M_STA) {
		rx.join = started.join;
		rx.active = true;
		rx.started_ms = now;
	}
	IOSimpleLockUnlock(lock);
	if (replaced.active) {
		replaced.active = false;
		replaced.ended_ms = now;
		mwx_diag27_log(sc, replaced, state, "replaced");
	}
	if (prior.active)
		mwx_diag24_log(sc, prior, "replaced");
	mwx_diag24_log(sc, started, "begin");
}

void
mwx_diag24_wcl_end(struct ieee80211com *ic, const char *stage,
    IOReturn result, uint16_t reason, bool keep_active)
{
	auto sc = static_cast<struct mwx_softc *>(ic->ic_softc);
	auto lock = mwx_diag24_lock(sc);
	if (!lock)
		return;
	IOSimpleLockLock(lock);
	const bool active = sc->sc_diag24.active;
	if (!keep_active)
		sc->sc_diag24.active = false;
	const auto d = sc->sc_diag24;
	auto &rx = sc->sc_diag27;
	const bool rx_active = rx.active && ic->ic_opmode == IEEE80211_M_STA;
	if (rx.active) {
		if (!keep_active) {
			rx.active = false;
			rx.ended_ms = mwx_diag24_now_ms();
		}
		rx.revision++;
	}
	const mwx_diag27_summary summary = rx;
	const auto state = ic->ic_state;
	IOSimpleLockUnlock(lock);
	if (rx_active)
		mwx_diag27_log(sc, summary, state, stage);
	if (active)
		mwx_diag24_log(sc, d, stage, result, reason);
}

static uint64_t
mwx_diag24_select(struct mwx_softc *sc, const struct ieee80211_node *ni)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || !ni || sc->sc_ic.ic_opmode != IEEE80211_M_STA)
		return 0;
	IOSimpleLockLock(lock);
	auto &d = sc->sc_diag24;
	if (!d.active) {
		IOSimpleLockUnlock(lock);
		return 0;
	}
	const bool changed = !d.peer || !IEEE80211_ADDR_EQ(d.bssid, ni->ni_bssid);
	const auto prior = d;
	if (changed) {
		d = {};
		d.serial = prior.serial + 1;
		d.join = prior.join;
		d.peer = prior.peer + 1;
		d.request_chanspec = prior.request_chanspec;
		d.active = true;
		d.started_ms = prior.started_ms;
		d.auth_token = -1;
		d.auth_free_token = -1;
		IEEE80211_ADDR_COPY(d.bssid, ni->ni_bssid);
		auto &rx = sc->sc_diag27;
		if (rx.active) {
			rx.peer = d.peer;
			rx.join_control = 0;
			rx.revision++;
		}
	}
	const auto selected = d;
	IOSimpleLockUnlock(lock);
	if (changed && prior.peer)
		mwx_diag24_log(sc, prior, "peer-replaced");
	if (changed)
		mwx_diag24_log(sc, selected, "selected");
	return selected.serial;
}

static void
mwx_diag26_post_timing(struct mwx_softc *sc, uint64_t serial,
    const mwx_diag24_channel &channel)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || !serial || sc->sc_ic.ic_opmode != IEEE80211_M_STA)
		return;
	IOSimpleLockLock(lock);
	auto &d = sc->sc_diag24;
	if (!d.active || d.serial != serial || !d.peer || d.arb_channel_sampled ||
	    sc->sc_diag25.resetting) {
		IOSimpleLockUnlock(lock);
		return;
	}
	d.arb_channel_sampled = true;
	const auto join = d.join, peer = d.peer;
	const uint32_t arb = mwx_read(sc, MT_ARB_SCR(0));
	IOSimpleLockUnlock(lock);
	MWX_DEV_LOG(sc,
	    "0026 arb join=%u peer=%u stage=post-timing control=%u center=%u bw=%u band=%u arb_scr=0x%08x tx_disable=%u rx_disable=%u\n",
	    join, peer, channel.control, channel.center, channel.width, channel.band,
	    arb, !!(arb & MT_ARB_SCR_TX_DISABLE), !!(arb & MT_ARB_SCR_RX_DISABLE));
}

static void
mwx_diag24_switch(struct mwx_softc *sc, uint64_t serial,
    const mwx_diag24_channel &channel, int result)
{
	if (!serial)
		return;
	auto lock = mwx_diag24_lock(sc);
	IOSimpleLockLock(lock);
	auto &d = sc->sc_diag24;
	const bool match = d.active && d.serial == serial;
	if (match) {
		d.switches++;
		d.channel = channel;
		d.switch_result = result;
		auto &rx = sc->sc_diag27;
		if (rx.active) {
			rx.join_control = result == 0 ? channel.control : 0;
			rx.revision++;
		}
	}
	const auto snapshot = d;
	IOSimpleLockUnlock(lock);
	if (match && snapshot.switches <= 4)
		mwx_diag24_log(sc, snapshot, "channel");
}

static uint64_t
mwx_diag24_tsf(const struct ieee80211_frame *wh)
{
	uint64_t tsf;
	memcpy(&tsf, wh + 1, sizeof(tsf));
	return le64toh(tsf);
}

static void
mwx_diag24_rx(struct mwx_softc *sc, const struct ieee80211_frame *wh,
    size_t len, uint8_t channel)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || len < sizeof(*wh))
		return;
	const uint8_t subtype = wh->i_fc[0] & 0xfc;
	if (subtype != IEEE80211_FC0_SUBTYPE_BEACON &&
	    subtype != IEEE80211_FC0_SUBTYPE_PROBE_RESP &&
	    subtype != IEEE80211_FC0_SUBTYPE_AUTH)
		return;
	IOSimpleLockLock(lock);
	auto &d = sc->sc_diag24;
	if (mwx_diag24_peer(d, wh, false)) {
		if (subtype == IEEE80211_FC0_SUBTYPE_BEACON) {
			d.rx_beacons++;
			d.rx_beacon_channel = channel;
			d.rx_beacon_ms = mwx_diag24_now_ms();
			d.rx_beacon_tsf = len >= sizeof(*wh) + 8 ? mwx_diag24_tsf(wh) : 0;
		} else if (subtype == IEEE80211_FC0_SUBTYPE_PROBE_RESP) {
			d.rx_probes++;
		} else if (IEEE80211_ADDR_EQ(wh->i_addr1, sc->sc_ic.ic_myaddr)) {
			d.auth_in++;
			d.auth_in_channel = channel;
			d.auth_rx_ms = mwx_diag24_now_ms();
			const auto body = reinterpret_cast<const uint8_t *>(wh + 1);
			d.auth_rx_body_valid = len >= sizeof(*wh) + 6 &&
			    !(wh->i_fc[1] & IEEE80211_FC1_PROTECTED);
			if (d.auth_rx_body_valid) {
				d.auth_in_valid++;
				d.auth_algorithm = body[0] | (body[1] << 8);
				d.auth_sequence = body[2] | (body[3] << 8);
				d.auth_status = body[4] | (body[5] << 8);
				if (d.auth_status == 0)
					d.auth_in_ok++;
			}
		}
	}
	IOSimpleLockUnlock(lock);
}

static mwx_diag25_auth
mwx_diag24_auth_tx(struct mwx_softc *sc, struct mbuf *m)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || mbuf_len(m) < sizeof(struct ieee80211_frame))
		return {};
	const auto hdr = mtod(m, const struct ieee80211_frame *);
	if ((hdr->i_fc[0] & 0xfc) != IEEE80211_FC0_SUBTYPE_AUTH)
		return {};
	uint8_t body[4];
	const bool valid = !(hdr->i_fc[1] & IEEE80211_FC1_PROTECTED) &&
	    mbuf_copydata(m, sizeof(*hdr), sizeof(body), body) == 0;
	IOSimpleLockLock(lock);
	auto &d = sc->sc_diag24;
	mwx_diag25_auth auth = {};
	if (mwx_diag24_peer(d, hdr, true)) {
		d.auth_out++;
		if (valid) {
			d.auth_out_valid++;
			d.auth_tx_algorithm = body[0] | (body[1] << 8);
			d.auth_tx_sequence = body[2] | (body[3] << 8);
		}
		auth = {d.serial, d.join, d.peer, valid, d.auth_tx_algorithm,
		    d.auth_tx_sequence, valid && !d.auth_tx_algorithm &&
		    d.auth_tx_sequence == 1 && !IEEE80211_IS_MULTICAST(hdr->i_addr1) &&
		    mbuf_pkthdr_len(m) >= sizeof(*hdr) + 6};
	}
	IOSimpleLockUnlock(lock);
	return auth;
}

/* Called with the diagnostic lock held. */
static void
mwx_diag24_submission_result(mwx_diag24 &d, uint64_t serial, int rv, int token,
    uint64_t now)
{
	if (d.active && d.serial == serial) {
		d.auth_submit_result = rv;
		d.auth_token = token;
		d.auth_submit_ms = now;
		if (!rv)
			d.auth_submitted++;
	}
}

static void
mwx_diag24_submit_error(struct mwx_softc *sc, const mwx_diag25_auth &auth, int rv)
{
	if (!auth.serial)
		return;
	auto lock = mwx_diag24_lock(sc);
	IOSimpleLockLock(lock);
	mwx_diag24_submission_result(sc->sc_diag24, auth.serial, rv, -1,
	    mwx_diag24_now_ms());
	IOSimpleLockUnlock(lock);
}

static unsigned
mwx_diag25_slot(uint64_t id)
{
	return (id - 1) % mwx_diag25_capacity;
}

static unsigned
mwx_diag28_arm(mwx_diag28 &txs, const mwx_diag24 &join, const mwx_diag25_auth &auth,
    uint64_t epoch, uint64_t now, unsigned wcid, unsigned token)
{
	if (!auth.open_auth_request || !join.active || join.serial != auth.serial ||
	    txs.attempted)
		return 0;
	txs.attempted = true;
	txs.revision++;
	if (txs.issued == nitems(txs.entries) || wcid >= MWX_WTBL_SIZE) {
		mwx_diag27_bump(txs.skipped);
		return 0;
	}

	auto &entry = txs.entries[txs.issued];
	entry.epoch = epoch;
	entry.join = auth.join;
	entry.peer = auth.peer;
	entry.start_ms = join.started_ms;
	entry.submit_ms = now;
	entry.wcid = wcid;
	entry.token = token;
	return MT_PACKET_ID_FIRST + txs.issued++;
}

static void
mwx_diag25_doorbell(struct mwx_softc *sc, struct mwx_queue *q, struct mwx_txwi *mt,
    const mwx_diag25_auth &auth, unsigned slot)
{
	auto lock = mwx_diag24_lock(sc);
	IOSimpleLockLock(lock);
	auto &history = sc->sc_diag25;
	const auto id = ++history.issued;
	const auto now = mwx_diag24_now_ms();
	auto &entry = history.entries[mwx_diag25_slot(id)];
	entry = {};
	entry.id = id;
	entry.epoch = history.epoch;
	entry.join = auth.join;
	entry.peer = auth.peer;
	entry.token = mt->mt_idx;
	entry.submit_ms = now;
	entry.body_valid = auth.valid;
	entry.algorithm = auth.valid ? auth.algorithm : 0;
	entry.sequence = auth.valid ? auth.sequence : 0;
	if (history.resetting) {
		entry.outcome = mwx_diag25_outcome::reset;
		entry.end_ms = now;
	} else {
		mt->mt_diag25_auth_id = id;
		mt->mt_diag25_auth_serial = auth.serial;
	}
	history.revision++;
	const unsigned token = mt->mt_idx;
	auto &d = sc->sc_diag24;
	mwx_diag24_submission_result(d, auth.serial, 0, token, now);
	const bool sample_arb = !history.resetting && sc->sc_ic.ic_opmode == IEEE80211_M_STA &&
	    d.active && d.serial == auth.serial && !d.arb_auth_sampled;
	auto &rx = sc->sc_diag27;
	if (sample_arb && rx.active && !rx.first_auth_ms) {
		rx.first_auth_ms = now;
		rx.first_auth_peer = auth.peer;
		rx.first_auth_frames = rx.frames;
		rx.revision++;
	}

	uint32_t arb = 0, txd0 = 0, cpu = 0, dma = 0, ring = 0;
	unsigned cons = 0;
	if (sample_arb) {
		d.arb_auth_sampled = true;
		ring = q->mq_regbase;
		cons = q->mq_cons;
		txd0 = le32toh(mt->mt_desc->txwi[0]);
		cpu = mwx_read(sc, ring + MT_DMA_CPU_IDX);
		dma = mwx_read(sc, ring + MT_DMA_DMA_IDX);
		arb = mwx_read(sc, MT_ARB_SCR(0));
	}

	if (!history.resetting && sc->sc_ic.ic_opmode == IEEE80211_M_STA) {
		auto txwi = mt->mt_desc;
		const auto wcid = le32toh(txwi->txwi[1]) & MT_TXD1_WLAN_IDX_MASK;
		const auto pid = mwx_diag28_arm(sc->sc_diag28, d, auth, history.epoch,
		    now, wcid, token);
		if (pid)
			txwi->txwi[5] = htole32(pid | MT_TXD5_TX_STATUS_HOST);
	}

	/* The firmware can complete the TXWI as soon as this write is visible. */
	const unsigned prod = q->mq_prod;
	mwx_write(sc, q->mq_regbase + MT_DMA_CPU_IDX, prod);
	IOSimpleLockUnlock(lock);
	if (sample_arb)
		MWX_DEV_LOG(sc,
		    "0026 arb join=%u peer=%u stage=pre-auth-doorbell arb_scr=0x%08x tx_disable=%u rx_disable=%u token=%u txd0=0x%08x qid=%u ring=0x%05x slot=%u prod=%u cons=%u cpu_before=%u dma_before=%u\n",
		    auth.join, auth.peer, arb, !!(arb & MT_ARB_SCR_TX_DISABLE),
		    !!(arb & MT_ARB_SCR_RX_DISABLE), token, txd0,
		    (unsigned)FIELD_GET(MT_TXD0_Q_IDX_MASK, txd0),
		    ring, slot, prod, cons, cpu, dma);
}

static uint64_t
mwx_diag25_epoch(struct mwx_softc *sc)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock)
		return 0;
	IOSimpleLockLock(lock);
	const auto epoch = sc->sc_diag25.epoch;
	IOSimpleLockUnlock(lock);
	return epoch;
}

static uint64_t
mwx_diag25_notify_cutoff(struct mwx_softc *sc, uint64_t epoch)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock)
		return 0;
	IOSimpleLockLock(lock);
	const auto &history = sc->sc_diag25;
	/* The same packet cannot complete a later lifetime of a reused token. */
	const auto cutoff = !history.resetting && epoch == history.epoch ?
	    history.issued : 0;
	IOSimpleLockUnlock(lock);
	return cutoff;
}

static void
mwx_diag25_reset(struct mwx_softc *sc, bool begin)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock)
		return;
	IOSimpleLockLock(lock);
	auto &history = sc->sc_diag25;
	history.epoch++;
	history.resetting = begin;
	sc->sc_diag28.revision++;
	sc->sc_diag29.revision++;
	if (begin) {
		history.reset_floor = history.issued;
		const auto now = mwx_diag24_now_ms();
		for (auto &entry : history.entries) {
			if (entry.id && entry.outcome == mwx_diag25_outcome::pending) {
				entry.outcome = mwx_diag25_outcome::reset;
				entry.end_ms = now;
			}
		}
	}
	if (history.issued)
		history.revision++;
	IOSimpleLockUnlock(lock);
}

static void
mwx_diag25_reclaim(struct mwx_softc *sc, struct mwx_txwi *mt)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock)
		return;
	IOSimpleLockLock(lock);
	const auto id = mt->mt_diag25_auth_id;
	if (id) {
		auto &history = sc->sc_diag25;
		auto &entry = history.entries[mwx_diag25_slot(id)];
		if (entry.id == id && entry.outcome == mwx_diag25_outcome::pending) {
			entry.outcome = mwx_diag25_outcome::reclaimed;
			entry.end_ms = mwx_diag24_now_ms();
			history.revision++;
		}
		mt->mt_diag25_auth_id = 0;
		mt->mt_diag25_auth_serial = 0;
	}
	IOSimpleLockUnlock(lock);
}

static void
mwx_diag25_tx_free(struct mwx_softc *sc, struct mwx_txwi *mt, uint32_t info,
    uint64_t epoch, uint64_t cutoff)
{
	if (!cutoff)
		return;
	auto lock = mwx_diag24_lock(sc);
	IOSimpleLockLock(lock);
	const auto id = mt->mt_diag25_auth_id;
	auto &history = sc->sc_diag25;
	if (id <= history.reset_floor || id > cutoff || epoch != history.epoch ||
	    history.resetting) {
		IOSimpleLockUnlock(lock);
		return;
	}
	const auto serial = mt->mt_diag25_auth_serial;
	mt->mt_diag25_auth_id = 0;
	mt->mt_diag25_auth_serial = 0;
	const auto now = mwx_diag24_now_ms();
	const auto status = (info & MT_TX_FREE_STATUS_MASK) >> 13;
	const auto count = info & MT_TX_FREE_COUNT_MASK;
	auto &d = sc->sc_diag24;
	const bool active = d.active && d.serial == serial;
	auto &entry = history.entries[mwx_diag25_slot(id)];
	if (entry.id == id && entry.epoch == epoch &&
	    entry.outcome == mwx_diag25_outcome::pending) {
		entry.outcome = mwx_diag25_outcome::complete;
		entry.end_ms = now;
		entry.fw_status = status;
		entry.fw_count = count;
		entry.origin_active = active;
		history.revision++;
	}
	if (active) {
		d.auth_freed++;
		d.auth_free_token = mt->mt_idx;
		d.auth_free_status = status;
		d.auth_free_count = count;
		d.auth_free_ms = now;
		if (status)
			d.auth_free_failed++;
	}
	IOSimpleLockUnlock(lock);
}

static const char *
mwx_diag25_outcome_name(mwx_diag25_outcome outcome)
{
	switch (outcome) {
	case mwx_diag25_outcome::complete:
		return "complete";
	case mwx_diag25_outcome::reset:
		return "reset";
	case mwx_diag25_outcome::reclaimed:
		return "reclaimed";
	case mwx_diag25_outcome::pending:
		return "pending";
	}
	return "unknown";
}

static bool
mwx_diag25_format(char *text, size_t size, const mwx_diag25_history &history)
{
	const uint64_t evicted = history.issued > mwx_diag25_capacity ?
	    history.issued - mwx_diag25_capacity : 0;
	int n = snprintf(text, size,
	    "0025 auth_tx at_ms=%llu epoch=%llu resetting=%u issued=%llu evicted=%llu capacity=%u\n",
	    mwx_diag24_now_ms(), history.epoch, (unsigned)history.resetting,
	    history.issued, evicted, mwx_diag25_capacity);
	if (n < 0 || (size_t)n >= size)
		return false;
	size_t off = n;
	for (uint64_t id = evicted; id < history.issued;) {
		const auto &entry = history.entries[mwx_diag25_slot(++id)];
		n = snprintf(text + off, size - off,
		    "0025 auth_tx id=%llu epoch=%llu join=%u peer=%u token=%u submit_ms=%llu "
		    "body_valid=%u algorithm=%u sequence=%u outcome=%s end_ms=%llu "
		    "fw_status=%u fw_count=%u origin_active=%u\n",
		    entry.id, entry.epoch, entry.join, entry.peer, entry.token, entry.submit_ms,
		    (unsigned)entry.body_valid, entry.algorithm, entry.sequence,
		    mwx_diag25_outcome_name(entry.outcome), entry.end_ms, entry.fw_status,
		    entry.fw_count, (unsigned)entry.origin_active);
		if (n < 0 || (size_t)n >= size - off)
			return false;
		off += n;
	}
	return true;
}

static void
mwx_diag25_publish(struct mwx_softc *sc)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || !sc->sc_tag)
		return;
	auto &history = sc->sc_diag25;
	IOSimpleLockLock(lock);
	const bool dirty = history.revision != history.published_revision;
	IOSimpleLockUnlock(lock);
	if (!dirty)
		return;

	/* Keep the bounded snapshot and formatting buffer off the kernel stack. */
	struct snapshot {
		mwx_diag25_history history;
		char text[10240];
	};
	auto snap = static_cast<snapshot *>(malloc(sizeof(snapshot), M_DEVBUF, M_NOWAIT));
	if (!snap)
		return;
	IOSimpleLockLock(lock);
	snap->history = history;
	IOSimpleLockUnlock(lock);
	if (mwx_diag25_format(snap->text, sizeof(snap->text), snap->history) &&
	    sc->sc_tag->setProperty("Mtk7902AuthTxHistory", snap->text)) {
		IOSimpleLockLock(lock);
		history.published_revision = snap->history.revision;
		IOSimpleLockUnlock(lock);
	}
	free(snap, M_DEVBUF, sizeof(snapshot));
}

/*
 * Connac2 MT7902 RX TXS uses two header dwords and eight dwords per record.
 * Match the report to the original request, even if WCL has moved on.
 */
static const char *
mwx_diag28_match(mwx_diag28 &txs, const mwx_diag24 &join, uint64_t epoch,
    bool resetting, uint64_t irq_epoch, uint64_t now, const uint32_t (&raw)[8])
{
	const auto format = FIELD_GET(MT_TXS0_TXS_FORMAT, raw[0]);
	const auto pid = FIELD_GET(MT_TXS3_PID, raw[3]);
	const auto wcid = FIELD_GET(MT_TXS2_WCID, raw[2]);
	if (format > 1 || !(raw[0] & MT_TXS0_TX_STATUS_HOST))
		return "unsupported";
	if (pid < MT_PACKET_ID_FIRST || pid >= MT_PACKET_ID_FIRST + txs.issued)
		return "unissued-pid";
	auto &entry = txs.entries[pid - MT_PACKET_ID_FIRST];
	if (entry.wcid != wcid)
		return "wrong-wcid";
	if (resetting || irq_epoch != epoch || entry.epoch != epoch || now < entry.submit_ms)
		return "stale-epoch";
	if (entry.report_ms)
		return "duplicate";

	entry.report_ms = now;
	entry.late = !join.active || join.join != entry.join ||
	    join.started_ms != entry.start_ms || join.peer != entry.peer;
	memcpy(entry.raw, raw, sizeof(entry.raw));
	return nullptr;
}

static constexpr size_t mwx_diag28_header_size = 2 * sizeof(uint32_t);
static constexpr size_t mwx_diag28_record_size = 8 * sizeof(uint32_t);
static constexpr size_t mwx_diag28_line_size = 384;

static bool
mwx_diag28_packet_valid(size_t len)
{
	return len <= UINT16_MAX && len >= mwx_diag28_header_size + mwx_diag28_record_size &&
	    (len - mwx_diag28_header_size) % mwx_diag28_record_size == 0;
}

static void
mwx_diag28_rx(struct mwx_softc *sc, struct mbuf *m, uint64_t irq_epoch)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || sc->sc_ic.ic_opmode != IEEE80211_M_STA)
		return;
	auto &txs = sc->sc_diag28;
	const auto len = mbuf_pkthdr_len(m);
	/*
	 * Use DMA-delivered length, as in the pinned Linux PKT_TYPE_TXS
	 * handler. Reject a packet with a partial record.
	 */
	if (!mwx_diag28_packet_valid(len)) {
		IOSimpleLockLock(lock);
		mwx_diag27_bump(txs.malformed);
		txs.revision++;
		IOSimpleLockUnlock(lock);
		return;
	}
	for (size_t off = mwx_diag28_header_size; off < len; off += mwx_diag28_record_size) {
		uint32_t raw[8];
		if (mbuf_copydata(m, off, sizeof(raw), raw) != 0) {
			IOSimpleLockLock(lock);
			mwx_diag27_bump(txs.malformed);
			txs.revision++;
			IOSimpleLockUnlock(lock);
			return;
		}
		for (auto &word : raw)
			word = le32toh(word);

		IOSimpleLockLock(lock);
		const auto now = mwx_diag24_now_ms();
		const auto reason = mwx_diag28_match(txs, sc->sc_diag24, sc->sc_diag25.epoch,
		    sc->sc_diag25.resetting, irq_epoch, now, raw);
		if (reason)
			mwx_diag27_bump(txs.unmatched);
		const bool sample = reason && txs.samples < 24;
		if (sample)
			txs.samples++;
		txs.revision++;
		IOSimpleLockUnlock(lock);
		if (sample)
			MWX_DEV_LOG(sc,
			    "0028 txs unmatched reason=%s at_ms=%llu irq_epoch=%llu raw=%08x/%08x/%08x/%08x/%08x/%08x/%08x/%08x\n",
			    reason, now, irq_epoch, raw[0], raw[1], raw[2], raw[3],
			    raw[4], raw[5], raw[6], raw[7]);
	}
}

static bool
mwx_diag28_format(char *text, size_t size, const mwx_diag28 &txs, uint64_t epoch)
{
	int n = snprintf(text, size,
	    "0028 txs epoch=%llu issued=%u unmatched=%u malformed=%u skipped=%u unmatched_samples=%u\n",
	    epoch, txs.issued, txs.unmatched, txs.malformed, txs.skipped, txs.samples);
	if (n < 0 || (size_t)n >= size)
		return false;
	size_t off = n;
	for (unsigned i = 0; i < txs.issued; i++) {
		const auto &e = txs.entries[i];
		const auto status = e.raw[0];
		/* Linux derives reported ACK from the three ACK-error bits. */
		const auto ack = !e.report_ms ? "unknown" :
		    (status & MT_TXS0_ACK_ERROR_MASK) ? "no-ack-reported" : "ack-reported";
		n = snprintf(text + off, size - off,
		    "0028 txs join=%u peer=%u start_ms=%llu submit_ms=%llu epoch=%llu token=%u "
		    "wcid=%u pid=%u state=%s report_ms=%llu late=%u ack=%s",
		    e.join, e.peer, e.start_ms, e.submit_ms, e.epoch, e.token, e.wcid,
		    MT_PACKET_ID_FIRST + i,
		    e.report_ms ? "matched" : (e.epoch == epoch ? "pending" : "reset"),
		    e.report_ms, e.late, ack);
		if (n < 0 || (size_t)n >= size - off)
			return false;
		off += n;
		if (e.report_ms) {
			n = snprintf(text + off, size - off,
			    " ack_error=0x%x ack_timeout=%u rts_timeout=%u queue_timeout=%u "
			    "txop_timeout=%u raw=%08x/%08x/%08x/%08x/%08x/%08x/%08x/%08x",
			    (unsigned)(status & MT_TXS0_ACK_ERROR_MASK), !!(status & MT_TXS0_ACK_TIMEOUT),
			    !!(status & MT_TXS0_RTS_TIMEOUT), !!(status & MT_TXS0_QUEUE_TIMEOUT),
			    !!(status & MT_TXS0_TXOP_TIMEOUT),
			    e.raw[0], e.raw[1], e.raw[2], e.raw[3], e.raw[4], e.raw[5], e.raw[6], e.raw[7]);
			if (n < 0 || (size_t)n >= size - off)
				return false;
			off += n;
		}
		if (size - off < 2)
			return false;
		text[off++] = '\n';
		text[off] = '\0';
	}
	return true;
}

static void
mwx_diag28_publish(struct mwx_softc *sc)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || !sc->sc_tag || sc->sc_ic.ic_opmode != IEEE80211_M_STA)
		return;
	auto &txs = sc->sc_diag28;
	IOSimpleLockLock(lock);
	const bool dirty = txs.revision != txs.published_revision;
	const auto issued = txs.issued;
	IOSimpleLockUnlock(lock);
	if (!dirty)
		return;

	/* Allocate room only for currently issued PIDs. A racing new request
	 * invalidates this sample and will be included on the next poll. */
	const size_t text_size = mwx_diag28_line_size * issued + 256;
	const auto snapshot_size = sizeof(mwx_diag28) + text_size;
	auto snap = static_cast<mwx_diag28 *>(malloc(snapshot_size, M_DEVBUF, M_NOWAIT));
	if (!snap)
		return;
	IOSimpleLockLock(lock);
	*snap = txs;
	const auto epoch = sc->sc_diag25.epoch;
	IOSimpleLockUnlock(lock);
	auto text = reinterpret_cast<char *>(snap + 1);
	if (snap->issued == issued && mwx_diag28_format(text, text_size, *snap, epoch) &&
	    sc->sc_tag->setProperty("Mtk7902AuthTxStatus", text)) {
		IOSimpleLockLock(lock);
		txs.published_revision = snap->revision;
		IOSimpleLockUnlock(lock);
	}
	free(snap, M_DEVBUF, snapshot_size);
}

static const char *
mwx_diag29_name(mwx_diag29_state state)
{
	switch (state) {
	case mwx_diag29_state::matched:		return "matched";
	case mwx_diag29_state::short_payload:	return "short";
	case mwx_diag29_state::all_zero:		return "all-zero";
	case mwx_diag29_state::unissued:		return "unissued-pid";
	case mwx_diag29_state::wrong_wcid:		return "wrong-wcid";
	case mwx_diag29_state::stale:		return "stale-epoch";
	case mwx_diag29_state::duplicate:	return "duplicate";
	}
	return "unknown";
}

static const char *
mwx_diag29_inner_name(mwx_diag29_inner state)
{
	switch (state) {
	case mwx_diag29_inner::truncated:	return "truncated";
	case mwx_diag29_inner::all_zero:		return "all-zero";
	case mwx_diag29_inner::unsupported:	return "unsupported";
	case mwx_diag29_inner::conflict:		return "conflict";
	case mwx_diag29_inner::valid:		return "valid";
	}
	return "unknown";
}

/*
 * Decode an MCU_EVENT_TX_DONE payload that the caller already stripped of
 * its MCU RXD header. Mode 6 is the only gate, and only MT7902 WCL builds
 * reach this code. Every field is read from bytes actually present in the
 * mbuf; missing bytes stay unknown rather than being zero-filled and
 * mistaken for evidence.
 */
static void
mwx_diag29_tx_done(struct mwx_softc *sc, struct mbuf *m)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || sc->sc_hwtype != MWX_HW_MT7902 || sc->sc_mcu_diag != 6 ||
	    sc->sc_ic.ic_opmode != IEEE80211_M_STA)
		return;

	const auto at_ms = mwx_diag24_now_ms();
	const size_t len = mbuf_len(m);
	uint8_t buf[mwx_diag29_prefix_size];
	const size_t avail = len < sizeof(buf) ? len : sizeof(buf);
	if (avail && mbuf_copydata(m, 0, avail, buf) != 0)
		return;
	if (avail < sizeof(buf))
		memset(buf + avail, 0, sizeof(buf) - avail);

	mwx_diag29_entry e = {};
	e.at_ms = at_ms;
	e.len = (uint32_t)len;
	e.avail = (uint32_t)avail;
	e.outer_pid = e.outer_wcid = e.outer_status = e.outer_seq = -1;
	e.tx_rate = e.tx_cnt = e.tid = e.bw = e.tx_pwr = -1;
	e.outer_reason = -1;
	e.inner_format = e.inner_pid = e.inner_wcid = -1;

	bool all_zero = true;
	for (size_t i = 0; i < avail; i++) {
		if (buf[i]) {
			all_zero = false;
			break;
		}
	}

	if (avail >= 1)
		e.outer_pid = buf[0];
	if (avail >= 2)
		e.outer_status = buf[1];
	if (avail >= 4) {
		uint16_t v;
		memcpy(&v, buf + 2, sizeof(v));
		e.outer_seq = le16toh(v);
	}
	if (avail >= 5)
		e.outer_wcid = buf[4];
	if (avail >= 6)
		e.tx_cnt = buf[5];
	if (avail >= 8) {
		uint16_t v;
		memcpy(&v, buf + 6, sizeof(v));
		e.tx_rate = le16toh(v);
	}
	if (avail >= 10)
		e.tid = buf[9];
	if (avail >= 13)
		e.bw = buf[12];
	if (avail >= 14)
		e.tx_pwr = buf[13];
	if (avail >= 15)
		e.outer_reason = buf[14];
	if (avail >= 20) {
		uint32_t v;
		memcpy(&v, buf + 16, sizeof(v));
		e.delay = le32toh(v);
	}
	if (avail >= 24) {
		uint32_t v;
		memcpy(&v, buf + 20, sizeof(v));
		e.timestamp = le32toh(v);
	}
	if (avail >= 28) {
		uint32_t v;
		memcpy(&v, buf + 24, sizeof(v));
		e.applied_flag = le32toh(v);
	}

	if (avail > mwx_diag29_txs_offset) {
		const size_t bytes = avail - mwx_diag29_txs_offset;
		const unsigned words = (unsigned)(bytes / sizeof(uint32_t));
		e.inner_words = words < mwx_diag29_txs_words ? words :
		    mwx_diag29_txs_words;
	}
	for (unsigned i = 0; i < e.inner_words; i++) {
		uint32_t v;
		memcpy(&v, buf + mwx_diag29_txs_offset + i * sizeof(v),
		    sizeof(v));
		e.raw[i] = le32toh(v);
	}

	bool inner_zero = true;
	for (unsigned i = 0; i < e.inner_words; i++) {
		if (e.raw[i]) {
			inner_zero = false;
			break;
		}
	}
	if (e.inner_words >= 1)
		e.inner_format = FIELD_GET(MT_TXS0_TXS_FORMAT, e.raw[0]);
	if (e.inner_words >= 3)
		e.inner_wcid = FIELD_GET(MT_TXS2_WCID, e.raw[2]);
	if (e.inner_words >= 4)
		e.inner_pid = FIELD_GET(MT_TXS3_PID, e.raw[3]);

	/* The pinned decoder interprets PID and WCID in formats 0 and 1. */
	if (e.inner_words < mwx_diag29_txs_words)
		e.inner = mwx_diag29_inner::truncated;
	else if (inner_zero)
		e.inner = mwx_diag29_inner::all_zero;
	else if (e.inner_format > 1)
		e.inner = mwx_diag29_inner::unsupported;
	else if (e.outer_wcid >= 0 &&
	    (e.inner_pid != e.outer_pid || e.inner_wcid != e.outer_wcid))
		e.inner = mwx_diag29_inner::conflict;
	else if (e.inner_pid < MT_PACKET_ID_FIRST || e.inner_wcid >= MWX_WTBL_SIZE)
		e.inner = mwx_diag29_inner::unsupported;
	else
		e.inner = mwx_diag29_inner::valid;

	IOSimpleLockLock(lock);
	auto &d = sc->sc_diag29;
	mwx_diag27_bump(d.events);
	switch (e.inner) {
	case mwx_diag29_inner::truncated:	mwx_diag27_bump(d.short_payload); break;
	case mwx_diag29_inner::all_zero:		mwx_diag27_bump(d.inner_empty); break;
	case mwx_diag29_inner::unsupported:	mwx_diag27_bump(d.unsupported); break;
	case mwx_diag29_inner::conflict:		mwx_diag27_bump(d.conflict); break;
	case mwx_diag29_inner::valid:		break;
	}

	const auto &history = sc->sc_diag25;
	const auto issued = sc->sc_diag28.issued;
	if (e.outer_wcid < 0) {
		e.state = mwx_diag29_state::short_payload;
	} else if (all_zero) {
		e.state = mwx_diag29_state::all_zero;
		mwx_diag27_bump(d.empty);
	} else if (e.outer_pid < MT_PACKET_ID_FIRST ||
	    e.outer_pid >= MT_PACKET_ID_FIRST + (int)issued) {
		e.state = mwx_diag29_state::unissued;
		mwx_diag27_bump(d.unissued);
	} else {
		const auto &ref = sc->sc_diag28.entries[e.outer_pid - MT_PACKET_ID_FIRST];
		if (history.resetting || ref.epoch != history.epoch ||
		    e.at_ms < ref.submit_ms) {
			e.state = mwx_diag29_state::stale;
			mwx_diag27_bump(d.stale);
		} else if (e.outer_wcid != ref.wcid) {
			e.state = mwx_diag29_state::wrong_wcid;
			mwx_diag27_bump(d.wrong_wcid);
		} else if (d.seen[e.outer_pid]) {
			e.state = mwx_diag29_state::duplicate;
			mwx_diag27_bump(d.duplicate);
		} else {
			const auto &join = sc->sc_diag24;
			e.state = mwx_diag29_state::matched;
			e.join = ref.join;
			e.peer = ref.peer;
			e.start_ms = ref.start_ms;
			e.epoch = ref.epoch;
			e.token = ref.token;
			e.submit_ms = ref.submit_ms;
			e.late = !join.active || join.join != e.join ||
			    join.started_ms != e.start_ms || join.peer != e.peer;
			/* 0028 PIDs are never reused, including across reset. */
			d.seen[e.outer_pid] = true;
			mwx_diag27_bump(d.matched);
			if (e.late)
				mwx_diag27_bump(d.late);
		}
	}

	const bool relevant = (e.outer_pid >= MT_PACKET_ID_FIRST &&
	    e.outer_pid < MT_PACKET_ID_FIRST + (int)issued) ||
	    (e.inner_pid >= MT_PACKET_ID_FIRST &&
	    e.inner_pid < MT_PACKET_ID_FIRST + (int)issued);
	if (e.state != mwx_diag29_state::duplicate &&
	    (relevant || e.state != mwx_diag29_state::unissued)) {
		d.entries[d.next] = e;
		d.next = (d.next + 1) % mwx_diag29_capacity;
		if (d.used < mwx_diag29_capacity)
			d.used++;
		else
			mwx_diag27_bump(d.wrapped);
	} else {
		mwx_diag27_bump(d.ignored);
	}
	const bool sample = d.samples < 24;
	if (sample)
		d.samples++;
	d.revision++;
	IOSimpleLockUnlock(lock);

	if (sample)
		MWX_DEV_LOG(sc,
		    "0029 txdone at_ms=%llu len=%u avail=%u state=%s outer_pid=%d outer_wcid=%d "
		    "outer_status=%d tx_cnt=%d reason=%d inner_words=%u inner_pid=%d inner_wcid=%d "
		    "inner_format=%d matched_pid=%u\n",
		    e.at_ms, e.len, e.avail, mwx_diag29_name(e.state), e.outer_pid,
		    e.outer_wcid, e.outer_status, e.tx_cnt, e.outer_reason,
		    e.inner_words, e.inner_pid, e.inner_wcid, e.inner_format,
		    e.state == mwx_diag29_state::matched ? (unsigned)e.outer_pid : 0);
}

static constexpr size_t mwx_diag29_line_size = 640;

static bool
mwx_diag29_format(char *text, size_t size, const mwx_diag29 &d, uint64_t epoch)
{
	int n = snprintf(text, size,
	    "0029 txdone epoch=%llu events=%u matched=%u late=%u duplicate=%u conflict=%u "
	    "stale=%u unissued=%u wrong_wcid=%u unsupported=%u inner_empty=%u short=%u "
	    "empty=%u ignored=%u wrapped=%u samples=%u\n",
	    epoch, d.events, d.matched, d.late, d.duplicate, d.conflict, d.stale,
	    d.unissued, d.wrong_wcid, d.unsupported, d.inner_empty,
	    d.short_payload, d.empty, d.ignored, d.wrapped, d.samples);
	if (n < 0 || (size_t)n >= size)
		return false;
	size_t off = n;
	const unsigned start = (d.next + mwx_diag29_capacity - d.used) %
	    mwx_diag29_capacity;
	for (unsigned row = 0; row < d.used; row++) {
		const auto &e = d.entries[(start + row) % mwx_diag29_capacity];
		const bool matched = e.state == mwx_diag29_state::matched;
		const bool consistent = matched && e.inner == mwx_diag29_inner::valid;
		const bool host = e.inner_words && (e.raw[0] & MT_TXS0_TX_STATUS_HOST);
		const bool wireless = consistent && host;
		const char *ack = !wireless ? "unknown" :
		    (e.raw[0] & MT_TXS0_ACK_ERROR_MASK) ? "error-bits-set" :
		    "error-bits-clear";
		const char *identity = !matched ? "none" : consistent ? "outer+inner" : "outer";
		char status[8], reason[8], applied[12], delay[12], timestamp[12];
		char timeouts[64] = "timeouts=unknown";

		if (wireless)
			snprintf(timeouts, sizeof(timeouts),
			    "ack_timeout=%u rts_timeout=%u queue_timeout=%u txop_timeout=%u",
			    !!(e.raw[0] & MT_TXS0_ACK_TIMEOUT), !!(e.raw[0] & MT_TXS0_RTS_TIMEOUT),
			    !!(e.raw[0] & MT_TXS0_QUEUE_TIMEOUT), !!(e.raw[0] & MT_TXS0_TXOP_TIMEOUT));
		snprintf(delay, sizeof(delay), e.avail >= 20 ? "%u" : "na", e.delay);
		snprintf(timestamp, sizeof(timestamp), e.avail >= 24 ? "%u" : "na", e.timestamp);

		if (e.outer_status < 0)
			snprintf(status, sizeof(status), "na");
		else
			snprintf(status, sizeof(status), "0x%02x", e.outer_status);
		if (e.outer_reason < 0)
			snprintf(reason, sizeof(reason), "na");
		else
			snprintf(reason, sizeof(reason), "0x%02x", e.outer_reason);
		if (e.avail < 28)
			snprintf(applied, sizeof(applied), "na");
		else
			snprintf(applied, sizeof(applied), "0x%08x",
			    (unsigned)e.applied_flag);

		n = snprintf(text + off, size - off,
		    "0029 txdone at_ms=%llu len=%u avail=%u state=%s identity=%s "
		    "completion=%s late=%u inner=%s ack=%s %s outer_pid=%d outer_wcid=%d "
		    "outer_status=%s outer_seq=%d tx_rate=%d tx_cnt=%d tid=%d bw=%d "
		    "tx_pwr=%d outer_reason=%s delay=%s ts=%s applied=%s "
		    "inner_words=%u inner_format=%d inner_pid=%d inner_wcid=%d "
		    "inner_host=%u join=%u peer=%u start_ms=%llu epoch=%llu token=%u "
		    "submit_ms=%llu raw7=",
		    e.at_ms, e.len, e.avail, mwx_diag29_name(e.state), identity,
		    matched ? "observed" : "unknown", e.late, mwx_diag29_inner_name(e.inner),
		    ack, timeouts, e.outer_pid, e.outer_wcid, status,
		    e.outer_seq, e.tx_rate, e.tx_cnt, e.tid, e.bw, e.tx_pwr,
		    reason, delay, timestamp, applied, e.inner_words,
		    e.inner_format, e.inner_pid, e.inner_wcid,
		    (unsigned)host,
		    e.join, e.peer, e.start_ms, e.epoch, e.token, e.submit_ms);
		if (n < 0 || (size_t)n >= size - off)
			return false;
		off += n;
		for (unsigned w = 0; w < e.inner_words; w++) {
			n = snprintf(text + off, size - off, "%s%08x",
			    w ? "/" : "", e.raw[w]);
			if (n < 0 || (size_t)n >= size - off)
				return false;
			off += n;
		}
		if (!e.inner_words) {
			n = snprintf(text + off, size - off, "none");
			if (n < 0 || (size_t)n >= size - off)
				return false;
			off += n;
		}
		if (size - off < 2)
			return false;
		text[off++] = '\n';
		text[off] = '\0';
	}
	return true;
}

static void
mwx_diag29_publish(struct mwx_softc *sc)
{
	auto lock = mwx_diag24_lock(sc);
	if (!lock || !sc->sc_tag || sc->sc_hwtype != MWX_HW_MT7902 ||
	    sc->sc_mcu_diag != 6 || sc->sc_ic.ic_opmode != IEEE80211_M_STA)
		return;
	auto &d = sc->sc_diag29;
	IOSimpleLockLock(lock);
	const bool dirty = d.revision != d.published_revision;
	IOSimpleLockUnlock(lock);
	if (!dirty)
		return;

	const size_t text_size = mwx_diag29_line_size * mwx_diag29_capacity + 256;
	const auto snapshot_size = sizeof(mwx_diag29) + text_size;
	auto snap = static_cast<mwx_diag29 *>(malloc(snapshot_size, M_DEVBUF,
	    M_NOWAIT));
	if (!snap)
		return;
	IOSimpleLockLock(lock);
	*snap = d;
	const auto epoch = sc->sc_diag25.epoch;
	IOSimpleLockUnlock(lock);
	auto text = reinterpret_cast<char *>(snap + 1);
	if (mwx_diag29_format(text, text_size, *snap, epoch) &&
	    sc->sc_tag->setProperty("Mtk7902TxDoneDiag", text)) {
		IOSimpleLockLock(lock);
		d.published_revision = snap->revision;
		IOSimpleLockUnlock(lock);
	}
	free(snap, M_DEVBUF, snapshot_size);
}

void
mwx_diag24_wcl_beacon(struct ieee80211com *ic, const uint8_t *frame,
    size_t len, bool cached)
{
	auto sc = static_cast<struct mwx_softc *>(ic->ic_softc);
	auto lock = mwx_diag24_lock(sc);
	if (!lock || !frame || len < sizeof(struct ieee80211_frame) + 8)
		return;
	const auto wh = reinterpret_cast<const struct ieee80211_frame *>(frame);
	IOSimpleLockLock(lock);
	auto &d = sc->sc_diag24;
	if (mwx_diag24_peer(d, wh, false)) {
		if ((wh->i_fc[0] & 0xfc) == IEEE80211_FC0_SUBTYPE_BEACON)
			d.accepted_beacons++;
		else if ((wh->i_fc[0] & 0xfc) == IEEE80211_FC0_SUBTYPE_PROBE_RESP)
			d.accepted_probes++;
		if (cached) {
			d.cached++;
			d.cached_ms = mwx_diag24_now_ms();
			d.cached_tsf = mwx_diag24_tsf(wh);
		}
	}
	IOSimpleLockUnlock(lock);
}

void
mwx_diag24_wcl_first_beacon(struct ieee80211com *ic, const uint8_t *frame,
    size_t len)
{
	auto sc = static_cast<struct mwx_softc *>(ic->ic_softc);
	auto lock = mwx_diag24_lock(sc);
	if (!lock)
		return;
	IOSimpleLockLock(lock);
	auto &d = sc->sc_diag24;
	const bool active = d.active;
	if (active)
		d.first_subtype = frame && len ? frame[0] & 0xfc : 0xff;
	const auto snapshot = d;
	IOSimpleLockUnlock(lock);
	if (active)
		mwx_diag24_log(sc, snapshot, "first-beacon");
}

void
mwx_diag24_wcl_beacon_info(struct ieee80211com *ic, IOReturn result,
    const void *data, bool bss_valid)
{
	auto sc = ic ? static_cast<struct mwx_softc *>(ic->ic_softc) : NULL;
	auto lock = mwx_diag24_lock(sc);
	if (!lock)
		return;
	IOSimpleLockLock(lock);
	auto &d = sc->sc_diag24;
	if (d.active) {
		d.queries++;
		d.query_result = result;
		d.query_bss_valid = bss_valid;
		d.query_ms = mwx_diag24_now_ms();
		d.query_length = 0;
		if (result == kIOReturnSuccess && data) {
			const auto bytes = static_cast<const uint8_t *>(data);
			memcpy(&d.query_length, bytes, sizeof(d.query_length));
			if (d.query_length >= sizeof(struct ieee80211_frame) + 8) {
				const auto wh = reinterpret_cast<const struct ieee80211_frame *>(
				    bytes + sizeof(d.query_length));
				const uint64_t tsf = mwx_diag24_tsf(wh);
				if (d.query_success && tsf == d.query_tsf)
					d.query_repeated++;
				d.query_tsf = tsf;
			}
			d.query_success++;
		}
	}
	IOSimpleLockUnlock(lock);
}
#endif

int
mwx_newstate(struct ieee80211com *ic, enum ieee80211_state nstate, int arg)
{
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;

	/*
	 * Prevent attempts to transition towards the same state, unless
	 * we are scanning in which case a SCAN -> SCAN transition
	 * triggers another scan iteration. And AUTH -> AUTH is needed
	 * to support band-steering.
	 */
	if (sc->sc_ns_state == nstate && nstate != IEEE80211_S_SCAN &&
	    nstate != IEEE80211_S_AUTH)
		return 0;

	if (ic->ic_state == IEEE80211_S_RUN) {
		/* cancel other tasks here */
	}

	sc->sc_ns_state = nstate;
	sc->sc_ns_arg = arg;

	task_add(sc->sc_nswq, &sc->sc_newstate_task);
	return 0;
}

void
mwx_newstate_task(void *ptr)
{
	struct mwx_softc *sc = (struct mwx_softc *)ptr;
	struct ieee80211com *ic = &sc->sc_ic;
	enum ieee80211_state ostate = ic->ic_state;
	enum ieee80211_state nstate = sc->sc_ns_state;
	int arg = sc->sc_ns_arg;
	int s = splnet();
	int rv = 0;

	switch (ostate) {
	case IEEE80211_S_RUN:
		if (nstate != ostate && sc->sc_hwtype != MWX_HW_MT7902)
			mwx_mcu_set_deep_sleep(sc, 1);
		/*
		 * Leaving the BSS: tell the firmware the BSS is gone and remove
		 * the peer station record (like Linux does on disassoc). Without
		 * this the next association reused wcid 1 on top of the stale
		 * record and the chip stopped decrypting RX in hardware.
		 */
		if (nstate < IEEE80211_S_RUN &&
		    ic->ic_opmode == IEEE80211_M_STA) {
			int brv = mt7921_mcu_set_associated_bss(sc, 0);
			int srv = mt7921_mac_sta_update(sc, ic->ic_bss, 0, 0);
			MWX_DEV_LOG(sc, "leave BSS: bss_off=%d sta_remove=%d\n",
			    brv, srv);
			sc->sc_sta_added = 0;
		}
		break;
	case IEEE80211_S_SCAN:
		if (nstate == ostate) {
			if (sc->sc_flags & MWX_FLAG_SCANNING) {
				splx(s);
				return;
			}
		}
		break;
	default:
		break;
	}

	DPRINTF("%s: %s %d -> %d\n", DEVNAME(sc), __func__, ostate, nstate);
	MWX_DEV_LOG(sc, "newstate task %d -> %d arg=%d\n", ostate, nstate, arg);

	switch (nstate) {
	case IEEE80211_S_INIT:
		break;
	case IEEE80211_S_SCAN:
#ifdef AIRPORT_WCL
		if (sc->sc_hwtype == MWX_HW_MT7902 &&
		    ostate == IEEE80211_S_INIT &&
		    !ic->ic_wcl_scan_requested && !ic->ic_wcl_join_requested) {
			/*
			 * init's ieee80211_begin_scan prepares the host scan cursor,
			 * but WCL has not requested a hardware scan yet. WCL may now
			 * apply a private MAC and restart the HAL. Run I submitted
			 * START_HW_SCAN, CANCEL_HW_SCAN and BSS removal in the same
			 * millisecond, then the WM stopped answering. Keep S_INIT
			 * until WCL requests a scan/join after address setup. A real
			 * request queues this SCAN transition again (SCAN is exempt
			 * from duplicate-state suppression in mwx_newstate).
			 */
			mwx_diag17_checkpoint(sc, MWX_DIAG17_SCAN_DEFERRED);
			MWX_DEV_LOG(sc, "0011 initial scan deferred: waiting for WCL request\n");
			splx(s);
			return;
		}
		if (sc->sc_hwtype == MWX_HW_MT7902)
			MWX_DEV_LOG(sc,
			    "0011 scan dispatch requested=%d join=%d mac_reconfig=%d\n",
			    ic->ic_wcl_scan_requested, ic->ic_wcl_join_requested,
			    ic->ic_wcl_mac_reconfig);
#endif
		rv = mwx_scan(sc);
		if (rv)
			break;
		break;
	case IEEE80211_S_AUTH:
#ifdef AIRPORT_WCL
		{
			const auto serial = mwx_diag24_select(sc, ic->ic_bss);
			mwx_diag24_channel channel = {};
			rv = mt7921_set_channel(sc, serial ? &channel : NULL, serial);
			mwx_diag24_switch(sc, serial, channel, rv);
		}
#else
		rv = mt7921_set_channel(sc);
#endif
		if (rv)
			break;
		mwx_mcu_set_deep_sleep(sc, 0);
		/*
		 * A previous attempt (failed association, or AUTH retry on
		 * another AP) may have left the peer record in firmware; adding
		 * a new peer on top of it breaks hardware decryption.
		 */
		/*
		 * Starting a new connection: clean up local firmware peer state.
		 * Do not send over-the-air deauth to the AP before authenticating;
		 * mobile hotspots (e.g. Android hostapd) treat pre-auth deauth as an
		 * immediate client teardown and reject subsequent association with Reason 9.
		 */
		if (sc->sc_sta_added) {
			int srv = mt7921_mac_sta_update(sc, sc->sc_ic.ic_bss, 0, 0);
			MWX_DEV_LOG(sc, "AUTH: removed stale peer record rv=%d\n", srv);
			sc->sc_sta_added = 0;
		}
		if (mt7921_mac_sta_update(sc, sc->sc_ic.ic_bss, 1, 1) == 0)
			sc->sc_sta_added = 1;
		break;
	case IEEE80211_S_ASSOC:
		mwx_mcu_set_deep_sleep(sc, 0);
		break;
	case IEEE80211_S_RUN:
		if (ic->ic_opmode == IEEE80211_M_MONITOR)
			break;

		mt7921_mcu_hw_scan_cancel(sc);
		mwx_mcu_set_deep_sleep(sc, 0);
		{
			struct ieee80211_node *bni = ic->ic_bss;
			MWX_DEV_LOG(sc,
			    "RUN peer ht=%d vht=%d chw=%d vht_chanwidth=%u vht_chan1=%u center_freq1=%u htcaps=0x%04x vhtcaps=0x%08x\n",
			    !!(bni->ni_flags & IEEE80211_NODE_HT),
			    !!(bni->ni_flags & IEEE80211_NODE_VHT), bni->ni_chw,
			    bni->ni_vht_chanwidth, bni->ni_vht_chan1,
			    bni->ni_chan->ic_center_freq1, bni->ni_htcaps,
			    bni->ni_vhtcaps);
			uint8_t rbw, rcenter;
			mwx_node_chan_width(bni, &rbw, &rcenter);
			if (rbw != CMD_CBW_20MHZ) {
				int crv = mt7921_mcu_set_chan_info(sc,
				    MCU_EXT_CMD_CHANNEL_SWITCH);
				MWX_DEV_LOG(sc, "RUN switch to %s MHz center=%u rv=%d\n",
				    rbw == CMD_CBW_160MHZ ? "160" : rbw == CMD_CBW_80MHZ ? "80" : "40", rcenter, crv);
			}
		}
		mt7921_mac_set_timing(sc);
		rv = mt7921_mcu_set_associated_bss(sc, 1);
		if (!rv)
			rv = mt7921_mcu_set_associated_peer(sc);
		if (rv)
			break;
		mt7921_mcu_set_rts_thresh(sc, 0x92b, 0);
		break;
	}

	if (rv)
		mwx_reset(sc);
	else if (sc->sc_hwtype == MWX_HW_MT7902 &&
	    (sc->sc_flags & MWX_FLAG_SCANNING) &&
	    (ic->ic_flags & IEEE80211_F_ASCAN)) {
		/*
		 * Never transmit while the firmware scan runs. net80211's
		 * "scan next" newstate transition sends a wildcard probe
		 * request through the normal TX path on the current channel
		 * right after START_HW_SCAN went out (ic_flags 0x8803/0x8843
		 * show IEEE80211_F_ASCAN set in every scan run). On MT7902
		 * that host TX wedges the WM: the probe's TxS is the last
		 * event the firmware ever delivers - no channel hop, no
		 * MCU_EVENT_SCAN_DONE, no RX at all - and only the watchdog
		 * hard reset recovers it. Linux mac80211 stops every
		 * transmission for the whole scan; hide the active-scan flag
		 * for this transition and transmit nothing either.
		 */
		ic->ic_flags &= ~IEEE80211_F_ASCAN;
		sc->sc_newstate(ic, nstate, arg);
		ic->ic_flags |= IEEE80211_F_ASCAN;
	} else
		sc->sc_newstate(ic, nstate, arg);
	splx(s);
}

int
mwx_bgscan(struct ieee80211com *ic)
{
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;
	int err;

	if (sc->sc_flags & MWX_FLAG_SCANNING)
		return 0;

	/*
	 * While associated, a full hardware scan keeps the radio off the
	 * home channel for ~11 s. The client asks for one every ~20 s to
	 * refresh its network list, which halved throughput. Allow at most
	 * one background scan per 2 minutes while in RUN.
	 */
	if (ic->ic_state == IEEE80211_S_RUN) {
		static uint64_t last_bgscan_ns;
		uint64_t now_ns, min_ns = 120ULL * 1000000000ULL;

#ifdef AIRPORT_WCL
		/*
		 * macOS asks for a few channels at a time (well under a second
		 * off channel); only full sweeps get the 2 minute limit.
		 */
		if (ic->ic_wcl_scan_requested && ic->ic_wcl_scan_restricted)
			min_ns = 10ULL * 1000000000ULL;
#endif
		absolutetime_to_nanoseconds(mach_absolute_time(), &now_ns);
		if (last_bgscan_ns != 0 && now_ns - last_bgscan_ns < min_ns)
			return EBUSY;
		last_bgscan_ns = now_ns;
	}

	err = mt7921_mcu_hw_scan(sc, 1);
	if (err) {
		printf("%s: could not initiate scan\n", DEVNAME(sc));
		return err;
	}

	sc->sc_flags |= MWX_FLAG_BGSCAN;
	return 0;
}

void
mwx_bgscan_done(struct ieee80211com *ic,
    struct ieee80211_node_switch_bss_arg *arg, size_t arg_size)
{
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;

	free(sc->sc_bgscan_arg, M_DEVBUF, sc->sc_bgscan_arg_size);
	sc->sc_bgscan_arg = arg;
	sc->sc_bgscan_arg_size = arg_size;
	task_add(sc->sc_nswq, &sc->sc_bgscan_done_task);
}

void
mwx_bgscan_done_task(void *arg)
{
	struct mwx_softc *sc = (struct mwx_softc *)arg;
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = ic->ic_bss;
	int err = 0;
	int s = splnet();

	if (ic->ic_state != IEEE80211_S_RUN ||
	    (ic->ic_flags & IEEE80211_F_BGSCAN) == 0) {
		err = ENXIO;
		goto done;
	}

	/*
	 * net80211 queued a deauth for the current AP. Push it out on the
	 * current channel before switching; otherwise the AP keeps a stale
	 * session and rejects us (disassoc 8 / deauth 9) when we come back.
	 */
	mwx_start(&ic->ic_if);
	delay(30 * 1000);

	/*
	 * Remove installed crypto keys while we still have access to them.
	 * Once mwx_newstate() is entered ic_bss will already contain
	 * information about our next AP.
	 */
	if (ic->ic_flags & IEEE80211_F_RSNON) {
		struct ieee80211_key *k;

		if (ni->ni_pairwise_key.k_cipher != IEEE80211_CIPHER_NONE)
			(*ic->ic_delete_key)(ic, ni, &ni->ni_pairwise_key);

		if (ic->ic_def_txkey == 1 || ic->ic_def_txkey == 2) {
			k = &ic->ic_nw_keys[ic->ic_def_txkey];
			if ((k->k_flags & IEEE80211_KEY_GROUP) &&
			    k->k_cipher == IEEE80211_CIPHER_CCMP)
				(*ic->ic_delete_key)(ic, ni, k);
		}

		if (ic->ic_igtk_kid == 4 || ic->ic_igtk_kid == 5) {
			k = &ic->ic_nw_keys[ic->ic_igtk_kid];
			if (k->k_flags & IEEE80211_KEY_IGTK)
				(*ic->ic_delete_key)(ic, ni, k);
		}

		ni->ni_port_valid = 0;
		ni->ni_flags &= ~IEEE80211_NODE_TXRXPROT;
		ni->ni_flags &= ~IEEE80211_NODE_TXMGMTPROT;
		ni->ni_flags &= ~IEEE80211_NODE_RXMGMTPROT;
		ni->ni_rsn_supp_state = RSNA_SUPP_INITIALIZE;
	}

	/*
	 * The local net80211 port switches BSS from ni_unref_cb when the
	 * current node's final reference is released. Install the same
	 * callback after the driver has removed hardware keys.
	 */
	ni->ni_unref_arg = sc->sc_bgscan_arg;
	ni->ni_unref_arg_size = sc->sc_bgscan_arg_size;
	ni->ni_unref_cb = ieee80211_node_switch_bss;
	sc->sc_bgscan_arg = NULL;
	sc->sc_bgscan_arg_size = 0;
	if (ni->ni_flags & IEEE80211_NODE_MFP)
		ieee80211_node_switch_bss(ic, ni);

 done:
	if (err) {
		free(sc->sc_bgscan_arg, M_DEVBUF, sc->sc_bgscan_arg_size);
		sc->sc_bgscan_arg = NULL;
		sc->sc_bgscan_arg_size = 0;
	}
	splx(s);
}

int
mwx_set_key(struct ieee80211com *ic, struct ieee80211_node *ni,
    struct ieee80211_key *k)
{
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;
	struct mwx_setkey_task_arg *a;

	DPRINTF("%s: set_key: ni %p, k_id %d, k_flags %x k_cipher %d\n",
	    DEVNAME(sc), ni, k->k_id, k->k_flags, k->k_cipher);

	/*
	 * MT7921 does not reliably decrypt group-addressed frames with the
	 * GTK installed in hardware; those arrive without RXI_HWDEC and were
	 * dropped as wepfail (broadcast ARP / DHCP never reached the stack).
	 * Also set up the software crypto context for group keys so net80211
	 * can decrypt them itself. Group keys are RX-only for a station.
	 */
	/*
	 * Same fallback for the pairwise key: after a reassociation the chip
	 * sometimes stops decrypting unicast frames too. net80211 never
	 * encrypts TX in software, so this only affects RX.
	 */
	if (!(k->k_flags & IEEE80211_KEY_SWCRYPTO)) {
		int err = ieee80211_set_key(ic, ni, k);
		MWX_DEV_LOG(sc, "%s key id=%d cipher=%d sw crypto setup=%d\n",
		    (k->k_flags & IEEE80211_KEY_GROUP) ? "group" : "pairwise",
		    k->k_id, k->k_cipher, err);
	}

	if ((sc->sc_setkey_cur + 1) % nitems(sc->sc_setkey_arg) ==
	    sc->sc_setkey_tail)
		return ENOSPC;

	a = &sc->sc_setkey_arg[sc->sc_setkey_cur];
	a->ni = ni;
	a->k = k;
	sc->sc_setkey_cur = (sc->sc_setkey_cur + 1) % nitems(sc->sc_setkey_arg);
	task_add(sc->sc_nswq, &sc->sc_setkey_task);
	return EBUSY;
}

void
mwx_delete_key(struct ieee80211com *ic, struct ieee80211_node *ni,
    struct ieee80211_key *k)
{
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;

	DPRINTF("%s: delete_key: ni %p, k_id %d, k_flags %x k_cipher %d\n",
	    DEVNAME(sc), ni, k->k_id, k->k_flags, k->k_cipher);

	mt7921_mcu_sta_key_delete(sc, ni, k);
	/* release the software crypto context set up in mwx_set_key() */
	if (k->k_flags & IEEE80211_KEY_SWCRYPTO)
		ieee80211_delete_key(ic, ni, k);
}

void
mwx_setkey_task(void *arg)
{
	struct mwx_softc *sc = (struct mwx_softc *)arg;
	struct mwx_setkey_task_arg *a;
	int s = splnet();

	while (sc->sc_setkey_tail != sc->sc_setkey_cur) {
		a = &sc->sc_setkey_arg[sc->sc_setkey_tail];
		mt7921_mcu_sta_key_update(sc, a->ni, a->k);
		a->ni = NULL;
		a->k = NULL;

		sc->sc_setkey_tail = (sc->sc_setkey_tail + 1) %
		    nitems(sc->sc_setkey_arg);
	}

	splx(s);
}

#if NBPFILTER > 0
void
mwx_radiotap_attach(struct mwx_softc *sc)
{
	bpfattach(&sc->sc_drvbpf, &sc->sc_ic.ic_if, DLT_IEEE802_11_RADIO,
	    sizeof(struct ieee80211_frame) + IEEE80211_RADIOTAP_HDRLEN);

	sc->sc_rxtap_len = sizeof sc->sc_rxtapu;
	sc->sc_rxtap.wr_ihdr.it_len = htole16(sc->sc_rxtap_len);
	sc->sc_rxtap.wr_ihdr.it_present = htole32(MWX_RX_RADIOTAP_PRESENT);

	sc->sc_txtap_len = sizeof sc->sc_txtapu;
	sc->sc_txtap.wt_ihdr.it_len = htole16(sc->sc_txtap_len);
	sc->sc_txtap.wt_ihdr.it_present = htole32(MWX_TX_RADIOTAP_PRESENT);
}
#endif

/*
 * Copy a TX frame into one freshly allocated cluster so the firmware sees a
 * single contiguous buffer. Experiment: the WFDMA stalled on the first DHCP
 * frame (a multi-mbuf chain) on MT7921.
 */
static struct mbuf *
mwx_tx_linearize(struct mbuf *m)
{
	size_t len = mbuf_pkthdr_len(m);
	struct mbuf *n;

	if (mbuf_next(m) == NULL || len == 0 || len > MCLBYTES * 2)
		return m;
	{
		static uint32_t lin_log_count;
		if (lin_log_count < 48) {
			struct mbuf *c;
			char chain[96];
			size_t off = 0;

			chain[0] = 0;
			for (c = m; c != NULL && off < sizeof(chain) - 12;
			    c = mbuf_next(c))
				off += snprintf(chain + off, sizeof(chain) - off,
				    "%zu%s@%p,", mbuf_len(c),
				    (mbuf_flags(c) & MBUF_EXT) ? "e" : "",
				    mbuf_data(c));
			MWX_LOG("tx linearize len=%zu chain=%s\n", len, chain);
			lin_log_count++;
		}
	}
	n = MCLGETL(NULL, M_DONTWAIT, len);
	if (n == NULL)
		return m;
	if (mbuf_next(n) != NULL) {
		m_freem(n);
		return m;
	}
	mbuf_setlen(n, len);
	mbuf_pkthdr_setlen(n, len);
	if (mbuf_copydata(m, 0, len, mtod(n, void *)) != 0) {
		m_freem(n);
		return m;
	}
	m_freem(m);
	return n;
}

int
mwx_tx(struct mwx_softc *sc, struct mbuf *m, struct ieee80211_node *ni)
{
	struct mwx_node *mn = (struct mwx_node *)ni;
	struct mwx_txwi *mt;
	struct mt76_txwi *txp;
	int rv;
#ifdef AIRPORT_WCL
	struct ieee80211_frame *wcl_wh;
	bool wcl_data;
	unsigned wcl_ac;
	const auto auth = mwx_diag24_auth_tx(sc, m);
#endif

	if ((mt = mwx_txwi_get(sc)) == NULL) {
#ifdef AIRPORT_WCL
		mwx_diag24_submit_error(sc, auth, ENOBUFS);
#endif
		m_freem(m);
		return ENOBUFS;
	}
	m = mwx_tx_linearize(m);
	/* XXX DMA memory access without BUS_DMASYNC_PREWRITE */
	txp = mt->mt_desc;
	memset(txp, 0, sizeof(*txp));
	mt7921_mac_write_txwi(sc, m, ni, txp);

#ifdef AIRPORT_WCL
	/* Per access category data counters for macOS's link quality. */
	wcl_wh = mtod(m, struct ieee80211_frame *);
	wcl_data = (wcl_wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK) == IEEE80211_FC0_TYPE_DATA &&
	    !(wcl_wh->i_fc[0] & IEEE80211_FC0_SUBTYPE_NODATA);
	wcl_ac = ieee80211_has_qos(wcl_wh) ?
	    ieee80211_wcl_ac(ieee80211_get_qos(wcl_wh) & IEEE80211_QOS_TID) : EDCA_AC_BE;
#endif
	rv = mwx_txwi_enqueue(sc, mt, m);
	if (rv != 0) {
		/* Mapping failed before ownership reached the TXWI. */
#ifdef AIRPORT_WCL
		mwx_diag24_submit_error(sc, auth, rv);
#endif
		m_freem(m);
		mwx_txwi_put(sc, mt);
		return rv;
	}
#ifdef AIRPORT_WCL
	if (wcl_data)
		++sc->sc_ic.ic_wcl_tx_packets[wcl_ac];
#endif

	static uint32_t tx_log_count;
	if (tx_log_count < 32) {
		MWX_DEV_LOG(sc, "tx frame wcid=%u pid=%d len=%zu\n",
		    mn->wcid, mt->mt_idx, mbuf_pkthdr_len(m));
		MWX_DEV_LOG(sc,
		    "txwi %08x %08x %08x %08x %08x %08x %08x %08x\n",
		    txp->txwi[0], txp->txwi[1], txp->txwi[2], txp->txwi[3],
		    txp->txwi[4], txp->txwi[5], txp->txwi[6], txp->txwi[7]);
		MWX_DEV_LOG(sc,
		    "tx desc msdu=%u/%u/%u/%u len=%u/%u/%u/%u\n",
		    txp->msdu_id[0], txp->msdu_id[1], txp->msdu_id[2],
		    txp->msdu_id[3], txp->ptr[0].len0, txp->ptr[0].len1,
		    txp->ptr[1].len0, txp->ptr[1].len1);
		tx_log_count++;
	}

	rv = mwx_dma_txwi_enqueue(sc, &sc->sc_txq, mt
#ifdef AIRPORT_WCL
	    , auth
#endif
	    );
#ifdef AIRPORT_WCL
	if (rv != 0)
		mwx_diag24_submit_error(sc, auth, rv);
#endif
	if (rv != 0)
		mwx_txwi_put(sc, mt);
	return rv;
}

/* Hand one received MPDU to net80211. */
static void
mwx_rx_deliver(struct mwx_softc *sc, struct mbuf *m, struct ieee80211_rxinfo *rxi,
    struct mbuf_list *ml)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = &ic->ic_if;
	struct ieee80211_frame *wh = mtod(m, struct ieee80211_frame *);
	struct ieee80211_node *ni;

	/* grab a reference to the source node */
	ni = ieee80211_find_rxnode(ic, wh);

	if (ic->ic_max_rssi && rxi->rxi_rssi < 0)
		rxi->rxi_rssi = mwx_dbm_to_rssi(rxi->rxi_rssi);

	/* send the frame to the 802.11 layer */
	ieee80211_inputm(ifp, m, ni, rxi, ml);

	/* node is no longer needed */
	ieee80211_release_node(ic, ni);
}

/*
 * RX A-MSDU: deliver the collected subframes as one A-MSDU MPDU
 * (802.11 header of the first, then every subframe padded to 4 bytes but
 * the last), as it was sent over the air. One subframe goes as it is.
 */
static void
mwx_amsdu_flush(struct mwx_softc *sc, struct mbuf_list *ml)
{
	int n = sc->sc_amsdu_n, i;
	u_int hl = sc->sc_amsdu_hdrlen;
	size_t total, off;
	struct mbuf *nm = NULL;
	u_int32_t chunks = 1;
	uint8_t *dst;

	if (n == 0)
		return;
	sc->sc_amsdu_n = 0;
	if (n == 1) {
		mwx_rx_deliver(sc, sc->sc_amsdu_sub[0], &sc->sc_amsdu_rxi, ml);
		sc->sc_amsdu_sub[0] = NULL;
		return;
	}
	total = hl;
	for (i = 0; i < n; i++)
		total += i < n - 1 ? ((sc->sc_amsdu_len[i] + 3) & ~3U) : sc->sc_amsdu_len[i];
	if (mbuf_allocpacket(MBUF_DONTWAIT, total, &chunks, &nm) != 0 || nm == NULL ||
	    mbuf_next(nm) != NULL) {	/* chunks = 1: one buffer of >= total bytes */
		if (nm != NULL)
			m_freem(nm);
		for (i = 0; i < n; i++) {
			m_freem(sc->sc_amsdu_sub[i]);
			sc->sc_amsdu_sub[i] = NULL;
		}
		return;
	}
	mbuf_setlen(nm, total);
	mbuf_pkthdr_setlen(nm, total);
	dst = mtod(nm, uint8_t *);
	memcpy(dst, mtod(sc->sc_amsdu_sub[0], uint8_t *), hl);
	off = hl;
	for (i = 0; i < n; i++) {
		struct mbuf *sm = sc->sc_amsdu_sub[i];
		u_int len = sc->sc_amsdu_len[i];

		mbuf_copydata(sm, hl, len, dst + off);
		off += len;
		if (i < n - 1) {
			u_int pad = ((len + 3) & ~3U) - len;
			memset(dst + off, 0, pad);
			off += pad;
		}
		m_freem(sm);
		sc->sc_amsdu_sub[i] = NULL;
	}
	mwx_rx_deliver(sc, nm, &sc->sc_amsdu_rxi, ml);
}

/* RX A-MSDU: collect one hardware-split subframe (see fill_rx). */
static void
mwx_amsdu_add(struct mwx_softc *sc, struct mbuf *m, struct ieee80211_rxinfo *rxi,
    struct mbuf_list *ml)
{
	struct ieee80211_frame *wh = mtod(m, struct ieee80211_frame *);
	int fmt = (rxi->rxi_flags & MWX_RXI_AMSDU_MASK) >> MWX_RXI_AMSDU_SHIFT;
	uint16_t seq = letoh16(*(uint16_t *)wh->i_seq) >> IEEE80211_SEQ_SEQ_SHIFT;
	u_int hl = ieee80211_get_hdrlen(wh);

	rxi->rxi_flags &= ~MWX_RXI_AMSDU_MASK;
	if (sc->sc_amsdu_n > 0 &&
	    (fmt == MT_RXD4_FIRST_AMSDU_FRAME || seq != sc->sc_amsdu_seq || hl != sc->sc_amsdu_hdrlen ||
	     !IEEE80211_ADDR_EQ(wh->i_addr2, sc->sc_amsdu_ta))) {
		mwx_amsdu_flush(sc, ml);
	}
	if (sc->sc_amsdu_n == MWX_AMSDU_MAX_SUB) {
		mwx_amsdu_flush(sc, ml);
	}
	sc->sc_amsdu_idle = 0;
	if (sc->sc_amsdu_n == 0) {
		sc->sc_amsdu_seq = seq;
		sc->sc_amsdu_hdrlen = hl;
		IEEE80211_ADDR_COPY(sc->sc_amsdu_ta, wh->i_addr2);
		sc->sc_amsdu_rxi = *rxi;
	}
	sc->sc_amsdu_sub[sc->sc_amsdu_n] = m;
	sc->sc_amsdu_len[sc->sc_amsdu_n] = (uint16_t)(mbuf_len(m) - hl);	/* one RX buffer */
	sc->sc_amsdu_n++;
	if (fmt == MT_RXD4_LAST_AMSDU_FRAME)
		mwx_amsdu_flush(sc, ml);
}

void
mwx_rx(struct mwx_softc *sc, struct mbuf *m, struct mbuf_list *ml)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = &ic->ic_if;
	struct ieee80211_frame *wh;
	struct ieee80211_rxinfo rxi = { 0 };
	int rv;

	rv = mt7921_mac_fill_rx(sc, m, &rxi);
	if (rv != 0) {
		if (sc->sc_rx_fill_fail < 32) {
			MWX_DEV_LOG(sc,
			    "rx fill failed rv=%d len=%zu fail_count=%u\n",
			    rv, mbuf_len(m), sc->sc_rx_fill_fail + 1);
		}
		sc->sc_rx_fill_fail++;
#ifdef AIRPORT_WCL
		mwx_diag27_fill_fail(sc);
#endif
		ifp->if_ierrors++;
		m_freem(m);
		return;
	}

#ifdef AIRPORT_WCL
	mwx_diag27_rx(sc, mtod(m, const struct ieee80211_frame *),
	    mbuf_len(m), rxi.rxi_chan);
#endif
	if (rxi.rxi_flags & MWX_RXI_AMSDU_MASK) {	/* RX A-MSDU subframe */
		mwx_amsdu_add(sc, m, &rxi, ml);
		return;
	}
	if (sc->sc_amsdu_n > 0)		/* another frame ends a pending A-MSDU */
		mwx_amsdu_flush(sc, ml);

	wh = mtod(m, struct ieee80211_frame *);
#ifdef AIRPORT_WCL
	mwx_diag24_rx(sc, wh, mbuf_len(m), rxi.rxi_chan);
#endif
	if (sc->sc_rx_delivered < 32) {
		uint8_t type = wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK;
		uint8_t subtype = wh->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK;

		MWX_DEV_LOG(sc,
		    "rx frame delivered type=0x%02x subtype=0x%02x chan=%u rssi=%d len=%zu\n",
		    type, subtype, rxi.rxi_chan, rxi.rxi_rssi, mbuf_len(m));
	}
	{
		static uint32_t rx_run_log_count;
		uint8_t type = wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK;
		uint8_t subtype = wh->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK;

		if (rx_run_log_count < 48 &&
		    (type == IEEE80211_FC0_TYPE_DATA ||
		    (ic->ic_state == IEEE80211_S_RUN &&
		    (rxi.rxi_flags & IEEE80211_RXI_HWDEC)))) {
			MWX_DEV_LOG(sc,
			    "rx run frame state=%d fc=%02x/%02x type=0x%02x subtype=0x%02x rxi_flags=0x%x chan=%u rssi=%d len=%zu\n",
			    ic->ic_state, wh->i_fc[0], wh->i_fc[1], type, subtype,
			    rxi.rxi_flags, rxi.rxi_chan, rxi.rxi_rssi, mbuf_len(m));
			rx_run_log_count++;
		}
	}
	sc->sc_rx_delivered++;
	if ((wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK) == IEEE80211_FC0_TYPE_CTL) {
		mwx_rx_ctl_cnt++;
		if ((wh->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK) ==
		    IEEE80211_FC0_SUBTYPE_BAR)
			mwx_rx_bar_cnt++;
	}
	if (rxi.rxi_flags & IEEE80211_RXI_HWDEC)
		mwx_rx_hwdec_cnt++;
	else if (wh->i_fc[1] & IEEE80211_FC1_PROTECTED)
		mwx_rx_swdec_cnt++;

#if NBPFILTER > 0
	if (__predict_false(sc->sc_drvbpf != NULL)) {
		struct mwx_rx_radiotap_header *tap = &sc->sc_rxtap;
		uint32_t tsf_lo, tsf_hi;
		/* get timestamp (low and high 32 bits) */
		tsf_hi = 0;
		tsf_lo = 0;
		tap->wr_tsft = htole64(((uint64_t)tsf_hi << 32) | tsf_lo);
		tap->wr_flags = 0;
		tap->wr_rate = 2;	/* XXX */
		tap->wr_chan_freq =
		    htole16(ic->ic_channels[rxi.rxi_chan].ic_freq);
		tap->wr_chan_flags =
		    ic->ic_channels[rxi.rxi_chan].ic_flags;
		tap->wr_dbm_antsignal = rxi.rxi_rssi;
		bpf_mtap_hdr(sc->sc_drvbpf, tap, sc->sc_rxtap_len, m,
		    BPF_DIRECTION_IN);
	}
#endif

	mwx_rx_deliver(sc, m, &rxi, ml);
}

int
mwx_count_nodes(struct ieee80211com *ic)
{
	struct ieee80211_node *ni;
	int count = 0;

	RB_FOREACH(ni, ieee80211_tree, &ic->ic_tree)
		count++;
	return count;
}

/*
 * Driver specific functions.
 */
static uint32_t mwx_intr_calls;

int
mwx_intr(void *arg)
{
	struct mwx_softc *sc = (struct mwx_softc *)arg;
	struct mwx_diag21_irq irq = {};
	uint32_t intr, intr_sw;
	uint32_t mask = sc->sc_intr_mask;
	static uint32_t intr_log_count;
	static uint32_t intr_unhandled_log_count;

	mwx_intr_calls++;

	/*
	 * Asleep, or the card is not powered yet after wake: its registers
	 * read all ones and the DMA rings are stale. Touching them panicked
	 * (NULL mbuf in mwx_dma_rx_dequeue) on wake.
	 */
	if (sc->sc_suspended)
		return 0;

	if (sc->sc_diag17.lock != NULL)
		irq.sample_time = mach_absolute_time();
#ifdef AIRPORT_WCL
	irq.auth_epoch = mwx_diag25_epoch(sc);
#endif
	mwx_write(sc, MT_WFDMA0_HOST_INT_ENA, 0);
	intr = mwx_read(sc, MT_WFDMA0_HOST_INT_STA);
	irq.status = intr;
	mwx_diag21_irq_enter(sc, irq);
	if (intr == 0xffffffff)
		return 0;

	if (sc->sc_hwtype == MWX_HW_MT7902 &&
	    (sc->sc_flags & MWX_FLAG_SCANNING) &&
	    sc->sc_scan_intr_log < 32) {
		/*
		 * Scan-window interrupt trace: during a healthy scan the WM
		 * keeps interrupting while it hops channels and delivers
		 * beacons; during a wedged one it goes silent right after
		 * fetching START_HW_SCAN. 32 lines per boot are enough to see
		 * the difference (counter reset in mwx_preinit).
		 */
		sc->sc_scan_intr_log++;
		MWX_DEV_LOG(sc,
		    "scan intr sta=0x%08x fwdl cpu=%u dma=%u rxq cpu=%u dma=%u txmcu cpu=%u dma=%u\n",
		    intr,
		    mwx_read(sc, sc->sc_rxfwdlq.mq_regbase + MT_DMA_CPU_IDX),
		    mwx_read(sc, sc->sc_rxfwdlq.mq_regbase + MT_DMA_DMA_IDX),
		    mwx_read(sc, sc->sc_rxq.mq_regbase + MT_DMA_CPU_IDX),
		    mwx_read(sc, sc->sc_rxq.mq_regbase + MT_DMA_DMA_IDX),
		    mwx_read(sc, sc->sc_txmcuq.mq_regbase + MT_DMA_CPU_IDX),
		    mwx_read(sc, sc->sc_txmcuq.mq_regbase + MT_DMA_DMA_IDX));
	}
	if (intr == 0) {
		mwx_write(sc, MT_WFDMA0_HOST_INT_ENA, mask);
		return 0;
	}

	/* TODO power management */
//	mt76_connac_pm_ref(&dev->mphy, &dev->pm);

	if (intr_log_count < 16) {
		MWX_DEV_LOG(sc, "interrupt status=0x%08x mask=0x%08x\n",
		    intr, mask);
		intr_log_count++;
	}

	if (intr & ~mask && intr_unhandled_log_count < 16) {
		printf("%s: unhandled interrupt %08x\n", DEVNAME(sc),
		    intr & ~mask);
		intr_unhandled_log_count++;
	}
	/* ack interrupts */
	intr &= mask;
	mwx_write(sc, MT_WFDMA0_HOST_INT_STA, intr);

	if (intr & MT_INT_MCU_CMD) {
		intr_sw = mwx_read(sc, MT_MCU_CMD);
		if (intr_log_count < 16)
			MWX_DEV_LOG(sc, "mcu interrupt status=0x%08x\n", intr_sw);
		/* ack MCU2HOST_SW_INT_STA */
		mwx_write(sc, MT_MCU_CMD, intr_sw);
		if (intr_sw & MT_MCU_CMD_WAKE_RX_PCIE)
			intr |= MT_INT_RX_DONE_DATA;
	}

	for (int pass = 0; ; pass++) {
		irq.cause = intr;
		if (intr & MT_INT_TX_DONE_ALL)
			mwx_dma_tx_done(sc);

		if (intr & MT_INT_RX_DONE_WM)
			mwx_dma_rx_done(sc, &sc->sc_rxfwdlq, irq);
		if (intr & MT_INT_RX_DONE_WM2) {
			/* MT7902 has no MCU-WA ring: all MCU events (pre- and
			 * post-download, plus TXS/notify) arrive on the shared
			 * event ring (RX ring 0). */
			mwx_dma_rx_done(sc, sc->sc_hwtype == MWX_HW_MT7902 ?
			    &sc->sc_rxfwdlq : &sc->sc_rxmcuq, irq);
		}
		if (intr & MT_INT_RX_DONE_DATA)
			mwx_dma_rx_done(sc, &sc->sc_rxq, irq);

		/*
		 * MSI is edge triggered: events that arrived while the host
		 * interrupt enable was cleared do not raise a new message, so
		 * drain them here before re-enabling.
		 */
		if (pass >= 8)
			break;
		intr = mwx_read(sc, MT_WFDMA0_HOST_INT_STA) & mask;
		if (intr == 0)
			break;
		mwx_write(sc, MT_WFDMA0_HOST_INT_STA, intr);
		if (intr & MT_INT_MCU_CMD) {
			intr_sw = mwx_read(sc, MT_MCU_CMD);
			mwx_write(sc, MT_MCU_CMD, intr_sw);
			if (intr_sw & MT_MCU_CMD_WAKE_RX_PCIE)
				intr |= MT_INT_RX_DONE_DATA;
		}
	}

	/* TODO power management */
//	mt76_connac_pm_unref(&dev->mphy, &dev->pm);

	mwx_write(sc, MT_WFDMA0_HOST_INT_ENA, mask);

	return 1;
}

int
mwx_preinit(struct mwx_softc *sc)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = &ic->ic_if;
	int rv, i;
	uint8_t chan;

	MWX_DEV_LOG(sc, "preinit start fw_loaded=%d\n", sc->sc_fw_loaded);

	if (sc->sc_hwtype == MWX_HW_MT7902) {
		/*
		 * Per-boot log visibility: the MCU command and event log
		 * budgets used to be function statics, i.e. one budget per
		 * kext load. Boot 3+ of a session had already spent it, so
		 * those boots logged no "mcu tx cmd=" lines at all (Run E).
		 * They are softc counters now; give every firmware boot a
		 * fresh budget. Also drop a SCANNING flag left behind by a
		 * scan that was interrupted mid-flight: boot 2 of a session
		 * issued its first scan with MWX_FLAG_SCANNING still set from
		 * boot 1's aborted scan (Run E: "sc_flags=0x1").
		 */
		sc->sc_log_evt = 0;
		sc->sc_mcu_diag_snapshots = 0;
		if (mwx_mcu_diag_mmio_only(sc)) {
			__atomic_store_n(&sc->sc_mcu_diag_tx_armed, false, __ATOMIC_RELAXED);
			__atomic_store_n(&sc->sc_mcu_diag_phase_tx, 0, __ATOMIC_RELAXED);
			__atomic_store_n(&sc->sc_mcu_diag_ordinary_tx, 0, __ATOMIC_RELAXED);
			__atomic_store_n(&sc->sc_mcu_diag_samples, 0, __ATOMIC_RELAXED);
		}
		if (mwx_mcu_diag_scan_mode(sc)) {
			mwx_diag21_fw_advance(sc);
			__atomic_store_n(&sc->sc_mcu_diag_glo_logs, 0, __ATOMIC_RELAXED);
		}
		sc->sc_log_mcu_tx = 0;
		sc->sc_scan_intr_log = 0;
		sc->sc_scan_wd_resets = 0;
		sc->sc_scan_wd_ena = 0;
		PE_parse_boot_argn("mtk7902scanwd", &sc->sc_scan_wd_ena,
		    sizeof(sc->sc_scan_wd_ena));
		MWX_DEV_LOG(sc, "preinit scan watchdog armed=%d\n",
		    sc->sc_scan_wd_ena);
		if (sc->sc_flags & (MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN)) {
			MWX_DEV_LOG(sc,
			    "preinit: stale SCANNING flag 0x%x from an "
			    "interrupted scan, clearing\n", sc->sc_flags);
			sc->sc_flags &= ~(MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN);
		}
	}

	if ((rv = mwx_init_hardware(sc)) != 0) {
		MWX_DEV_LOG(sc, "preinit hardware init failed error=%d\n", rv);
		return rv;
	}
	MWX_DEV_LOG(sc, "preinit hardware init ok\n");

	if (sc->sc_hwtype == MWX_HW_MT7902) {
		/* mt7902e keeps deep sleep off for this chip
		 * (dev->pm.ds_enable = false). */
		MWX_DEV_LOG(sc, "preinit deep sleep skipped on MT7902\n");
	} else if ((rv = mwx_mcu_set_deep_sleep(sc, 1)) != 0) {
		MWX_DEV_LOG(sc, "preinit deep sleep enable failed error=%d\n", rv);
		return rv;
	} else {
		MWX_DEV_LOG(sc, "preinit deep sleep enabled\n");
	}

	ic->ic_sup_rates[IEEE80211_MODE_11B] = ieee80211_std_rateset_11b;
	ic->ic_sup_rates[IEEE80211_MODE_11G] = ieee80211_std_rateset_11g;
	MWX_DEV_LOG(sc, "preinit capability 2ghz=%d 5ghz=%d 6ghz=%d streams=%u antenna_mask=0x%x\n",
	    sc->sc_capa.has_2ghz, sc->sc_capa.has_5ghz,
	    sc->sc_capa.has_6ghz, sc->sc_capa.num_streams,
	    sc->sc_capa.antenna_mask);

	/*
	 * Wi-Fi band selection knob (NVRAM mtk-wifi-band / nullmoth-wifi-band):
	 *   '5'   = 5 GHz only (2.4 GHz channels are omitted from scans and associations)
	 *   '2'   = neutral band handling (no 5 GHz preference)
	 *   unset = prefer 5 GHz (scans 5 GHz channels first, hides 2.4 GHz twins of 5 GHz SSIDs)
	 */
	nmx_wifi_band = 0;
	if (IORegistryEntry *opts = IORegistryEntry::fromPath("/options", gIODTPlane)) {
		OSData *d = OSDynamicCast(OSData, opts->copyProperty("mtk-wifi-band"));
		if (!d)
			d = OSDynamicCast(OSData, opts->copyProperty("nullmoth-wifi-band"));
		if (d) {
			if (d->getLength() >= 1)
				nmx_wifi_band = ((const char *)d->getBytesNoCopy())[0];
			d->release();
		}
		opts->release();
	}
	bool only5 = nmx_wifi_band == '5';
	MWX_DEV_LOG(sc, "preinit wifi-band=%c: %s\n", nmx_wifi_band ? nmx_wifi_band : '-',
	    only5 ? "5 GHz only" : nmx_wifi_band == '2' ? "no band preference" : "prefer 5 GHz");

	if (sc->sc_capa.has_2ghz && !(only5 && sc->sc_capa.has_5ghz)) {
		for (i = 0; i < MWX_NUM_2GHZ_CHANNELS; i++) {
			chan = mwx_channels_2ghz[i];
			ic->ic_channels[chan].ic_freq =
			    ieee80211_ieee2mhz(chan, IEEE80211_CHAN_2GHZ);
			ic->ic_channels[chan].ic_flags =
			    IEEE80211_CHAN_CCK | IEEE80211_CHAN_OFDM |
			    IEEE80211_CHAN_DYN | IEEE80211_CHAN_2GHZ |
			    IEEE80211_CHAN_HT20;
		}

	}
	if (sc->sc_capa.has_5ghz) {
		ic->ic_sup_rates[IEEE80211_MODE_11A] =
		    ieee80211_std_rateset_11a;
		/* set supported .11a channels */
		for (i = 0; i < MWX_NUM_5GHZ_CHANNELS; i++) {
			chan = mwx_channels_5ghz[i];
			ic->ic_channels[chan].ic_freq =
			    ieee80211_ieee2mhz(chan, IEEE80211_CHAN_5GHZ);
			/*
			 * Capability flags only; the operating width comes
			 * from what net80211 negotiates (ni_chw).
			 */
			ic->ic_channels[chan].ic_flags = IEEE80211_CHAN_A |
			    IEEE80211_CHAN_HT20 | IEEE80211_CHAN_HT40 |
			    IEEE80211_CHAN_VHT20 |
			    IEEE80211_CHAN_VHT40 | IEEE80211_CHAN_VHT80;
			int no_160 = 0;
			if ((sc->sc_hwtype == MWX_HW_MT7922) &&
			    !PE_parse_boot_argn("-no160", &no_160, sizeof(no_160)) &&
			    ((chan >= 36 && chan <= 64) || (chan >= 100 && chan <= 128)))
				ic->ic_channels[chan].ic_flags |= IEEE80211_CHAN_VHT160;
		}
	}
#ifdef NOTYET
	/* TODO support for 6GHz */
	if (sc->sc_capa.has_6ghz) {
		for (i = 0; i < MWX_NUM_6GHZ_CHANNELS; i++) {
		}
	}
#endif

	/* HT MCS set: MCS 0-7 per spatial stream. */
	memset(ic->ic_sup_mcs, 0, sizeof(ic->ic_sup_mcs));
	ic->ic_sup_mcs[0] = 0xff;
	if (sc->sc_capa.num_streams >= 2)
		ic->ic_sup_mcs[1] = 0xff;
	ic->ic_tx_mcs_set = IEEE80211_TX_MCS_SET_DEFINED;

	/* Configure channel information obtained from firmware. */
	ieee80211_channel_init(ifp);
	/* Retain IEEE80211_MODE_11AX for Wi-Fi 6 (HE) unless -nohe is specified. */
	{
		int no_he = 0;
		if (PE_parse_boot_argn("-nohe", &no_he, sizeof(no_he)))
			ic->ic_modecaps &= ~(1 << IEEE80211_MODE_11AX);
	}
	MWX_DEV_LOG(sc, "preinit channel table ready\n");

	if (IEEE80211_ADDR_EQ(etheranyaddr, sc->sc_ic.ic_myaddr))
		IEEE80211_ADDR_COPY(ic->ic_myaddr, sc->sc_lladdr);

	/* Configure MAC address. */
	rv = if_setlladdr(ifp, ic->ic_myaddr);
	if (rv)
		printf("%s: could not set MAC address (error %d)\n",
		    DEVNAME(sc), rv);
	else
		MWX_DEV_LOG(sc, "preinit mac address=%s\n",
		    ether_sprintf(ic->ic_myaddr));

	ieee80211_media_init(ifp);
	/* Enable HT, VHT and HE when supported */
	if (ic->ic_modecaps & (1 << IEEE80211_MODE_11N))
		ic->ic_flags |= IEEE80211_F_HTON;
	if (ic->ic_modecaps & (1 << IEEE80211_MODE_11AC))
		ic->ic_flags |= IEEE80211_F_VHTON;
	if (ic->ic_modecaps & (1 << IEEE80211_MODE_11AX))
		ic->ic_flags |= IEEE80211_F_HEON;
	ic->ic_flags |= IEEE80211_F_QOS;
	MWX_DEV_LOG(sc, "preinit 11n htcaps=0x%04x mcs=%02x%02x hton=%d qos=%d vhton=%d heon=%d vhtcaps=0x%08x\n",
	    ic->ic_htcaps, ic->ic_sup_mcs[1], ic->ic_sup_mcs[0],
	    !!(ic->ic_flags & IEEE80211_F_HTON),
	    !!(ic->ic_flags & IEEE80211_F_QOS),
	    !!(ic->ic_flags & IEEE80211_F_VHTON),
	    !!(ic->ic_flags & IEEE80211_F_HEON), ic->ic_vhtcaps);

	sc->sc_sta_added = 0;	/* fresh firmware has no peer records */
	sc->sc_fw_loaded = 1;
	MWX_DEV_LOG(sc, "preinit complete\n");
	return 0;
}

void
mwx_attach_hook(struct device *self)
{
	struct mwx_softc *sc = (struct mwx_softc *)self;

	MWX_DEV_LOG(sc, "attach hook start\n");
	mwx_preinit(sc);
	MWX_DEV_LOG(sc, "attach hook done fw_loaded=%d\n", sc->sc_fw_loaded);
}

bool
mwx_attach(struct device *parent, struct device *self, void *aux)
{
	struct mwx_softc *sc = (struct mwx_softc *)self;
	struct ieee80211com *ic = &sc->sc_ic;
	struct ifnet *ifp = &ic->ic_if;
	struct pci_attach_args *pa = (struct pci_attach_args *)aux;
	pci_intr_handle_t ih;
	pcireg_t memtype;
	uint32_t hwid, hwrev;
	int error;

	MWX_DEV_LOG(sc, "attach start pci_id=0x%08x vendor=0x%04x product=0x%04x\n",
	    pa->pa_id, PCI_VENDOR(pa->pa_id), PCI_PRODUCT(pa->pa_id));
	sc->sc_pc = pa->pa_pc;
	sc->sc_tag = pa->pa_tag;
	sc->sc_dmat = pa->pa_dmat;
	sc->sc_intr_mask = MT_INT_RX_DONE_ALL | MT_INT_TX_DONE_ALL |
	    MT_INT_MCU_CMD;
	if (PCI_PRODUCT(pa->pa_id) == PCI_PRODUCT_MEDIATEK_MT7902)
		sc->sc_hwtype = MWX_HW_MT7902;
	else if (PCI_PRODUCT(pa->pa_id) == PCI_PRODUCT_MEDIATEK_MT7922 ||
	    PCI_PRODUCT(pa->pa_id) == PCI_PRODUCT_MEDIATEK_MT7922K)
		sc->sc_hwtype = MWX_HW_MT7922;
	else
		sc->sc_hwtype = MWX_HW_MT7921;
	MWX_DEV_LOG(sc, "attach hardware type=%s\n", mwx_hw_name(sc->sc_hwtype));
	/* MT7902 has no MCU-WA ring: never enable the WM2 (RX ring 4) done
	 * bit, and route any stray WM2 event to the shared event ring. */
	if (sc->sc_hwtype == MWX_HW_MT7902) {
		sc->sc_intr_mask &= ~MT_INT_RX_DONE_WM2;
		/* DMA allocation enables WFDMA before firmware initialization. */
		PE_parse_boot_argn("mtk7902mcudiag", &sc->sc_mcu_diag,
		    sizeof(sc->sc_mcu_diag));
		if (sc->sc_mcu_diag == 3)
			MWX_DEV_LOG(sc, "0014 MCU diagnostics mode=3 consecutive-dev-bss addr=0x%08x\n",
			    MT_HW_CHIPID);
		else if (sc->sc_mcu_diag == 4)
			MWX_DEV_LOG(sc, "0015 MCU diagnostics mode=4 host-MMIO only\n");
		else if (sc->sc_mcu_diag == 5)
			MWX_DEV_LOG(sc, "0016 MCU diagnostics mode=5 requested-scan MMIO\n");
		else if (sc->sc_mcu_diag == 6)
			MWX_DEV_LOG(sc, "0017 MCU diagnostics mode=6 scan lifecycle and DMA timeline (0018 DUMMY_CR sampling)\n");
	}

	memtype = pci_mapreg_type(pa->pa_pc, pa->pa_tag, PCI_MAPREG_START);
	if (pci_mapreg_map(pa, PCI_MAPREG_START, memtype, 0,
	    &sc->sc_st, &sc->sc_memh, NULL, &sc->sc_mems, 0)) {
		printf("%s: can't map mem space\n", DEVNAME(sc));
		return false;
	}
	MWX_DEV_LOG(sc, "attach BAR mapped memtype=0x%x size=%zu\n",
	    memtype, (size_t)sc->sc_mems);

	/* MT7902: keep the PCIe link out of L1, the chip is not stable
	 * behind ASPM (see mwx_pci_disable_aspm). */
	if (sc->sc_hwtype == MWX_HW_MT7902)
		mwx_pci_disable_aspm(sc);

	if (pci_intr_map_msix(pa, 0, &ih) &&
	    pci_intr_map_msi(pa, &ih) &&
	    pci_intr_map(pa, &ih)) {
		printf("%s: can't map interrupt\n", DEVNAME(sc));
		/* HAL detach owns the mapping on failure. */
		return false;
	}
	MWX_DEV_LOG(sc, "attach interrupt mapped source=%s\n",
	    pci_intr_string(pa->pa_pc, ih));

	if (mwx_mcu_fw_pmctrl(sc) != 0 ||
	    mwx_mcu_drv_pmctrl(sc) != 0) {
		/*
		 * A warm reboot does not power-cycle the M.2 card, so the chip
		 * can be left wedged by the previous OS session. Try to recover
		 * instead of failing: WFSYS reset first, then a PCIe FLR.
		 */
		MWX_DEV_LOG(sc, "attach MCU power control failed lpctl=0x%08x, "
		    "trying WFSYS reset\n", mwx_read(sc, MT_CONN_ON_LPCTL));
		mwx_wfsys_reset(sc);
		if (mwx_mcu_fw_pmctrl(sc) != 0 ||
		    mwx_mcu_drv_pmctrl(sc) != 0) {
			MWX_DEV_LOG(sc, "still failing lpctl=0x%08x, trying PCIe FLR\n",
			    mwx_read(sc, MT_CONN_ON_LPCTL));
			if (mwx_pci_flr(sc, pa->pa_tag) != 0 ||
			    mwx_mcu_fw_pmctrl(sc) != 0 ||
			    mwx_mcu_drv_pmctrl(sc) != 0) {
				MWX_DEV_LOG(sc, "attach MCU power control failed after "
				    "recovery lpctl=0x%08x\n",
				    mwx_read(sc, MT_CONN_ON_LPCTL));
				goto fail;
			}
		}
		MWX_DEV_LOG(sc, "attach MCU power control recovered\n");
	}
	MWX_DEV_LOG(sc, "attach MCU power control ok\n");

	hwid = mwx_read(sc, MT_HW_CHIPID) & 0xffff;
	hwrev = mwx_read(sc, MT_HW_REV) & 0xff;

	MWX_DEV_LOG(sc, "attach chip id=0x%04x hwrev=0x%02x interrupt=%s\n",
	    hwid, hwrev, pci_intr_string(pa->pa_pc, ih));

	mwx_set(sc, MT_MCU2HOST_SW_INT_ENA, MT_MCU_CMD_WAKE_RX_PCIE);
	if (mwx_wfsys_reset(sc) != 0) {
		MWX_DEV_LOG(sc, "attach WFSYS reset failed\n");
		goto fail;
	}
	MWX_DEV_LOG(sc, "attach WFSYS reset ok\n");

	mwx_write(sc, MT_WFDMA0_HOST_INT_ENA, 0);
	mwx_write(sc, MT_PCIE_MAC_INT_ENABLE, 0xff);

	sc->sc_ih = pci_intr_establish(pa->pa_pc, ih, IPL_NET,
	    mwx_intr, sc, DEVNAME(sc));
	if (sc->sc_ih == NULL) {
		printf("%s: can't establish interrupt\n", DEVNAME(sc));
		goto fail;
	}
	MWX_DEV_LOG(sc, "attach interrupt established handle=%p\n",
	    (void *)sc->sc_ih);

	if ((error = mwx_txwi_alloc(sc, MWX_TXWI_MAX)) != 0) {
		printf("%s: failed to allocate DMA resources %d\n",
		    DEVNAME(sc), error);
		goto fail;
	}

	if ((error = mwx_dma_alloc(sc)) != 0) {
		printf("%s: failed to allocate DMA resources %d\n",
		    DEVNAME(sc), error);
		goto fail;
	}
	MWX_DEV_LOG(sc, "attach DMA resources ready\n");

	/* set regulatory domain to '00' */
	sc->sc_alpha2[0] = '0';
	sc->sc_alpha2[1] = '0';

	/*
	 * Boot-arg "mtk_skip=0x20024,0x4001d" (hex, comma-separated): silently
	 * drop these MCU commands at the TX layer, pretending they succeeded.
	 * Bisection aid for commands the MT7902 WM firmware chokes on.  Do
	 * NOT list firmware-download phase commands (0xee scatter, patch
	 * semaphore, fw start) - those have no safe pre-completed path.
	 */
	{
		char skip_list[128];
		char *p, *end;

		if (PE_parse_boot_argn("mtk_skip", skip_list,
		    sizeof(skip_list))) {
			p = skip_list;
			while (sc->sc_n_skip_cmd < MWX_SKIP_CMD_MAX &&
			    *p != '\0') {
				unsigned long v = strtoul(p, &end, 16);

				if (end == p)
					break;
				sc->sc_skip_cmd[sc->sc_n_skip_cmd++] =
				    (uint32_t)v;
				MWX_DEV_LOG(sc,
				    "boot-arg mtk_skip: cmd=0x%08x\n",
				    (uint32_t)v);
				if (*end == ',')
					end++;
				p = end;
			}
		}
	}

	if (sc->sc_hwtype == MWX_HW_MT7902) {
		MWX_DEV_LOG(sc, "0012 MCU phase diagnostics enabled=%d\n",
		    sc->sc_mcu_diag != 0);
		if (sc->sc_mcu_diag == 2)
			MWX_DEV_LOG(sc, "0013 MCU phase probe=reg-read addr=0x%08x timeout-snapshots=4\n",
			    MT_HW_CHIPID);
	}

	ic->ic_phytype = IEEE80211_T_OFDM;	/* not only, but not used */
	ic->ic_opmode = IEEE80211_M_STA;	/* default to BSS mode */
	ic->ic_state = IEEE80211_S_INIT;

	/* Set device capabilities. */
	ic->ic_caps =
#if NOTYET
	    IEEE80211_C_QOS | IEEE80211_C_TX_AMPDU | /* A-MPDU */
	    IEEE80211_C_ADDBA_OFFLOAD | /* device sends ADDBA/DELBA frames */
#endif
	    IEEE80211_C_WEP |		/* WEP */
	    IEEE80211_C_RSN |		/* WPA/RSN */
	    IEEE80211_C_SCANALL |	/* device scans all channels at once */
	    IEEE80211_C_SCANALLBAND |	/* device scans all bands at once */
	    IEEE80211_C_MONITOR |	/* monitor mode supported */
#ifndef IEEE80211_STA_ONLY
	    IEEE80211_C_IBSS |		/* IBSS mode supported */
	    IEEE80211_C_HOSTAP |	/* HostAP mode supported */
	    IEEE80211_C_APPMGT |	/* HostAP power management */
#endif
	    IEEE80211_C_SHSLOT |	/* short slot time supported */
	    IEEE80211_C_SHPREAMBLE |	/* short preamble supported */
	    IEEE80211_C_QOS |		/* WMM, required for 11n */
	    IEEE80211_C_AMSDU_IN_AMPDU | /* RX A-MSDU inside A-MPDU */
	    IEEE80211_C_HE |		/* Wi-Fi 6 (802.11ax) HE support */
	    IEEE80211_C_TX_AMPDU;	/* TX A-MPDU, BA set up in firmware */
	    /* IEEE80211_C_MFP; disabled: enables clean WPA2-PSK fallback without PMF mismatch */

	/*
	 * Hardware TX A-MSDU (MT_TXD7_HW_AMSDU), like Linux mt7921 and
	 * pengubow's MT7922 port: the MAC packs several MSDUs of a TID with a
	 * Block Ack agreement into one A-MSDU when the AP allows A-MSDU in
	 * A-MPDU. Fewer, larger frames: more upload.
	 */
	{
		int off = 0;
		sc->sc_tx_amsdu = !PE_parse_boot_argn("-mtknoamsdu", &off,
		    sizeof(off));
		if (sc->sc_tx_amsdu)
			ic->ic_caps |= IEEE80211_C_TX_AMSDU_IN_AMPDU;
	}

	/*
	 * 802.11n. 20/40 MHz must be advertised even when only VHT80 is used:
	 * an AP treats a station without the HT "20/40" bit as 20 MHz-only and
	 * never transmits 80 MHz to it. 40 MHz is only actually used on 5 GHz
	 * (2.4 GHz channels are not marked HT40, so net80211 masks the bit).
	 */
	ic->ic_htcaps = IEEE80211_HTCAP_LDPC |
	    IEEE80211_HTCAP_SGI20 | IEEE80211_HTCAP_SGI40 |
	    IEEE80211_HTCAP_CBW20_40 |
	    (1U << IEEE80211_HTCAP_RXSTBC_SHIFT);	/* RX STBC, 1 stream */
	ic->ic_htcaps |=
	    (IEEE80211_HTCAP_SMPS_DIS << IEEE80211_HTCAP_SMPS_SHIFT);
	ic->ic_htxcaps = 0;
	ic->ic_txbfcaps = 0;
	ic->ic_aselcaps = 0;
	ic->ic_ampdu_params = (IEEE80211_AMPDU_PARAM_SS_4 | 0x3 /* 64k */);

	/*
	 * 802.11ac: 80 MHz, SGI80, RX LDPC, MCS 0-9 on 2 streams. MPDUs are
	 * capped at 3895 bytes and A-MPDUs at 64K (RX buffers are 2 KB clusters).
	 */
	/*
	 * SU/MU beamformee with 4 sounding dimensions (STS 3), like Linux
	 * mt7921 and pengubow's MT7922 port: lets the AP beamform toward us,
	 * worth a few dB (higher MCS) on a weak link. The firmware answers the
	 * sounding (NDPA/NDP) by itself.
	 */
	ic->ic_vhtcaps = IEEE80211_VHTCAP_MAX_MPDU_LENGTH_3895 |
	    IEEE80211_VHTCAP_RXLDPC | IEEE80211_VHTCAP_SHORT_GI_80 |
	    IEEE80211_VHTCAP_RXSTBC_1 |
	    IEEE80211_VHTCAP_SU_BEAMFORMEE_CAPABLE |
	    IEEE80211_VHTCAP_MU_BEAMFORMEE_CAPABLE |
	    (3U << IEEE80211_VHTCAP_BEAMFORMEE_STS_SHIFT) |
	    (3U << IEEE80211_VHTCAP_MAX_A_MPDU_LENGTH_EXPONENT_SHIFT) |
	    IEEE80211_VHTCAP_RX_ANTENNA_PATTERN |
	    IEEE80211_VHTCAP_TX_ANTENNA_PATTERN;

	{
		bool enable_160 = (sc->sc_hwtype == MWX_HW_MT7922);
		int no_160 = 0;
		if (PE_parse_boot_argn("-no160", &no_160, sizeof(no_160)))
			enable_160 = false;

		if (enable_160) {
			ic->ic_vhtcaps |= IEEE80211_VHTCAP_SHORT_GI_160 |
			    IEEE80211_VHTCAP_SUPP_CHAN_WIDTH_160MHZ;
		}
		/* 2 bits per NSS: 2 = MCS 0-9, 3 = not supported */
		ic->ic_vht_rx_mcs_map = 0xfffa;
		ic->ic_vht_tx_mcs_map = 0xfffa;
		ic->ic_vht_rx_highest = 0;
		ic->ic_vht_tx_highest = 0;

		/* 802.11ax Wi-Fi 6 HE capabilities & MCS rates */
		ic->ic_he_mcs_nss_supp.rx_mcs_80 = htole16(0xfffa);
		ic->ic_he_mcs_nss_supp.tx_mcs_80 = htole16(0xfffa);
		if (enable_160) {
			ic->ic_he_cap_elem.phy_cap_info[0] |=
			    IEEE80211_HE_PHY_CAP0_CHANNEL_WIDTH_SET_160MHZ_IN_5G;
			ic->ic_he_mcs_nss_supp.rx_mcs_160 = htole16(0xfffa);
			ic->ic_he_mcs_nss_supp.tx_mcs_160 = htole16(0xfffa);
		} else {
			ic->ic_he_mcs_nss_supp.rx_mcs_160 = htole16(0xffff);
			ic->ic_he_mcs_nss_supp.tx_mcs_160 = htole16(0xffff);
		}
		ic->ic_he_mcs_nss_supp.rx_mcs_80p80 = htole16(0xffff);
		ic->ic_he_mcs_nss_supp.tx_mcs_80p80 = htole16(0xffff);
	}

#if NOTYET
	ic->ic_vhtcaps = IEEE80211_VHTCAP_MAX_MPDU_LENGTH_11454 |
	    (IEEE80211_VHTCAP_MAX_AMPDU_LEN_64K <<
	    IEEE80211_VHTCAP_MAX_AMPDU_LEN_SHIFT) |
	    (IEEE80211_VHTCAP_CHAN_WIDTH_80 <<
	    IEEE80211_VHTCAP_CHAN_WIDTH_SHIFT) | IEEE80211_VHTCAP_SGI80 |
	    IEEE80211_VHTCAP_RX_ANT_PATTERN | IEEE80211_VHTCAP_TX_ANT_PATTERN;
#endif

	/* IBSS channel undefined for now. */
	ic->ic_ibss_chan = &ic->ic_channels[1];

	/* HW supports up to 288 STAs in HostAP and IBSS modes */
	ic->ic_max_aid = min(IEEE80211_AID_MAX, MWX_WTBL_STA - 1);

	ic->ic_max_rssi = 100;	/* rxi_rssi is normalized for ni_rssi. */

	ifp->if_softc = sc;
	ifp->if_flags = IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST;
	ifp->if_ioctl = mwx_ioctl;
	ifp->if_start = mwx_start;
	ifp->if_watchdog = mwx_watchdog;
	memcpy(ifp->if_xname, DEVNAME(sc), IFNAMSIZ);

	if_attach(ifp);
	ieee80211_ifattach(ifp, gMwxHal->mwxController());
	sc->sc_net_attached = true;
	ieee80211_media_init(ifp);
	MWX_DEV_LOG(sc, "attach net80211 attached caps=0x%x max_aid=%u\n",
	    ic->ic_caps, ic->ic_max_aid);

#if NBPFILTER > 0
	mwx_radiotap_attach(sc);
#endif

	ic->ic_node_alloc = mwx_node_alloc;
	ic->ic_newassoc = mwx_newassoc;
#ifndef IEEE80211_STA_ONLY
	ic->ic_node_leave = mwx_node_leave;
#endif
	ic->ic_bgscan_start = mwx_bgscan;
	ic->ic_bgscan_done = mwx_bgscan_done;
	ic->ic_set_key = mwx_set_key;
	ic->ic_ampdu_rx_start = mwx_ampdu_rx_start;
	ic->ic_ampdu_rx_stop = mwx_ampdu_rx_stop;
	ic->ic_ampdu_tx_start = mwx_ampdu_tx_start;
	ic->ic_ampdu_tx_stop = mwx_ampdu_tx_stop;
	ic->ic_delete_key = mwx_delete_key;

	/* Override 802.11 state transition machine. */
	sc->sc_newstate = ic->ic_newstate;
	ic->ic_newstate = mwx_newstate;

	sc->sc_nswq = taskq_create("mwxns", 1, IPL_NET, 0);
	if (sc->sc_nswq == NULL) {
		printf("%s: can't create task queue\n", DEVNAME(sc));
		goto fail;
	}

	task_set(&sc->sc_newstate_task, mwx_newstate_task, sc, "mwx_newstate");
	task_set(&sc->sc_bgscan_done_task, mwx_bgscan_done_task, sc, "mwx_bgscan");
	task_set(&sc->sc_setkey_task, mwx_setkey_task, sc, "mwx_setkey");
	task_set(&sc->sc_reset_task, mwx_reset_task, sc, "mwx_reset");
	task_set(&sc->sc_scan_task, mwx_end_scan_task, sc, "mwx_scan");
	timeout_set(&sc->sc_reset_to, mwx_reset_timeo, sc);

	if (sc->sc_hwtype == MWX_HW_MT7902 && sc->sc_mcu_diag == 6)
		mwx_diag17_init(sc);

	/*
	 * We cannot read the MAC address without loading the
	 * firmware from disk. Postpone until mountroot is done.
	 */
	config_mountroot(self, mwx_attach_hook);

	MWX_DEV_LOG(sc, "attach complete\n");
	return true;

fail:
	/* The HAL caller owns partial-attach cleanup through detach(). */
	return false;
}

int
mwx_activate(struct device *self, int act)
{
	/* XXX TODO */
	return 0;
}

#if 0
/* OpenBSD autoconf metadata is replaced by SimpleMtkWlan's IOKit matching path. */
struct cfdriver mwx_cd = {
	NULL, "mwx", DV_IFNET
};

struct cfattach mwx_ca = {
	sizeof(struct mwx_softc), mwx_match, mwx_attach,
	NULL, mwx_activate
};
#endif

void
mwx_reset(struct mwx_softc *sc)
{
	if (sc->sc_resetting || sc->sc_detaching)
		return;
	sc->sc_resetting = 1;
	mwx_diag17_invalidate(sc);
	task_add(sc->sc_nswq, &sc->sc_reset_task);
}

void
mwx_reset_timeo(void *arg)
{
	mwx_reset((struct mwx_softc *)arg);
}

void
mwx_reset_task(void *arg)
{
	struct mwx_softc *sc = (struct mwx_softc *)arg;
	struct ifnet *ifp = &sc->sc_ic.ic_if;
	int fatal = 0;

	IOLog("SimpleMtkWlan-mwx: reset task begin hard=%d fw_loaded=%d\n",
	    sc->sc_hard_reset, sc->sc_fw_loaded);

	if (ifp->if_flags & IFF_RUNNING)
		mwx_stop(ifp);

	if (sc->sc_hard_reset) {
		/* mwx_init() -> mwx_preinit() does WFSYS reset + firmware load. */
		MWX_DEV_LOG(sc, "hard reset: reloading firmware\n");
		sc->sc_hard_reset = 0;
		sc->sc_fw_loaded = 0;
	}

	if (!fatal && (ifp->if_flags & (IFF_UP | IFF_RUNNING)) == IFF_UP) {
		int rv = mwx_init(ifp);
		MWX_DEV_LOG(sc, "reset done init=%d fw_loaded=%d\n", rv,
		    sc->sc_fw_loaded);
		IOLog("SimpleMtkWlan-mwx: reset task done init=%d fw_loaded=%d\n",
		    rv, sc->sc_fw_loaded);
	}
	sc->sc_resetting = 0;
	sc->sc_coredump_cnt = 0;
}

int
mwx_txwi_alloc(struct mwx_softc *sc, int count)
{
	int error, nsegs, i;
	struct mwx_txwi_desc *q = &sc->sc_txwi;
	bus_size_t size = count * sizeof(*q->mt_desc);
	uint32_t addr;

	MWX_DEV_LOG(sc, "txwi alloc start count=%d size=%zu\n",
	    count, (size_t)size);
	LIST_INIT(&q->mt_freelist);
	q->mt_nfree = 0;
	q->mt_count = count;

	error = bus_dmamap_create(sc->sc_dmat, size, 1, size, 0,
	    BUS_DMA_NOWAIT, &q->mt_map);
	if (error != 0) {
		printf("%s: could not create desc TWXI map\n", DEVNAME(sc));
		goto fail;
	}

	error = bus_dmamem_alloc(sc->sc_dmat, size, PAGE_SIZE, 0, &q->mt_seg,
	    1, &nsegs, BUS_DMA_NOWAIT | BUS_DMA_ZERO);
	if (error != 0) {
		printf("%s: could not allocate TWXI memory\n", DEVNAME(sc));
		goto fail;
	}

	error = bus_dmamem_map(sc->sc_dmat, &q->mt_seg, nsegs, size,
	    (void **)&q->mt_desc, BUS_DMA_NOWAIT);
	if (error != 0) {
		printf("%s: can't map desc DMA memory\n", DEVNAME(sc));
		goto fail;
	}

	error = bus_dmamap_load(sc->sc_dmat, q->mt_map, q->mt_desc,
	    size, NULL, BUS_DMA_NOWAIT);
	if (error != 0) {
		printf("%s: could not load desc DMA map\n", DEVNAME(sc));
		goto fail;
	}

	addr = q->mt_map->dm_segs[0].ds_addr;

	q->mt_data = (struct mwx_txwi *)mallocarray(count, sizeof(*q->mt_data),
	    M_DEVBUF, M_NOWAIT | M_ZERO);
	if (q->mt_data == NULL) {
		printf("%s: could not allocate soft data\n", DEVNAME(sc));
		error = ENOMEM;
		goto fail;
	}

	for (i = 0; i < count; i++) {
		q->mt_data[i].mt_idx = i;
		q->mt_data[i].mt_desc = &q->mt_desc[i];
		q->mt_data[i].mt_addr = addr + i * sizeof(*q->mt_desc);
		error = bus_dmamap_create(sc->sc_dmat, MT_TXD_LEN_MASK,
		    MT_MAX_SCATTER, MT_TXD_LEN_MASK, 0, BUS_DMA_NOWAIT,
		    &q->mt_data[i].mt_map);
		if (error != 0) {
			printf("%s: could not create data DMA map\n",
			    DEVNAME(sc));
			goto fail;
		}
	}

	for (i = count - 1; i >= MT_PACKET_ID_FIRST; i--) {
		LIST_INSERT_HEAD(&q->mt_freelist, &q->mt_data[i], mt_entry);
		q->mt_nfree++;
	}

	MWX_DEV_LOG(sc, "txwi alloc ok count=%d dma=0x%08x\n", count, addr);
	return 0;

fail:
	MWX_DEV_LOG(sc, "txwi alloc failed error=%d\n", error);
	mwx_txwi_free(sc);
	return error;
}

void
mwx_txwi_free(struct mwx_softc *sc)
{
	struct mwx_txwi_desc *q = &sc->sc_txwi;

	if (q->mt_data != NULL) {
		int i;
		for (i = 0; i < q->mt_count; i++) {
			struct mwx_txwi *mt = &q->mt_data[i];
			bus_dmamap_destroy(sc->sc_dmat, mt->mt_map);
			m_freem(mt->mt_mbuf);
			if (i >= MT_PACKET_ID_FIRST)
				LIST_REMOVE(mt, mt_entry);
		}
		free(q->mt_data, M_DEVBUF, q->mt_count * sizeof(*q->mt_data));
	}

	if (q->mt_desc != NULL) {
		bus_dmamap_sync(sc->sc_dmat, q->mt_map, 0,
			q->mt_map->dm_mapsize, BUS_DMASYNC_POSTWRITE);
		bus_dmamap_unload(sc->sc_dmat, q->mt_map);
	}

	/*
	 * XXX TODO this is probably not correct as a check, should use
	 * some state variable bitfield to decide which steps need to be run.
	 */
	if (q->mt_seg.ds_len != 0)
		bus_dmamem_unmap(sc->sc_dmat, (caddr_t)q->mt_desc,
			q->mt_count * sizeof(*q->mt_desc));
	if (q->mt_map != NULL)
		bus_dmamem_free(sc->sc_dmat, &q->mt_seg, 1);

	memset(q, 0, sizeof(*q));
}

struct mwx_txwi *
mwx_txwi_get(struct mwx_softc *sc)
{
	struct mwx_txwi *mt;

	mt = LIST_FIRST(&sc->sc_txwi.mt_freelist);
	if (mt == NULL)
		return NULL;
	LIST_REMOVE(mt, mt_entry);
	sc->sc_txwi.mt_nfree--;
	mt->mt_busy = 1;
	return mt;
}

void
mwx_txwi_put(struct mwx_softc *sc, struct mwx_txwi *mt)
{
	if (mt->mt_busy == 0)
		return;

	if (mt->mt_mbuf != NULL) {
		bus_dmamap_sync(sc->sc_dmat, mt->mt_map, 0,
		    mt->mt_map->dm_mapsize, BUS_DMASYNC_POSTWRITE);
		bus_dmamap_unload(sc->sc_dmat, mt->mt_map);
		m_freem(mt->mt_mbuf);
		mt->mt_mbuf = NULL;
	}

	memset(mt->mt_desc, 0, sizeof(*mt->mt_desc));
#ifdef AIRPORT_WCL
	mwx_diag25_reclaim(sc, mt);
#endif
	mt->mt_busy = 0;

	if (mt->mt_idx < MT_PACKET_ID_FIRST)
		return;
	LIST_INSERT_HEAD(&sc->sc_txwi.mt_freelist, mt, mt_entry);
	sc->sc_txwi.mt_nfree++;
}

int
mwx_txwi_enqueue(struct mwx_softc *sc, struct mwx_txwi *mt, struct mbuf *m)
{
	struct mwx_txwi_desc *q = &sc->sc_txwi;
	struct mt76_txwi *txp = mt->mt_desc;
	struct mt76_connac_txp_ptr *ptr = &txp->ptr[0];
	uint32_t addr;
	uint16_t len;
	int i, nsegs, rv;

	rv = bus_dmamap_load_mbuf(sc->sc_dmat, mt->mt_map, m,
	    BUS_DMA_WRITE | BUS_DMA_NOWAIT);
	if (rv == EFBIG && m_defrag(m, M_DONTWAIT) == 0)
		rv = bus_dmamap_load_mbuf(sc->sc_dmat, mt->mt_map, m,
		    BUS_DMA_WRITE | BUS_DMA_NOWAIT);
	if (rv != 0)
		return rv;

	nsegs = mt->mt_map->dm_nsegs;

	{
		static uint32_t seg_log_count;
		if (seg_log_count < 64) {
			struct mbuf *c;
			int nmb = 0;
			char chain[96];
			size_t off = 0;

			chain[0] = 0;
			for (c = m; c != NULL && off < sizeof(chain) - 12;
			    c = mbuf_next(c), nmb++)
				off += snprintf(chain + off, sizeof(chain) - off,
				    "%zu%s,", mbuf_len(c),
				    (mbuf_flags(c) & MBUF_EXT) ? "e" : "");
			MWX_DEV_LOG(sc,
			    "txseg idx=%u len=%zu nmbuf=%d chain=%s nsegs=%d bounce=%d s0=0x%llx/%llu s1=0x%llx/%llu s2=0x%llx/%llu s3=0x%llx/%llu\n",
			    mt->mt_idx, mbuf_pkthdr_len(m), nmb, chain, nsegs,
			    mt->mt_map->dm_bounce,
			    nsegs > 0 ? (unsigned long long)mt->mt_map->dm_segs[0].ds_addr : 0ULL,
			    nsegs > 0 ? (unsigned long long)mt->mt_map->dm_segs[0].ds_len : 0ULL,
			    nsegs > 1 ? (unsigned long long)mt->mt_map->dm_segs[1].ds_addr : 0ULL,
			    nsegs > 1 ? (unsigned long long)mt->mt_map->dm_segs[1].ds_len : 0ULL,
			    nsegs > 2 ? (unsigned long long)mt->mt_map->dm_segs[2].ds_addr : 0ULL,
			    nsegs > 2 ? (unsigned long long)mt->mt_map->dm_segs[2].ds_len : 0ULL,
			    nsegs > 3 ? (unsigned long long)mt->mt_map->dm_segs[3].ds_addr : 0ULL,
			    nsegs > 3 ? (unsigned long long)mt->mt_map->dm_segs[3].ds_len : 0ULL);
			seg_log_count++;
		}
	}
	if (nsegs > MT_HW_TXP_MAX_BUF_NUM) {
		MWX_DEV_LOG(sc, "txseg idx=%u too many segments %d, dropping\n",
		    mt->mt_idx, nsegs);
		bus_dmamap_unload(sc->sc_dmat, mt->mt_map);
		return EFBIG;
	}

	bus_dmamap_sync(sc->sc_dmat, mt->mt_map, 0, mt->mt_map->dm_mapsize,
	    BUS_DMASYNC_PREWRITE);

	txp->msdu_id[0] = htole16(mt->mt_idx | MT_MSDU_ID_VALID);
	mt->mt_mbuf = m;

	bus_dmamap_sync(sc->sc_dmat, q->mt_map, 0, q->mt_map->dm_mapsize,
	    BUS_DMASYNC_PREWRITE);
	for (i = 0; i < nsegs; i++) {
		KASSERT(mt->mt_map->dm_segs[i].ds_addr <= UINT32_MAX);
		KASSERT(mt->mt_map->dm_segs[i].ds_len <= MT_TXD_LEN_MASK);
		addr = mt->mt_map->dm_segs[i].ds_addr;
		len = mt->mt_map->dm_segs[i].ds_len;

		if (i == nsegs - 1)
			len |= MT_TXD_LEN_LAST;

		if ((i & 1) == 0) {
			ptr->buf0 = htole32(addr);
			ptr->len0 = htole16(len);
		} else {
			ptr->buf1 = htole32(addr);
			ptr->len1 = htole16(len);
			ptr++;
		}
	}
	bus_dmamap_sync(sc->sc_dmat, q->mt_map, 0, q->mt_map->dm_mapsize,
	    BUS_DMASYNC_POSTWRITE);

	return 0;
}

int
mwx_queue_alloc(struct mwx_softc *sc, struct mwx_queue *q, int count,
    uint32_t regbase)
{
	int error, nsegs, i;
	bus_size_t size = count * sizeof(*q->mq_desc);

	MWX_DEV_LOG(sc, "queue alloc start regbase=0x%08x count=%d size=%zu\n",
	    regbase, count, (size_t)size);
	q->mq_regbase = regbase;
	q->mq_count = count;

	error = bus_dmamap_create(sc->sc_dmat, size, 1, size, 0,
	    BUS_DMA_NOWAIT, &q->mq_map);
	if (error != 0) {
		printf("%s: could not create desc DMA map\n", DEVNAME(sc));
		goto fail;
	}

	error = bus_dmamem_alloc(sc->sc_dmat, size, PAGE_SIZE, 0, &q->mq_seg,
	    1, &nsegs, BUS_DMA_NOWAIT | BUS_DMA_ZERO);
	if (error != 0) {
		printf("%s: could not allocate DMA memory\n", DEVNAME(sc));
		goto fail;
	}

	error = bus_dmamem_map(sc->sc_dmat, &q->mq_seg, nsegs, size,
	    (void **)&q->mq_desc, BUS_DMA_NOWAIT);
	if (error != 0) {
		printf("%s: can't map desc DMA memory\n", DEVNAME(sc));
		goto fail;
	}

	error = bus_dmamap_load(sc->sc_dmat, q->mq_map, q->mq_desc,
	    size, NULL, BUS_DMA_NOWAIT);
	if (error != 0) {
		printf("%s: could not load desc DMA map\n", DEVNAME(sc));
		goto fail;
	}

	q->mq_data = (struct mwx_queue_data *)mallocarray(count, sizeof(*q->mq_data),
	    M_DEVBUF, M_NOWAIT | M_ZERO);
	if (q->mq_data == NULL) {
		printf("%s: could not allocate soft data\n", DEVNAME(sc));
		error = ENOMEM;
		goto fail;
	}

	for (i = 0; i < count; i++) {
		error = bus_dmamap_create(sc->sc_dmat, MT_MAX_SIZE,
		    MT_MAX_SCATTER, MT_MAX_SIZE, 0, BUS_DMA_NOWAIT,
		    &q->mq_data[i].md_map);
		if (error != 0) {
			printf("%s: could not create data DMA map\n",
			    DEVNAME(sc));
			goto fail;
		}
	}

	mwx_queue_reset(sc, q);
	MWX_DEV_LOG(sc, "queue alloc ok regbase=0x%08x count=%d dma=0x%llx\n",
	    regbase, count, (unsigned long long)q->mq_map->dm_segs[0].ds_addr);
	return 0;

fail:
	MWX_DEV_LOG(sc, "queue alloc failed regbase=0x%08x error=%d\n",
	    regbase, error);
	mwx_queue_free(sc, q);
	return error;
}

void
mwx_queue_free(struct mwx_softc *sc, struct mwx_queue *q)
{
	if (q->mq_data != NULL) {
		int i;
		for (i = 0; i < q->mq_count; i++) {
			struct mwx_queue_data  *md = &q->mq_data[i];
			bus_dmamap_destroy(sc->sc_dmat, md->md_map);
			m_freem(md->md_mbuf);
		}
		free(q->mq_data, M_DEVBUF, q->mq_count * sizeof(*q->mq_data));
	}

	if (q->mq_desc != NULL) {
		bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0,
			q->mq_map->dm_mapsize, BUS_DMASYNC_POSTWRITE);
		bus_dmamap_unload(sc->sc_dmat, q->mq_map);
	}

	/*
	 * XXX TODO this is probably not correct as a check, should use
	 * some state variable bitfield to decide which steps need to be run.
	 */
	if (q->mq_seg.ds_len != 0)
		bus_dmamem_unmap(sc->sc_dmat, (caddr_t)q->mq_desc,
			q->mq_count * sizeof(*q->mq_desc));
	if (q->mq_map != NULL)
		bus_dmamem_free(sc->sc_dmat, &q->mq_seg, 1);

	memset(q, 0, sizeof(*q));
}

void
mwx_queue_reset(struct mwx_softc *sc, struct mwx_queue *q)
{
	int i;
	uint32_t dmaaddr;
	struct mwx_queue_data *md;

	/* clear descriptors */
	bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0, q->mq_map->dm_mapsize,
	    BUS_DMASYNC_PREWRITE);

	for (i = 0; i < q->mq_count; i++) {
		q->mq_desc[i].buf0 = 0;
		q->mq_desc[i].buf1 = 0;
		q->mq_desc[i].info = 0;
		q->mq_desc[i].ctrl = htole32(MT_DMA_CTL_DMA_DONE);
	}

	bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0, q->mq_map->dm_mapsize,
	    BUS_DMASYNC_POSTWRITE);

	/* reset DMA registers */
	KASSERT(q->mq_map->dm_nsegs == 1);
	KASSERT(q->mq_map->dm_segs[0].ds_addr <= UINT32_MAX);
	dmaaddr	= q->mq_map->dm_segs[0].ds_addr;
	mwx_write(sc, q->mq_regbase + MT_DMA_DESC_BASE, dmaaddr);
	mwx_write(sc, q->mq_regbase + MT_DMA_RING_SIZE, q->mq_count);
	mwx_write(sc, q->mq_regbase + MT_DMA_CPU_IDX, 0);
	mwx_write(sc, q->mq_regbase + MT_DMA_DMA_IDX, 0);
	q->mq_cons = 0;
	q->mq_prod = 0;

	/* free buffers */
	for (i = 0; i < q->mq_count; i++) {
		md = &q->mq_data[i];
		if (md->md_mbuf != NULL) {
			bus_dmamap_sync(sc->sc_dmat, md->md_map, 0,
			    md->md_map->dm_mapsize,
			    BUS_DMASYNC_POSTREAD | BUS_DMASYNC_POSTWRITE);
			bus_dmamap_unload(sc->sc_dmat, md->md_map);
			m_freem(md->md_mbuf);
			md->md_mbuf = NULL;
		}
		if (md->md_txwi != NULL) {
			/* return TXWI (and its frame) owned by this slot */
			mwx_txwi_put(sc, md->md_txwi);
			md->md_txwi = NULL;
		}
	}
}

int
mwx_buf_fill(struct mwx_softc *sc, struct mwx_queue_data *md,
    struct mwx_desc *desc)
{
	struct mbuf *m;
	uint32_t buf0, len0, ctrl;
	int rv;

	m = MCLGETL(NULL, M_DONTWAIT, MT_RX_BUF_SIZE);
	if (m == NULL)
		return (ENOMEM);

	mbuf_setlen(m, MT_RX_BUF_SIZE);
	mbuf_pkthdr_setlen(m, MT_RX_BUF_SIZE);

	rv = bus_dmamap_load_mbuf(sc->sc_dmat, md->md_map, m,
	     BUS_DMA_READ | BUS_DMA_NOWAIT);
	if (rv != 0) {
		printf("%s: could not load data, %d\n", DEVNAME(sc), rv);
		m_freem(m);
		return (rv);
	}

	bus_dmamap_sync(sc->sc_dmat, md->md_map, 0,
	    md->md_map->dm_mapsize, BUS_DMASYNC_PREREAD);

	md->md_mbuf = m;

	KASSERT(md->md_map->dm_nsegs == 1);
	KASSERT(md->md_map->dm_segs[0].ds_addr <= UINT32_MAX);
	buf0 = md->md_map->dm_segs[0].ds_addr;
	len0 = md->md_map->dm_segs[0].ds_len;
	ctrl = MT_DMA_CTL_SD_LEN0(len0);
	ctrl |= MT_DMA_CTL_LAST_SEC0;

	desc->buf0 = htole32(buf0);
	desc->buf1 = 0;
	desc->info = 0;
	desc->ctrl = htole32(ctrl);

	return 0;
}

int
mwx_queue_fill(struct mwx_softc *sc, struct mwx_queue *q)
{
	u_int idx, last;
	int rv;

	last = (q->mq_count + q->mq_cons - 1) % q->mq_count;
	idx = q->mq_prod;

	bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0, q->mq_map->dm_mapsize,
	    BUS_DMASYNC_PREWRITE);

	while (idx != last) {
		rv = mwx_buf_fill(sc, &q->mq_data[idx], &q->mq_desc[idx]);
		if (rv != 0) {
			printf("%s: could not fill data, slot %d err %d\n",
			    DEVNAME(sc), idx, rv);
			return rv;
		}
		idx = (idx + 1) % q->mq_count;
	}

	bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0, q->mq_map->dm_mapsize,
	    BUS_DMASYNC_POSTWRITE);

	q->mq_prod = idx;
	mwx_write(sc, q->mq_regbase + MT_DMA_CPU_IDX, q->mq_prod);

	return 0;
}

int
mwx_dma_alloc(struct mwx_softc *sc)
{
	uint32_t tx_mcu_base;
	int rx_event_n;
	int rv;

	MWX_DEV_LOG(sc, "dma alloc start\n");
	/* TX queues.  MT7902 programs MCU-WM commands into WFDMA TX ring 15
	 * (MT7921/MT7922 use ring 17). */
	tx_mcu_base = sc->sc_hwtype == MWX_HW_MT7902 ?
	    MT7902_TX_MCU_RING_BASE : MT_TX_MCU_RING_BASE;
	if ((rv = mwx_queue_alloc(sc, &sc->sc_txq, MWX_TX_RING_COUNT,
	    MT_TX_DATA_RING_BASE)) != 0)
		return rv;
	if ((rv = mwx_queue_alloc(sc, &sc->sc_txmcuq, 256,
	    tx_mcu_base)) != 0)
		return rv;
	if ((rv = mwx_queue_alloc(sc, &sc->sc_txfwdlq, 16 /* XXX */,
	    MT_TX_FWDL_RING_BASE)) != 0)
		return rv;

	/* RX queues */
	if ((rv = mwx_queue_alloc(sc, &sc->sc_rxq, MWX_RX_RING_COUNT,
	    MT_RX_DATA_RING_BASE)) != 0 ||
	    (rv = mwx_queue_fill(sc, &sc->sc_rxq)) != 0)
		return rv;
	if ((rv = mwx_queue_alloc(sc, &sc->sc_rxmcuq, 256,
	    MT_RX_MCU_RING_BASE)) != 0 ||
	    (rv = mwx_queue_fill(sc, &sc->sc_rxmcuq)) != 0)
		return rv;
	/*
	 * MT7902 has no MCU-WA ring: pre-download AND post-download MCU
	 * events (plus TXS/TX-notify) all arrive on RX ring 0, which is
	 * this queue.  Linux sizes it at 512 entries
	 * (MT7902_RX_MCU_RING_SIZE); sc_rxmcuq above stays unused/inert
	 * on MT7902.
	 */
	rx_event_n = sc->sc_hwtype == MWX_HW_MT7902 ? 512 : 16 /* XXX */;
	if ((rv = mwx_queue_alloc(sc, &sc->sc_rxfwdlq, rx_event_n,
	    MT_RX_FWDL_RING_BASE)) != 0 ||
	    (rv = mwx_queue_fill(sc, &sc->sc_rxfwdlq)) != 0)
		return rv;

	/* enable DMA engine */
	mwx_dma_enable(sc);

	MWX_DEV_LOG(sc, "dma alloc complete\n");
	return 0;
}

int
mwx_dma_reset(struct mwx_softc *sc, int fullreset)
{
	int rv;

	DPRINTF("%s: DMA reset\n", DEVNAME(sc));

#ifdef AIRPORT_WCL
	mwx_diag25_reset(sc, true);
#endif
	if ((rv = mwx_dma_disable(sc, fullreset)) != 0)
		return rv;
	if (fullreset) {
		IOLog("SimpleMtkWlan-mwx: dma full reset: WFSYS reload begin\n");
		if ((rv = mwx_wfsys_reset(sc)) != 0) {
			IOLog("SimpleMtkWlan-mwx: dma full reset: WFSYS reload failed\n");
			return rv;
		}
		IOLog("SimpleMtkWlan-mwx: dma full reset: WFSYS reload done\n");
	}

	/* TX queues */
	mwx_queue_reset(sc, &sc->sc_txq);
	mwx_queue_reset(sc, &sc->sc_txmcuq);
	mwx_queue_reset(sc, &sc->sc_txfwdlq);

	/* RX queues */
	mwx_queue_reset(sc, &sc->sc_rxq);
	mwx_queue_reset(sc, &sc->sc_rxmcuq);
	mwx_queue_reset(sc, &sc->sc_rxfwdlq);

	/* TDOD mt76_tx_status_check */

	/* refill RX queues */
	if ((rv = mwx_queue_fill(sc, &sc->sc_rxq)) != 0 ||
	    (rv = mwx_queue_fill(sc, &sc->sc_rxmcuq)) != 0 ||
	    (rv = mwx_queue_fill(sc, &sc->sc_rxfwdlq)) != 0)
		return rv;

	/* enable DMA engine */
#ifdef AIRPORT_WCL
	mwx_diag25_reset(sc, false);
#endif
	mwx_dma_enable(sc);

	return 0;
}

void
mwx_dma_free(struct mwx_softc *sc)
{
	/* TX queues */
	mwx_queue_free(sc, &sc->sc_txq);
	mwx_queue_free(sc, &sc->sc_txmcuq);
	mwx_queue_free(sc, &sc->sc_txfwdlq);

	/* RX queues */
	mwx_queue_free(sc, &sc->sc_rxq);
	mwx_queue_free(sc, &sc->sc_rxmcuq);
	mwx_queue_free(sc, &sc->sc_rxfwdlq);
}

static inline int
mwx_dma_free_slots(struct mwx_queue *q)
{
	int free = q->mq_count - 1;
	free += q->mq_cons;
	free -= q->mq_prod;
	free %= q->mq_count;
	return free;
}

static void
mwx_mcu_diag_scan_glo(struct mwx_softc *sc, struct mwx_mcu_diag_scan_sample *s)
{
	s->host = __atomic_load_n(&sc->sc_mcu_diag_host_changes, __ATOMIC_RELAXED);
	s->glo_writes = __atomic_load_n(&sc->sc_mcu_diag_glo_writes, __ATOMIC_RELAXED);
	s->sample_time = mach_absolute_time();
	s->glo = mwx_read(sc, MT_WFDMA0_GLO_CFG);
}

static void
mwx_mcu_diag_scan_context(struct mwx_softc *sc, struct mwx_mcu_diag_scan_sample *s)
{
	struct mwx_queue *tx = &sc->sc_txmcuq, *event = &sc->sc_rxfwdlq;

	s->own = mwx_read(sc, MT_CONN_ON_LPCTL);
	s->dummy = mwx_read(sc, MT_WFDMA_DUMMY_CR);
	s->sta = mwx_read(sc, MT_WFDMA0_HOST_INT_STA);
	s->ena = mwx_read(sc, MT_WFDMA0_HOST_INT_ENA);
	s->mask = sc->sc_intr_mask;
	s->tx_cpu = mwx_read(sc, tx->mq_regbase + MT_DMA_CPU_IDX);
	s->tx_dma = mwx_read(sc, tx->mq_regbase + MT_DMA_DMA_IDX);
	s->tx_cons = tx->mq_cons;
	s->event_cpu = mwx_read(sc, event->mq_regbase + MT_DMA_CPU_IDX);
	s->event_dma = mwx_read(sc, event->mq_regbase + MT_DMA_DMA_IDX);
	s->event_cons = event->mq_cons;
	s->events = sc->sc_rx_pkt_event;
}

static void
mwx_mcu_diag_scan_log(struct mwx_softc *sc, const char *phase,
    const struct mwx_mcu_diag_tx *tx, const struct mwx_mcu_diag_scan_sample *s)
{
	const struct mwx_mcu_diag_scan *scan = tx->scan;

	MWX_DEV_LOG(sc,
	    "0016 scan %s fw=%u ticks=%llu source=%s bg=%u scan_seq=%u cmd=0x%08x mcu_seq=%d slot=%d next=%d host=%u glo_writes=%u glo=0x%08x own=0x%08x dummy=0x%08x sta=0x%08x ena=0x%08x mask=0x%08x tx=%u/%u tx_cons=%u event=%u/%u cons=%u events=%u\n",
	    phase, scan->epoch >> 1, (unsigned long long)s->sample_time,
	    scan->join ? "join" : "scan", scan->background, scan->scan_seq,
	    tx->cmd, tx->seq, tx->slot, tx->next, s->host, s->glo_writes,
	    s->glo, s->own, s->dummy, s->sta, s->ena, s->mask,
	    s->tx_cpu, s->tx_dma, s->tx_cons, s->event_cpu, s->event_dma,
	    s->event_cons, s->events);
}

struct mwx_diag17_observation {
	struct mwx_diag17_dma sample, preceding_enabled;
	uint64_t start;
	uint32_t generation;
	bool first_disable;
};

static const char *
mwx_diag17_stage_name(enum mwx_diag17_stage stage)
{
	static const char *const names[] = {
		"bss-result", "setup-end", "scan-deferred", "scan-idle", "async",
		"scan-pre-doorbell", "scan-post-doorbell", "overdue"
	};
	return names[stage];
}

static uint64_t
mwx_diag17_ms(uint64_t sample_time)
{
	uint64_t ns;
	absolutetime_to_nanoseconds(sample_time, &ns);
	return ns / 1000000;
}

/* The diagnostic lock serializes observations with setup and invalidation.
 * Reads of live DMA and interrupt state are sequential. */
static void
mwx_diag17_observe(struct mwx_softc *sc, struct mwx_diag17_observation *obs,
    enum mwx_diag17_stage stage, bool sample_dummy = false, uint16_t target_ms = 0)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	struct mwx_diag17_dma &d = obs->sample;
	const uint32_t enables = MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN;

	obs->generation = diag.generation;
	obs->start = diag.start;
	d.sample_time = mach_absolute_time();
	d.stage = stage;
	d.target_ms = target_ms;
	d.glo = mwx_read(sc, MT_WFDMA0_GLO_CFG);
	d.own = mwx_read(sc, MT_CONN_ON_LPCTL);
	d.host = __atomic_load_n(&sc->sc_mcu_diag_host_changes, __ATOMIC_RELAXED);
	d.writes = __atomic_load_n(&sc->sc_mcu_diag_glo_writes, __ATOMIC_RELAXED);
	if (sample_dummy) {
		d.dummy = mwx_read(sc, MT_WFDMA_DUMMY_CR);
		d.dummy_sampled = true;
	}
	if (!diag.capture_setup || diag.first_disabled.sample_time || d.glo == UINT32_MAX)
		return;
	if ((d.glo & enables) == enables) {
		diag.last_enabled = d;
	} else {
		obs->first_disable = true;
		obs->preceding_enabled = diag.last_enabled;
		diag.first_disabled = d;
	}
}

static const char *
mwx_diag17_dummy_status(const struct mwx_diag17_dma &d)
{
	if (!d.dummy_sampled)
		return "unsampled";
	return d.dummy == UINT32_MAX ? "invalid" : "valid";
}

static void
mwx_diag17_dma_log(struct mwx_softc *sc, const struct mwx_diag17_observation *obs,
    bool timeline)
{
	const struct mwx_diag17_dma &d = obs->sample;
	const struct mwx_diag17_dma &prev = obs->preceding_enabled;
	if (timeline)
		MWX_DEV_LOG(sc,
		    "0017 DMA setup=%u stage=%s ticks=%llu target_ms=%u since_setup_ms=%llu glo=0x%08x own=0x%08x host=%u glo_writes=%u"
		    " dummy=0x%08x dummy_status=%s\n",
		    obs->generation, mwx_diag17_stage_name(d.stage), (unsigned long long)d.sample_time,
		    d.target_ms, (unsigned long long)(obs->start ?
		    mwx_diag17_ms(d.sample_time - obs->start) : 0), d.glo, d.own, d.host, d.writes,
		    d.dummy, mwx_diag17_dummy_status(d));
	if (obs->first_disable)
		MWX_DEV_LOG(sc,
		    "0017 DMA first-disabled setup=%u ticks=%llu stage=%s glo=0x%08x own=0x%08x host=%u glo_writes=%u last_enabled_ticks=%llu stage=%s glo=0x%08x own=0x%08x host=%u glo_writes=%u"
		    " dummy=0x%08x dummy_status=%s last_enabled_dummy=0x%08x last_enabled_dummy_status=%s\n",
		    obs->generation, (unsigned long long)d.sample_time, mwx_diag17_stage_name(d.stage),
		    d.glo, d.own, d.host, d.writes, (unsigned long long)prev.sample_time,
		    prev.sample_time ? mwx_diag17_stage_name(prev.stage) : "none",
		    prev.glo, prev.own, prev.host, prev.writes, d.dummy, mwx_diag17_dummy_status(d),
		    prev.dummy, mwx_diag17_dummy_status(prev));
}

static void
mwx_diag17_read_rings(struct mwx_softc *sc, struct mwx_diag17_rings *rings)
{
	struct mwx_queue *tx = &sc->sc_txmcuq, *event = &sc->sc_rxfwdlq;

	rings->tx_cpu = mwx_read(sc, tx->mq_regbase + MT_DMA_CPU_IDX);
	rings->tx_dma = mwx_read(sc, tx->mq_regbase + MT_DMA_DMA_IDX);
	rings->event_cpu = mwx_read(sc, event->mq_regbase + MT_DMA_CPU_IDX);
	rings->event_dma = mwx_read(sc, event->mq_regbase + MT_DMA_DMA_IDX);
	rings->event_cons = __atomic_load_n(&event->mq_cons, __ATOMIC_RELAXED);
	rings->events = __atomic_load_n(&sc->sc_rx_pkt_event, __ATOMIC_RELAXED);
}

static void
mwx_diag17_scan_log(struct mwx_softc *sc, const char *what,
    const struct mwx_diag17_scan_record *r, const struct mwx_diag17_rings *rings)
{
	MWX_DEV_LOG(sc,
	    "0017 scan %s id=%llu setup=%u fw=%u submit_ticks=%llu end_ticks=%llu state=%u seq=%u mcu_seq=%u browse=%u join=%u bg=%u slot=%u next=%u tx=%u/%u event=%u/%u cons=%u events=%u\n",
	    what, (unsigned long long)r->id, r->generation, r->firmware,
	    (unsigned long long)r->submitted, (unsigned long long)r->finished,
	    r->state, r->seq, r->mcu_seq, r->browse, r->join, r->background, r->slot,
	    r->next, rings->tx_cpu, rings->tx_dma, rings->event_cpu, rings->event_dma,
	    rings->event_cons, rings->events);
}

/* Every scheduled or executing invocation carries one inflight reference.
 * Replacement keeps that reference; cancellation or the callback drops it. */
static void
mwx_diag17_arm(struct mwx_diag17 &diag)
{
	uint64_t deadline = 0;
	if (diag.active && diag.capture_setup && diag.sample < nitems(diag.offsets))
		deadline = diag.start + diag.offsets[diag.sample];
	if (diag.bss_pending && !diag.bss.sampled &&
	    (deadline == 0 || diag.bss.deadline < deadline))
		deadline = diag.bss.deadline;
	if (diag.active && !diag.overdue) {
		for (const auto &r : diag.history) {
			if (r.id && r.state == MWX_DIAG17_PENDING &&
			    (deadline == 0 || r.deadline < deadline))
				deadline = r.deadline;
		}
	}
	if (deadline) {
		if (!thread_call_enter_delayed(diag.call, deadline))
			diag.inflight++;
	} else if (thread_call_cancel(diag.call)) {
		diag.inflight--;
	}
}

/* Also used by the IRQ fast path to avoid locking outside a BSS wait. */
static void
mwx_diag21_set_pending(struct mwx_diag17 &diag, bool pending)
{
	__atomic_store_n(&diag.bss_pending, pending, __ATOMIC_RELAXED);
}

static uint32_t
mwx_diag21_firmware(struct mwx_softc *sc)
{
	return __atomic_load_n(&sc->sc_mcu_diag_scan_epoch, __ATOMIC_RELAXED) >> 1;
}

static void
mwx_diag21_fw_advance(struct mwx_softc *sc)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	if (diag.lock != NULL)
		IOSimpleLockLock(diag.lock);
	uint32_t epoch = __atomic_load_n(&sc->sc_mcu_diag_scan_epoch, __ATOMIC_RELAXED);
	__atomic_store_n(&sc->sc_mcu_diag_scan_epoch, (epoch & ~1U) + 2U,
	    __ATOMIC_RELAXED);
	if (diag.lock != NULL) {
		bool was_pending = diag.bss_pending;
		mwx_diag21_set_pending(diag, false);
		diag.bss = {};
		if (was_pending)
			mwx_diag17_arm(diag);
		IOSimpleLockUnlock(diag.lock);
	}
}

static void
mwx_diag17_retire(struct mwx_diag17 &diag, struct mwx_diag17_scan_record &r)
{
	r.state = MWX_DIAG17_CANCELED;
	r.finished = mach_absolute_time();
	diag.retired_firmware[r.seq] = r.firmware;
}

static uint32_t
mwx_diag17_invalidate(struct mwx_softc *sc, bool detaching)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	if (diag.lock == NULL)
		return 0;
	IOSimpleLockLock(diag.lock);
	diag.detaching |= detaching;
	diag.active = false;
	mwx_diag21_set_pending(diag, false);
	diag.bss = {};
	diag.start = 0;
	diag.sample = diag.idle_samples = 0;
	diag.saw_deferred = false;
	diag.last_enabled = diag.first_disabled = {};
	diag.capture_setup = diag.setups < mwx_diag17_setup_limit;
	for (auto &r : diag.history) {
		if (r.id && r.state == MWX_DIAG17_PENDING)
			mwx_diag17_retire(diag, r);
	}
	uint32_t next = ++diag.generation;
	mwx_diag17_arm(diag);
	IOSimpleLockUnlock(diag.lock);
	return next;
}

static void
mwx_diag17_checkpoint(struct mwx_softc *sc, enum mwx_diag17_stage stage,
    uint32_t generation)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	struct mwx_diag17_observation obs = {};
	if (diag.lock == NULL)
		return;
	IOSimpleLockLock(diag.lock);
	if (!diag.detaching && (generation ? generation == diag.generation : diag.active)) {
		if (stage == MWX_DIAG17_BSS_RESULT && diag.capture_setup)
			diag.setups++;
		if (stage == MWX_DIAG17_SETUP_END && generation) {
			diag.active = true;
			diag.start = mach_absolute_time();
		}
		bool record = diag.capture_setup;
		if (stage == MWX_DIAG17_SCAN_DEFERRED) {
			record &= !diag.saw_deferred;
			diag.saw_deferred = true;
		} else if (stage == MWX_DIAG17_SCAN_IDLE) {
			record &= diag.idle_samples < 2;
			if (record)
				diag.idle_samples++;
		}
		if (record)
			mwx_diag17_observe(sc, &obs, stage, true);
		if (stage == MWX_DIAG17_SETUP_END)
			mwx_diag17_arm(diag);
	}
	IOSimpleLockUnlock(diag.lock);
	if (obs.sample.sample_time)
		mwx_diag17_dma_log(sc, &obs, true);
}

struct mwx_diag17_overdue {
	uint64_t id, sample_time, elapsed_ms;
	unsigned count;
	uint32_t sta, ena, mask, mcu, ctrl, buf0, buf1, info, cons_after;
	bool desc_valid;
	struct mwx_diag17_observation dma;
	struct mwx_diag17_rings rings;
	struct mwx_diag17_scan_record history[mwx_diag17_history_size];
};

static void
mwx_diag17_snapshot(struct mwx_softc *sc, const struct mwx_diag17_scan_record &scan,
    struct mwx_diag17_overdue *snap)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	struct mwx_queue &event = sc->sc_rxfwdlq;
	snap->id = scan.id;
	snap->sample_time = mach_absolute_time();
	snap->elapsed_ms = mwx_diag17_ms(snap->sample_time - scan.submitted);
	mwx_diag17_observe(sc, &snap->dma, MWX_DIAG17_OVERDUE);
	snap->sta = mwx_read(sc, MT_WFDMA0_HOST_INT_STA);
	snap->ena = mwx_read(sc, MT_WFDMA0_HOST_INT_ENA);
	snap->mask = __atomic_load_n(&sc->sc_intr_mask, __ATOMIC_RELAXED);
	snap->mcu = mwx_read(sc, MT_MCU_CMD);
	mwx_diag17_read_rings(sc, &snap->rings);
	uint32_t cons = snap->rings.event_cons;
	if (event.mq_desc && cons < event.mq_count) {
		const volatile struct mwx_desc *desc = &event.mq_desc[cons];
		snap->desc_valid = true;
		snap->ctrl = le32toh(desc->ctrl);
		snap->buf0 = le32toh(desc->buf0);
		snap->buf1 = le32toh(desc->buf1);
		snap->info = le32toh(desc->info);
	}
	snap->cons_after = __atomic_load_n(&event.mq_cons, __ATOMIC_RELAXED);
	for (unsigned i = 0; i < nitems(diag.history); i++) {
		const auto &r = diag.history[(diag.serial + i) % nitems(diag.history)];
		if (r.id)
			snap->history[snap->count++] = r;
	}
}

static void
mwx_diag17_overdue_log(struct mwx_softc *sc, const struct mwx_diag17_overdue *snap)
{
	const auto &d = snap->dma.sample;
	const auto &q = snap->rings;
	MWX_DEV_LOG(sc,
	    "0017 overdue id=%llu setup=%u ticks=%llu elapsed_ms=%llu glo_ticks=%llu glo=0x%08x own=0x%08x host=%u glo_writes=%u int_sta=0x%08x int_ena=0x%08x int_mask=0x%08x mcu=0x%08x tx=%u/%u event=%u/%u cons=%u events=%u desc_valid=%u ctrl=0x%08x done=%u cons_after=%u\n",
	    (unsigned long long)snap->id, snap->dma.generation,
	    (unsigned long long)snap->sample_time, (unsigned long long)snap->elapsed_ms,
	    (unsigned long long)d.sample_time,
	    d.glo, d.own, d.host, d.writes, snap->sta, snap->ena, snap->mask, snap->mcu,
	    q.tx_cpu, q.tx_dma, q.event_cpu, q.event_dma, q.event_cons, q.events,
	    snap->desc_valid, snap->ctrl, !!(snap->ctrl & MT_DMA_CTL_DMA_DONE), snap->cons_after);
	if (snap->desc_valid)
		MWX_DEV_LOG(sc,
		    "0017 overdue event-desc id=%llu cons=%u buf0=0x%08x buf1=0x%08x info=0x%08x\n",
		    (unsigned long long)snap->id, q.event_cons, snap->buf0, snap->buf1, snap->info);
	mwx_diag17_dma_log(sc, &snap->dma, false);
	for (unsigned i = 0; i < snap->count; i++) {
		const auto &r = snap->history[i];
		mwx_diag17_scan_log(sc, "history-submit", &r, &r.tx);
		if (r.state == MWX_DIAG17_DONE)
			mwx_diag17_scan_log(sc, "history-done", &r, &r.done);
	}
}

static bool
mwx_diag21_live(struct mwx_softc *sc, const struct mwx_diag21_request &req,
    unsigned seq)
{
	const struct mwx_diag17 &diag = sc->sc_diag17;

	return !diag.detaching && !sc->sc_suspended && req.setup != 0 &&
	    req.setup == diag.generation && req.firmware == mwx_diag21_firmware(sc) &&
	    seq != 0 && seq < nitems(diag.bss_tickets) &&
	    req.ticket != 0 && req.ticket == diag.bss_tickets[seq];
}

static void
mwx_diag21_reserve(struct mwx_softc *sc, unsigned seq, struct mwx_diag21_request *req)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	if (diag.lock == NULL)
		return;
	IOSimpleLockLock(diag.lock);
	/* The four-bit wire sequence is reusable even for a skipped command. */
	if (diag.bss.submitted && diag.bss.seq == seq) {
		mwx_diag21_set_pending(diag, false);
		diag.bss = {};
		mwx_diag17_arm(diag);
	}
	uint64_t ticket = ++diag.bss_serial;
	diag.bss_tickets[seq] = ticket;
	if (req != NULL) {
		req->ticket = ticket;
		req->firmware = mwx_diag21_firmware(sc);
	}
	IOSimpleLockUnlock(diag.lock);
}

/* Serialize publication with dispatch, including a reply on another CPU
 * immediately after the existing doorbell. Exactly one doorbell is written. */
static void
mwx_diag21_submit(struct mwx_softc *sc, struct mwx_queue *q,
    const struct mwx_mcu_diag_tx &tx)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	IOSimpleLockLock(diag.lock);
	if (!mwx_diag21_live(sc, *tx.bss, tx.seq) ||
	    diag.bss.request.setup == tx.bss->setup || diag.bss_submissions >= mwx_diag21_limit) {
		IOSimpleLockUnlock(diag.lock);
		mwx_write(sc, q->mq_regbase + MT_DMA_CPU_IDX, q->mq_prod);
		return;
	}
	struct mwx_diag21_bss &r = diag.bss;
	r = {};
	r.request = *tx.bss;
	r.seq = tx.seq;
	r.slot = tx.slot;
	r.next = tx.next;
	mwx_diag21_set_pending(diag, true);
	mwx_write(sc, q->mq_regbase + MT_DMA_CPU_IDX, q->mq_prod);
	r.submitted = mach_absolute_time();
	r.deadline = r.submitted + diag.bss_ticks;
	diag.bss_submissions++;
	mwx_diag17_arm(diag);
	IOSimpleLockUnlock(diag.lock);
}

static void
mwx_diag21_irq_enter(struct mwx_softc *sc, const struct mwx_diag21_irq &irq)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	if (!irq.sample_time || !__atomic_load_n(&diag.bss_pending, __ATOMIC_RELAXED))
		return;
	IOSimpleLockLock(diag.lock);
	struct mwx_diag21_bss &r = diag.bss;
	if (diag.bss_pending && irq.sample_time >= r.submitted &&
	    mwx_diag21_live(sc, r.request, r.seq)) {
		if (r.irq_entries++ == 0)
			r.first_irq = irq;
		r.last_irq = irq;
		if (irq.status != UINT32_MAX &&
		    (irq.status & (MT_INT_RX_DONE_WM | MT_INT_RX_DONE_WM2)))
			r.irq_event_entries++;
	}
	IOSimpleLockUnlock(diag.lock);
}

static bool
mwx_diag21_unsolicited(const struct mwx_diag21_event &event)
{
	return event.seq == 0 || (event.option & MCU_UNI_CMD_UNSOLICITED_EVENT) ||
	    event.ext_eid == MCU_EXT_EVENT_RATE_REPORT ||
	    event.eid == MCU_EVENT_SCHED_SCAN_DONE || event.eid == MCU_EVENT_SCAN_DONE ||
	    event.eid == MCU_EVENT_COREDUMP || event.eid == MCU_EVENT_LP_INFO ||
	    event.eid == MCU_EVENT_TX_DONE;
}

static void
mwx_diag21_rx_unsolicited(struct mwx_softc *sc, struct mwx_diag21_event event)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	if (!__atomic_load_n(&diag.bss_pending, __ATOMIC_RELAXED) ||
	    !mwx_diag21_unsolicited(event))
		return;
	event.sample_time = mach_absolute_time();
	IOSimpleLockLock(diag.lock);
	struct mwx_diag21_bss &r = diag.bss;
	if (diag.bss_pending && event.sample_time >= r.submitted &&
	    mwx_diag21_live(sc, r.request, r.seq)) {
		r.unsolicited++;
		r.last_unsolicited = event;
	}
	IOSimpleLockUnlock(diag.lock);
}

static void
mwx_diag21_dispatch(struct mwx_softc *sc, struct mwx_diag21_event event,
    uint32_t cmd, uint8_t cid, uint32_t status, const struct mwx_diag21_irq &irq,
    bool shared_ring)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	if (!__atomic_load_n(&diag.bss_pending, __ATOMIC_RELAXED) ||
	    cmd != MCU_UNI_CMD_BSS_INFO_UPDATE)
		return;
	event.sample_time = mach_absolute_time();
	IOSimpleLockLock(diag.lock);
	struct mwx_diag21_bss &r = diag.bss;
	if (diag.bss_pending && event.seq == r.seq && event.sample_time >= r.submitted &&
	    mwx_diag21_live(sc, r.request, r.seq)) {
		r.dispatch = event.sample_time;
		r.reply = event;
		r.reply_irq = irq;
		r.status = status;
		r.cid = cid;
		r.shared_ring = shared_ring;
		r.matched = shared_ring && !mwx_diag21_unsolicited(event) &&
		    event.eid == MCU_UNI_EVENT_RESULT && cid == (cmd & MCU_CMD_FIELD_ID_MASK);
		/* The existing dispatcher is about to complete this wait slot. */
		mwx_diag21_set_pending(diag, false);
	}
	IOSimpleLockUnlock(diag.lock);
}

struct mwx_diag21_observation {
	struct mwx_diag21_bss bss;
	struct mwx_diag17_rings rings;
	uint32_t sta, ena, mask, glo, tx_cons, cons_after, next_desc, ctrl, next_ctrl;
	bool desc_valid;
};

static void
mwx_diag21_take(struct mwx_softc *sc, uint64_t now, struct mwx_diag21_observation &obs)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	struct mwx_diag21_bss &r = diag.bss;
	if (!diag.bss_pending || r.sampled || now < r.deadline)
		return;
	if (!mwx_diag21_live(sc, r.request, r.seq)) {
		mwx_diag21_set_pending(diag, false);
		return;
	}

	/* Sequential MMIO and coherent descriptor-control reads only. The
	 * adjacent host consumer reads expose concurrent draining/refilling. */
	r.sampled = mach_absolute_time();
	obs.bss = r;
	obs.sta = mwx_read(sc, MT_WFDMA0_HOST_INT_STA);
	obs.ena = mwx_read(sc, MT_WFDMA0_HOST_INT_ENA);
	obs.mask = __atomic_load_n(&sc->sc_intr_mask, __ATOMIC_RELAXED);
	obs.glo = mwx_read(sc, MT_WFDMA0_GLO_CFG);
	mwx_diag17_read_rings(sc, &obs.rings);
	obs.tx_cons = __atomic_load_n(&sc->sc_txmcuq.mq_cons, __ATOMIC_RELAXED);
	const struct mwx_queue &q = sc->sc_rxfwdlq;
	unsigned cons = obs.rings.event_cons;
	if (q.mq_desc != NULL && cons < q.mq_count) {
		const volatile struct mwx_desc *desc = q.mq_desc;
		obs.desc_valid = true;
		obs.next_desc = (cons + 1) % q.mq_count;
		obs.ctrl = le32toh(desc[cons].ctrl);
		obs.next_ctrl = le32toh(desc[obs.next_desc].ctrl);
	}
	obs.cons_after = __atomic_load_n(&q.mq_cons, __ATOMIC_RELAXED);
}

static unsigned long long
mwx_diag21_elapsed_us(uint64_t submitted, uint64_t observed)
{
	uint64_t ns = 0;
	if (observed >= submitted)
		absolutetime_to_nanoseconds(observed - submitted, &ns);
	return ns / 1000;
}

static void
mwx_diag21_sample_log(struct mwx_softc *sc, const struct mwx_diag21_observation &obs)
{
	const auto &r = obs.bss;
	const auto &q = obs.rings;
	MWX_DEV_LOG(sc,
	    "0021 BSS sample setup=%u fw=%u seq=%u id=%llu submit_ticks=%llu ticks=%llu target_ms=%u elapsed_us=%llu slot=%u next=%u tx=%u/%u tx_cons=%u event=%u/%u cons=%u cons_after=%u events=%u sta=0x%08x ena=0x%08x mask=0x%08x glo=0x%08x\n",
	    r.request.setup, r.request.firmware, r.seq, (unsigned long long)r.request.ticket,
	    (unsigned long long)r.submitted, (unsigned long long)r.sampled,
	    mwx_diag21_target_ms, mwx_diag21_elapsed_us(r.submitted, r.sampled),
	    r.slot, r.next, q.tx_cpu, q.tx_dma, obs.tx_cons, q.event_cpu, q.event_dma,
	    q.event_cons, obs.cons_after, q.events, obs.sta, obs.ena, obs.mask, obs.glo);
	MWX_DEV_LOG(sc,
	    "0021 BSS sample detail id=%llu desc_valid=%u cons=%u ctrl=0x%08x done=%u next_desc=%u next_ctrl=0x%08x next_done=%u irq_entries=%u event_irq_entries=%u first_irq_ticks=%llu first_irq_sta=0x%08x last_irq_ticks=%llu last_irq_sta=0x%08x unsolicited=%u\n",
	    (unsigned long long)r.request.ticket, obs.desc_valid, q.event_cons,
	    obs.ctrl, !!(obs.ctrl & MT_DMA_CTL_DMA_DONE), obs.next_desc,
	    obs.next_ctrl, !!(obs.next_ctrl & MT_DMA_CTL_DMA_DONE),
	    r.irq_entries, r.irq_event_entries, (unsigned long long)r.first_irq.sample_time,
	    r.first_irq.status, (unsigned long long)r.last_irq.sample_time, r.last_irq.status,
	    r.unsolicited);
}

static void
mwx_diag21_finish(struct mwx_softc *sc, const struct mwx_diag21_request &req,
    unsigned seq, int rv)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	if (!req.ticket)
		return;
	struct mwx_diag21_bss r = {};
	IOSimpleLockLock(diag.lock);
	if (diag.bss.request.ticket == req.ticket && mwx_diag21_live(sc, req, seq)) {
		mwx_diag21_set_pending(diag, false);
		r = diag.bss;
		mwx_diag17_arm(diag);
	}
	IOSimpleLockUnlock(diag.lock);
	if (!r.submitted)
		return;
	MWX_DEV_LOG(sc,
	    "0021 BSS result setup=%u fw=%u seq=%u id=%llu submit_ticks=%llu sample_ticks=%llu dispatch_ticks=%llu dispatch_us=%llu rv=%d matched=%u shared_ring=%u eid=0x%02x cid=0x%02x option=0x%02x status=0x%08x dispatch_irq_ticks=%llu dispatch_irq_sta=0x%08x dispatch_irq_cause=0x%08x\n",
	    req.setup, req.firmware, seq, (unsigned long long)req.ticket,
	    (unsigned long long)r.submitted, (unsigned long long)r.sampled,
	    (unsigned long long)r.dispatch, mwx_diag21_elapsed_us(r.submitted, r.dispatch),
	    rv, r.matched, r.shared_ring, r.reply.eid, r.cid, r.reply.option, r.status,
	    (unsigned long long)r.reply_irq.sample_time, r.reply_irq.status, r.reply_irq.cause);
	MWX_DEV_LOG(sc,
	    "0021 BSS result detail id=%llu irq_entries=%u event_irq_entries=%u first_irq_ticks=%llu first_irq_sta=0x%08x last_irq_ticks=%llu last_irq_sta=0x%08x unsolicited=%u unsol_ticks=%llu unsol_eid=0x%02x unsol_ext=0x%02x unsol_seq=%u unsol_option=0x%02x\n",
	    (unsigned long long)req.ticket, r.irq_entries, r.irq_event_entries,
	    (unsigned long long)r.first_irq.sample_time, r.first_irq.status,
	    (unsigned long long)r.last_irq.sample_time, r.last_irq.status, r.unsolicited,
	    (unsigned long long)r.last_unsolicited.sample_time, r.last_unsolicited.eid,
	    r.last_unsolicited.ext_eid, r.last_unsolicited.seq, r.last_unsolicited.option);
}

static void
mwx_diag17_tick(thread_call_param_t arg, thread_call_param_t)
{
	struct mwx_softc *sc = (struct mwx_softc *)arg;
	struct mwx_diag17 &diag = sc->sc_diag17;
	struct mwx_diag17_observation obs = {};
	struct mwx_diag17_overdue snap = {};
	struct mwx_diag21_observation bss = {};
	IOSimpleLockLock(diag.lock);
	uint64_t now = mach_absolute_time();
	mwx_diag21_take(sc, now, bss);
	if (diag.active) {
		unsigned due = diag.sample;
		while (due < nitems(diag.offsets) && diag.start + diag.offsets[due] <= now)
			due++;
		/* Coalesce targets missed by a delayed callback. */
		if (diag.capture_setup && due != diag.sample) {
			diag.sample = due;
			mwx_diag17_observe(sc, &obs, MWX_DIAG17_ASYNC, true,
			    mwx_diag17_targets_ms[due - 1]);
		}
		if (!diag.overdue) {
			const struct mwx_diag17_scan_record *oldest = NULL;
			for (const auto &r : diag.history) {
				if (r.id && r.state == MWX_DIAG17_PENDING && r.deadline <= now &&
				    (oldest == NULL || r.deadline < oldest->deadline))
					oldest = &r;
			}
			if (oldest != NULL) {
				diag.overdue = true;
				mwx_diag17_snapshot(sc, *oldest, &snap);
			}
		}
	}
	mwx_diag17_arm(diag);
	IOSimpleLockUnlock(diag.lock);
	if (obs.sample.sample_time)
		mwx_diag17_dma_log(sc, &obs, true);
	if (snap.id)
		mwx_diag17_overdue_log(sc, &snap);
	if (bss.bss.sampled)
		mwx_diag21_sample_log(sc, bss);
	IOSimpleLockLock(diag.lock);
	diag.inflight--;
	IOSimpleLockUnlock(diag.lock);
}

static void
mwx_diag17_init(struct mwx_softc *sc)
{
	struct mwx_diag17 &diag = sc->sc_diag17;

	diag.lock = IOSimpleLockAlloc();
	if (diag.lock)
		diag.call = thread_call_allocate_with_options(mwx_diag17_tick, sc,
		    THREAD_CALL_PRIORITY_KERNEL, THREAD_CALL_OPTIONS_ONCE);
	if (diag.call == NULL) {
		if (diag.lock) {
			IOSimpleLockFree(diag.lock);
			diag.lock = NULL;
		}
		MWX_DEV_LOG(sc, "0017 diagnostics unavailable: timer allocation failed\n");
		return;
	}
	for (unsigned i = 0; i < nitems(diag.offsets); i++)
		clock_interval_to_absolutetime_interval(mwx_diag17_targets_ms[i], NSEC_PER_MSEC,
		    &diag.offsets[i]);
	clock_interval_to_absolutetime_interval(mwx_diag17_fg_ms, NSEC_PER_MSEC, &diag.fg_ticks);
	clock_interval_to_absolutetime_interval(mwx_diag17_bg_ms, NSEC_PER_MSEC, &diag.bg_ticks);
	clock_interval_to_absolutetime_interval(mwx_diag21_target_ms, NSEC_PER_MSEC, &diag.bss_ticks);
	MWX_DEV_LOG(sc, "0017 diagnostics ready foreground_ms=%u background_ms=%u history=%u\n",
	    mwx_diag17_fg_ms, mwx_diag17_bg_ms, mwx_diag17_history_size);
	MWX_DEV_LOG(sc, "0021 BSS observation ready target_ms=%u limit=%u\n",
	    mwx_diag21_target_ms, mwx_diag21_limit);
}

/* Detach has stopped timer producers and quiesced the IRQ and task queues. */
static void
mwx_diag17_fini(struct mwx_softc *sc)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	if (diag.lock == NULL)
		return;
	for (;;) {
		IOSimpleLockLock(diag.lock);
		bool idle = diag.inflight == 0;
		IOSimpleLockUnlock(diag.lock);
		if (idle)
			break;
		IOSleep(1);
	}
	thread_call_free(diag.call);
	IOSimpleLockFree(diag.lock);
	diag.lock = NULL;
}

static uint32_t
mwx_diag17_scan_generation(struct mwx_softc *sc)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	if (diag.lock == NULL)
		return 0;
	IOSimpleLockLock(diag.lock);
	uint32_t generation = diag.active ? diag.generation : 0;
	IOSimpleLockUnlock(diag.lock);
	return generation;
}

static void
mwx_diag17_scan_submit(struct mwx_softc *sc, struct mwx_queue *q,
    struct mwx_mcu_diag_tx *trace, struct mwx_mcu_diag_scan_sample *pre,
    struct mwx_mcu_diag_scan_sample *post)
{
	const auto &scan = *trace->scan;
	struct mwx_diag17 &diag = sc->sc_diag17;
	struct mwx_diag17_observation before = {}, after = {};
	struct mwx_diag17_scan_record submitted = {};

	IOSimpleLockLock(diag.lock);
	bool track = diag.active && scan.generation == diag.generation;
	if (track)
		mwx_diag17_observe(sc, &before, MWX_DIAG17_SCAN_PRE);
	if (pre != NULL)
		mwx_mcu_diag_scan_glo(sc, pre);
	uint64_t sample_time = mach_absolute_time();
	mwx_write(sc, q->mq_regbase + MT_DMA_CPU_IDX, q->mq_prod);
	if (post != NULL)
		mwx_mcu_diag_scan_glo(sc, post);
	if (track && diag.capture_setup && !diag.first_disabled.sample_time)
		mwx_diag17_observe(sc, &after, MWX_DIAG17_SCAN_POST);
	if (post != NULL)
		mwx_mcu_diag_scan_context(sc, post);
	if (track) {
		struct mwx_diag17_scan_record &r = diag.history[diag.serial % nitems(diag.history)];
		if (r.id && r.state == MWX_DIAG17_PENDING)
			mwx_diag17_retire(diag, r);
		r = {};
		r.id = ++diag.serial;
		r.submitted = sample_time;
		r.deadline = sample_time + (scan.background ? diag.bg_ticks : diag.fg_ticks);
		r.generation = scan.generation;
		r.firmware = scan.epoch >> 1;
		r.slot = trace->slot;
		r.next = trace->next;
		r.seq = scan.scan_seq;
		r.mcu_seq = trace->seq;
		r.browse = scan.browse;
		r.join = scan.join;
		r.background = scan.background;
		mwx_diag17_read_rings(sc, &r.tx);
		submitted = r;
		mwx_diag17_arm(diag);
	}
	IOSimpleLockUnlock(diag.lock);
	bool log = submitted.id && submitted.id <= mwx_diag17_history_size;
	if (log)
		mwx_diag17_scan_log(sc, "submit", &submitted, &submitted.tx);
	if (log || before.first_disable)
		mwx_diag17_dma_log(sc, &before, log);
	if (after.first_disable)
		mwx_diag17_dma_log(sc, &after, false);
}

static struct mwx_diag17_scan_record *
mwx_diag17_pending(struct mwx_diag17 &diag, uint8_t seq)
{
	for (auto &r : diag.history) {
		if (r.id && r.state == MWX_DIAG17_PENDING && r.seq == seq)
			return &r;
	}
	return NULL;
}

static void
mwx_diag17_scan_done(struct mwx_softc *sc, uint8_t seq)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	struct mwx_diag17_scan_record done = {};
	bool ambiguous = false;
	uint64_t sample_time;
	if (diag.lock == NULL || seq >= nitems(diag.retired_firmware))
		return;
	sample_time = mach_absolute_time();
	IOSimpleLockLock(diag.lock);
	auto *r = mwx_diag17_pending(diag, seq);
	uint32_t fw = __atomic_load_n(&sc->sc_mcu_diag_scan_epoch, __ATOMIC_RELAXED) >> 1;
	if (fw && diag.retired_firmware[seq] == fw) {
		/* Firmware supplies only seq, so a late canceled/wrapped event
		 * cannot safely complete the newer submission. */
		diag.retired_firmware[seq] = 0;
		ambiguous = r != NULL;
	} else if (r != NULL && sample_time >= r->submitted) {
		r->state = MWX_DIAG17_DONE;
		r->finished = sample_time;
		mwx_diag17_read_rings(sc, &r->done);
		done = *r;
		mwx_diag17_arm(diag);
	}
	IOSimpleLockUnlock(diag.lock);
	if (done.id && done.id <= mwx_diag17_history_size)
		mwx_diag17_scan_log(sc, "done", &done, &done.done);
	if (ambiguous)
		MWX_DEV_LOG(sc, "0017 scan ambiguous completion fw=%u seq=%u ticks=%llu\n",
		    fw, seq, (unsigned long long)sample_time);
}

static uint64_t
mwx_diag17_cancel_id(struct mwx_softc *sc, uint8_t seq)
{
	struct mwx_diag17 &diag = sc->sc_diag17;
	if (diag.lock == NULL)
		return 0;
	IOSimpleLockLock(diag.lock);
	auto *r = mwx_diag17_pending(diag, seq);
	uint64_t id = r != NULL ? r->id : 0;
	IOSimpleLockUnlock(diag.lock);
	return id;
}

static void
mwx_diag17_cancel(struct mwx_softc *sc, uint64_t id)
{
	if (id == 0)
		return;
	struct mwx_diag17 &diag = sc->sc_diag17;
	struct mwx_diag17_scan_record canceled = {};
	IOSimpleLockLock(diag.lock);
	auto &r = diag.history[(id - 1) % nitems(diag.history)];
	if (r.id == id && r.state == MWX_DIAG17_PENDING) {
		mwx_diag17_retire(diag, r);
		canceled = r;
		mwx_diag17_arm(diag);
	}
	IOSimpleLockUnlock(diag.lock);
	if (canceled.id && canceled.id <= mwx_diag17_history_size)
		mwx_diag17_scan_log(sc, "cancel", &canceled, &canceled.tx);
}

int
mwx_dma_tx_enqueue(struct mwx_softc *sc, struct mwx_queue *q, struct mbuf *m,
    struct mwx_mcu_diag_tx *trace)
{
	struct mwx_queue_data *md;
	struct mwx_desc *desc;
	struct mwx_mcu_diag_scan_sample pre, post;
	bool capture_scan = false;
	int i, nsegs, idx, rv;

	idx = q->mq_prod;
	if (trace != NULL)
		trace->slot = idx;
	md = &q->mq_data[idx];
	desc = &q->mq_desc[idx];

	rv = bus_dmamap_load_mbuf(sc->sc_dmat, md->md_map, m,
	    BUS_DMA_WRITE | BUS_DMA_NOWAIT);
	if (rv == EFBIG && m_defrag(m, M_DONTWAIT) == 0)
		rv = bus_dmamap_load_mbuf(sc->sc_dmat, md->md_map, m,
		    BUS_DMA_WRITE | BUS_DMA_NOWAIT);
	if (rv != 0)
		return rv;

	nsegs = md->md_map->dm_nsegs;

	/* check if there is enough space */
	if ((nsegs + 1)/2 > mwx_dma_free_slots(q)) {
		bus_dmamap_unload(sc->sc_dmat, md->md_map);
		return EBUSY;
	}

	bus_dmamap_sync(sc->sc_dmat, md->md_map, 0, md->md_map->dm_mapsize,
	    BUS_DMASYNC_PREWRITE);
	md->md_mbuf = m;
	md->md_txwi = NULL;

	bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0, q->mq_map->dm_mapsize,
	    BUS_DMASYNC_PREWRITE);
	for (i = 0; i < nsegs; i += 2) {
		uint32_t	buf0, buf1 = 0;
		uint32_t	len0, len1 = 0, ctrl;

		KASSERT(md->md_map->dm_segs[i].ds_addr <= UINT32_MAX);
		buf0 = md->md_map->dm_segs[i].ds_addr;
		len0 = md->md_map->dm_segs[i].ds_len;
		ctrl = MT_DMA_CTL_SD_LEN0(len0);

		if (i < nsegs - 1) {
			KASSERT(md->md_map->dm_segs[i + 1].ds_addr <=
			    UINT32_MAX);
			buf1 = md->md_map->dm_segs[i + 1].ds_addr;
			len1 = md->md_map->dm_segs[i + 1].ds_len;
			ctrl |= MT_DMA_CTL_SD_LEN1(len1);
		}

		if (i == nsegs - 1)
			ctrl |= MT_DMA_CTL_LAST_SEC0;
		else if (i == nsegs - 2)
			ctrl |= MT_DMA_CTL_LAST_SEC1;

		desc->buf0 = htole32(buf0);
		desc->buf1 = htole32(buf1);
		desc->info = 0;
		desc->ctrl = htole32(ctrl);

		idx = (idx + 1) % q->mq_count;
		KASSERT(idx != q->mq_cons);
		md = &q->mq_data[idx];
		desc = &q->mq_desc[idx];
	}
	bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0, q->mq_map->dm_mapsize,
	    BUS_DMASYNC_POSTWRITE);

	q->mq_prod = idx;

	if (trace != NULL && trace->scan != NULL &&
	    trace->scan->capture_request && !sc->sc_suspended) {
		/* Claim the triplet only after a successful preparation. */
		uint32_t epoch = trace->scan->epoch;
		capture_scan = __atomic_compare_exchange_n(&sc->sc_mcu_diag_scan_epoch,
		    &epoch, epoch | 1U, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
	}
	if (trace != NULL)
		trace->next = idx;
	if (capture_scan)
		mwx_mcu_diag_scan_context(sc, &pre);
	if (trace != NULL && trace->scan != NULL && trace->scan->generation != 0) {
		mwx_diag17_scan_submit(sc, q, trace, capture_scan ? &pre : NULL,
		    capture_scan ? &post : NULL);
	} else if (trace != NULL && trace->bss != NULL && trace->bss->ticket) {
		mwx_diag21_submit(sc, q, *trace);
	} else {
		if (capture_scan)
			mwx_mcu_diag_scan_glo(sc, &pre);
		mwx_write(sc, q->mq_regbase + MT_DMA_CPU_IDX, q->mq_prod);
		if (capture_scan) {
			mwx_mcu_diag_scan_glo(sc, &post);
			mwx_mcu_diag_scan_context(sc, &post);
		}
	}
	if (capture_scan) {
		mwx_mcu_diag_scan_log(sc, "request", trace, &trace->scan->request);
		mwx_mcu_diag_scan_log(sc, "pre-doorbell", trace, &pre);
		mwx_mcu_diag_scan_log(sc, "post-doorbell", trace, &post);
	}

	return 0;
}

int
mwx_dma_txwi_enqueue(struct mwx_softc *sc, struct mwx_queue *q,
    struct mwx_txwi *mt
#ifdef AIRPORT_WCL
    , const struct mwx_diag25_auth &auth
#endif
    )
{
	struct mwx_queue_data *md;
	struct mwx_desc *desc;
	uint32_t buf0, len0, ctrl;
	int idx;

	idx = q->mq_prod;
	md = &q->mq_data[idx];
	desc = &q->mq_desc[idx];

	/* check if there is enough space */
	if (1 > mwx_dma_free_slots(q)) {
		bus_dmamap_unload(sc->sc_dmat, md->md_map);
		return EBUSY;
	}

	md->md_txwi = mt;
	md->md_mbuf = NULL;

	bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0, q->mq_map->dm_mapsize,
	    BUS_DMASYNC_PREWRITE);

	buf0 = mt->mt_addr;
	len0 = sizeof(*mt->mt_desc);
	ctrl = MT_DMA_CTL_SD_LEN0(len0);
	ctrl |= MT_DMA_CTL_LAST_SEC0;

	static uint32_t txwi_dma_log_count;
	if (txwi_dma_log_count < 16) {
		MWX_DEV_LOG(sc, "txwi dma idx=%d addr=0x%08x len=%u\n",
		    idx, buf0, len0);
		txwi_dma_log_count++;
	}

	desc->buf0 = htole32(buf0);
	desc->buf1 = 0;
	desc->info = 0;
	desc->ctrl = htole32(ctrl);

	const unsigned next = (idx + 1) % q->mq_count;
	KASSERT(next != q->mq_cons);

	bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0, q->mq_map->dm_mapsize,
	    BUS_DMASYNC_POSTWRITE);

	q->mq_prod = next;

#ifdef AIRPORT_WCL
	if (auth.serial)
		mwx_diag25_doorbell(sc, q, mt, auth, idx);
	else
#endif
	mwx_write(sc, q->mq_regbase + MT_DMA_CPU_IDX, q->mq_prod);

	return 0;
}

void
mwx_dma_tx_cleanup(struct mwx_softc *sc, struct mwx_queue *q)
{
	struct mwx_queue_data *md;
	struct mwx_desc *desc;
	int idx, last;

	idx = q->mq_cons;
	last = mwx_read(sc, q->mq_regbase + MT_DMA_DMA_IDX);

	if (idx == last)
		return;

	bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0, q->mq_map->dm_mapsize,
	     BUS_DMASYNC_PREWRITE);

	while (idx != last) {
		md = &q->mq_data[idx];
		desc = &q->mq_desc[idx];

		if (md->md_mbuf != NULL) {
			bus_dmamap_sync(sc->sc_dmat, md->md_map, 0,
			    md->md_map->dm_mapsize, BUS_DMASYNC_POSTWRITE);
			bus_dmamap_unload(sc->sc_dmat, md->md_map);
			m_freem(md->md_mbuf);
			md->md_mbuf = NULL;
		}
		if (md->md_txwi != NULL) {
			static uint32_t txwi_ack_log_count;

			/* TXWI cleanup is driven by the firmware TX free event. */
			md->md_txwi = NULL;
			if (txwi_ack_log_count < 32) {
				MWX_DEV_LOG(sc, "txwi acked idx=%d\n", idx);
				txwi_ack_log_count++;
			}
		}

		/* clear DMA desc just to be sure */
		desc->buf0 = 0;
		desc->buf1 = 0;
		desc->info = 0;
		desc->ctrl = htole32(MT_DMA_CTL_DMA_DONE);

		idx = (idx + 1) % q->mq_count;

		/* check if more data made it in */
		/* XXX should we actually do that? */
		if (idx == last)
			last = mwx_read(sc, q->mq_regbase + MT_DMA_DMA_IDX);
	}

	bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0, q->mq_map->dm_mapsize,
	    BUS_DMASYNC_POSTWRITE);

	q->mq_cons = idx;
	if (q->mq_wakeme) {
		q->mq_wakeme = 0;
		wakeup(q);
	}
}

void
mwx_dma_tx_done(struct mwx_softc *sc)
{
	mwx_dma_tx_cleanup(sc, &sc->sc_txq);
	mwx_dma_tx_cleanup(sc, &sc->sc_txmcuq);
	mwx_dma_tx_cleanup(sc, &sc->sc_txfwdlq);

	/* XXX do we need to wakeup someone */
}

/* XXX wrong place */
void
mwx_dma_rx_process(struct mwx_softc *sc, struct mbuf_list *ml,
    const struct mwx_diag21_irq &irq, bool shared_ring)
{
	struct mbuf_list mlout = MBUF_LIST_INITIALIZER();
	struct mbuf *m;
	uint32_t *data, rxd, type, flag;
	uint32_t event_count = 0, notify_count = 0, normal_mcu_count = 0;
	uint32_t normal_count = 0, unknown_count = 0;
	uint32_t first_unknown_type = 0, first_unknown_flag = 0, first_unknown_rxd = 0;

	while ((m = ml_dequeue(ml)) != NULL) {
		/* Even the packet type needs a complete first dword. */
		if (mbuf_len(m) < sizeof(rxd) &&
		    mbuf_copydata(m, 0, sizeof(rxd), &rxd) != 0) {
			m_freem(m);
			continue;
		}
		data = mtod(m, uint32_t *);
		rxd = le32toh(mbuf_len(m) >= sizeof(rxd) ? data[0] : rxd);

		type = MT_RXD0_PKT_TYPE_GET(rxd);
		flag = (rxd & MT_RXD0_PKT_FLAG_MASK) >> MT_RXD0_PKT_FLAG_SHIFT;

		if (type == PKT_TYPE_RX_EVENT && flag == 0x1)
			type = PKT_TYPE_NORMAL_MCU;

		switch (type) {
		case PKT_TYPE_RX_EVENT:
			event_count++;
			mwx_mcu_rx_event(sc, m, irq, shared_ring);
			break;
		case PKT_TYPE_TXRX_NOTIFY:
			notify_count++;
			mwx_mac_tx_free(sc, m, irq);
			break;
		case PKT_TYPE_TXS:
#ifdef AIRPORT_WCL
			mwx_diag28_rx(sc, m, irq.auth_epoch);
#endif
			m_freem(m);
			break;
		case PKT_TYPE_NORMAL_MCU:
			normal_mcu_count++;
			mwx_rx(sc, m, &mlout);
			break;
		case PKT_TYPE_NORMAL:
			normal_count++;
			mwx_rx(sc, m, &mlout);
			break;
		default:
			if (unknown_count == 0) {
				first_unknown_type = type;
				first_unknown_flag = flag;
				first_unknown_rxd = rxd;
			}
			unknown_count++;
			m_freem(m);
			break;
		}
	}

	if (event_count || notify_count || normal_mcu_count ||
	    normal_count || unknown_count) {
		sc->sc_rx_pkt_event += event_count;
		sc->sc_rx_pkt_txrx_notify += notify_count;
		sc->sc_rx_pkt_normal_mcu += normal_mcu_count;
		sc->sc_rx_pkt_normal += normal_count;
		sc->sc_rx_pkt_unknown += unknown_count;
		if (sc->sc_rx_process_events < 64 || unknown_count != 0) {
			MWX_DEV_LOG(sc,
			    "rx process event=%u notify=%u normal_mcu=%u normal=%u unknown=%u totals e=%u n=%u nmcu=%u norm=%u unk=%u\n",
			    event_count, notify_count, normal_mcu_count,
			    normal_count, unknown_count, sc->sc_rx_pkt_event,
			    sc->sc_rx_pkt_txrx_notify,
			    sc->sc_rx_pkt_normal_mcu, sc->sc_rx_pkt_normal,
			    sc->sc_rx_pkt_unknown);
			if (unknown_count != 0) {
				MWX_DEV_LOG(sc,
				    "rx unknown first type=%u flag=0x%x rxd0=0x%08x\n",
				    first_unknown_type, first_unknown_flag,
				    first_unknown_rxd);
			}
		}
		sc->sc_rx_process_events++;
	}

	if (sc->sc_amsdu_n > 0)
		sc->sc_amsdu_idle++;
	if_input(&sc->sc_ic.ic_if, &mlout);
}

void
mwx_dma_rx_dequeue(struct mwx_softc *sc, struct mwx_queue *q,
    struct mbuf_list *ml)
{
	struct mwx_queue_data *md;
	struct mwx_desc *desc;
	struct mbuf *m, *m0 = NULL, *mtail = NULL;
	int idx, last;

	idx = q->mq_cons;
	last = mwx_read(sc, q->mq_regbase + MT_DMA_DMA_IDX);

	if (idx == last)
		return;
	/* card gone or not reinitialized (all-ones read, e.g. after wake) */
	if (last < 0 || last >= q->mq_count)
		return;

	bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0, q->mq_map->dm_mapsize,
	     BUS_DMASYNC_PREREAD);

	while (idx != last) {
		uint32_t ctrl;

		md = &q->mq_data[idx];
		desc = &q->mq_desc[idx];

		bus_dmamap_sync(sc->sc_dmat, md->md_map, 0,
		    md->md_map->dm_mapsize, BUS_DMASYNC_POSTREAD);
		bus_dmamap_unload(sc->sc_dmat, md->md_map);

		/* dequeue mbuf */
		m = md->md_mbuf;
		if (m == NULL) {
			/* ring out of sync with the hardware: let a reset fix it */
			static uint32_t rx_empty_log;
			if (rx_empty_log++ < 8)
				MWX_DEV_LOG(sc, "rx slot %d without buffer (dma idx %d)\n",
				    idx, last);
			mwx_reset(sc);
			break;
		}
		md->md_mbuf = NULL;

		/* only buf0 is used on RX rings */
		ctrl = le32toh(desc->ctrl);
		mbuf_setlen(m, MT_DNA_CTL_SD_GET_LEN0(ctrl));

		if (m0 == NULL) {
			m0 = mtail = m;
			mbuf_pkthdr_setlen(m0, mbuf_len(m));
		} else {
			mbuf_setnext(mtail, m);
			mtail = m;
			mbuf_pkthdr_setlen(m0, mbuf_pkthdr_len(m0) + mbuf_len(m));
		}

		/* TODO handle desc->info */

		/* check if this was the last mbuf of the chain */
		if (ctrl & MT_DMA_CTL_LAST_SEC0) {
			ml_enqueue(ml, m0);
			m0 = NULL;
			mtail = NULL;
		}

		idx = (idx + 1) % q->mq_count;

		/* check if more data made it in */
		/* XXX should we actually do that? */
		if (idx == last) {
			last = mwx_read(sc, q->mq_regbase + MT_DMA_DMA_IDX);
			if (last < 0 || last >= q->mq_count)
				last = idx;
		}
	}

	/* a chain cut short by the out-of-sync check above */
	if (m0 != NULL) {
		m_freem(m0);
		m0 = NULL;
	}
	/* XXX make sure we don't have half processed data */
	KASSERT(m0 == NULL);

	bus_dmamap_sync(sc->sc_dmat, q->mq_map, 0, q->mq_map->dm_mapsize,
	    BUS_DMASYNC_POSTREAD);

	q->mq_cons = idx;
}

void
mwx_dma_rx_done(struct mwx_softc *sc, struct mwx_queue *q, const struct mwx_diag21_irq &irq)
{
	struct mbuf_list ml = MBUF_LIST_INITIALIZER();

	mwx_dma_rx_dequeue(sc, q, &ml);

	if (ml_empty(&ml))
		return;

	mwx_queue_fill(sc, q);	/* TODO what if it fails, run timer? */

	mwx_dma_rx_process(sc, &ml, irq, q == &sc->sc_rxfwdlq);
}

struct mbuf *
mwx_mcu_alloc_msg(size_t len)
{
	const int headspace = sizeof(struct mwx_mcu_txd);
	struct mbuf *m;

	/* Allocate mbuf with enough space */
	m = MCLGETL(NULL, M_DONTWAIT, len + headspace);
	if (m == NULL)
		return NULL;
	mbuf_setlen(m, len + headspace);
	mbuf_pkthdr_setlen(m, len + headspace);
	m_adj(m, headspace);

	return m;
}

void
mwx_mcu_set_len(struct mbuf *m, void *end)
{
	uint8_t *start = mtod(m, uint8_t *);
	uint8_t *finish = (uint8_t *)end;
	int len = mbuf_pkthdr_len(m), adj;

	KASSERT(start <= finish && finish - start <= len);
	adj = len - (finish - start);
	m_adj(m, -adj);
}

static int
mwx_mcu_cmd_skipped(struct mwx_softc *sc, uint32_t cmd)
{
	int i;

	for (i = 0; i < sc->sc_n_skip_cmd; i++) {
		if (sc->sc_skip_cmd[i] == cmd)
			return 1;
	}
	return 0;
}

int
mwx_mcu_send_mbuf(struct mwx_softc *sc, uint32_t cmd, struct mbuf *m, int *seqp,
    const char *phase, const struct mwx_mcu_diag_scan *scan, struct mwx_diag21_request *bss,
    bool check_rx_path)
{
	struct mwx_uni_txd *uni_txd;
	struct mwx_mcu_txd *mcu_txd;
	struct mwx_queue *q;
	struct mwx_mcu_diag_tx diag = {}, *trace = NULL;
	bool sample_enqueue = false;
	uint32_t *txd, val;
	int s, rv, txd_len = 0, mcu_cmd = cmd & MCU_CMD_FIELD_ID_MASK;
	int tot_len, len = mbuf_pkthdr_len(m);
	size_t lead;
	uint8_t seq = 0;

	if (cmd == MCU_CMD_FW_SCATTER) {
		q = &sc->sc_txfwdlq;
		goto enqueue;
	}

	seq = ++sc->sc_mcu_seq & 0x0f;
	if (seq == 0)
		seq = ++sc->sc_mcu_seq & 0x0f;

	KASSERT(seq < nitems(sc->sc_mcu_wait));
	mwx_diag21_reserve(sc, seq, bss);

	/*
	 * mtk_skip boot-arg: drop the command before it reaches the MCU
	 * ring.  Waited callers get a pre-completed wait slot (mcu_done)
	 * so init keeps going; fire-and-forget callers just get success.
	 */
	if (mwx_mcu_cmd_skipped(sc, cmd)) {
		MWX_DEV_LOG(sc, "skip cmd=0x%08x per mtk_skip\n", cmd);
		memset(&sc->sc_mcu_wait[seq], 0, sizeof(sc->sc_mcu_wait[0]));
		if (seqp != NULL) {
			sc->sc_mcu_wait[seq].mcu_cmd = cmd;
			sc->sc_mcu_wait[seq].mcu_done = 1;
			*seqp = seq;
		}
		m_freem(m);
		return 0;
	}

	txd_len = cmd & MCU_CMD_FIELD_UNI ? sizeof(*uni_txd) : sizeof(*mcu_txd);
	tot_len = txd_len + len;
	lead = m_leadingspace(m);
	if (lead < (size_t)txd_len) {
		static uint32_t rebuild_log_count;
		struct mbuf *n;

		if (rebuild_log_count < 32) {
			MWX_DEV_LOG(sc,
			    "MCU tx mbuf rebuild cmd=0x%08x len=%d lead=%zu txd_len=%d\n",
			    cmd, len, lead, txd_len);
			rebuild_log_count++;
		}
		n = MCLGETL(NULL, M_DONTWAIT, len + txd_len);
		if (n == NULL) {
			m_freem(m);
			return ENOMEM;
		}
		mbuf_setlen(n, len + txd_len);
		mbuf_pkthdr_setlen(n, len + txd_len);
		if (len != 0 &&
		    mbuf_copydata(m, 0, len, mtod(n, uint8_t *) + txd_len) != 0) {
			m_freem(n);
			m_freem(m);
			return EINVAL;
		}
		m_freem(m);
		m = n;
	} else {
		m = m_prepend(m, txd_len, M_DONTWAIT);
		if (m == NULL)
			return ENOMEM;
	}
	txd = mtod(m, uint32_t *);
	memset(txd, 0, txd_len);

	val = (tot_len & MT_TXD0_TX_BYTES_MASK) |
	    MT_TX_TYPE_CMD | MT_TXD0_Q_IDX(MT_TX_MCU_PORT_RX_Q0);
	txd[0] = htole32(val);

	val = MT_TXD1_LONG_FORMAT | MT_HDR_FORMAT_CMD;
	txd[1] = htole32(val);

	if (cmd & MCU_CMD_FIELD_UNI) {
		uni_txd = (struct mwx_uni_txd *)txd;
		uni_txd->len = htole16(tot_len - sizeof(uni_txd->txd));
		uni_txd->option = MCU_CMD_UNI_EXT_ACK;
		uni_txd->cid = htole16(mcu_cmd);
		uni_txd->s2d_index = CMD_S2D_IDX_H2N;
		uni_txd->pkt_type = MCU_PKT_ID;
		uni_txd->seq = seq;
	} else {
		mcu_txd = (struct mwx_mcu_txd *)txd;
		mcu_txd->len = htole16(tot_len - sizeof(uni_txd->txd));
		mcu_txd->pq_id = htole16(MCU_PQ_ID(MT_TX_PORT_IDX_MCU,
			MT_TX_MCU_PORT_RX_Q0));
		mcu_txd->pkt_type = MCU_PKT_ID;
		mcu_txd->seq = seq;
		mcu_txd->cid = mcu_cmd;
		mcu_txd->s2d_index = CMD_S2D_IDX_H2N;
		mcu_txd->ext_cid = MCU_GET_EXT_CMD(cmd);

		if (mcu_txd->ext_cid || (cmd & MCU_CMD_FIELD_CE)) {
			if (cmd & MCU_CMD_FIELD_QUERY)
				mcu_txd->set_query = MCU_Q_QUERY;
			else
				mcu_txd->set_query = MCU_Q_SET;
			mcu_txd->ext_cid_ack = !!mcu_txd->ext_cid;
		} else {
			mcu_txd->set_query = MCU_Q_NA;
		}
	}

	if (seqp != NULL) {
		memset(&sc->sc_mcu_wait[seq], 0, sizeof(sc->sc_mcu_wait[0]));
		sc->sc_mcu_wait[seq].mcu_cmd = cmd;
		if (check_rx_path)
			sc->sc_mcu_wait[seq].mcu_rx_path_reply = MWX_RX_PATH_PENDING;
		*seqp = seq;
	}
	q = &sc->sc_txmcuq;
enqueue:
	/* Reserve the existing enqueue samples for the same commands in both arms. */
	if (!check_rx_path && sc->sc_hwtype == MWX_HW_MT7902 && mwx_mcu_diag_mmio_only(sc) &&
	    q == &sc->sc_txmcuq && !sc->sc_suspended)
		sample_enqueue = phase != NULL ||
		    __atomic_load_n(&sc->sc_mcu_diag_tx_armed, __ATOMIC_RELAXED);
	if (sample_enqueue || scan != NULL) {
		diag.phase = phase;
		diag.cmd = cmd;
		diag.seq = seq;
		diag.waited = seqp != NULL;
		diag.scan = scan;
		diag.bss = bss;
		trace = &diag;
	}

	if (cmd != MCU_CMD_FW_SCATTER) {
		/* sc_log_mcu_tx is reset per firmware boot (mwx_preinit); the
		 * old function static went blind after ~2 boots (Run E). */
		if (sc->sc_log_mcu_tx < 96) {
			MWX_DEV_LOG(sc,
			    "mcu tx cmd=0x%08x seq=%u len=%d txd_len=%d q_reg=0x%08x\n",
			    cmd, seq, len, txd_len, q->mq_regbase);
			sc->sc_log_mcu_tx++;
		}
#ifdef MWX_PACKET_HEXDUMP
		pkt_hex_dump(m);
#endif
	}

	s = splnet();
	while (1) {
		rv = mwx_dma_tx_enqueue(sc, q, m, trace);
		if (rv != EBUSY)
			break;
		q->mq_wakeme = 1;
		tsleep_nsec(q, 0, "mwxq", MSEC_TO_NSEC(100));
	}
	splx(s);
	if (rv == 0 && sample_enqueue)
		mwx_mcu_diag_activation_sample(sc,
		    phase != NULL ? phase : "ordinary", 0, trace);
	if (rv != 0) {
		if (seqp != NULL)
			memset(&sc->sc_mcu_wait[seq], 0,
			    sizeof(sc->sc_mcu_wait[0]));
		m_freem(m);
	}
	return rv;
}

int
mwx_mcu_send_msg(struct mwx_softc *sc, uint32_t cmd, void *data, size_t len,
    int *seqp, const char *phase, struct mwx_diag21_request *bss, bool check_rx_path)
{
	struct mbuf *m;

	m = mwx_mcu_alloc_msg(len);
	if (m == NULL) {
		MWX_LOG("mcu msg alloc failed cmd=0x%08x len=%zu\n", cmd, len);
		return ENOMEM;
	}

	if (len != 0)
		memcpy(mtod(m, caddr_t), data, len);

	return mwx_mcu_send_mbuf(sc, cmd, m, seqp, phase, NULL, bss, check_rx_path);
}

int
mwx_mcu_send_wait(struct mwx_softc *sc, uint32_t cmd, void *data, size_t len)
{
	int rv, seq;

	rv = mwx_mcu_send_msg(sc, cmd, data, len, &seq);
	if (rv != 0)
		return rv;
	return mwx_mcu_wait_resp_int(sc, cmd, seq, NULL);
}

int
mwx_mcu_send_mbuf_wait(struct mwx_softc *sc, uint32_t cmd, struct mbuf *m)
{
	int rv, seq;

	rv = mwx_mcu_send_mbuf(sc, cmd, m, &seq);
	if (rv != 0)
		return rv;
	return mwx_mcu_wait_resp_int(sc, cmd, seq, NULL);
}

/* Count host operations that can affect DMA or ownership between samples. */
static void
mwx_mcu_diag_host_change(struct mwx_softc *sc, const char *operation)
{
	if (sc->sc_hwtype != MWX_HW_MT7902 ||
	    (sc->sc_mcu_diag != 3 && !mwx_mcu_diag_mmio_only(sc)))
		return;

	uint32_t change = __atomic_add_fetch(&sc->sc_mcu_diag_host_changes,
	    1, __ATOMIC_RELAXED);
	if (change <= 32)
		MWX_DEV_LOG(sc, "%s host transition #%u %s\n",
		    mwx_mcu_diag_mmio_only(sc) ? "0015" : "0014", change, operation);
}

/*
 * Take a bounded set of sequential, fixed-map MMIO reads. Each row records
 * the host transition counter so an intervening operation can be identified.
 * The independent timeout budget preserves pre-recovery evidence.
 */
static void
mwx_mcu_diag_activation_sample(struct mwx_softc *sc, const char *phase,
    int rv, const struct mwx_mcu_diag_tx *trace)
{
	struct mwx_queue *tx = &sc->sc_txmcuq, *event = &sc->sc_rxfwdlq;
	uint32_t sample, host, glo, own, dummy, sta, ena;
	uint32_t tx_cpu, tx_dma, rx_cpu, rx_dma;
	bool mmio_only = mwx_mcu_diag_mmio_only(sc);

	if (sc->sc_hwtype != MWX_HW_MT7902 || (sc->sc_mcu_diag != 3 && !mmio_only) ||
	    sc->sc_suspended)
		return;
	if (trace != NULL) {
		/* Reserve samples for real DEV/BSS submissions, including stop. */
		if (trace->phase != NULL) {
			__atomic_store_n(&sc->sc_mcu_diag_tx_armed, true, __ATOMIC_RELAXED);
			sample = __atomic_add_fetch(&sc->sc_mcu_diag_phase_tx,
			    1, __ATOMIC_RELAXED);
		} else {
			sample = __atomic_add_fetch(&sc->sc_mcu_diag_ordinary_tx,
			    1, __ATOMIC_RELAXED);
		}
		if (sample > 8)
			return;
	} else {
		sample = __atomic_add_fetch(&sc->sc_mcu_diag_samples,
		    1, __ATOMIC_RELAXED);
		if (sample > 16)
			return;
	}

	host = __atomic_load_n(&sc->sc_mcu_diag_host_changes, __ATOMIC_RELAXED);
	glo = mwx_read(sc, MT_WFDMA0_GLO_CFG);
	own = mwx_read(sc, MT_CONN_ON_LPCTL);
	dummy = mwx_read(sc, MT_WFDMA_DUMMY_CR);
	sta = mwx_read(sc, MT_WFDMA0_HOST_INT_STA);
	ena = mwx_read(sc, MT_WFDMA0_HOST_INT_ENA);
	tx_cpu = mwx_read(sc, tx->mq_regbase + MT_DMA_CPU_IDX);
	tx_dma = mwx_read(sc, tx->mq_regbase + MT_DMA_DMA_IDX);
	rx_cpu = mwx_read(sc, event->mq_regbase + MT_DMA_CPU_IDX);
	rx_dma = mwx_read(sc, event->mq_regbase + MT_DMA_DMA_IDX);
	if (trace != NULL)
		MWX_DEV_LOG(sc,
		    "0015 MCU enqueue %s #%u cmd=0x%08x seq=%d wait=%d slot=%d next=%d host=%u glo=0x%08x own=0x%08x dummy=0x%08x sta=0x%08x ena=0x%08x mask=0x%08x tx=%u/%u event=%u/%u cons=%u events=%u\n",
		    phase, sample, trace->cmd, trace->seq, trace->waited, trace->slot,
		    trace->next, host, glo, own, dummy, sta, ena, sc->sc_intr_mask,
		    tx_cpu, tx_dma, rx_cpu, rx_dma, event->mq_cons, sc->sc_rx_pkt_event);
	else
		MWX_DEV_LOG(sc,
		    "%s DMA sample %s #%u rv=%d host=%u glo=0x%08x own=0x%08x dummy=0x%08x sta=0x%08x ena=0x%08x mask=0x%08x tx=%u/%u event=%u/%u cons=%u events=%u\n",
		    mmio_only ? "0015" : "0014", phase, sample, rv, host, glo, own,
		    dummy, sta, ena, sc->sc_intr_mask, tx_cpu, tx_dma, rx_cpu, rx_dma,
		    event->mq_cons, sc->sc_rx_pkt_event);
}

/*
 * Record the timeout state before scheduling recovery. Reads only: never ACK
 * pending interrupts, drain queues, change ownership or write a descriptor.
 * These are sequential observations, not an atomic hardware snapshot.
 * The first four waits per firmware instance retain evidence without flooding
 * the ring. Mode 1 keeps the original 0012 diagnostics unchanged.
 */
static void
mwx_mcu_diag_snapshot(struct mwx_softc *sc, const char *where, uint32_t cmd, int seq)
{
	struct mwx_queue *q = &sc->sc_rxfwdlq;
	uint32_t sta, ena, glo, own, mcu, rx_cpu, rx_dma, tx_cpu, tx_dma;
	uint32_t host = 0, dummy = 0;
	uint32_t slot;

	if (sc->sc_hwtype != MWX_HW_MT7902 ||
	    (sc->sc_mcu_diag != 2 && sc->sc_mcu_diag != 3 && !mwx_mcu_diag_mmio_only(sc)) ||
	    sc->sc_suspended || sc->sc_mcu_diag_snapshots >= 4)
		return;
	sc->sc_mcu_diag_snapshots++;
	sta = mwx_read(sc, MT_WFDMA0_HOST_INT_STA);
	ena = mwx_read(sc, MT_WFDMA0_HOST_INT_ENA);
	glo = mwx_read(sc, MT_WFDMA0_GLO_CFG);
	own = mwx_read(sc, MT_CONN_ON_LPCTL);
	if (sc->sc_mcu_diag == 3 || mwx_mcu_diag_mmio_only(sc)) {
		host = __atomic_load_n(&sc->sc_mcu_diag_host_changes, __ATOMIC_RELAXED);
		dummy = mwx_read(sc, MT_WFDMA_DUMMY_CR);
	}
	mcu = mwx_read(sc, MT_MCU_CMD);
	rx_cpu = mwx_read(sc, q->mq_regbase + MT_DMA_CPU_IDX);
	rx_dma = mwx_read(sc, q->mq_regbase + MT_DMA_DMA_IDX);
	tx_cpu = mwx_read(sc, sc->sc_txmcuq.mq_regbase + MT_DMA_CPU_IDX);
	tx_dma = mwx_read(sc, sc->sc_txmcuq.mq_regbase + MT_DMA_DMA_IDX);
	MWX_DEV_LOG(sc,
	    "0013 timeout snapshot %s #%u sta=0x%08x ena=0x%08x mask=0x%08x glo=0x%08x own=0x%08x mcu=0x%08x events=%u\n",
	    where, sc->sc_mcu_diag_snapshots, sta, ena, sc->sc_intr_mask,
	    glo, own, mcu, sc->sc_rx_pkt_event);
	MWX_DEV_LOG(sc,
	    "0013 timeout rings tx=%u/%u host=%u/%u event=%u/%u host=%u/%u count=%u\n",
	    tx_cpu, tx_dma, sc->sc_txmcuq.mq_prod, sc->sc_txmcuq.mq_cons,
	    rx_cpu, rx_dma, q->mq_prod, q->mq_cons, q->mq_count);
	if (sc->sc_mcu_diag == 3)
		MWX_DEV_LOG(sc, "0014 timeout state %s #%u host=%u dummy=0x%08x\n",
		    where, sc->sc_mcu_diag_snapshots, host, dummy);
	else if (mwx_mcu_diag_mmio_only(sc))
		MWX_DEV_LOG(sc, "0015 timeout command %s #%u cmd=0x%08x seq=%d host=%u dummy=0x%08x\n",
		    where, sc->sc_mcu_diag_snapshots, cmd, seq, host, dummy);
	/* Inspect only a validated host consumer slot. A missing/stale hardware
	 * index must not become an array index in a diagnostic path. */
	slot = q->mq_cons;
	if (q->mq_desc != NULL && slot < q->mq_count) {
		struct mwx_desc *d = &q->mq_desc[slot];

		MWX_DEV_LOG(sc,
		    "0013 timeout event-desc idx=%u buf0=0x%08x ctrl=0x%08x buf1=0x%08x info=0x%08x has-buffer=%d\n",
		    slot, le32toh(d->buf0), le32toh(d->ctrl),
		    le32toh(d->buf1), le32toh(d->info),
		    q->mq_data != NULL && q->mq_data[slot].md_mbuf != NULL);
	}
}

/*
 * Mode 1 preserves 0012's capability query. Run P answered its third query
 * when DEV was omitted, but did not establish that this query is safe between
 * DEV and BSS activation. Mode 2 uses mt76's read-only MCU register query.
 * A valid echoed chip-ID reply before DEV is its hardware support control.
 * Mode 3 only uses the register probe on either side of DEV/BSS activation.
 * Modes 4 and 5 observe the ordinary command stream with host MMIO reads.
 * The probes leave the capabilities, MAC and activation request bytes intact.
 */
static int
mwx_mcu_diag_probe(struct mwx_softc *sc, const char *phase, bool activation)
{
	struct mbuf *reply = NULL;
	struct {
		uint32_t addr;
		uint32_t val;
	} __packed req = { htole32(MT_HW_CHIPID), 0 };
	uint32_t cmd = MCU_CE_CMD_GET_NIC_CAPAB;
	uint32_t expected = 0, value = UINT32_MAX, echoed = UINT32_MAX;
	void *data = NULL;
	size_t len = 0;
	int rv, seq = 0;
	size_t reply_len = 0;
	bool reg_read = sc->sc_mcu_diag == 2 || sc->sc_mcu_diag == 3;

	if (sc->sc_hwtype != MWX_HW_MT7902 || !sc->sc_mcu_diag ||
	    mwx_mcu_diag_mmio_only(sc) ||
	    (sc->sc_mcu_diag == 3 && !activation))
		return 0;
	if (reg_read) {
		cmd = MCU_CE_QUERY_REG_READ;
		data = &req;
		len = sizeof(req);
		expected = mwx_read(sc, MT_HW_CHIPID);
		if (expected == UINT32_MAX || (expected & 0xffff) != 0x7902) {
			MWX_DEV_LOG(sc, "0013 reg probe %s blocked: invalid MMIO chipid=0x%08x\n",
			    phase, expected);
			return EIO;
		}
	}
	if (mwx_mcu_cmd_skipped(sc, cmd)) {
		MWX_DEV_LOG(sc, "0012 probe %s blocked: query 0x%08x skipped\n",
		    phase, cmd);
		return EINVAL;
	}
	MWX_DEV_LOG(sc,
	    "0012 probe %s begin tx=%u/%u event=%u/%u cons=%u events=%u\n",
	    phase, sc->sc_txmcuq.mq_prod,
	    mwx_read(sc, sc->sc_txmcuq.mq_regbase + MT_DMA_DMA_IDX),
	    mwx_read(sc, sc->sc_rxfwdlq.mq_regbase + MT_DMA_CPU_IDX),
	    mwx_read(sc, sc->sc_rxfwdlq.mq_regbase + MT_DMA_DMA_IDX),
	    sc->sc_rxfwdlq.mq_cons, sc->sc_rx_pkt_event);
	rv = mwx_mcu_send_msg(sc, cmd, data, len, &seq);
	if (rv == 0)
		rv = mwx_mcu_wait_resp_msg(sc, cmd, seq, &reply);
	if (reply != NULL) {
		reply_len = mbuf_len(reply);
		if (rv == 0 && reg_read) {
			if (reply_len < sizeof(struct mt7921_mcu_reg_event)) {
				rv = EINVAL;
			} else {
				struct mt7921_mcu_reg_event *event =
				    mtod(reply, struct mt7921_mcu_reg_event *);

				echoed = le32toh(event->reg);
				value = le32toh(event->val);
				if (echoed != MT_HW_CHIPID || value != expected)
					rv = EIO;
			}
		} else if (rv == 0 && reply_len < 2 * sizeof(uint16_t)) {
			/* Capability replies start with a four-byte count header. */
			rv = EINVAL;
		}
		m_freem(reply);
	} else if (rv == 0) {
		rv = ENOENT;
	}
	MWX_DEV_LOG(sc,
	    "0012 probe %s end rv=%d seq=%d reply_len=%zu tx=%u/%u events=%u\n",
	    phase, rv, seq, reply_len, sc->sc_txmcuq.mq_prod,
	    mwx_read(sc, sc->sc_txmcuq.mq_regbase + MT_DMA_DMA_IDX),
	    sc->sc_rx_pkt_event);
	if (reg_read)
		MWX_DEV_LOG(sc,
		    "0013 reg probe %s rv=%d cmd=0x%08x addr=0x%08x echo=0x%08x value=0x%08x expected=0x%08x\n",
		    phase, rv, cmd, MT_HW_CHIPID, echoed, value, expected);
	return rv;
}

/* Expose actual request bytes and firmware status at the device/BSS boundary. */
static int
mwx_mcu_diag_send_wait(struct mwx_softc *sc, const char *phase,
    uint32_t cmd, void *data, size_t len, uint32_t bss_setup)
{
	uint32_t fw_status = UINT32_MAX;
	char payload[129] = { 0 };
	size_t i, n;
	int rv, seq = 0;
	struct mwx_diag21_request bss = { bss_setup, 0, 0 };

	if (sc->sc_hwtype != MWX_HW_MT7902 || !sc->sc_mcu_diag)
		return mwx_mcu_send_wait(sc, cmd, data, len);
	if (len != 0 && data == NULL)
		return EINVAL;
	n = len < (sizeof(payload) - 1) / 2 ?
	    len : (sizeof(payload) - 1) / 2;
	for (i = 0; i < n; i++)
		snprintf(payload + 2 * i, 3, "%02x", ((uint8_t *)data)[i]);
	MWX_DEV_LOG(sc,
	    "0012 command %s cmd=0x%08x len=%zu payload=%s\n",
	    phase, cmd, len, payload);
	rv = mwx_mcu_send_msg(sc, cmd, data, len, &seq,
	    mwx_mcu_diag_mmio_only(sc) ? phase : NULL, bss_setup ? &bss : NULL);
	if (rv == 0)
		rv = mwx_mcu_wait_resp_int(sc, cmd, seq, &fw_status);
	MWX_DEV_LOG(sc,
	    "0012 command %s end rv=%d fw_status=0x%08x seq=%d tx=%u/%u\n",
	    phase, rv, fw_status, seq, sc->sc_txmcuq.mq_prod,
	    mwx_read(sc, sc->sc_txmcuq.mq_regbase + MT_DMA_DMA_IDX));
	mwx_diag21_finish(sc, bss, seq, rv);
	/* MMIO-only modes observe status while preserving the ordinary wait result. */
	if (rv != 0 || mwx_mcu_diag_mmio_only(sc))
		return rv;
	return fw_status == 0 ? 0 : EIO;
}

void
mwx_mcu_rx_event(struct mwx_softc *sc, struct mbuf *m, const struct mwx_diag21_irq &irq,
    bool shared_ring)
{
	struct mwx_mcu_rxd *rxd;
	uint32_t cmd, mcu_int = 0;
	uint8_t rxd_eid, rxd_ext_eid, rxd_seq, uni_cid = 0;
	int len, rxd_size;

	rxd_size = MT7921_MCU_RXD_SIZE;
	if ((m = m_pullup(m, sizeof(*rxd) + rxd_size)) == NULL)
		return;
	m_adj(m, rxd_size);
	rxd = mtod(m, struct mwx_mcu_rxd *);

	if (rxd->ext_eid == MCU_EXT_EVENT_RATE_REPORT) {
		if (shared_ring)
			mwx_diag21_rx_unsolicited(sc, { 0, rxd->eid, rxd->seq, rxd->option, rxd->ext_eid });
		printf("%s: MCU_EXT_EVENT_RATE_REPORT COMMAND\n", DEVNAME(sc));
		m_freem(m);
		return;
	}

	len = le16toh(rxd->len);
	/* make sure all the data is in one mbuf */
	if ((m = m_pullup(m, len)) == NULL) {
		printf("%s: mwx_mcu_rx_event m_pullup failed\n", DEVNAME(sc));
		return;
	}
	/* refetch after pullup */
	rxd = mtod(m, struct mwx_mcu_rxd *);
	rxd_eid = rxd->eid;
	rxd_ext_eid = rxd->ext_eid;
	rxd_seq = rxd->seq;
	struct mwx_diag21_event observed = { 0, rxd_eid, rxd_seq, rxd->option, rxd_ext_eid };
	if (shared_ring)
		mwx_diag21_rx_unsolicited(sc, observed);
	m_adj(m, sizeof(*rxd));

	/*
	 * Event forensics: rate-limited one-liner for every MCU event, plus
	 * loud prints for coredump / assert dumps - the MT7902 WM firmware
	 * emits those when it rejected a command that wedged the MCU TX
	 * queue.  grep "WM COREDUMP" / "WM ASSERT_DUMP".
	 */
	{
		uint8_t		*p = mtod(m, uint8_t *);
		size_t		 plen = mbuf_len(m), n;
		int		 k;

		if (rxd_eid == MCU_EVENT_COREDUMP)
			printf("%s: WM COREDUMP event eid=0x%02x ext=0x%02x seq=%u\n",
			    DEVNAME(sc), rxd_eid, rxd_ext_eid, rxd_seq);
		if (rxd_ext_eid == MCU_EXT_EVENT_ASSERT_DUMP)
			printf("%s: WM ASSERT_DUMP event eid=0x%02x ext=0x%02x seq=%u\n",
			    DEVNAME(sc), rxd_eid, rxd_ext_eid, rxd_seq);
		/* sc_log_evt is reset per firmware boot (mwx_preinit). */
		if (sc->sc_log_evt < 128) {
			printf("%s: evt eid=0x%02x ext=0x%02x seq=%u len=%u p:",
			    DEVNAME(sc), rxd_eid, rxd_ext_eid, rxd_seq, len);
			n = plen < 8 ? plen : 8;
			for (k = 0; k < (int)n; k++)
				printf(" %02x", p[k]);
			printf("\n");
			sc->sc_log_evt++;
		}
	}

	switch (rxd_eid) {
	case MCU_EVENT_SCHED_SCAN_DONE:
	case MCU_EVENT_SCAN_DONE:
		mt7921_mcu_scan_event(sc, m);
		break;
#if 0
	case MCU_EVENT_BSS_BEACON_LOSS:
		mt7921_mcu_connection_loss_event(dev, skb);
		break;
	case MCU_EVENT_BSS_ABSENCE:
		mt7921_mcu_bss_event(dev, skb);
		break;
	case MCU_EVENT_DBG_MSG:
		mt7921_mcu_debug_msg_event(dev, skb);
		break;
#endif
	case MCU_EVENT_COREDUMP:
		/* it makes little sense to write the coredump down */
		if (!sc->sc_resetting)
			printf("%s: coredump event\n", DEVNAME(sc));
		mwx_reset(sc);
		break;
	case MCU_EVENT_LP_INFO:
		mt7921_mcu_low_power_event(sc, m);
		break;
	case MCU_EVENT_TX_DONE:
		mt7921_mcu_tx_done_event(sc, m);
		break;
	case 0x6:
		printf("%s: MAGIC COMMAND\n", DEVNAME(sc));
	default:
		if (rxd_seq == 0 || rxd_seq >= nitems(sc->sc_mcu_wait)) {
			printf("%s: mcu rx bad seq %x\n", DEVNAME(sc),
			    rxd_seq);
			break;
		}

		cmd = sc->sc_mcu_wait[rxd_seq].mcu_cmd;

		if (sc->sc_mcu_wait[rxd_seq].mcu_rx_path_reply != MWX_RX_PATH_NONE) {
			const struct mwx_rx_path_result *event =
			    mtod(m, const struct mwx_rx_path_result *);

			if (sc->sc_mcu_wait[rxd_seq].mcu_rx_path_reply != MWX_RX_PATH_PENDING)
				break;
			/* Legacy EXT result 0; correlate it to the pending SET_RX_PATH. */
			if (!shared_ring || rxd_eid != MCU_EVENT_EXT || rxd_ext_eid != 0 ||
			    (observed.option & MCU_UNI_CMD_UNSOLICITED_EVENT) ||
			    len < sizeof(*rxd) + sizeof(*event) ||
			    mbuf_len(m) < sizeof(*event) || event->ext_cid != MCU_GET_EXT_CMD(cmd)) {
				MWX_DEV_LOG(sc, "0022 RX path ignored reply seq=%u eid=0x%02x ext=0x%02x option=0x%02x len=%d shared=%u\n",
				    rxd_seq, rxd_eid, rxd_ext_eid, observed.option, len, shared_ring);
				break;
			}
			mcu_int = le32toh(event->status);
			sc->sc_mcu_wait[rxd_seq].mcu_rx_path_reply = MWX_RX_PATH_CLOSED;
			MWX_DEV_LOG(sc, "0022 RX path reply seq=%u eid=0x%02x ext=0x%02x cid=0x%02x status=0x%08x\n",
			    rxd_seq, rxd_eid, rxd_ext_eid, event->ext_cid, mcu_int);
		} else if (cmd == MCU_CMD_PATCH_SEM_CONTROL ||
		    cmd == MCU_CMD_PATCH_FINISH_REQ) {
			mcu_int = rxd_ext_eid;
			MWX_DEV_LOG(sc, "MCU patch response cmd=0x%08x seq=%u status=0x%x\n",
			    cmd, rxd_seq, mcu_int);
		} else if (cmd == MCU_EXT_CMD_THERMAL_CTRL) {
			if (mbuf_len(m) < sizeof(uint32_t) * 2)
				break;
			mcu_int = le32toh(mtod(m, uint32_t *)[1]);
		} else if (cmd == MCU_EXT_CMD_EFUSE_ACCESS) {
			//ret = mt7921_mcu_parse_eeprom(sc, m);
			printf("%s: mcu resp no handled yet\n", DEVNAME(sc));
		} else if (cmd == MCU_UNI_CMD_DEV_INFO_UPDATE ||
		    cmd == MCU_UNI_CMD_BSS_INFO_UPDATE ||
		    cmd == MCU_UNI_CMD_STA_REC_UPDATE ||
		    cmd == MCU_UNI_CMD_HIF_CTRL ||
		    cmd == MCU_UNI_CMD_OFFLOAD ||
		    cmd == MCU_UNI_CMD_SUSPEND) {
			struct mt7921_mcu_uni_event *event;

			if (mbuf_len(m) < sizeof(*event))
				break;
			event = mtod(m, struct mt7921_mcu_uni_event *);
			mcu_int = le32toh(event->status);
			uni_cid = event->cid;
		} else if (cmd == MCU_CE_QUERY_REG_READ) {
			struct mt7921_mcu_reg_event *event;

			if (mbuf_len(m) < sizeof(*event))
				break;
			event = mtod(m, struct mt7921_mcu_reg_event *);
			mcu_int = le32toh(event->val);
		}

		mwx_diag21_dispatch(sc, observed, cmd, uni_cid, mcu_int, irq, shared_ring);
		sc->sc_mcu_wait[rxd_seq].mcu_int = mcu_int;
		sc->sc_mcu_wait[rxd_seq].mcu_m = m;
		sc->sc_mcu_wait[rxd_seq].mcu_done = 1;
		wakeup(&sc->sc_mcu_wait[rxd_seq]);
		return;
	}

	m_freem(m);
}

int
mwx_mcu_wait_resp_int(struct mwx_softc *sc, uint32_t cmd, int seq,
    uint32_t *val)
{
	int rv;

	KASSERT(seq < nitems(sc->sc_mcu_wait));

	if (sc->sc_mcu_wait[seq].mcu_done) {
		/* mtk_skip pre-completed, or answered before we slept */
		sc->sc_mcu_wait[seq].mcu_done = 0;
	} else {
		rv = tsleep_nsec(&sc->sc_mcu_wait[seq], 0, "mwxwait",
		    SEC_TO_NSEC(3));
		if (rv != 0) {
			uint32_t cpu_idx = mwx_read(sc,
			    sc->sc_txmcuq.mq_regbase + MT_DMA_CPU_IDX);
			uint32_t dma_idx = mwx_read(sc,
			    sc->sc_txmcuq.mq_regbase + MT_DMA_DMA_IDX);

			printf("%s: command %x timeout txmcu cpu=%u dma=%u (%s)\n",
			    DEVNAME(sc), cmd, cpu_idx, dma_idx,
			    cpu_idx != dma_idx ?
			    "wm stopped fetching descriptors" :
			    "wm fetched the cmd but never answered");
			mwx_mcu_diag_snapshot(sc, "wait-int", cmd, seq);
			mwx_reset(sc);
			return rv;
		}
	}

	if (sc->sc_mcu_wait[seq].mcu_m != NULL) {
		m_freem(sc->sc_mcu_wait[seq].mcu_m);
		sc->sc_mcu_wait[seq].mcu_m = NULL;
	}
	if (val != NULL)
		*val = sc->sc_mcu_wait[seq].mcu_int;
	return 0;
}

int
mwx_mcu_wait_resp_msg(struct mwx_softc *sc, uint32_t cmd, int seq,
    struct mbuf **mp)
{
	int rv;

	KASSERT(seq < nitems(sc->sc_mcu_wait));

	if (sc->sc_mcu_wait[seq].mcu_done) {
		sc->sc_mcu_wait[seq].mcu_done = 0;
		if (sc->sc_mcu_wait[seq].mcu_m == NULL) {
			/* mtk_skip: pre-completed slot, no response coming */
			printf("%s: command %x skipped per mtk_skip\n",
			    DEVNAME(sc), cmd);
			return ENOENT;
		}
		/* firmware answered before we went to sleep */
	} else {
		rv = tsleep_nsec(&sc->sc_mcu_wait[seq], 0, "mwxwait",
		    SEC_TO_NSEC(3));
		if (rv != 0) {
			uint32_t cpu_idx = mwx_read(sc,
			    sc->sc_txmcuq.mq_regbase + MT_DMA_CPU_IDX);
			uint32_t dma_idx = mwx_read(sc,
			    sc->sc_txmcuq.mq_regbase + MT_DMA_DMA_IDX);

			printf("%s: command %x timeout txmcu cpu=%u dma=%u (%s)\n",
			    DEVNAME(sc), cmd, cpu_idx, dma_idx,
			    cpu_idx != dma_idx ?
			    "wm stopped fetching descriptors" :
			    "wm fetched the cmd but never answered");
			mwx_mcu_diag_snapshot(sc, "wait-msg", cmd, seq);
			mwx_reset(sc);
			return rv;
		}
	}
	if (sc->sc_mcu_wait[seq].mcu_m == NULL) {
		printf("%s: command response missing\n", DEVNAME(sc));
		return ENOENT;
	}
	if (mp != NULL)
		*mp = sc->sc_mcu_wait[seq].mcu_m;
	else
		m_freem(sc->sc_mcu_wait[seq].mcu_m);
	sc->sc_mcu_wait[seq].mcu_m = NULL;
	return 0;
}

int
mwx_dma_disable(struct mwx_softc *sc, int force)
{
	int rv;

	mwx_mcu_diag_host_change(sc, force ? "dma-disable-force" : "dma-disable");
	/* disable WFDMA0 */
	mwx_clear(sc, MT_WFDMA0_GLO_CFG,
	    MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN |
	    MT_WFDMA0_GLO_CFG_CSR_DISP_BASE_PTR_CHAIN_EN |
	    MT_WFDMA0_GLO_CFG_OMIT_TX_INFO |
	    MT_WFDMA0_GLO_CFG_OMIT_RX_INFO |
	    MT_WFDMA0_GLO_CFG_OMIT_RX_INFO_PFET2);

	rv = mwx_poll(sc, MT_WFDMA0_GLO_CFG, 0,
	    MT_WFDMA0_GLO_CFG_TX_DMA_BUSY | MT_WFDMA0_GLO_CFG_RX_DMA_BUSY, 100);
	if (!force && rv != 0)
		return rv;

	/* disable DMASHDL and set bypass */
	mwx_clear(sc, MT_WFDMA0_GLO_CFG_EXT0, MT_WFDMA0_CSR_TX_DMASHDL_ENABLE);
	mwx_set(sc, MT_DMASHDL_SW_CONTROL, MT_DMASHDL_DMASHDL_BYPASS);

	if (force) {
		/* reset */
		mwx_clear(sc, MT_WFDMA0_RST, MT_WFDMA0_RST_DMASHDL_ALL_RST |
		    MT_WFDMA0_RST_LOGIC_RST);
		mwx_set(sc, MT_WFDMA0_RST, MT_WFDMA0_RST_DMASHDL_ALL_RST |
		    MT_WFDMA0_RST_LOGIC_RST);
		delay(20);
	}

	return 0;
}

void
mwx_dma_enable(struct mwx_softc *sc)
{
#define PREFETCH(base, depth)   ((base) << 16 | (depth))
	/* configure perfetch settings */
	if (sc->sc_hwtype == MWX_HW_MT7902) {
		/*
		 * MT7902 WFDMA0 prefetch layout (Linux mt792x_dma.c):
		 * RX rings 0-3, TX rings 0-6, MCU-WM TX on ring 15, FWDL on
		 * ring 16.  There is no MCU-WA RX ring.
		 */
		mwx_write(sc, MT_WFDMA0_RX_RING0_EXT_CTRL, PREFETCH(0x0, 0x4));
		mwx_write(sc, MT_WFDMA0_RX_RING1_EXT_CTRL, PREFETCH(0x40, 0x4));
		mwx_write(sc, MT_WFDMA0_RX_RING2_EXT_CTRL, PREFETCH(0x80, 0x4));
		mwx_write(sc, MT_WFDMA0_RX_RING3_EXT_CTRL, PREFETCH(0xc0, 0x4));

		mwx_write(sc, MT_WFDMA0_TX_RING0_EXT_CTRL, PREFETCH(0x100, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING1_EXT_CTRL, PREFETCH(0x140, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING2_EXT_CTRL, PREFETCH(0x180, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING3_EXT_CTRL, PREFETCH(0x1c0, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING4_EXT_CTRL, PREFETCH(0x200, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING5_EXT_CTRL, PREFETCH(0x240, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING6_EXT_CTRL, PREFETCH(0x280, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING15_EXT_CTRL, PREFETCH(0x2c0, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING16_EXT_CTRL, PREFETCH(0x300, 0x4));
	} else {
		mwx_write(sc, MT_WFDMA0_RX_RING0_EXT_CTRL, PREFETCH(0x0, 0x4));
		mwx_write(sc, MT_WFDMA0_RX_RING2_EXT_CTRL, PREFETCH(0x40, 0x4));
		mwx_write(sc, MT_WFDMA0_RX_RING3_EXT_CTRL, PREFETCH(0x80, 0x4));
		mwx_write(sc, MT_WFDMA0_RX_RING4_EXT_CTRL, PREFETCH(0xc0, 0x4));
		mwx_write(sc, MT_WFDMA0_RX_RING5_EXT_CTRL, PREFETCH(0x100, 0x4));

		mwx_write(sc, MT_WFDMA0_TX_RING0_EXT_CTRL, PREFETCH(0x140, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING1_EXT_CTRL, PREFETCH(0x180, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING2_EXT_CTRL, PREFETCH(0x1c0, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING3_EXT_CTRL, PREFETCH(0x200, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING4_EXT_CTRL, PREFETCH(0x240, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING5_EXT_CTRL, PREFETCH(0x280, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING6_EXT_CTRL, PREFETCH(0x2c0, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING16_EXT_CTRL, PREFETCH(0x340, 0x4));
		mwx_write(sc, MT_WFDMA0_TX_RING17_EXT_CTRL, PREFETCH(0x380, 0x4));
	}

	/* reset dma idx */
	mwx_write(sc, MT_WFDMA0_RST_DTX_PTR, ~0);

	/* configure delay interrupt */
	mwx_write(sc, MT_WFDMA0_PRI_DLY_INT_CFG0, 0);

	mwx_set(sc, MT_WFDMA0_GLO_CFG,
	    MT_WFDMA0_GLO_CFG_TX_WB_DDONE |
	    MT_WFDMA0_GLO_CFG_FIFO_LITTLE_ENDIAN |
	    MT_WFDMA0_GLO_CFG_CLK_GAT_DIS |
	    MT_WFDMA0_GLO_CFG_OMIT_TX_INFO |
	    MT_WFDMA0_GLO_CFG_DMA_SIZE(3) |
	    MT_WFDMA0_GLO_CFG_FIFO_DIS_CHECK |
	    MT_WFDMA0_GLO_CFG_RX_WB_DDONE |
	    MT_WFDMA0_GLO_CFG_CSR_DISP_BASE_PTR_CHAIN_EN |
	    MT_WFDMA0_GLO_CFG_OMIT_RX_INFO_PFET2);

	mwx_barrier(sc);
	mwx_set(sc, MT_WFDMA0_GLO_CFG,
	    MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN);

	mwx_set(sc, MT_WFDMA_DUMMY_CR, MT_WFDMA_NEED_REINIT);

	/* enable interrupts for TX/RX rings */
	mwx_write(sc, MT_WFDMA0_HOST_INT_ENA, sc->sc_intr_mask);
	mwx_set(sc, MT_MCU2HOST_SW_INT_ENA, MT_MCU_CMD_WAKE_RX_PCIE);
	mwx_write(sc, MT_PCIE_MAC_INT_ENABLE, 0xff);
	mwx_mcu_diag_activation_sample(sc, "dma-enable", 0);
}

/*
 * PCIe Function Level Reset: resets the whole function like a power cycle.
 * Config space (BARs, command, MSI) is saved and restored around it.
 */
int
mwx_pci_flr(struct mwx_softc *sc, IOPCIDevice *dev)
{
	UInt8 cap = 0;
	UInt32 devcap;
	UInt16 devctl;

	if (dev == NULL ||
	    !dev->findPCICapability(kIOPCICapabilityIDPCIExpress, &cap) ||
	    cap == 0) {
		MWX_DEV_LOG(sc, "FLR: no PCIe capability\n");
		return ENODEV;
	}
	devcap = dev->configRead32(cap + 0x04);
	if (!(devcap & (1U << 28))) {
		MWX_DEV_LOG(sc, "FLR: not supported devcap=0x%08x\n", devcap);
		return ENODEV;
	}
	mwx_mcu_diag_host_change(sc, "pcie-flr");
	dev->saveDeviceState();
	devctl = dev->configRead16(cap + 0x08);
	dev->configWrite16(cap + 0x08, devctl | (1U << 15));
	IOSleep(150);
	dev->restoreDeviceState();
	dev->setMemoryEnable(true);
	dev->setBusMasterEnable(true);
	MWX_DEV_LOG(sc, "FLR done vendor=0x%04x\n", dev->configRead16(0));
	return 0;
}

/*
 * MT7902 loses sync with the AP when the PCIe link drops into L1: the wake
 * handshake does not line up cleanly with the WiFi power state (Linux
 * users report the same class of failure, and mt7902e ships a
 * disable_aspm knob).  Clear ASPM L0s/L1 in the Link Control register of
 * the PCIe capability.  Boot-arg "mtk7902keepaspm=1" keeps the platform
 * default instead.
 */
void
mwx_pci_disable_aspm(struct mwx_softc *sc)
{
	IOPCIDevice *dev = (IOPCIDevice *)sc->sc_tag;
	UInt8 cap = 0;
	UInt16 lctl;
	int keep = 0;

	if (dev == NULL)
		return;
	if (PE_parse_boot_argn("mtk7902keepaspm", &keep, sizeof(keep)) &&
	    keep != 0) {
		MWX_DEV_LOG(sc, "ASPM left at platform default (boot-arg)\n");
		return;
	}
	if (!dev->findPCICapability(kIOPCICapabilityIDPCIExpress, &cap) ||
	    cap == 0) {
		MWX_DEV_LOG(sc, "ASPM: no PCIe capability found\n");
		return;
	}
	lctl = dev->configRead16(cap + 0x10);
	if ((lctl & 0x3) == 0) {
		MWX_DEV_LOG(sc, "ASPM already disabled lctl=0x%04x\n", lctl);
		return;
	}
	dev->configWrite16(cap + 0x10, lctl & ~0x3);
	MWX_DEV_LOG(sc, "ASPM L0s/L1 disabled lctl=0x%04x -> 0x%04x\n",
	    lctl, lctl & ~0x3);
}

int
mwx_mcu_fw_pmctrl(struct mwx_softc *sc)
{
	int i;

	mwx_mcu_diag_host_change(sc, "firmware-own-request");
	for (i = 0; i < MWX_MCU_INIT_RETRY_COUNT; i++) {
		mwx_write(sc, MT_CONN_ON_LPCTL, PCIE_LPCR_HOST_SET_OWN);
		if (mwx_poll(sc, MT_CONN_ON_LPCTL, PCIE_LPCR_HOST_OWN_SYNC,
		    4, 50) == 0)
			break;
	}

	if (i == MWX_MCU_INIT_RETRY_COUNT) {
		printf("%s: firmware own failed\n", DEVNAME(sc));
		return EIO;
	}

	return 0;
}

int
mwx_mcu_drv_pmctrl(struct mwx_softc *sc)
{
	int i;

	mwx_mcu_diag_host_change(sc, "driver-own-request");
	for (i = 0; i < MWX_MCU_INIT_RETRY_COUNT; i++) {
		mwx_write(sc, MT_CONN_ON_LPCTL, PCIE_LPCR_HOST_CLR_OWN);
		delay(3000);
		if (mwx_poll(sc, MT_CONN_ON_LPCTL, 0,
		    PCIE_LPCR_HOST_OWN_SYNC, 50) == 0)
			break;
	}

	if (i == MWX_MCU_INIT_RETRY_COUNT) {
		printf("%s: driver own failed\n", DEVNAME(sc));
		return EIO;
	}

	return 0;
}

int
mwx_wfsys_reset(struct mwx_softc *sc)
{
	DPRINTF("%s: WFSYS reset\n", DEVNAME(sc));

	mwx_mcu_diag_host_change(sc, "wfsys-reset");
	mwx_clear(sc, MT_WFSYS_SW_RST_B, WFSYS_SW_RST_B);
	delay(50 * 1000);
	mwx_set(sc, MT_WFSYS_SW_RST_B, WFSYS_SW_RST_B);

	return mwx_poll(sc, MT_WFSYS_SW_RST_B, WFSYS_SW_INIT_DONE,
	    WFSYS_SW_INIT_DONE, 500);
}

/*
 * To be honest this is ridiculous.
 */
uint32_t
mwx_reg_addr(struct mwx_softc *sc, uint32_t reg)
{
	static const struct {
		uint32_t phys;
		uint32_t mapped;
		uint32_t size;
	} fixed_map[] = {
	{ 0x820d0000, 0x30000, 0x10000 }, /* WF_LMAC_TOP (WF_WTBLON) */
	{ 0x820ed000, 0x24800, 0x00800 }, /* WF_LMAC_TOP BN0 (WF_MIB) */
	{ 0x820e4000, 0x21000, 0x00400 }, /* WF_LMAC_TOP BN0 (WF_TMAC) */
	{ 0x820e7000, 0x21e00, 0x00200 }, /* WF_LMAC_TOP BN0 (WF_DMA) */
	{ 0x820eb000, 0x24200, 0x00400 }, /* WF_LMAC_TOP BN0 (WF_LPON) */
	{ 0x820e2000, 0x20800, 0x00400 }, /* WF_LMAC_TOP BN0 (WF_AGG) */
	{ 0x820e3000, 0x20c00, 0x00400 }, /* WF_LMAC_TOP BN0 (WF_ARB) */
	{ 0x820e5000, 0x21400, 0x00800 }, /* WF_LMAC_TOP BN0 (WF_RMAC) */
	{ 0x00400000, 0x80000, 0x10000 }, /* WF_MCU_SYSRAM */
	{ 0x00410000, 0x90000, 0x10000 }, /* WF_MCU_SYSRAM (conf register) */
	{ 0x40000000, 0x70000, 0x10000 }, /* WF_UMAC_SYSRAM */
	{ 0x54000000, 0x02000, 0x01000 }, /* WFDMA PCIE0 MCU DMA0 */
	{ 0x55000000, 0x03000, 0x01000 }, /* WFDMA PCIE0 MCU DMA1 */
	{ 0x58000000, 0x06000, 0x01000 }, /* WFDMA PCIE1 MCU DMA0 (MEM_DMA) */
	{ 0x59000000, 0x07000, 0x01000 }, /* WFDMA PCIE1 MCU DMA1 */
	{ 0x7c000000, 0xf0000, 0x10000 }, /* CONN_INFRA */
	{ 0x7c020000, 0xd0000, 0x10000 }, /* CONN_INFRA, WFDMA */
	{ 0x7c060000, 0xe0000, 0x10000 }, /* CONN_INFRA, conn_host_csr_top */
	{ 0x80020000, 0xb0000, 0x10000 }, /* WF_TOP_MISC_OFF */
	{ 0x81020000, 0xc0000, 0x10000 }, /* WF_TOP_MISC_ON */
	{ 0x820c0000, 0x08000, 0x04000 }, /* WF_UMAC_TOP (PLE) */
	{ 0x820c8000, 0x0c000, 0x02000 }, /* WF_UMAC_TOP (PSE) */
	{ 0x820cc000, 0x0e000, 0x01000 }, /* WF_UMAC_TOP (PP) */
	{ 0x820cd000, 0x0f000, 0x01000 }, /* WF_MDP_TOP */
	{ 0x820ce000, 0x21c00, 0x00200 }, /* WF_LMAC_TOP (WF_SEC) */
	{ 0x820cf000, 0x22000, 0x01000 }, /* WF_LMAC_TOP (WF_PF) */
	{ 0x820e0000, 0x20000, 0x00400 }, /* WF_LMAC_TOP BN0 (WF_CFG) */
	{ 0x820e1000, 0x20400, 0x00200 }, /* WF_LMAC_TOP BN0 (WF_TRB) */
	{ 0x820e9000, 0x23400, 0x00200 }, /* WF_LMAC_TOP BN0 (WF_WTBLOFF) */
	{ 0x820ea000, 0x24000, 0x00200 }, /* WF_LMAC_TOP BN0 (WF_ETBF) */
	{ 0x820ec000, 0x24600, 0x00200 }, /* WF_LMAC_TOP BN0 (WF_INT) */
	{ 0x820f0000, 0xa0000, 0x00400 }, /* WF_LMAC_TOP BN1 (WF_CFG) */
	{ 0x820f1000, 0xa0600, 0x00200 }, /* WF_LMAC_TOP BN1 (WF_TRB) */
	{ 0x820f2000, 0xa0800, 0x00400 }, /* WF_LMAC_TOP BN1 (WF_AGG) */
	{ 0x820f3000, 0xa0c00, 0x00400 }, /* WF_LMAC_TOP BN1 (WF_ARB) */
	{ 0x820f4000, 0xa1000, 0x00400 }, /* WF_LMAC_TOP BN1 (WF_TMAC) */
	{ 0x820f5000, 0xa1400, 0x00800 }, /* WF_LMAC_TOP BN1 (WF_RMAC) */
	{ 0x820f7000, 0xa1e00, 0x00200 }, /* WF_LMAC_TOP BN1 (WF_DMA) */
	{ 0x820f9000, 0xa3400, 0x00200 }, /* WF_LMAC_TOP BN1 (WF_WTBLOFF) */
	{ 0x820fa000, 0xa4000, 0x00200 }, /* WF_LMAC_TOP BN1 (WF_ETBF) */
	{ 0x820fb000, 0xa4200, 0x00400 }, /* WF_LMAC_TOP BN1 (WF_LPON) */
	{ 0x820fc000, 0xa4600, 0x00200 }, /* WF_LMAC_TOP BN1 (WF_INT) */
	{ 0x820fd000, 0xa4800, 0x00800 }, /* WF_LMAC_TOP BN1 (WF_MIB) */
	};
	int i;

	if (reg < 0x100000)
		return reg;

	for (i = 0; i < nitems(fixed_map); i++) {
		uint32_t ofs;

		if (reg < fixed_map[i].phys)
			continue;

		ofs = reg - fixed_map[i].phys;
		if (ofs > fixed_map[i].size)
			continue;

		return fixed_map[i].mapped + ofs;
	}

	if ((reg >= 0x18000000 && reg < 0x18c00000) ||
	    (reg >= 0x70000000 && reg < 0x78000000) ||
	    (reg >= 0x7c000000 && reg < 0x7c400000))
		return mt7921_map_reg_l1(sc, reg);

	panic("%s: Access to currently unsupported address %08x\n",
	    DEVNAME(sc), reg);
}

int
mwx_init_hardware(struct mwx_softc *sc)
{
	int rv;

	MWX_DEV_LOG(sc, "hardware init start\n");
	/* reset dma */
	rv = mwx_dma_reset(sc, 1);
	if (rv != 0) {
		MWX_DEV_LOG(sc, "hardware init dma reset failed error=%d\n", rv);
		return rv;
	}
	MWX_DEV_LOG(sc, "hardware init dma reset ok\n");

	/*
	 * force firmware operation mode into normal state,
	 * which should be set before firmware download stage.
	 */
	mwx_write(sc, MT_SWDEF_MODE, MT_SWDEF_NORMAL_MODE);
	mwx_barrier(sc);
	MWX_DEV_LOG(sc, "hardware init normal firmware mode set\n");

	rv = mt7921_mcu_init(sc);
	if (rv != 0) {
		MWX_DEV_LOG(sc, "hardware init MCU init failed error=%d\n", rv);
		goto fail;
	}
	MWX_DEV_LOG(sc, "hardware init MCU init ok\n");
	/* TODO override eeprom for systems with FDT */
	rv = mt7921_mcu_set_eeprom(sc);
	if (rv != 0) {
		MWX_DEV_LOG(sc, "hardware init EEPROM setup failed error=%d\n", rv);
		goto fail;
	}
	MWX_DEV_LOG(sc, "hardware init EEPROM setup ok\n");
	mwx_mac_init(sc);

	sc->sc_vif.vif_mn.wcid = MWX_WTBL_RESERVED;

	/* MAYBE alloc beacon and mgmt frame wcid 0 here */

	MWX_DEV_LOG(sc, "hardware init complete\n");
	return 0;

 fail:
	/* reset dma */
	MWX_DEV_LOG(sc, "hardware init recovery dma reset start\n");
	rv = mwx_dma_reset(sc, 1);
	if (rv != 0) {
		MWX_DEV_LOG(sc, "hardware init recovery dma reset failed error=%d\n",
		    rv);
		return rv;
	}
	return EAGAIN;
}

int
mt7921_mcu_init(struct mwx_softc *sc)
{
	int rv;

	MWX_DEV_LOG(sc, "MCU init start\n");
	/* this read is needed to make interrupts work */
	(void) mwx_read(sc, MT_TOP_LPCR_HOST_BAND0);
	mwx_mcu_diag_host_change(sc, "mcu-init-driver-own-request");
	mwx_write(sc, MT_TOP_LPCR_HOST_BAND0, MT_TOP_LPCR_HOST_DRV_OWN);
	if (mwx_poll(sc, MT_TOP_LPCR_HOST_BAND0, 0, MT_TOP_LPCR_HOST_FW_OWN,
	    5000) != 0) {
	    MWX_DEV_LOG(sc, "MCU init timeout for driver own\n");
	    return EIO;
	}
	MWX_DEV_LOG(sc, "MCU init driver own ok\n");

	mwx_set(sc, MT_PCIE_MAC_PM, MT_PCIE_MAC_PM_L0S_DIS);

	IOLog("SimpleMtkWlan-mwx: firmware download begin\n");
	if ((rv = mwx_load_firmware(sc)) != 0) {
		MWX_DEV_LOG(sc, "MCU init firmware load failed error=%d\n", rv);
		IOLog("SimpleMtkWlan-mwx: firmware download failed error=%d\n", rv);
		return rv;
	}
	MWX_DEV_LOG(sc, "MCU init firmware load ok\n");
	IOLog("SimpleMtkWlan-mwx: firmware download done\n");

	if ((rv = mt7921_mcu_get_nic_capability(sc)) != 0) {
		MWX_DEV_LOG(sc, "MCU init NIC capability failed error=%d\n", rv);
		return rv;
	}
	MWX_DEV_LOG(sc, "MCU init NIC capability ok\n");
	if ((rv = mt7921_mcu_fw_log_2_host(sc, 1)) != 0) {
		MWX_DEV_LOG(sc, "MCU init firmware log enable failed error=%d\n",
		    rv);
		return rv;
	}

	/* TODO mark MCU running */

	MWX_DEV_LOG(sc, "MCU init complete\n");
	return 0;
}

static inline uint32_t
mwx_get_data_mode(struct mwx_softc *sc, uint32_t info)
{
	uint32_t mode = DL_MODE_NEED_RSP;

	if (info == PATCH_SEC_NOT_SUPPORT)
		return mode;
	switch (info & PATCH_SEC_ENC_TYPE_MASK) {
	case PATCH_SEC_ENC_TYPE_PLAIN:
		break;
	case PATCH_SEC_ENC_TYPE_AES:
		mode |= DL_MODE_ENCRYPT;
		mode |= (info << DL_MODE_KEY_IDX_SHIFT) & DL_MODE_KEY_IDX_MASK;
		mode |= DL_MODE_RESET_SEC_IV;
		break;
	case PATCH_SEC_ENC_TYPE_SCRAMBLE:
		mode |= DL_MODE_ENCRYPT;
		mode |= DL_CONFIG_ENCRY_MODE_SEL;
		mode |= DL_MODE_RESET_SEC_IV;
		break;
	default:
		printf("%s: encryption type not supported\n", DEVNAME(sc));
	}
	return mode;
}

static inline uint32_t
mwx_mcu_gen_dl_mode(uint8_t feature_set)
{
	uint32_t ret = DL_MODE_NEED_RSP;

	if (feature_set & FW_FEATURE_SET_ENCRYPT)
		ret |= (DL_MODE_ENCRYPT | DL_MODE_RESET_SEC_IV);
	if (feature_set & FW_FEATURE_ENCRY_MODE)
		ret |= DL_CONFIG_ENCRY_MODE_SEL;

	/* FW_FEATURE_SET_KEY_IDX_MASK == DL_MODE_KEY_IDX_MASK */
	ret |= feature_set & FW_FEATURE_SET_KEY_IDX_MASK;

	return ret;
}


int
mwx_load_firmware(struct mwx_softc *sc)
{
	struct mwx_patch_hdr *hdr;
	struct mwx_fw_trailer *fwhdr;
	const char *rompatch, *fw;
	u_char *buf = NULL, *fwbuf = NULL, *dl;
	size_t buflen = 0, fwlen = 0, offset = 0;
	uint32_t reg, n_region, override = 0, option = 0;
	int i, rv, sem;

	MWX_DEV_LOG(sc, "firmware load start hwtype=%s\n",
	    mwx_hw_name(sc->sc_hwtype));
	reg = mwx_read(sc, MT_CONN_ON_MISC) & MT_TOP_MISC2_FW_N9_RDY;
	if (reg != 0) {
		MWX_DEV_LOG(sc, "firmware already downloaded status=0x%08x\n", reg);
		return 0;
	}

	switch (sc->sc_hwtype) {
	case MWX_HW_MT7921:
		rompatch = MT7921_ROM_PATCH;
		fw = MT7921_FIRMWARE_WM;
		break;
	case MWX_HW_MT7922:
		rompatch = MT7922_ROM_PATCH;
		fw = MT7922_FIRMWARE_WM;
		break;
	case MWX_HW_MT7902:
		rompatch = MT7902_ROM_PATCH;
		fw = MT7902_FIRMWARE_WM;
		break;
	}
	MWX_DEV_LOG(sc, "firmware selected patch=%s wm=%s\n", rompatch, fw);

	if ((rv = loadfirmware(rompatch, &buf, &buflen)) != 0) {
		MWX_DEV_LOG(sc, "patch firmware load failed name=%s error=%d\n",
		    rompatch, rv);
		return rv;
	}
	if ((rv = loadfirmware(fw, &fwbuf, &fwlen)) != 0) {
		MWX_DEV_LOG(sc, "WM firmware load failed name=%s error=%d\n",
		    fw, rv);
		free(buf, M_DEVBUF, buflen);
		return rv;
	}
	MWX_DEV_LOG(sc, "firmware blobs loaded patch_size=%zu wm_size=%zu\n",
	    buflen, fwlen);

	rv = mwx_mcu_patch_sem_ctrl(sc, 1);
	if (rv != 0) {
		MWX_DEV_LOG(sc, "patch semaphore acquire failed error=%d\n", rv);
		goto fail;
	}
	MWX_DEV_LOG(sc, "patch semaphore acquired\n");

	if (buflen < sizeof(*hdr)) {
		MWX_DEV_LOG(sc, "invalid patch firmware size=%zu min=%zu\n",
		    buflen, sizeof(*hdr));
		rv = EINVAL;
		goto out;
	}
	hdr = (struct mwx_patch_hdr *)buf;
	n_region = be32toh(hdr->desc.n_region);
	if (buflen < sizeof(*hdr) + n_region * sizeof(struct mwx_patch_sec)) {
		MWX_DEV_LOG(sc, "invalid patch firmware short header size=%zu regions=%u\n",
		    buflen, n_region);
		rv = EINVAL;
		goto out;
	}
	MWX_DEV_LOG(sc, "patch header hw_sw=0x%x patch_ver=0x%x regions=%u build=%.15s\n",
	    be32toh(hdr->hw_sw_ver), be32toh(hdr->patch_ver),
	    n_region, hdr->build_date);

	for (i = 0; i < n_region; i++) {
		struct mwx_patch_sec *sec;
		uint32_t len, addr, mode, sec_info;

		sec = (struct mwx_patch_sec *)(buf + sizeof(*hdr) +
		    i * sizeof(*sec));
		if ((be32toh(sec->type) & PATCH_SEC_TYPE_MASK) !=
		    PATCH_SEC_TYPE_INFO) {
			MWX_DEV_LOG(sc, "invalid patch region index=%d type=0x%x\n",
			    i, be32toh(sec->type));
			rv = EINVAL;
			goto out;
		}

		addr = be32toh(sec->info.addr);
		len = be32toh(sec->info.len);
		dl = buf + be32toh(sec->offs);
		sec_info = be32toh(sec->info.sec_key_idx);
		mode = mwx_get_data_mode(sc, sec_info);
		MWX_DEV_LOG(sc, "patch region index=%d addr=0x%08x len=%u mode=0x%08x sec=0x%08x\n",
		    i, addr, len, mode, sec_info);

		if (dl + len > buf + buflen) {
			MWX_DEV_LOG(sc, "patch region index=%d exceeds payload len=%u\n",
			    i, len);
			rv = EINVAL;
			goto out;
		}

		rv = mwx_mcu_init_download(sc, addr, len, mode);
		if (rv != 0) {
			MWX_DEV_LOG(sc, "patch download request failed index=%d error=%d\n",
			    i, rv);
			goto out;
		}
		rv = mwx_mcu_send_firmware(sc, MCU_CMD_FW_SCATTER,
		    dl, len, MWX_FW_CHUNK_SIZE);
		if (rv != 0) {
			MWX_DEV_LOG(sc, "patch send failed index=%d error=%d\n",
			    i, rv);
			goto out;
		}
	}

	delay(5000);
	rv = mwx_mcu_start_patch(sc);
	if (rv != 0) {
		MWX_DEV_LOG(sc, "patch start failed error=%d\n", rv);
		goto out;
	}
	MWX_DEV_LOG(sc, "patch start ok\n");

out:
	sem = mwx_mcu_patch_sem_ctrl(sc, 0);
	if (sem != 0)
		rv = sem;
	if (rv != 0)
		goto fail;

	if (fwlen < sizeof(*fwhdr)) {
		MWX_DEV_LOG(sc, "invalid WM firmware size=%zu min=%zu\n",
		    fwlen, sizeof(*fwhdr));
		rv = EINVAL;
		goto fail;
	}
	fwhdr = (struct mwx_fw_trailer *)(fwbuf + fwlen - sizeof(*fwhdr));
	MWX_DEV_LOG(sc, "WM header version=%.10s build=%.15s chip=0x%02x eco=0x%02x regions=%u\n",
	    fwhdr->fw_ver, fwhdr->build_date, fwhdr->chip_id,
	    fwhdr->eco_code, fwhdr->n_region);

	if (fwlen < sizeof(*fwhdr) +
	    fwhdr->n_region * sizeof(struct mwx_fw_region)) {
		MWX_DEV_LOG(sc, "invalid WM firmware short header size=%zu regions=%u\n",
		    fwlen, fwhdr->n_region);
		rv = EINVAL;
		goto fail;
	}

	for (i = 0; i < fwhdr->n_region; i++) {
		struct mwx_fw_region *region;
		uint32_t len, addr, mode;

		region = (struct mwx_fw_region *)((u_char *)fwhdr -
		    (fwhdr->n_region - i) * sizeof(*region));

		addr = le32toh(region->addr);
		len = le32toh(region->len);
		mode = mwx_mcu_gen_dl_mode(region->feature_set);

		if (region->feature_set & FW_FEATURE_OVERRIDE_ADDR)
			override = addr;
		MWX_DEV_LOG(sc, "WM region index=%d addr=0x%08x len=%u mode=0x%08x feature=0x%02x offset=%zu\n",
		    i, addr, len, mode, region->feature_set, offset);

		if (offset + len > fwlen - sizeof(*fwhdr) -
		    fwhdr->n_region * sizeof(struct mwx_fw_region)) {
			MWX_DEV_LOG(sc, "WM region index=%d exceeds payload len=%u offset=%zu\n",
			    i, len, offset);
			rv = EINVAL;
			goto fail;
		}

		if (region->feature_set & FW_FEATURE_NON_DL) {
			offset += len;
			continue;
		}

		rv = mwx_mcu_init_download(sc, addr, len, mode);
		if (rv != 0) {
			MWX_DEV_LOG(sc, "WM download request failed index=%d error=%d\n",
			    i, rv);
			goto fail;
		}

		rv = mwx_mcu_send_firmware(sc, MCU_CMD_FW_SCATTER,
		    fwbuf + offset, len, MWX_FW_CHUNK_SIZE);
		if (rv != 0) {
			MWX_DEV_LOG(sc, "WM send failed index=%d error=%d\n",
			    i, rv);
			goto fail;
		}
		offset += len;
	}

	if (override != 0)
		option |= FW_START_OVERRIDE;

	rv = mwx_mcu_start_firmware(sc, override, option);
	if (rv != 0) {
		MWX_DEV_LOG(sc, "firmware start failed override=0x%08x option=0x%08x error=%d\n",
		    override, option, rv);
		goto fail;
	}
	MWX_DEV_LOG(sc, "firmware start ok override=0x%08x option=0x%08x\n",
	    override, option);

	/* XXX should not busy poll here */
	if (mwx_poll(sc, MT_CONN_ON_MISC, MT_TOP_MISC2_FW_N9_RDY,
	    MT_TOP_MISC2_FW_N9_RDY, 1500) != 0) {
		MWX_DEV_LOG(sc, "firmware ready poll timed out\n");
		rv = EIO;
		goto fail;
	}

	MWX_DEV_LOG(sc, "firmware loaded and ready\n");
	rv = 0;

fail:
	if (buf != NULL)
		free(buf, M_DEVBUF, buflen);
	if (fwbuf != NULL)
		free(fwbuf, M_DEVBUF, fwlen);
	return rv;
}

int
mwx_mac_wtbl_update(struct mwx_softc *sc, int idx)
{
	mwx_rmw(sc, MT_WTBL_UPDATE,
	    (idx & MT_WTBL_UPDATE_WLAN_IDX_MASK) | MT_WTBL_UPDATE_ADM_COUNT_CLEAR,
	    MT_WTBL_UPDATE_WLAN_IDX_MASK);

	return mwx_poll(sc, MT_WTBL_UPDATE, 0, MT_WTBL_UPDATE_BUSY, 5000);
}

void
mwx_mac_init_band(struct mwx_softc *sc, uint32_t band)
{
	mwx_rmw(sc, MT_TMAC_CTCR0(band), 0x3f, MT_TMAC_CTCR0_INS_DDLMT_REFTIME);
	mwx_set(sc, MT_TMAC_CTCR0(band),
	    MT_TMAC_CTCR0_INS_DDLMT_VHT_SMPDU_EN |
	    MT_TMAC_CTCR0_INS_DDLMT_EN);

	mwx_set(sc, MT_WF_RMAC_MIB_TIME0(band), MT_WF_RMAC_MIB_RXTIME_EN);
	mwx_set(sc, MT_WF_RMAC_MIB_AIRTIME0(band), MT_WF_RMAC_MIB_RXTIME_EN);

	/* enable MIB tx-rx time reporting */
	mwx_set(sc, MT_MIB_SCR1(band), MT_MIB_TXDUR_EN);
	mwx_set(sc, MT_MIB_SCR1(band), MT_MIB_RXDUR_EN);

	mwx_rmw(sc, MT_DMA_DCR0(band),
	    1536 << MT_DMA_DCR0_MAX_RX_LEN_SHIFT, MT_DMA_DCR0_MAX_RX_LEN_MASK);
	/* disable rx rate report by default due to hw issues */
	mwx_clear(sc, MT_DMA_DCR0(band), MT_DMA_DCR0_RXD_G5_EN);

	/* filter out non-resp frames and get instantaneous signal reporting */
	mwx_rmw(sc, MT_WTBLOFF_TOP_RSCR(band),
	    0 << MT_WTBLOFF_TOP_RSCR_RCPI_MODE_SHIFT |
	    0x3 << MT_WTBLOFF_TOP_RSCR_RCPI_PARAM_SHIFT,
	    MT_WTBLOFF_TOP_RSCR_RCPI_MODE_MASK |
	    MT_WTBLOFF_TOP_RSCR_RCPI_PARAM_MASK);
}

void
mwx_mac_init(struct mwx_softc *sc)
{
	int i;

	mwx_rmw(sc, MT_MDP_DCR1, 1536 << MT_MDP_DCR1_MAX_RX_LEN_SHIFT,
	    MT_MDP_DCR1_MAX_RX_LEN_MASK);

	/* enable hardware de-agg */
	mwx_set(sc, MT_MDP_DCR0, MT_MDP_DCR0_DAMSDU_EN);
#if 0
	/* not enabled since our stack does not handle 802.3 frames */
	/* enable hardware rx header translation */
	mwx_set(sc, MT_MDP_DCR0, MT_MDP_DCR0_RX_HDR_TRANS_EN);
#endif

	for (i = 0; i < MWX_WTBL_SIZE; i++)
		mwx_mac_wtbl_update(sc, i);

	mwx_mac_init_band(sc, 0);
	mwx_mac_init_band(sc, 1);

	sc->sc_rxfilter = mwx_read(sc, MT_WF_RFCR(0));
}

int
mwx_mcu_patch_sem_ctrl(struct mwx_softc *sc, int semget)
{
#define	PATCH_SEM_RELEASE		0
#define PATCH_SEM_GET			1
#define	PATCH_NOT_DL_SEM_FAIL		0
#define	PATCH_IS_DL			1
#define	PATCH_NOT_DL_SEM_SUCCESS	2
#define	PATCH_REL_SEM_SUCCESS		3

	uint32_t op = semget ? PATCH_SEM_GET : PATCH_SEM_RELEASE;
	struct {
		uint32_t op;
	} req = {
		.op = htole32(op),
	};
	int rv, seq;
	uint32_t sem;

	rv = mwx_mcu_send_msg(sc, MCU_CMD_PATCH_SEM_CONTROL,
	    &req, sizeof(req), &seq);
	if (rv != 0)
		return rv;

	rv = mwx_mcu_wait_resp_int(sc, MCU_CMD_PATCH_SEM_CONTROL, seq, &sem);
	if (rv != 0)
		return rv;

	if (semget) {
		switch (sem) {
		case PATCH_IS_DL:
			return -1;
		case PATCH_NOT_DL_SEM_SUCCESS:
			return 0;
		default:
			DPRINTF("%s: failed to %s patch semaphore\n",
			    DEVNAME(sc), "get");
			return EAGAIN;
		}
	} else {
		switch (sem) {
		case PATCH_REL_SEM_SUCCESS:
			return 0;
		default:
			DPRINTF("%s: failed to %s patch semaphore\n",
			    DEVNAME(sc), "release");
			return EAGAIN;
		}
	}
}

int
mwx_mcu_init_download(struct mwx_softc *sc, uint32_t addr,
    uint32_t len, uint32_t mode)
{
	struct {
		uint32_t addr;
		uint32_t len;
		uint32_t mode;
	} req = {
		.addr = htole32(addr),
		.len = htole32(len),
		.mode = htole32(mode),
	};
	int cmd;

	if (addr == 0x200000 || addr == 0x900000)
		cmd = MCU_CMD_PATCH_START_REQ;
	else
		cmd = MCU_CMD_TARGET_ADDRESS_LEN_REQ;

	return mwx_mcu_send_wait(sc, cmd, &req, sizeof(req));
}

int
mwx_mcu_send_firmware(struct mwx_softc *sc, int cmd, u_char *data,
    size_t len, size_t max_len)
{
	size_t cur_len;
	int rv;

	while (len > 0) {
		cur_len = len;
		if (cur_len > max_len)
			cur_len = max_len;

		rv = mwx_mcu_send_msg(sc, cmd, data, cur_len, NULL);
		if (rv != 0)
			return rv;

		data += cur_len;
		len -= cur_len;

		mwx_dma_tx_cleanup(sc, &sc->sc_txfwdlq);
	}

	return 0;
}

int
mwx_mcu_start_patch(struct mwx_softc *sc)
{
	struct {
		uint8_t check_crc;
		uint8_t reserved[3];
	} req = {
		.check_crc = 0,
	};

	return mwx_mcu_send_wait(sc, MCU_CMD_PATCH_FINISH_REQ, &req,
	    sizeof(req));
}

int
mwx_mcu_start_firmware(struct mwx_softc *sc, uint32_t addr, uint32_t option)
{
	struct {
		uint32_t option;
		uint32_t addr;
	} req = {
		.option = htole32(option),
		.addr = htole32(addr),
	};

	return mwx_mcu_send_wait(sc, MCU_CMD_FW_START_REQ, &req, sizeof(req));
}

int
mt7921_mcu_get_nic_capability(struct mwx_softc *sc)
{
	struct mt76_connac_cap_hdr {
		uint16_t	n_elements;
		uint16_t	pad;
	} __packed *hdr;
	struct tlv_hdr {
		uint32_t	type;
		uint32_t	len;
	} __packed *tlv;
	struct mt76_connac_phy_cap {
		uint8_t		ht;
		uint8_t		vht;
		uint8_t		_5g;
		uint8_t		max_bw;
		uint8_t		nss;
		uint8_t		dbdc;
		uint8_t		tx_ldpc;
		uint8_t		rx_ldpc;
		uint8_t		tx_stbc;
		uint8_t		rx_stbc;
		uint8_t		hw_path;
		uint8_t		he;
	} __packed *cap;
	struct mbuf *m;
	int rv, seq, count, i;

	rv = mwx_mcu_send_msg(sc, MCU_CE_CMD_GET_NIC_CAPAB, NULL, 0, &seq);
	if (rv != 0)
		return rv;

	rv = mwx_mcu_wait_resp_msg(sc, MCU_CE_CMD_GET_NIC_CAPAB, seq, &m);
	if (rv != 0)
		return rv;

	/* the message was already pulled up by mwx_mcu_rx_event() */
	if (mbuf_len(m) < sizeof(*hdr)) {
		printf("%s: GET_NIC_CAPAB response size error\n", DEVNAME(sc));
		m_freem(m);
		return EINVAL;
	}
	hdr = mtod(m, struct mt76_connac_cap_hdr *);
	count = le16toh(hdr->n_elements);
	m_adj(m, sizeof(*hdr));

	for (i = 0; i < count; i++) {
		uint32_t type, len;

		if (mbuf_len(m) < sizeof(*tlv)) {
			printf("%s: GET_NIC_CAPAB tlv size error\n",
			    DEVNAME(sc));
			m_freem(m);
			return EINVAL;
		}

		tlv = mtod(m, struct tlv_hdr *);
		type = le32toh(tlv->type);
		len = le32toh(tlv->len);
		m_adj(m, sizeof(*tlv));

		if (mbuf_len(m) < len)
			break;
		switch (type) {
		case MT_NIC_CAP_6G:
			sc->sc_capa.has_6ghz = 1;
			break;
		case MT_NIC_CAP_MAC_ADDR:
			if (len < ETHER_ADDR_LEN)
				break;
			memcpy(sc->sc_lladdr, mtod(m, caddr_t), ETHER_ADDR_LEN);
			break;
		case MT_NIC_CAP_PHY:
			if (len < sizeof(*cap))
				break;
			cap = mtod(m, struct mt76_connac_phy_cap *);

			sc->sc_capa.num_streams = cap->nss;
			sc->sc_capa.antenna_mask = (1U << cap->nss) - 1;
			sc->sc_capa.has_2ghz = cap->hw_path & 0x01;
			sc->sc_capa.has_5ghz = cap->hw_path & 0x02;
			break;
		case MT_NIC_CAP_TX_RESOURCE:
			/* unused on PCIe devices */
			break;
		}
		m_adj(m, len);
	}

	printf("%s: address %s\n", DEVNAME(sc), ether_sprintf(sc->sc_lladdr));

	m_freem(m);
	return 0;
}

int
mt7921_mcu_fw_log_2_host(struct mwx_softc *sc, uint8_t ctrl)
{
	struct {
		uint8_t	ctrl;
		uint8_t	pad[3];
	} req = {
		.ctrl = ctrl,
	};

	return mwx_mcu_send_msg(sc, MCU_CE_CMD_FWLOG_2_HOST, &req,
	    sizeof(req), NULL);
}

int
mt7921_mcu_set_eeprom(struct mwx_softc *sc)
{
	struct req_hdr {
		uint8_t	buffer_mode;
		uint8_t	format;
		uint8_t pad[2];
	} req = {
		.buffer_mode = EE_MODE_EFUSE,
		.format = EE_FORMAT_WHOLE,
	};

	return mwx_mcu_send_wait(sc, MCU_EXT_CMD_EFUSE_BUFFER_MODE, &req,
	    sizeof(req));
}

int
mt7921_mcu_set_rts_thresh(struct mwx_softc *sc, uint32_t val, uint8_t band)
{
	struct {
		uint8_t		prot_idx;
		uint8_t		band;
		uint8_t		rsv[2];
		uint32_t	len_thresh;
		uint32_t	pkt_thresh;
	} __packed req = {
		.prot_idx = 1,
		.band = band,
		.len_thresh = htole32(val),
		.pkt_thresh = htole32(0x2),
	};

	return mwx_mcu_send_wait(sc, MCU_EXT_CMD_PROTECT_CTRL, &req,
	    sizeof(req));
}

int
mwx_mcu_set_deep_sleep(struct mwx_softc *sc, int ena)
{
	struct mwx_connac_config req = {
		.resp_type = 0,
	};

	DPRINTF("%s: %s deep sleep\n", DEVNAME(sc), ena ? "enable" : "disable");
	snprintf((char *)req.data, sizeof(req.data), "KeepFullPwr %d", !ena);
	mwx_mcu_diag_host_change(sc, ena ? "deep-sleep-enable-request" :
	    "deep-sleep-disable-request");
	return mwx_mcu_send_msg(sc, MCU_CE_CMD_CHIP_CONFIG, &req,
	     sizeof(req), NULL);
}

void
mt7921_mcu_low_power_event(struct mwx_softc *sc, struct mbuf *m)
{
	struct mt7921_mcu_lp_event {
		uint8_t state;
		uint8_t reserved[3];
	} __packed *event;

	if (mbuf_len(m) < sizeof(*event))
		return;
	event = mtod(m, struct mt7921_mcu_lp_event *);
	DPRINTF("%s: low power event state %d\n", DEVNAME(sc), event->state);
}

void
mt7921_mcu_tx_done_event(struct mwx_softc *sc, struct mbuf *m)
{
	struct mt7921_mcu_tx_done_event {
		uint8_t		pid;
		uint8_t		status;
		uint16_t	seq;
		uint8_t		wlan_idx;
		uint8_t		tx_cnt;
		uint16_t	tx_rate;
		uint8_t		flag;
		uint8_t		tid;
		uint8_t		rsp_rate;
		uint8_t		mcs;
		uint8_t		bw;
		uint8_t		tx_pwr;
		uint8_t		reason;
		uint8_t		rsv0[1];
		uint32_t	delay;
		uint32_t	timestamp;
		uint32_t	applied_flag;
		uint8_t		txs[28];
		uint8_t		rsv1[32];
	} __packed *event;

#ifdef AIRPORT_WCL
	/* The MCU RXD header is already stripped by mwx_mcu_rx_event(). */
	mwx_diag29_tx_done(sc, m);
#endif
	if (mbuf_len(m) < sizeof(*event))
		return;
	event = mtod(m, struct mt7921_mcu_tx_done_event *);
	// TODO mt7921_mac_add_txs(dev, event->txs);
}

int
mt7921_mcu_hw_scan(struct mwx_softc *sc, int bgscan)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_channel *c;
	struct mt76_connac_hw_scan_req	*req;
	struct mwx_mcu_diag_scan diag = {}, *trace = NULL;
	struct mbuf *m;
	int n_ssids = 0;
	int rv;
	uint8_t nchan, n_2g = 0, n_5g = 0;

	m = mwx_mcu_alloc_msg(sizeof(*req));
	if (m == NULL)
		return ENOMEM;
	diag.generation = mwx_diag17_scan_generation(sc);
	diag.epoch = __atomic_load_n(&sc->sc_mcu_diag_scan_epoch, __ATOMIC_RELAXED);
	diag.background = bgscan != 0;
	if (diag.generation != 0)
		trace = &diag;
#ifdef AIRPORT_WCL
	if (mwx_mcu_diag_scan_mode(sc) && !sc->sc_suspended &&
	    (ic->ic_wcl_scan_requested || ic->ic_wcl_join_requested) &&
	    !mwx_mcu_cmd_skipped(sc, MCU_CE_CMD_START_HW_SCAN)) {
		diag.browse = ic->ic_wcl_scan_requested;
		diag.join = !ic->ic_wcl_scan_requested;
		if ((diag.epoch & 1U) == 0) {
			mwx_mcu_diag_scan_glo(sc, &diag.request);
			mwx_mcu_diag_scan_context(sc, &diag.request);
			diag.capture_request = true;
			trace = &diag;
		}
	}
#endif
	req = mtod(m, struct mt76_connac_hw_scan_req *);
	/* The mbuf payload is not initialized by allocation. */
	memset(req, 0, sizeof(*req));

	sc->sc_flags |= MWX_FLAG_SCANNING;
	sc->sc_scan_seq_num = (sc->sc_scan_seq_num + 1) & 0x7f;

	req->seq_num = sc->sc_scan_seq_num /* | sc->sc_band_idx << 7 */;
	if (trace != NULL)
		trace->scan_seq = req->seq_num;
	req->bss_idx = /* mvif->idx */ 0;
	req->scan_type = /* sreq->n_ssids ? 1 : */ 0;
	req->probe_req_num = /* sreq->n_ssids ? 2 : */ 0;
	req->version = 1;

	/*
	 * Diagnostic escape hatch: "mtk7902passive=1" keeps the MT7902 scan
	 * fully passive - no probe request from the host (suppressed in the
	 * newstate task) and none from the firmware either (scan_type 0,
	 * probe_req_num 0, which is exactly what the Linux vendor driver
	 * sends for a scan request with no SSIDs). APs announce themselves
	 * with beacons, so networks still show up. Use it to tell a probe
	 * engine wedge apart from a channel hop / RX delivery wedge.
	 */
	int force_passive = 0;
	if (sc->sc_hwtype == MWX_HW_MT7902)
		PE_parse_boot_argn("mtk7902passive", &force_passive,
		    sizeof(force_passive));

#ifdef AIRPORT_WCL
	/*
	 * A scan macOS asked for (AirportMtkWlan): active when it wants probes,
	 * with its SSID (hidden networks), on its channels. Scans the driver
	 * starts itself stay passive over every channel, as with SimpleMtkWlan.
	 * Like Linux mt76: probing with no SSID is the wildcard (ssid_type 1).
	 */
	if (force_passive) {
		MWX_DEV_LOG(sc, "scan: mtk7902passive=1, keeping scan passive\n");
	} else if (ic->ic_wcl_scan_requested &&
	    AirportWCL::scanUsesProbes(true, ic->ic_wcl_scan_active)) {
		req->scan_type = 1;
		req->probe_req_num = 2;
		if (ic->ic_wcl_scan_ssid_length > 0 &&
		    ic->ic_wcl_scan_ssid_length <= IEEE80211_NWID_LEN) {
			req->ssids[0].ssid_len = htole32(ic->ic_wcl_scan_ssid_length);
			memcpy(req->ssids[0].ssid, ic->ic_wcl_scan_ssid,
			    ic->ic_wcl_scan_ssid_length);
			n_ssids = 1;
		}
	}
#endif

#ifdef NOTYET
	for (i = 0; i < sreq->n_ssids; i++) {
		if (!sreq->ssids[i].ssid_len)
			continue;
		req->ssids[i].ssid_len = htole32(sreq->ssids[i].ssid_len);
		memcpy(req->ssids[i].ssid, sreq->ssids[i].ssid,
		    sreq->ssids[i].ssid_len);
		n_ssids++;
	}
#endif

	req->ssid_type = n_ssids ? 0x4 : 0x1;
	req->ssid_type_ext = n_ssids ? 1 : 0;
	req->ssids_num = n_ssids;

	/* Prefer-5 GHz mode visits 5 GHz first, so a dual-band SSID's 5 GHz node is known before its 2.4 GHz beacon. */
	bool from5 = nmx_wifi_band != '2' && nmx_wifi_band != '5';
	nchan = 0;
	for (int pass = 0; pass < (from5 ? 2 : 1); pass++)
	for (c = &ic->ic_channels[1];
	    c <= &ic->ic_channels[IEEE80211_CHAN_MAX] &&
	    nchan < 64; c++) {
		struct mt76_connac_mcu_scan_channel *chan;
		uint8_t channel_num;

		if (c->ic_flags == 0)
			continue;
		/* prefer-5 GHz: pass 0 takes the 5 GHz channels, pass 1 the 2.4 GHz ones */
		if (from5 && (pass == 0) == IEEE80211_IS_CHAN_2GHZ(c))
			continue;
#ifdef AIRPORT_WCL
		bool restrict_chan = ic->ic_wcl_scan_requested && ic->ic_wcl_scan_restricted;
		if (restrict_chan && ic->ic_wcl_scan_ssid_length == 0 && !IEEE80211_IS_CHAN_2GHZ(c)) {
			// Allow full 5 GHz discovery during broadcast network scans
		} else if (!AirportWCL::scanChannelSelected(ic->ic_wcl_scan_channels,
		    restrict_chan,
		    ieee80211_mhz2ieee(c->ic_freq, 0)))
			continue;
#endif

		if (nchan < 32)
			chan = &req->channels[nchan];
		else
			chan = &req->ext_channels[nchan - 32];

		channel_num = ieee80211_mhz2ieee(c->ic_freq, 0);
		/* TODO IEEE80211_IS_CHAN_6GHZ -> chan->band = 3*/
		if (IEEE80211_IS_CHAN_2GHZ(c)) {
			chan->band = 1;
			n_2g++;
		} else {
			chan->band = 2;
			n_5g++;
		}
		chan->channel_num = channel_num;
		nchan++;
	}

	if (nchan <= 32) {
		req->channels_num = nchan;
	} else {
		req->channels_num = 32;
		req->ext_channels_num = nchan - 32;
	}

	req->channel_type = nchan ? 4 : 0;
	req->timeout_value = htole16(nchan * 120);
	req->channel_min_dwell_time = htole16(120);
	req->channel_dwell_time = htole16(120);
	if (sc->sc_hwtype == MWX_HW_MT7902) {
		/*
		 * Linux mt76 puts MT7902 on the connac2 scan path and zeroes the
		 * scan timing there (mt76_connac_mcu_hw_scan: "duration =
		 * is_connac2() ? 0 : MT76_CONNAC_SCAN_CHANNEL_TIME"; is_connac2()
		 * includes is_mt7902()), letting the firmware apply its internal
		 * per-channel defaults. Nonzero dwell values stall the WM mid-scan:
		 * one probe request goes out, then silence and no
		 * MCU_EVENT_SCAN_DONE, so no scan results are ever delivered.
		 */
		req->timeout_value = 0;
		req->channel_min_dwell_time = 0;
		req->channel_dwell_time = 0;
	}


#ifdef NOTYET
	if (sreq->ie_len > 0) {
		memcpy(req->ies, sreq->ie, sreq->ie_len);
		req->ies_len = htole16(sreq->ie_len);
	}
#endif

	req->scan_func |= SCAN_FUNC_SPLIT_SCAN;

	/* wildcard BSSID */
	memset(req->bssid, 0xff, ETHER_ADDR_LEN);
#ifdef NOTYET
	if (sreq->flags & NL80211_SCAN_FLAG_RANDOM_ADDR) {
		get_random_mask_addr(req->random_mac, sreq->mac_addr,
		    sreq->mac_addr_mask);
		req->scan_func |= SCAN_FUNC_RANDOM_MAC;
	}
#endif

	MWX_DEV_LOG(sc,
	    "scan request seq=%u channels=%u 2g=%u 5g=%u primary=%u ext=%u timeout=%u dwell=%u min_dwell=%u scan_func=0x%08x scan_type=%u probes=%u ssid_type=0x%x\n",
	    sc->sc_scan_seq_num, nchan, n_2g, n_5g, req->channels_num,
	    req->ext_channels_num, le16toh(req->timeout_value),
	    le16toh(req->channel_dwell_time),
	    le16toh(req->channel_min_dwell_time),
	    le32toh(req->scan_func), req->scan_type,
	    req->probe_req_num, req->ssid_type);

	rv = mwx_mcu_send_mbuf(sc, MCU_CE_CMD_START_HW_SCAN, m, NULL, NULL, trace);
	if (rv != 0)
		sc->sc_flags &= ~(MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN);

	return rv;
}

int
mt7921_mcu_hw_scan_cancel(struct mwx_softc *sc)
{
	struct {
		uint8_t		seq_num;
		uint8_t		is_ext_channel;
		uint8_t		rsv[2];
	} __packed req = {
		.seq_num = sc->sc_scan_seq_num,
	};
	uint64_t diag_id = mwx_diag17_cancel_id(sc, req.seq_num);
	int rv;

	rv = mwx_mcu_send_msg(sc, MCU_CE_CMD_CANCEL_HW_SCAN, &req,
	    sizeof(req), NULL);
	if (rv == 0) {
		mwx_diag17_cancel(sc, diag_id);
		sc->sc_flags &= ~(MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN);
	}
	return rv;
}

/*
 * Configure the RX filter through the MCU, the only way Linux mt76
 * programs it on MT7902 (mt7921_configure_filter ->
 * mt7921_mcu_set_rxfilter, payload verbatim). mode 1 applies `fif` as
 * the whole config, mode 2 only updates the drop bits selected by
 * bit_map (bit_op 0=set, 1=clear). fif BIT(31) is MT7921_FILTER_ENABLE;
 * BIT(2)/BIT(5)/BIT(6) are the FCSFAIL/CONTROL/OTHER_BSS pass-through
 * flags. With the filter enabled and no extra drop bits, the firmware
 * passes beacons and probe responses from every BSS, which is the
 * state Linux keeps while scanning.
 */
int
mt7921_mcu_set_rx_filter(struct mwx_softc *sc, uint32_t fif,
    uint8_t bit_op, uint32_t bit_map)
{
	struct {
		uint8_t	rsv[4];
		uint8_t	mode;
		uint8_t	rsv2[3];
		uint32_t	fif;
		uint32_t	bit_map;
		uint8_t	bit_op;
		uint8_t	pad[51];
	} __packed req = {
		.mode = fif ? 1 : 2,
		.fif = htole32(fif),
		.bit_map = htole32(bit_map),
		.bit_op = bit_op,
	};

	return mwx_mcu_send_msg(sc, MCU_CE_CMD_SET_RX_FILTER, &req,
	    sizeof(req), NULL);
}

void
mwx_end_scan_task(void *arg)
{
	struct mwx_softc *sc = (struct mwx_softc *)arg;
	struct ieee80211com *ic = &sc->sc_ic;
	int s;

	s = splnet();
	/*
	 * Entering RUN cancels the hardware scan, but the firmware can still
	 * report its completion afterwards. Ending that stale scan made
	 * net80211 choose and re-join the BSS we had just associated to
	 * (without a deauth), which the AP then ignored. Only background
	 * scans may complete while associated.
	 */
	if (ic->ic_state == IEEE80211_S_RUN &&
	    (ic->ic_flags & IEEE80211_F_BGSCAN) == 0) {
		MWX_DEV_LOG(sc, "ignoring stale scan completion in RUN\n");
		splx(s);
		return;
	}
#ifdef AIRPORT_WCL
	bool was_idle = ic->ic_wcl_scan_idle;
#endif
	ieee80211_end_scan(&ic->ic_if);
#ifdef AIRPORT_WCL
	if (!was_idle && ic->ic_wcl_scan_idle)
		mwx_diag17_checkpoint(sc, MWX_DIAG17_SCAN_IDLE);
#endif
	splx(s);
}

void
mt7921_mcu_scan_event(struct mwx_softc *sc, struct mbuf *m)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct mt76_connac_hw_scan_done *event;
	uint32_t probe_sum = 0, mdrdy_sum = 0;
	int i, nodes_before;

	if (mbuf_len(m) >= sizeof(*event))
		mwx_diag17_scan_done(sc, mtod(m, struct mt76_connac_hw_scan_done *)->seq_num);
	sc->sc_scan_done_count++;
	nodes_before = mwx_count_nodes(ic);
	sc->sc_scan_last_ieee80211_nodes = nodes_before;

	if (mbuf_len(m) >= sizeof(*event)) {
		event = mtod(m, struct mt76_connac_hw_scan_done *);
		for (i = 0; i < MT76_HW_SCAN_DONE_MAX_CHANNEL_NUM; i++) {
			probe_sum += event->beacon_probe_num[i];
			mdrdy_sum += event->mdrdy_count[i];
		}
		MWX_DEV_LOG(sc,
		    "scan done #%u seq=%u complete_ch=%u state=%u version=%u beacon_scan=%u probe_sum=%u mdrdy_sum=%u beacon_2g=%u beacon_5g=%u nodes_before=%d rx_norm=%u rx_fail=%u\n",
		    sc->sc_scan_done_count, event->seq_num,
		    event->complete_channel_num, event->current_state,
		    event->version, le32toh(event->beacon_scan_num),
		    probe_sum, mdrdy_sum, le32toh(event->beacon_2g_num),
		    le32toh(event->beacon_5g_num), nodes_before,
		    sc->sc_rx_pkt_normal, sc->sc_rx_fill_fail);
		if (sc->sc_hwtype == MWX_HW_MT7902) {
			/*
			 * Per-channel capture quality. Run E: a "good" scan summed
			 * mdrdy_sum=181 but delivered only 2 beacons, and a 27x5GHz
			 * active scan ran 1.5 s and reported zero activity on every
			 * channel. The done event carries per-channel channel_num /
			 * beacon_probe_num / mdrdy_count arrays - dump them to see
			 * which channels actually heard the medium.
			 */
			char chs[400];
			int k, lo, hi;
			size_t pos;
			unsigned int nch = event->complete_channel_num;

			if (nch > MT76_HW_SCAN_DONE_MAX_CHANNEL_NUM)
				nch = MT76_HW_SCAN_DONE_MAX_CHANNEL_NUM;

			for (lo = 0; lo < nch; lo = hi) {
				hi = lo + 32 > nch ? nch : lo + 32;
				pos = 0;
				chs[0] = '\0';
				for (k = lo; k < hi; k++) {
					int n = snprintf(chs + pos,
					    sizeof(chs) - pos, " %u/%u+%u",
					    event->channel_num[k],
					    event->beacon_probe_num[k],
					    event->mdrdy_count[k]);
					/* snprintf returns the size it wanted, even on truncation. */
					if (n < 0 || (size_t)n >= sizeof(chs) - pos)
						break;
					pos += (size_t)n;
				}
				MWX_DEV_LOG(sc,
				    "scan done chs[%u..%u] (ch/bcn+mdrdy):%s\n",
				    lo, hi - 1, chs);
			}
		}
	} else {
		MWX_DEV_LOG(sc,
		    "scan done #%u short event len=%zu nodes_before=%d rx_norm=%u rx_fail=%u\n",
		    sc->sc_scan_done_count, mbuf_len(m), nodes_before,
		    sc->sc_rx_pkt_normal, sc->sc_rx_fill_fail);
	}

	if (sc->sc_hwtype == MWX_HW_MT7902) {
		/*
		 * The firmware just reported the scan as done - a CANCEL_HW_SCAN
		 * for it can only confuse the fragile scan engine, and Run E
		 * showed the WM dying on the very next scan 220 ms later (scan
		 * #6) after this cancel + teardown + re-add sequence. Linux
		 * never cancels here either: mt7921_mcu_scan_event only queues
		 * the event and mt7921_scan_work completes the scan. Drop the
		 * flags and end the scan, exactly like mt76.
		 */
		sc->sc_flags &= ~(MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN);
	} else if (mt7921_mcu_hw_scan_cancel(sc) != 0) {
		return;
	}
	task_add(systq, &sc->sc_scan_task);
}

int
mt7921_mcu_set_mac_enable(struct mwx_softc *sc, int band, int enable)
{
	struct {
		uint8_t		enable;
		uint8_t		band;
		uint8_t		rsv[2];
	} __packed req = {
		.enable = (uint8_t)enable,
		.band = (uint8_t)band,
	};

	return mwx_mcu_send_wait(sc, MCU_EXT_CMD_MAC_INIT_CTRL, &req,
	    sizeof(req));
}

int
mt7921_mcu_set_channel_domain(struct mwx_softc *sc)
{
	struct {
		uint8_t		alpha2[4]; /* regulatory_request.alpha2 */
		uint8_t		bw_2g;	/* BW_20_40M		0
					 * BW_20M		1
					 * BW_20_40_80M		2
					 * BW_20_40_80_160M	3
					 * BW_20_40_80_8080M	4
					 */
		uint8_t		bw_5g;
		uint8_t		bw_6g;
		uint8_t		pad;
		uint8_t		n_2ch;
		uint8_t		n_5ch;
		uint8_t		n_6ch;
		uint8_t		pad2;
	} __packed *hdr;
	struct {
		uint16_t	hw_value;
		uint16_t	pad;
		uint32_t	flags;
	} __packed *channel;
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_channel *chan;
	struct mbuf *m;
	int i, len, rv;
	int n_2ch = 0, n_5ch = 0, n_6ch = 0;

	len = sizeof(*hdr) + IEEE80211_CHAN_MAX * sizeof(channel);
	m = mwx_mcu_alloc_msg(len);
	if (m == NULL)
		return ENOMEM;
	hdr = (decltype(hdr))mbuf_data(m);

	hdr->alpha2[0] = '0';
	hdr->alpha2[1] = '0';

	channel = (decltype(channel))(hdr + 1);

	hdr->bw_2g = 0;	/* BW_20_40M */
	for (i = 0; i <= IEEE80211_CHAN_MAX; i++) {
		chan = &ic->ic_channels[i];
		if (!IEEE80211_IS_CHAN_2GHZ(chan))
			continue;

		channel->hw_value = htole16(ieee80211_chan2ieee(ic, chan));
		channel->flags = htole32(0);	/* XXX */

		channel++;
		n_2ch++;
	}
	hdr->bw_5g = (sc->sc_hwtype == MWX_HW_MT7922) ? 3 : 2; /* 3 = 160M, 2 = 80M */
	for (i = 0; i <= IEEE80211_CHAN_MAX; i++) {
		chan = &ic->ic_channels[i];
		if (!IEEE80211_IS_CHAN_5GHZ(chan))
			continue;

		channel->hw_value = htole16(ieee80211_chan2ieee(ic, chan));
		channel->flags = htole32(0);	/* XXX */

		channel++;
		n_5ch++;
	}
#ifdef NOTYET
	/* 6GHz handling */
	hdr->bw_6g = (sc->sc_hwtype == MWX_HW_MT7922) ? 3 : 2; /* 3 = 160M, 2 = 80M */
	for (i = 0; i <= IEEE80211_CHAN_MAX; i++) {
		chan = &ic->ic_channels[i];
		if (!IEEE80211_IS_CHAN_6GHZ(chan))
			continue;

		channel->hw_value = htole16(ieee80211_chan2ieee(ic, chan));
		channel->flags = htole32(0);	/* XXX */

		channel++;
		n_6ch++;
	}
#endif

	memcpy(hdr->alpha2, sc->sc_alpha2, sizeof(sc->sc_alpha2));
	hdr->n_2ch = n_2ch;
	hdr->n_5ch = n_5ch;
	hdr->n_6ch = n_6ch;

	mwx_mcu_set_len(m, channel);
	rv = mwx_mcu_send_mbuf(sc, MCU_CE_CMD_SET_CHAN_DOMAIN, m, NULL);
	return rv;
}

uint8_t
mt7921_mcu_chan_bw(struct ieee80211_channel *channel)
{
	/*
	 * following modes are not yet supported
	 *  CMD_CBW_5MHZ, CMD_CBW_10MHZ, CMD_CBW_8080MHZ
	 */
	if (channel->ic_flags & IEEE80211_CHAN_VHT160)
		return CMD_CBW_160MHZ;
	if (channel->ic_flags & IEEE80211_CHAN_VHT80)
		return CMD_CBW_80MHZ;
	if (channel->ic_flags & IEEE80211_CHAN_40MHZ)
		return CMD_CBW_40MHZ;
	return CMD_CBW_20MHZ;
}

/*
 * Operating bandwidth and center channel negotiated with the AP: VHT80,
 * HT40 or 20 MHz.
 */
static void
mwx_node_chan_width(struct ieee80211_node *ni, uint8_t *bw, uint8_t *center)
{
	*bw = CMD_CBW_20MHZ;
	*center = ieee80211_mhz2ieee(ni->ni_chan->ic_freq, ni->ni_chan->ic_flags);
	if (ni->ni_chan->ic_center_freq1 == 0)
		return;
	if (((ni->ni_flags & IEEE80211_NODE_VHT) || (ni->ni_flags & IEEE80211_NODE_HE)) &&
	    ni->ni_chw == IEEE80211_CHAN_WIDTH_160) {
		*bw = CMD_CBW_160MHZ;
		*center = ieee80211_mhz2ieee(ni->ni_chan->ic_center_freq1,
		    ni->ni_chan->ic_flags);
	} else if (((ni->ni_flags & IEEE80211_NODE_VHT) || (ni->ni_flags & IEEE80211_NODE_HE)) &&
	    ni->ni_chw == IEEE80211_CHAN_WIDTH_80) {
		*bw = CMD_CBW_80MHZ;
		*center = ieee80211_mhz2ieee(ni->ni_chan->ic_center_freq1,
		    ni->ni_chan->ic_flags);
	} else if ((ni->ni_flags & (IEEE80211_NODE_HT | IEEE80211_NODE_VHT | IEEE80211_NODE_HE)) &&
	    ni->ni_chw == IEEE80211_CHAN_WIDTH_40) {
		*bw = CMD_CBW_40MHZ;
		*center = ieee80211_mhz2ieee(ni->ni_chan->ic_center_freq1,
		    ni->ni_chan->ic_flags);
	}
}

static int
mwx_mt7902_start_rx_path(struct mwx_softc *sc, uint32_t setup)
{
	const uint32_t cmd = MCU_EXT_CMD_SET_RX_PATH;
	struct ieee80211com *ic = &sc->sc_ic;
	if (sc->sc_hwtype != MWX_HW_MT7902 || ic->ic_opmode != IEEE80211_M_STA)
		return 0;
	int enabled = 0;
	PE_parse_boot_argn("mtk7902rxpath", &enabled, sizeof(enabled));
	if (enabled != 1) {
		MWX_DEV_LOG(sc, "0022 RX path disabled setup=%u boot_arg=%d\n", setup, enabled);
		return 0;
	}
	if (mwx_mcu_cmd_skipped(sc, cmd)) {
		MWX_DEV_LOG(sc, "0022 RX path rejected setup=%u reason=mtk_skip cmd=0x%08x\n",
		    setup, cmd);
		return EINVAL;
	}

	/* The initial PHY default lives in the channel table; the BSS may be empty. */
	const struct ieee80211_channel *channel = ic->ic_ibss_chan;
	const auto find_channel = [ic, channel](const auto &channels) -> unsigned {
		for (uint8_t number : channels)
			if (channel == &ic->ic_channels[number])
				return number;
		return 0;
	};
	unsigned band = IEEE80211_CHAN_2GHZ;
	unsigned control = sc->sc_capa.has_2ghz ? find_channel(mwx_channels_2ghz) : 0;
	if (control == 0 && sc->sc_capa.has_5ghz) {
		band = IEEE80211_CHAN_5GHZ;
		control = find_channel(mwx_channels_5ghz);
	}
	if (control == 0 ||
	    (channel->ic_flags & (IEEE80211_CHAN_2GHZ | IEEE80211_CHAN_5GHZ)) != band ||
	    channel->ic_freq != ieee80211_ieee2mhz(control, band)) {
		MWX_DEV_LOG(sc, "0022 RX path rejected setup=%u reason=initial-channel index=%u\n",
		    setup, control);
		return EINVAL;
	}
	const uint8_t mask = sc->sc_capa.antenna_mask;
	const unsigned streams = __builtin_popcount(mask);
	if (streams == 0 || streams != sc->sc_capa.num_streams) {
		MWX_DEV_LOG(sc, "0022 RX path rejected setup=%u reason=stream-mask mask=0x%02x streams=%u nss=%u\n",
		    setup, mask, streams, sc->sc_capa.num_streams);
		return EINVAL;
	}

	/* mt76 mt7921_mcu_set_chan_info(): primary PHY, initial 20 MHz chandef. */
	struct {
		uint8_t control_ch, center_ch, bw, tx_streams_num, rx_streams;
		uint8_t switch_reason, band_idx, center_ch2;
		uint16_t cac_case;
		uint8_t channel_band, rsv0;
		uint32_t outband_freq;
		uint8_t txpower_drop, ap_bw, ap_center_ch, rsv1[57];
	} __packed req = {};
	static_assert(sizeof(req) == 76, "SET_RX_PATH ABI");
	req.control_ch = req.center_ch = control;
	req.bw = CMD_CBW_20MHZ;
	req.tx_streams_num = streams;
	req.rx_streams = mask;
	req.switch_reason = CH_SWITCH_NORMAL;
	req.channel_band = band == IEEE80211_CHAN_5GHZ ? 1 : 0;

	MWX_DEV_LOG(sc, "0022 RX path begin setup=%u cmd=0x%08x len=%zu freq=%u control=%u center=%u bw=%u tx_streams=%u rx_mask=0x%02x band=%u\n",
	    setup, cmd, sizeof(req), channel->ic_freq, req.control_ch, req.center_ch,
	    req.bw, req.tx_streams_num, req.rx_streams, req.channel_band);
	const uint64_t started = mach_absolute_time();
	int seq = 0;
	int rv = mwx_mcu_send_msg(sc, cmd, &req, sizeof(req), &seq, NULL, NULL, true);
	if (rv != 0) {
		MWX_DEV_LOG(sc, "0022 RX path result setup=%u seq=%d stage=send rv=%d\n", setup, seq, rv);
		return rv;
	}
	struct mbuf *reply = NULL;
	rv = mwx_mcu_wait_resp_msg(sc, cmd, seq, &reply);
	sc->sc_mcu_wait[seq].mcu_rx_path_reply = MWX_RX_PATH_CLOSED;
	if (rv != 0) {
		MWX_DEV_LOG(sc, "0022 RX path result setup=%u seq=%d stage=wait rv=%d elapsed_us=%llu\n",
		    setup, seq, rv, mwx_diag21_elapsed_us(started, mach_absolute_time()));
		return rv;
	}
	const uint32_t status = le32toh(mtod(reply, const struct mwx_rx_path_result *)->status);
	m_freem(reply);
	rv = status == 0 ? 0 : EIO;
	MWX_DEV_LOG(sc, "0022 RX path result setup=%u seq=%d stage=firmware rv=%d status=0x%08x elapsed_us=%llu\n",
	    setup, seq, rv, status, mwx_diag21_elapsed_us(started, mach_absolute_time()));
	return rv;
}

int
mt7921_mcu_set_chan_info(struct mwx_softc *sc, int cmd, mwx_diag24_channel *observed)
{
	struct ieee80211_channel *channel;
	struct {
		uint8_t		control_ch;
		uint8_t		center_ch;
		uint8_t		bw;
		uint8_t		tx_streams_num;
		uint8_t		rx_streams;	/* mask or num */
		uint8_t		switch_reason;
		uint8_t		band_idx;
		uint8_t		center_ch2;	/* for 80+80 only */
		uint16_t	cac_case;
		uint8_t		channel_band;
		uint8_t		rsv0;
		uint32_t	outband_freq;
		uint8_t		txpower_drop;
		uint8_t		ap_bw;
		uint8_t		ap_center_ch;
		uint8_t		rsv1[57];
	} __packed req = {
		.tx_streams_num = sc->sc_capa.num_streams,
		.rx_streams = sc->sc_capa.antenna_mask,
		.band_idx = 0,	/* XXX 0 or 1 */
	};

	/* A newly allocated BSS has ni_chan == IEEE80211_CHAN_ANYC (NULL).
	 * 0008 introduced a call here before ieee80211_begin_scan initializes it.
	 * Linux uses the PHY chandef, not an unassociated BSS's channel. */
	if (sc->sc_hwtype == MWX_HW_MT7902 &&
	    sc->sc_ic.ic_state == IEEE80211_S_INIT)
		channel = sc->sc_ic.ic_ibss_chan;
	else if (sc->sc_ic.ic_opmode == IEEE80211_M_STA && sc->sc_ic.ic_bss != NULL)
		channel = sc->sc_ic.ic_bss->ni_chan;
	else
		channel = sc->sc_ic.ic_ibss_chan;

	if (sc->sc_hwtype == MWX_HW_MT7902 &&
	    (channel == NULL || channel->ic_freq == 0 ||
	    (channel->ic_flags & (IEEE80211_CHAN_2GHZ | IEEE80211_CHAN_5GHZ)) == 0)) {
		IOLog("SimpleMtkWlan-mwx: 0010 channel command rejected cmd=0x%x state=%d\n",
		    cmd, sc->sc_ic.ic_state);
		return EINVAL;
	}

	req.control_ch = ieee80211_mhz2ieee(channel->ic_freq,
		    channel->ic_flags);
	req.center_ch = req.control_ch;
	req.bw = CMD_CBW_20MHZ;
	/* Use the negotiated operating width, not the channel capabilities. */
	if (sc->sc_ic.ic_opmode == IEEE80211_M_STA && sc->sc_ic.ic_bss != NULL &&
	    channel == sc->sc_ic.ic_bss->ni_chan &&
	    (sc->sc_hwtype != MWX_HW_MT7902 ||
	    sc->sc_ic.ic_state != IEEE80211_S_INIT))
		mwx_node_chan_width(sc->sc_ic.ic_bss, &req.bw, &req.center_ch);

	req.ap_bw = req.bw;
	req.ap_center_ch = req.center_ch;

#ifdef NOTYET
	if (channel->ic_flags & IEEE80211_CHAN_6GHZ)
		req.channel_band = 2;
	else
#endif
	if (channel->ic_flags & IEEE80211_CHAN_5GHZ)
		req.channel_band = 1;
	else
		req.channel_band = 0;

#ifdef NOTYET
	if (dev->mt76.hw->conf.flags & IEEE80211_CONF_OFFCHANNEL)
		req.switch_reason = CH_SWITCH_SCAN_BYPASS_DPD;
	else if ((chandef->chan->flags & IEEE80211_CHAN_RADAR) &&
		 chandef->chan->dfs_state != NL80211_DFS_AVAILABLE)
		req.switch_reason = CH_SWITCH_DFS;
	else
#endif
		req.switch_reason = CH_SWITCH_NORMAL;

	if (cmd == MCU_EXT_CMD_CHANNEL_SWITCH)
		req.rx_streams = sc->sc_capa.num_streams;

#ifdef NOTYET
	if (chandef->width == NL80211_CHAN_WIDTH_80P80) {
		int freq2 = chandef->center_freq2;
		req.center_ch2 = ieee80211_frequency_to_channel(freq2);
	}
#endif

	if (sc->sc_hwtype == MWX_HW_MT7902)
		IOLog("SimpleMtkWlan-mwx: 0010 channel command cmd=0x%x control=%u center=%u bw=%u band=%u\n",
		    cmd, req.control_ch, req.center_ch, req.bw, req.channel_band);
	if (observed)
		*observed = { req.control_ch, req.center_ch, req.bw, req.channel_band };
	return mwx_mcu_send_wait(sc, cmd, &req, sizeof(req));
}

/* hardcoded version of what linux does */
void
mt7921_mcu_build_sku(struct mwx_softc *sc, int band, int8_t *sku)
{
	int max_power = 127;
	int i, offset = 4;

	memset(sku, max_power, MT_SKU_POWER_LIMIT);

	if (band == MT_TX_PWR_BAND_2GHZ) {
		/* cck */
		memset(sku, 0x28, 4);
	}

	/* ofdm */
	memset(sku + offset, 0x28, 8);
	offset += 8;

	/* ht */
	for (i = 0; i < 2; i++) {
		memset(sku + offset, 0x28, 8);
		offset += 8;
	}
	sku[offset++] = 0x28;

	/* vht */
	for (i = 0; i < 4; i++) {
		/* this only sets 10 out of 12 bytes on purpose */
		memset(sku + offset, 0x28, 10);
		offset += 12;
	}

	/* he */
	for (i = 0; i < 7; i++) {
		memset(sku + offset, 0x28, 12);
		offset += 12;
	}
}

int
mt7921_mcu_rate_txpower_band(struct mwx_softc *sc, int band,
    const uint8_t *chans, int n_chans, int is_last)
{
	struct mt76_connac_sku_tlv *sku_tlv;
	struct mt76_connac_tx_power_limit_tlv *tx_power_tlv;
	struct mbuf *m;
	int batch_size = 8;
	const int len = sizeof(*tx_power_tlv) + batch_size * sizeof(*sku_tlv);
	int rv = 0, idx, j;

	for (idx = 0; idx < n_chans; ) {
		int num_ch = batch_size;

		m = mwx_mcu_alloc_msg(len);
		if (m == NULL)
			return ENOMEM;
		tx_power_tlv = mtod(m, struct mt76_connac_tx_power_limit_tlv *);
		tx_power_tlv->band = band;
		memcpy(tx_power_tlv->alpha2, sc->sc_alpha2,
		    sizeof(sc->sc_alpha2));

		if (n_chans - idx < batch_size) {
			num_ch = n_chans - idx;
			if (is_last)
				tx_power_tlv->last_msg = 1;
		}
		tx_power_tlv->n_chan = sc->sc_hwtype == MWX_HW_MT7902 ?
		    num_ch : batch_size;

		sku_tlv = (struct mt76_connac_sku_tlv *)(tx_power_tlv + 1);

		for (j = 0; j < num_ch; j++, idx++) {
			sku_tlv->channel = chans[idx];
			mt7921_mcu_build_sku(sc, band, sku_tlv->pwr_limit);
			sku_tlv++;
		}

		mwx_mcu_set_len(m, sku_tlv);
		rv = mwx_mcu_send_mbuf(sc, MCU_CE_CMD_SET_RATE_TX_POWER, m,
		    NULL);
		if (rv != 0)
			break;
	}

	return rv;
}

int
mt7921_mcu_set_rate_txpower(struct mwx_softc *sc)
{
	static const uint8_t chan_list_2ghz[] = {
	    1, 2,  3,  4,  5,  6,  7,
	    8, 9, 10, 11, 12, 13, 14
	};
	static const uint8_t chan_list_5ghz[] = {
	    36,  38,  40,  42,  44,  46,  48,
	    50,  52,  54,  56,  58,  60,  62,
	    64, 100, 102, 104, 106, 108, 110,
	    112, 114, 116, 118, 120, 122, 124,
	    126, 128, 132, 134, 136, 138, 140,
	    142, 144, 149, 151, 153, 155, 157,
	    159, 161, 165
	};
	static const uint8_t chan_list_6ghz[] = {
	    1,   3,   5,   7,   9,  11,  13,
	    15,  17,  19,  21,  23,  25,  27,
	    29,  33,  35,  37,  39,  41,  43,
	    45,  47,  49,  51,  53,  55,  57,
	    59,  61,  65,  67,  69,  71,  73,
	    75,  77,  79,  81,  83,  85,  87,
	    89,  91,  93,  97,  99, 101, 103,
	    105, 107, 109, 111, 113, 115, 117,
	    119, 121, 123, 125, 129, 131, 133,
	    135, 137, 139, 141, 143, 145, 147,
	    149, 151, 153, 155, 157, 161, 163,
	    165, 167, 169, 171, 173, 175, 177,
	    179, 181, 183, 185, 187, 189, 193,
	    195, 197, 199, 201, 203, 205, 207,
	    209, 211, 213, 215, 217, 219, 221,
	    225, 227, 229, 233
	};
	int rv = 0;

	if (sc->sc_capa.has_2ghz)
		rv = mt7921_mcu_rate_txpower_band(sc, MT_TX_PWR_BAND_2GHZ,
		    chan_list_2ghz, nitems(chan_list_2ghz),
		    !(sc->sc_capa.has_5ghz || sc->sc_capa.has_6ghz));
	if (rv == 0 && sc->sc_capa.has_5ghz)
		rv = mt7921_mcu_rate_txpower_band(sc, MT_TX_PWR_BAND_5GHZ,
		    chan_list_5ghz, nitems(chan_list_5ghz),
		    !sc->sc_capa.has_6ghz);
	if (rv == 0 && sc->sc_capa.has_6ghz)
		rv = mt7921_mcu_rate_txpower_band(sc, MT_TX_PWR_BAND_6GHZ,
		    chan_list_6ghz, nitems(chan_list_6ghz), 1);
	return rv;
}

void
mt7921_mac_reset_counters(struct mwx_softc *sc)
{
	int i;

	for (i = 0; i < 4; i++) {
		mwx_read(sc, MT_TX_AGG_CNT(0, i));
		mwx_read(sc, MT_TX_AGG_CNT2(0, i));
	}

	/* XXX TODO stats in softc */

	/* reset airtime counters */
	mwx_read(sc, MT_MIB_SDR9(0));
	mwx_read(sc, MT_MIB_SDR36(0));
	mwx_read(sc, MT_MIB_SDR37(0));
	mwx_set(sc, MT_WF_RMAC_MIB_TIME0(0), MT_WF_RMAC_MIB_RXTIME_CLR);
	mwx_set(sc, MT_WF_RMAC_MIB_AIRTIME0(0), MT_WF_RMAC_MIB_RXTIME_CLR);
}

void
mt7921_mac_set_timing(struct mwx_softc *sc)
{
	uint16_t coverage_class = 0;		/* XXX */
	uint32_t val, reg_offset;
	uint32_t cck = MT_TIMEOUT_CCK_DEF_VAL;
	uint32_t ofdm = MT_TIMEOUT_OFDM_DEF_VAL;
	uint32_t offset;
	struct ieee80211_channel *chan = NULL;
	if (sc->sc_ic.ic_opmode == IEEE80211_M_STA && sc->sc_ic.ic_bss != NULL)
		chan = sc->sc_ic.ic_bss->ni_chan;
	else
		chan = sc->sc_ic.ic_ibss_chan;

	int is_2ghz = (chan && IEEE80211_IS_CHAN_2GHZ(chan)) ? 1 : (chan ? 0 : 1);
	uint32_t sifs = is_2ghz ? 10 : 16;
	uint32_t slottime = (!is_2ghz || (sc->sc_ic.ic_flags & IEEE80211_F_SHSLOT)) ?
	    IEEE80211_DUR_DS_SHSLOT : 20;

#ifdef NOTYET
	if (!test_bit(MT76_STATE_RUNNING, &phy->mt76->state))
		return;
#endif

	mwx_set(sc, MT_ARB_SCR(0),
	    MT_ARB_SCR_TX_DISABLE | MT_ARB_SCR_RX_DISABLE);
	delay(1);

	offset = 3 * coverage_class;
	reg_offset = offset | (offset << 16);

	mwx_write(sc, MT_TMAC_CDTR(0), cck + reg_offset);
	mwx_write(sc, MT_TMAC_ODTR(0), ofdm + reg_offset);
	mwx_write(sc, MT_TMAC_ICR0(0),
	    MT_IFS_EIFS_DEF | MT_IFS_RIFS_DEF |
	    (sifs << MT_IFS_SIFS_SHIFT) |
	    (slottime << MT_IFS_SLOT_SHIFT));

	if (slottime < 20 || !is_2ghz)
		val = MT7921_CFEND_RATE_DEFAULT;
	else
		val = MT7921_CFEND_RATE_11B;

	mwx_rmw(sc, MT_AGG_ACR0(0), val, MT_AGG_ACR_CFEND_RATE_MASK);
	mwx_clear(sc, MT_ARB_SCR(0),
	    MT_ARB_SCR_TX_DISABLE | MT_ARB_SCR_RX_DISABLE);
}

int
mt7921_mcu_uni_add_dev(struct mwx_softc *sc, struct mwx_vif *mvif,
    struct mwx_node *mn, int enable, uint32_t diag_generation)
{
	struct {
		struct {
			uint8_t		omac_idx;
			uint8_t		band_idx;
			uint16_t	pad;
		} __packed hdr;
		struct req_tlv {
			uint16_t	tag;
			uint16_t	len;
			uint8_t		active;
			uint8_t		pad;
			uint8_t		omac_addr[ETHER_ADDR_LEN];
		} __packed tlv;
	} dev_req = {
		.hdr = {
			.omac_idx = mvif->omac_idx,
			.band_idx = mvif->band_idx,
		},
		.tlv = {
			.tag = htole16(DEV_INFO_ACTIVE),
			.len = htole16(sizeof(dev_req.tlv)),
			.active = (uint8_t)enable,
		},
	};
	struct {
		struct {
			uint8_t		bss_idx;
			uint8_t		pad[3];
		} __packed hdr;
		struct mt76_connac_bss_basic_tlv basic;
	} basic_req = {
		.hdr = {
			.bss_idx = mvif->idx,
		},
		.basic = {
			.tag = htole16(UNI_BSS_INFO_BASIC),
			.len = htole16(
			    sizeof(struct mt76_connac_bss_basic_tlv)),
			.omac_idx = mvif->omac_idx,
			.band_idx = mvif->band_idx,
			.wmm_idx = mvif->wmm_idx,
			.active = (uint8_t)enable,
			.bmc_tx_wlan_idx = htole16(mn->wcid),
			.sta_idx = htole16(mn->wcid),
			.conn_state = 1,
		},
	};
	bool consecutive = sc->sc_hwtype == MWX_HW_MT7902 && sc->sc_mcu_diag == 3;
	bool mmio_only = sc->sc_hwtype == MWX_HW_MT7902 && mwx_mcu_diag_mmio_only(sc);
	int rv, idx, cmd, len;
	void *data;

	switch (sc->sc_ic.ic_opmode) {
	case IEEE80211_M_MONITOR:
#ifndef IEEE80211_STA_ONLY
	case IEEE80211_M_HOSTAP:
#endif
		basic_req.basic.conn_type =
		    htole32(STA_TYPE_AP | NETWORK_INFRA);
		break;
	case IEEE80211_M_STA:
		basic_req.basic.conn_type =
		    htole32(STA_TYPE_STA | NETWORK_INFRA);
		/* Linux assigns the reserved WCID after the interface add. */
		if (sc->sc_hwtype == MWX_HW_MT7902 && enable) {
			basic_req.basic.bmc_tx_wlan_idx = 0;
			basic_req.basic.sta_idx = 0;
		}
		break;
#ifndef IEEE80211_STA_ONLY
	case IEEE80211_M_IBSS:
		basic_req.basic.conn_type =
		    htole32(STA_TYPE_ADHOC | NETWORK_IBSS);
		break;
#endif
	default:
		panic("%s: unknown operation mode", DEVNAME(sc));
	}

	idx = mvif->omac_idx > EXT_BSSID_START ? HW_BSSID_0 : mvif->omac_idx;
	basic_req.basic.hw_bss_idx = idx;

	/* The address the vif answers to: the current one, not the factory one. */
	memcpy(dev_req.tlv.omac_addr,
	    IEEE80211_ADDR_EQ(sc->sc_ic.ic_myaddr, etheranyaddr) ?
	    sc->sc_lladdr : sc->sc_ic.ic_myaddr, ETHER_ADDR_LEN);

	if (enable) {
		if (consecutive && (mwx_mcu_cmd_skipped(sc,
		    MCU_UNI_CMD_DEV_INFO_UPDATE) || mwx_mcu_cmd_skipped(sc,
		    MCU_UNI_CMD_BSS_INFO_UPDATE))) {
			MWX_DEV_LOG(sc, "0014 activation blocked: DEV or BSS in mtk_skip\n");
			return EINVAL;
		}
		cmd = MCU_UNI_CMD_DEV_INFO_UPDATE;
		data = &dev_req;
		len = sizeof(dev_req);
	} else {
		cmd = MCU_UNI_CMD_BSS_INFO_UPDATE;
		data = &basic_req;
		len = sizeof(basic_req);
	}

printf("%s: %s cmd %x mvif idx %d omac %d band %d wmm %d\n", DEVNAME(sc), __func__, cmd, mvif->idx, mvif->omac_idx, mvif->band_idx, mvif->wmm_idx);
	rv = mwx_mcu_diag_probe(sc, enable ? "before-dev-enable" :
	    "before-bss-disable", enable != 0);
	if (rv != 0)
		return rv;
	if ((consecutive || mmio_only) && enable)
		mwx_mcu_diag_activation_sample(sc, "pre-dev", 0);
	rv = mwx_mcu_diag_send_wait(sc, enable ? "dev-enable" : "bss-disable",
	    cmd, data, len);
	if ((consecutive && enable) || mmio_only)
		mwx_mcu_diag_activation_sample(sc,
		    enable ? "dev-result" : "bss-disable-result", rv);
	/* Darwin wait failures are positive. Do not send the second command
	 * after the first has timed out on MT7902. Preserve the other chips. */
	if (rv < 0 || (sc->sc_hwtype == MWX_HW_MT7902 && rv != 0))
		return rv;
	if (!consecutive && !mmio_only) {
		rv = mwx_mcu_diag_probe(sc, enable ? "after-dev-enable" :
		    "after-bss-disable");
		if (rv != 0)
			return rv;
	}

	if (enable) {
		cmd = MCU_UNI_CMD_BSS_INFO_UPDATE;
		data = &basic_req;
		len = sizeof(basic_req);
	} else {
		cmd = MCU_UNI_CMD_DEV_INFO_UPDATE;
		data = &dev_req;
		len = sizeof(dev_req);
	}

printf("%s: %s cmd %x wcid %d\n", DEVNAME(sc), __func__, cmd, mn->wcid);
	uint32_t bss_setup = enable && sc->sc_hwtype == MWX_HW_MT7902 &&
	    sc->sc_mcu_diag == 6 && sc->sc_ic.ic_opmode == IEEE80211_M_STA ?
	    diag_generation : 0;
	rv = mwx_mcu_diag_send_wait(sc, enable ? "bss-enable" : "dev-disable",
	    cmd, data, len, bss_setup);
	if ((consecutive && enable) || mmio_only)
		mwx_mcu_diag_activation_sample(sc,
		    enable ? "bss-result" : "dev-disable-result", rv);
	if (rv != 0)
		return rv;
	return mwx_mcu_diag_probe(sc, enable ? "after-bss-enable" :
	    "after-dev-disable", enable != 0);
}

int
mt7921_mcu_set_sniffer(struct mwx_softc *sc, int enable)
{
	struct {
		uint8_t		band_idx;
		uint8_t		pad[3];
		struct sniffer_enable_tlv {
			uint16_t	tag;
			uint16_t	len;
			uint8_t		enable;
			uint8_t		pad[3];
		}		enable;
	} req = {
		.band_idx = 0,
		.enable = {
			.tag = htole16(0),
			.len = htole16(sizeof(req.enable)),
			.enable = (uint8_t)enable,
		},
	};

	return mwx_mcu_send_wait(sc, MCU_UNI_CMD_SNIFFER, &req, sizeof(req));
}

int
mt7921_mcu_set_beacon_filter(struct mwx_softc *sc, int enable)
{
	int rv;

	if (enable) {
#ifdef NOTYET
		rv = mt7921_mcu_uni_bss_bcnft(dev, vif, true);
		if (rv)
			return rv;
#endif
		mwx_set(sc, MT_WF_RFCR(0), MT_WF_RFCR_DROP_OTHER_BEACON);
	} else {
		rv = mt7921_mcu_set_bss_pm(sc, 0);
		if (rv)
			return rv;
		mwx_clear(sc, MT_WF_RFCR(0), MT_WF_RFCR_DROP_OTHER_BEACON);
	}
	return 0;
}

int
mt7921_mcu_set_bss_pm(struct mwx_softc *sc, int enable)
{
#ifdef NOTYET
	struct {
		uint8_t		bss_idx;
		uint8_t		dtim_period;
		uint16_t	aid;
		uint16_t	bcn_interval;
		uint16_t	atim_window;
		uint8_t		uapsd;
		uint8_t		bmc_delivered_ac;
		uint8_t		bmc_triggered_ac;
		uint8_t		pad;
	} req = {
		.bss_idx = mvif->mt76.idx,
		.aid = htole16(vif->cfg.aid),
		.dtim_period = vif->bss_conf.dtim_period,
		.bcn_interval = htole16(vif->bss_conf.beacon_int),
	};
#endif
	struct {
		uint8_t		bss_idx;
		uint8_t		pad[3];
	} req_hdr = {
		.bss_idx = /* mvif->mt76.idx XXX */ 0,
	};
	int rv;

	rv = mwx_mcu_send_msg(sc, MCU_CE_CMD_SET_BSS_ABORT,
		&req_hdr, sizeof(req_hdr), NULL);
#ifdef NOTYET
	if (rv != 0 || !enable)
		return rv;
	rv = mwx_mcu_send_msg(sc, MCU_CE_CMD_SET_BSS_CONNECTED,
		&req, sizeof(req), NULL);
#endif
	return rv;
}

#define IEEE80211_NUM_ACS	4
int
mt7921_mcu_set_tx(struct mwx_softc *sc, struct mwx_vif *mvif)
{
	struct edca {
		uint16_t	cw_min;
		uint16_t	cw_max;
		uint16_t	txop;
		uint16_t	aifs;
		uint8_t		guardtime;
		uint8_t		acm;
	} __packed;
	struct mt7921_mcu_tx {
		struct edca	edca[IEEE80211_NUM_ACS];
		uint8_t		bss_idx;
		uint8_t		qos;
		uint8_t		wmm_idx;
		uint8_t		pad;
	} __packed req = {
		.bss_idx = mvif->idx,
		.qos = /* vif->bss_conf.qos */ 0,
		.wmm_idx = mvif->wmm_idx,
	};
#ifdef NOTYET
	struct mu_edca {
		uint8_t		cw_min;
		uint8_t		cw_max;
		uint8_t		aifsn;
		uint8_t		acm;
		uint8_t		timer;
		uint8_t		padding[3];
	};
	struct mt7921_mcu_mu_tx {
		uint8_t		ver;
		uint8_t		pad0;
		uint16_t	len;
		uint8_t		bss_idx;
		uint8_t		qos;
		uint8_t		wmm_idx;
		uint8_t		pad1;
		struct mu_edca	edca[IEEE80211_NUM_ACS];
		uint8_t		pad3[32];
	} __packed req_mu = {
		.bss_idx = mvif->mt76.idx,
		.qos = vif->bss_conf.qos,
		.wmm_idx = mvif->mt76.wmm_idx,
	};
#endif
	static const int to_aci[] = { 1, 0, 2, 3 };
	int ac, rv;

	for (ac = 0; ac < IEEE80211_NUM_ACS; ac++) {
		//struct ieee80211_tx_queue_params *q = &mvif->queue_params[ac];
		struct edca *e = &req.edca[to_aci[ac]];

		e->aifs = htole16(/* q->aifs */ 2);
		e->txop = htole16(/* q->txop */ 0);

#ifdef NOTYET
		if (q->cw_min)
			e->cw_min = htole16(q->cw_min);
		else
#endif
			e->cw_min = htole16(5);

#ifdef NOTYET
		if ( q->cw_max)
			e->cw_max = htole16(q->cw_max);
		else
#endif
			e->cw_max = htole16(10);
	}

	rv = mwx_mcu_send_msg(sc, MCU_CE_CMD_SET_EDCA_PARMS, &req,
	    sizeof(req), NULL);

#ifdef NOTYET
	if (rv)
		return rv;
	if (!vif->bss_conf.he_support)
		return 0;

	for (ac = 0; ac < IEEE80211_NUM_ACS; ac++) {
		struct ieee80211_he_mu_edca_param_ac_rec *q;
		struct mu_edca *e;

		if (!mvif->queue_params[ac].mu_edca)
			break;

		q = &mvif->queue_params[ac].mu_edca_param_rec;
		e = &(req_mu.edca[to_aci[ac]]);

		e->cw_min = q->ecw_min_max & 0xf;
		e->cw_max = (q->ecw_min_max & 0xf0) >> 4;
		e->aifsn = q->aifsn;
		e->timer = q->mu_edca_timer;
	}

	rv = mt76_mcu_send_msg(&dev->mt76, MCU_CE_CMD(SET_MU_EDCA_PARMS),
	    &req_mu, sizeof(req_mu), false);
#endif
	return rv;
}

int
mt7921_mac_fill_rx(struct mwx_softc *sc, struct mbuf *m,
    struct ieee80211_rxinfo *rxi)
{
	struct ieee80211com *ic = &sc->sc_ic;
	uint32_t *rxd, *rxv = NULL;
	uint32_t rxd0, rxd1, rxd2, rxd3, rxd4;
//	uint32_t mode = 0;
	uint16_t hdr_gap /*, seq_ctrl = 0, fc = 0 */;
	uint8_t chfnum, remove_pad /*, qos_ctl = 0, amsdu_info */;
	int idx, unicast, num_rxd = 6;
	int i;
//	bool insert_ccmp_hdr = false;

	if (mbuf_len(m) < num_rxd * sizeof(uint32_t)) {
		if (sc->sc_rx_fill_fail < 64) {
			MWX_DEV_LOG(sc,
			    "rx drop reason=short-rxd len=%zu need=%zu\n",
			    mbuf_len(m), num_rxd * sizeof(uint32_t));
		}
		return -1;
	}

	rxd = mtod(m, uint32_t *);
	rxd0 = le32toh(rxd[0]);
	rxd1 = le32toh(rxd[1]);
	rxd2 = le32toh(rxd[2]);
	rxd3 = le32toh(rxd[3]);
	rxd4 = le32toh(rxd[4]);

	if (rxd1 & MT_RXD1_NORMAL_BAND_IDX) {
		MWX_RX_DROP_LOG(sc, "band-idx", -1, rxd0, rxd1, rxd2,
		    rxd3, rxd4);
		return -1;
	}

	if (rxd2 & MT_RXD2_NORMAL_AMSDU_ERR) {
		MWX_RX_DROP_LOG(sc, "amsdu-err", -1, rxd0, rxd1, rxd2,
		    rxd3, rxd4);
		return -1;
	}

	if (rxd2 & MT_RXD2_NORMAL_HDR_TRANS) {
		MWX_RX_DROP_LOG(sc, "hdr-trans", -1, rxd0, rxd1, rxd2,
		    rxd3, rxd4);
		return -1;
	}

	/* ICV error or CCMP/BIP/WPI MIC error */
	if (rxd1 & MT_RXD1_NORMAL_ICV_ERR) {
		MWX_RX_DROP_LOG(sc, "icv", -1, rxd0, rxd1, rxd2, rxd3,
		    rxd4);
		ic->ic_stats.is_rx_decryptcrc++;
		return -1;
	}

	if (rxd1 & MT_RXD1_NORMAL_FCS_ERR) {
		MWX_RX_DROP_LOG(sc, "fcs", -1, rxd0, rxd1, rxd2, rxd3,
		    rxd4);
		return -1;
	}

	if (rxd1 & MT_RXD1_NORMAL_TKIP_MIC_ERR) {
		/* report MIC failures to net80211 for TKIP */
		MWX_RX_DROP_LOG(sc, "tkip-mic", -1, rxd0, rxd1, rxd2,
		    rxd3, rxd4);
		ic->ic_stats.is_rx_locmicfail++;
		ieee80211_michael_mic_failure(ic, 0/* XXX */);
		return -1;
	}


	chfnum = (rxd3 & MT_RXD3_NORMAL_CH_NUM_MASK) >>
	    MT_RXD3_NORMAL_CH_NUM_SHIFT;
	unicast = (rxd3 & MT_RXD3_NORMAL_ADDR_TYPE_MASK) == MT_RXD3_NORMAL_U2M;
	idx = rxd1 & MT_RXD1_NORMAL_WLAN_IDX_MASK;

#if 0
	status->wcid = mt7921_rx_get_wcid(dev, idx, unicast);
	if (status->wcid) {
		struct mt7921_sta *msta;

		msta = container_of(status->wcid, struct mt7921_sta, wcid);
		spin_lock_bh(&dev->sta_poll_lock);
		if (list_empty(&msta->poll_list))
			list_add_tail(&msta->poll_list, &dev->sta_poll_list);
		spin_unlock_bh(&dev->sta_poll_lock);
	}
#endif

#if NOTYET
	if ((rxd0 & (MT_RXD0_NORMAL_IP_SUM | MT_RXD0_NORMAL_UDP_TCP_SUM)) ==
	    (MT_RXD0_NORMAL_IP_SUM | MT_RXD0_NORMAL_UDP_TCP_SUM)) {
		m->m_pkthdr.csum_flags = M_IPV4_CSUM_IN_OK |
		    M_TCP_CSUM_IN_OK | M_UDP_CSUM_IN_OK;
	}
#endif

	if ((rxd1 & MT_RXD1_NORMAL_SEC_MODE_MASK) != 0 &&
	    !(rxd1 & (MT_RXD1_NORMAL_CLM | MT_RXD1_NORMAL_CM))) {
		rxi->rxi_flags |= IEEE80211_RXI_HWDEC;
	} else if (ic->ic_state == IEEE80211_S_RUN) {
		/* Diagnose why the chip did not decrypt this frame. */
		static uint32_t nodec_log_count;
		if (nodec_log_count < 24) {
			MWX_DEV_LOG(sc,
			    "rx no-hwdec wlan_idx=%u sec_mode=%u cm=%d clm=%d sec_done=%d unicast=%d rxd=%08x/%08x/%08x/%08x\n",
			    rxd1 & MT_RXD1_NORMAL_WLAN_IDX_MASK,
			    (rxd1 & MT_RXD1_NORMAL_SEC_MODE_MASK) >> 16,
			    !!(rxd1 & MT_RXD1_NORMAL_CM),
			    !!(rxd1 & MT_RXD1_NORMAL_CLM),
			    !!(rxd1 & MT_RXD1_NORMAL_SEC_DONE),
			    (rxd3 & MT_RXD3_NORMAL_ADDR_TYPE_MASK) ==
			    MT_RXD3_NORMAL_U2M, rxd0, rxd1, rxd2, rxd3);
			nodec_log_count++;
		}
	}

	remove_pad = (rxd2 & MT_RXD2_NORMAL_HDR_OFFSET_MASK) >>
	    MT_RXD2_NORMAL_HDR_OFFSET_SHIFT;

	if (rxd2 & MT_RXD2_NORMAL_MAX_LEN_ERROR) {
		MWX_RX_DROP_LOG(sc, "max-len", -EINVAL, rxd0, rxd1, rxd2,
		    rxd3, rxd4);
		return -EINVAL;
	}

	rxd += 6;

	if (rxd1 & MT_RXD1_NORMAL_GROUP_4) {
		num_rxd += 4;
		rxd += 4;
	}
	if (rxd1 & MT_RXD1_NORMAL_GROUP_1) {
		num_rxd += 4;
		rxd += 4;
	}
	if (rxd1 & MT_RXD1_NORMAL_GROUP_2) {
		num_rxd += 2;
		rxd += 2;
	}
	if (rxd1 & MT_RXD1_NORMAL_GROUP_3) {	
		uint32_t v0, v1;
		int8_t chain[4], signal;

		rxv = rxd;
		num_rxd += 2;
		rxd += 2;

		v0 = le32toh(rxv[0]); /* XXX not implemented yet */ 
		v1 = le32toh(rxv[1]);
		if ((rxd3 & MT_RXD3_NORMAL_ADDR_TYPE_MASK) == MT_RXD3_NORMAL_U2M)
			mwx_rx_rate_account(v0);

		if (rxd1 & MT_RXD1_NORMAL_GROUP_5) {
			num_rxd += 18;
			rxd += 6;
			rxv = rxd;
			v1 = le32toh(rxv[0]); 
			rxd += 12;
		}
	

		chain[0] = rcpi_to_rssi(MT_PRXV_RCPI0_SHIFT, v1);
		chain[1] = rcpi_to_rssi(MT_PRXV_RCPI1_SHIFT, v1);
		chain[2] = rcpi_to_rssi(MT_PRXV_RCPI2_SHIFT, v1);
		chain[3] = rcpi_to_rssi(MT_PRXV_RCPI3_SHIFT, v1);

		signal = -128;
		for (i = 0; i < sc->sc_capa.num_streams; i++) {
			if (!(sc->sc_capa.antenna_mask & (1U << i)))
				continue;	
			if (chain[i] >= 0)
				continue;
			signal = MAX(signal, chain[i]);
		}
		rxi->rxi_rssi = signal;
		}

	if (mbuf_len(m) < num_rxd * sizeof(uint32_t)) {
		if (sc->sc_rx_fill_fail < 64) {
			MWX_DEV_LOG(sc,
			    "rx drop reason=short-groups len=%zu need=%zu rxd=%08x/%08x/%08x/%08x/%08x\n",
			    mbuf_len(m), num_rxd * sizeof(uint32_t),
			    rxd0, rxd1, rxd2, rxd3, rxd4);
		}
		return -1;
	}

#if 0
	if (rxd1 & MT_RXD1_NORMAL_GROUP_4) {
		uint32_t v0 = le32toh(rxd[0]);
		uint32_t v2 = le32toh(rxd[2]);

		fc = htole16(FIELD_GET(MT_RXD6_FRAME_CONTROL, v0));
		seq_ctrl = FIELD_GET(MT_RXD8_SEQ_CTRL, v2);
		qos_ctl = FIELD_GET(MT_RXD8_QOS_CTL, v2);

		rxd += 4;
	}

	if (rxd1 & MT_RXD1_NORMAL_GROUP_1) {
		u8 *data = (u8 *)rxd;

		if (status->flag & RX_FLAG_DECRYPTED) {
			switch (FIELD_GET(MT_RXD1_NORMAL_SEC_MODE, rxd1)) {
			case MT_CIPHER_AES_CCMP:
			case MT_CIPHER_CCMP_CCX:
			case MT_CIPHER_CCMP_256:
				insert_ccmp_hdr =
					(rxd2 & MT_RXD2_NORMAL_FRAG);
				/* FALLTHROUGH */
			case MT_CIPHER_TKIP:
			case MT_CIPHER_TKIP_NO_MIC:
			case MT_CIPHER_GCMP:
			case MT_CIPHER_GCMP_256:
				status->iv[0] = data[5];
				status->iv[1] = data[4];
				status->iv[2] = data[3];
				status->iv[3] = data[2];
				status->iv[4] = data[1];
				status->iv[5] = data[0];
				break;
			default:
				break;
			}
		}
		rxd += 4;
	}

	if (rxd1 & MT_RXD1_NORMAL_GROUP_2) {
		status->timestamp = le32_to_cpu(rxd[0]);
		status->flag |= RX_FLAG_MACTIME_START;

		if (!(rxd2 & MT_RXD2_NORMAL_NON_AMPDU)) {
			status->flag |= RX_FLAG_AMPDU_DETAILS;

			/* all subframes of an A-MPDU have the same timestamp */
			if (phy->rx_ampdu_ts != status->timestamp) {
				if (!++phy->ampdu_ref)
					phy->ampdu_ref++;
			}
			phy->rx_ampdu_ts = status->timestamp;

			status->ampdu_ref = phy->ampdu_ref;
		}

		rxd += 2;
	}

	/* RXD Group 3 - P-RXV */
	if (rxd1 & MT_RXD1_NORMAL_GROUP_3) {
		u8 stbc, gi;
		u32 v0, v1;
		bool cck;

		rxv = rxd;
		rxd += 2;

		v0 = le32_to_cpu(rxv[0]);
		v1 = le32_to_cpu(rxv[1]);

		if (v0 & MT_PRXV_HT_AD_CODE)
			status->enc_flags |= RX_ENC_FLAG_LDPC;

		status->chains = mphy->antenna_mask;
		status->chain_signal[0] = to_rssi(MT_PRXV_RCPI0, v1);
		status->chain_signal[1] = to_rssi(MT_PRXV_RCPI1, v1);
		status->chain_signal[2] = to_rssi(MT_PRXV_RCPI2, v1);
		status->chain_signal[3] = to_rssi(MT_PRXV_RCPI3, v1);
		status->signal = -128;
		for (i = 0; i < hweight8(mphy->antenna_mask); i++) {
			if (!(status->chains & BIT(i)) ||
			    status->chain_signal[i] >= 0)
				continue;

			status->signal = max(status->signal,
					     status->chain_signal[i]);
		}

		stbc = FIELD_GET(MT_PRXV_STBC, v0);
		gi = FIELD_GET(MT_PRXV_SGI, v0);
		cck = false;

		idx = i = FIELD_GET(MT_PRXV_TX_RATE, v0);
		mode = FIELD_GET(MT_PRXV_TX_MODE, v0);

		switch (mode) {
		case MT_PHY_TYPE_CCK:
			cck = true;
			fallthrough;
		case MT_PHY_TYPE_OFDM:
			i = mt76_get_rate(&dev->mt76, sband, i, cck);
			break;
		case MT_PHY_TYPE_HT_GF:
		case MT_PHY_TYPE_HT:
			status->encoding = RX_ENC_HT;
			if (i > 31)
				return -EINVAL;
			break;
		case MT_PHY_TYPE_VHT:
			status->nss =
				FIELD_GET(MT_PRXV_NSTS, v0) + 1;
			status->encoding = RX_ENC_VHT;
			if (i > 9)
				return -EINVAL;
			break;
		case MT_PHY_TYPE_HE_MU:
		case MT_PHY_TYPE_HE_SU:
		case MT_PHY_TYPE_HE_EXT_SU:
		case MT_PHY_TYPE_HE_TB:
			status->nss =
				FIELD_GET(MT_PRXV_NSTS, v0) + 1;
			status->encoding = RX_ENC_HE;
			i &= GENMASK(3, 0);

			if (gi <= NL80211_RATE_INFO_HE_GI_3_2)
				status->he_gi = gi;

			status->he_dcm = !!(idx & MT_PRXV_TX_DCM);
			break;
		default:
			return -EINVAL;
		}

		status->rate_idx = i;

		switch (FIELD_GET(MT_PRXV_FRAME_MODE, v0)) {
		case IEEE80211_STA_RX_BW_20:
			break;
		case IEEE80211_STA_RX_BW_40:
			if (mode & MT_PHY_TYPE_HE_EXT_SU &&
			    (idx & MT_PRXV_TX_ER_SU_106T)) {
				status->bw = RATE_INFO_BW_HE_RU;
				status->he_ru =
					NL80211_RATE_INFO_HE_RU_ALLOC_106;
			} else {
				status->bw = RATE_INFO_BW_40;
			}
			break;
		case IEEE80211_STA_RX_BW_80:
			status->bw = RATE_INFO_BW_80;
			break;
		case IEEE80211_STA_RX_BW_160:
			status->bw = RATE_INFO_BW_160;
			break;
		default:
			return -EINVAL;
		}

		status->enc_flags |= RX_ENC_FLAG_STBC_MASK * stbc;
		if (mode < MT_PHY_TYPE_HE_SU && gi)
			status->enc_flags |= RX_ENC_FLAG_SHORT_GI;

		if (rxd1 & MT_RXD1_NORMAL_GROUP_5) {
			rxd += 18;
		}
	}

	amsdu_info = FIELD_GET(MT_RXD4_NORMAL_PAYLOAD_FORMAT, rxd4);
	status->amsdu = !!amsdu_info;
	if (status->amsdu) {
		status->first_amsdu = amsdu_info == MT_RXD4_FIRST_AMSDU_FRAME;
		status->last_amsdu = amsdu_info == MT_RXD4_LAST_AMSDU_FRAME;
	}
#endif

	hdr_gap = num_rxd * sizeof(uint32_t) + 2 * remove_pad;
	if (mbuf_len(m) < hdr_gap + sizeof(struct ieee80211_frame_min)) {
		if (sc->sc_rx_fill_fail < 64) {
			MWX_DEV_LOG(sc,
			    "rx drop reason=short-80211 len=%zu hdr_gap=%u rxd=%08x/%08x/%08x/%08x/%08x\n",
			    mbuf_len(m), hdr_gap, rxd0, rxd1, rxd2, rxd3,
			    rxd4);
		}
		return -1;
	}
	m_adj(m, hdr_gap);
#if 0
	if (status->amsdu) {
		memmove(skb->data + 2, skb->data,
			ieee80211_get_hdrlen_from_skb(skb));
		skb_pull(skb, 2);
	}

	struct ieee80211_hdr *hdr;

	if (insert_ccmp_hdr) {
		u8 key_id = FIELD_GET(MT_RXD1_NORMAL_KEY_ID, rxd1);

		mt76_insert_ccmp_hdr(skb, key_id);
	}

	hdr = mt76_skb_get_hdr(skb);
	fc = hdr->frame_control;
	if (ieee80211_is_data_qos(fc)) {
		seq_ctrl = le16_to_cpu(hdr->seq_ctrl);
		qos_ctl = *ieee80211_get_qos_ctl(hdr);
	}

	if (!status->wcid || !ieee80211_is_data_qos(fc))
		return 0;

	status->aggr = unicast && !ieee80211_is_qos_nullfunc(fc);
	status->seqno = IEEE80211_SEQ_TO_SN(seq_ctrl);
	status->qos_ctl = qos_ctl;
#endif
	rxi->rxi_chan = chfnum;

	if (rxi->rxi_flags & IEEE80211_RXI_HWDEC) {
		/*
		 * MT7921/MT7922 firmware decrypts and removes CCMP IV/MIC.
		 * Leave the protected bit clear so net80211 does not try to
		 * strip an IV which is no longer present.
		 */
		struct ieee80211_frame *wh;

		wh = mtod(m, struct ieee80211_frame *);
		wh->i_fc[1] &= ~IEEE80211_FC1_PROTECTED;
	}

	/*
	 * RX A-MSDU: the hardware A-MSDU splitter (MDP_DCR0_DAMSDU_EN)
	 * hands over every subframe as its own buffer: the 802.11 header
	 * (A-MSDU bit set in QoS), 2 pad bytes, then one subframe (DA, SA, length, payload).
	 * Drop the 2 pad bytes and tag with MWX_RXI_AMSDU_MASK so mwx_rx joins
	 * them back into a single MPDU for net80211 decap.
	 */
	if ((rxd4 & MT_RXD4_NORMAL_PAYLOAD_FORMAT) != 0) {
		struct ieee80211_frame *wh = mtod(m, struct ieee80211_frame *);
		uint8_t *d = mtod(m, uint8_t *);
		size_t plen = mbuf_len(m);
		u_int hdrlen = ieee80211_get_hdrlen(wh);
		u_int off, sublen;
		int fmt = rxd4 & MT_RXD4_NORMAL_PAYLOAD_FORMAT;

		if (!ieee80211_has_qos(wh) || plen < hdrlen + 14)
			return -1;

		if (plen >= hdrlen + 2 + 14 &&
		    memcmp(d + hdrlen + 2, wh->i_addr1, IEEE80211_ADDR_LEN) == 0)
			off = 2;
		else if (memcmp(d + hdrlen, wh->i_addr1, IEEE80211_ADDR_LEN) == 0)
			off = 0;
		else
			off = 2;

		if (off) {
			memmove(d + off, d, hdrlen);
			m_adj(m, off);
			d = mtod(m, uint8_t *);
			wh = (struct ieee80211_frame *)d;
			plen = mbuf_len(m);
		}
		sublen = ((u_int)d[hdrlen + 12] << 8) | d[hdrlen + 13];
		if (hdrlen + 14 + sublen > plen)
			return -1;
		if (plen > hdrlen + 14 + sublen)
			m_adj(m, -(int)(plen - (hdrlen + 14 + sublen)));
		{
			u_int qoff = hdrlen - 2;
			if ((wh->i_fc[1] & IEEE80211_FC1_ORDER) && hdrlen >= 30)
				qoff -= 4;
			d[qoff] |= (IEEE80211_QOS_AMSDU & 0xff);
		}
		rxi->rxi_flags |= (uint32_t)fmt << MWX_RXI_AMSDU_SHIFT;
	}

	return 0;
}

uint32_t
mt7921_mac_tx_rate_val(struct mwx_softc *sc)
{
	int rateidx = 0, offset = 4;
	uint32_t rate, mode;

	/* XXX TODO basic_rates
	rateidx = ffs(vif->bss_conf.basic_rates) - 1;
	*/

	if (IEEE80211_IS_CHAN_2GHZ(sc->sc_ic.ic_bss->ni_chan))
		offset = 0;
	/* pick the lowest rate for hidden nodes */
	if (rateidx < 0)
		rateidx = 0;

	rateidx += offset;

	if (rateidx >= nitems(mt76_rates))
		rateidx = offset;

	rate =  mt76_rates[rateidx].hw_value;
	mode = (rate >> 8) << MT_TX_RATE_MODE_SHIFT;
	rate &= 0xff;

	return (rate & MT_TX_RATE_IDX_MASK) | (mode & MT_TX_RATE_MODE_MASK);
}

/* Is this 802.11 data frame an EAPOL frame (LLC/SNAP, ethertype 0x888e)? (luzility 110c92c) */
static int
mwx_is_eapol(struct mbuf *m, u_int hdrlen)
{
	static const uint8_t eapol_llc[8] = {
		0xaa, 0xaa, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8e
	};
	uint8_t llc[sizeof(eapol_llc)];

	if (mbuf_pkthdr_len(m) < hdrlen + sizeof(llc))
		return 0;
	if (mbuf_copydata(m, hdrlen, sizeof(llc), llc) != 0)
		return 0;
	return memcmp(llc, eapol_llc, sizeof(llc)) == 0;
}

void
mt7921_mac_write_txwi_80211(struct mwx_softc *sc, struct mbuf *m,
    struct ieee80211_node *ni, struct mt76_txwi *txp)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_frame *wh;
	uint32_t val;
	uint8_t fc_type, type, subtype, tid = 0;
	u_int hdrlen;
	int multicast;


	wh = mtod(m, struct ieee80211_frame *);
	/*
	 * fc_type keeps net80211's in-place encoding for comparisons with IEEE80211_FC0_TYPE_*; type/subtype are
	 * shifted for the TXD fields. Comparing the shifted value with IEEE80211_FC0_TYPE_DATA (0x08) took every
	 * data frame for management: fixed basic rate (1 Mbit/s CCK on 2.4 GHz, 6 Mbit/s OFDM on 5 GHz) and
	 * BA_DISABLE on all TX (WIFI-7: upload 0.9 / 5.1 Mbit/s). Same fix as luzility/SimpleMtkWlan 110c92c.
	 */
	fc_type = wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK;
	type = fc_type >> IEEE80211_FC0_TYPE_SHIFT;
	subtype = wh->i_fc[0] & IEEE80211_FC0_SUBTYPE_MASK;
	subtype >>= IEEE80211_FC0_SUBTYPE_SHIFT;
	multicast = IEEE80211_IS_MULTICAST(wh->i_addr1);

	if (fc_type == IEEE80211_FC0_TYPE_CTL)
		hdrlen = sizeof(struct ieee80211_frame_min);
	else
		hdrlen = ieee80211_get_hdrlen(wh);

	/* Put QoS frames on the data queue which maps to their TID. */
	if (ieee80211_has_qos(wh)) {
		uint16_t qos = ieee80211_get_qos(wh);

		tid = qos & IEEE80211_QOS_TID;
	}

	/*
	 * Like Linux: aggregate only TIDs with a TX Block Ack agreement, and
	 * let the MAC build A-MSDUs where the AP allowed A-MSDU in A-MPDU.
	 */
	if (type == (IEEE80211_FC0_TYPE_DATA >> IEEE80211_FC0_TYPE_SHIFT) &&
	    !multicast) {
		struct ieee80211_tx_ba *ba = ieee80211_has_qos(wh) && tid < 8 ?
		    &ni->ni_tx_ba[tid] : NULL;

		if (ba == NULL || ba->ba_state != IEEE80211_BA_AGREED)
			txp->txwi[3] |= htole32(MT_TXD3_BA_DISABLE);
		else if (sc->sc_tx_amsdu &&
		    (ba->ba_params & IEEE80211_ADDBA_AMSDU))
			txp->txwi[7] |= htole32(MT_TXD7_HW_AMSDU);
	}

#ifdef NOTYET
	if (ieee80211_is_action(fc) &&
	    mgmt->u.action.category == WLAN_CATEGORY_BACK &&
	    mgmt->u.action.u.addba_req.action_code == WLAN_ACTION_ADDBA_REQ) {
		u16 capab = le16_to_cpu(mgmt->u.action.u.addba_req.capab);

		txp->txwi[5] |= htole32(MT_TXD5_ADD_BA);
		tid = (capab >> 2) & IEEE80211_QOS_CTL_TID_MASK;
	} else if (ieee80211_is_back_req(hdr->frame_control)) {
		struct ieee80211_bar *bar = (struct ieee80211_bar *)hdr;
		u16 control = le16_to_cpu(bar->control);

		tid = FIELD_GET(IEEE80211_BAR_CTRL_TID_INFO_MASK, control);
	}
#endif

	/* Let the firmware know about our ADDBA requests (as Linux does). */
	if (type == (IEEE80211_FC0_TYPE_MGT >> IEEE80211_FC0_TYPE_SHIFT) &&
	    subtype == (IEEE80211_FC0_SUBTYPE_ACTION >>
	    IEEE80211_FC0_SUBTYPE_SHIFT) &&
	    mbuf_len(m) >= hdrlen + 5) {
		uint8_t *act = mtod(m, uint8_t *) + hdrlen;
		if (act[0] == IEEE80211_CATEG_BA &&
		    act[1] == IEEE80211_ACTION_ADDBA_REQ) {
			uint16_t capab = act[3] | (act[4] << 8);
			txp->txwi[5] |= htole32(MT_TXD5_ADD_BA);
			tid = (capab >> 2) & 0xf;
		}
	}

	val = MT_HDR_FORMAT_802_11 | MT_TXD1_HDR_INFO(hdrlen / 2) |
	    MT_TXD1_TID(tid);
	txp->txwi[1] |= htole32(val);

	val = MT_TXD2_FRAME_TYPE(type) | MT_TXD2_SUB_TYPE(subtype);
	if (multicast)
		val |= MT_TXD2_MULTICAST;

#ifdef NOTYET
	if (key && multicast && ieee80211_is_robust_mgmt_frame(skb) &&
	    key->cipher == WLAN_CIPHER_SUITE_AES_CMAC) {
		val |= MT_TXD2_BIP;
		txp->txwi[3] &= ~htole32(MT_TXD3_PROTECT_FRAME);
	}
#endif

	/* Like mt76 with IEEE80211_TX_CTL_USE_MINRATE, keep EAPOL at the basic rate. */
	if (multicast || fc_type != IEEE80211_FC0_TYPE_DATA ||
	    mwx_is_eapol(m, hdrlen)) {
		/* Fixed rata is available just for 802.11 txd */
		uint32_t rate, val6;

		val |= MT_TXD2_FIX_RATE;
		/* hardware won't add HTC for mgmt/ctrl frame */
		val |= htole32(MT_TXD2_HTC_VLD);

		rate = mt7921_mac_tx_rate_val(sc);

		val6 = MT_TXD6_FIXED_BW;
		val6 |= (rate << MT_TXD6_TX_RATE_SHIFT) & MT_TXD6_TX_RATE_MASK;
		txp->txwi[6] |= htole32(val6);
		txp->txwi[3] |= htole32(MT_TXD3_BA_DISABLE);
	}

	txp->txwi[2] |= htole32(val);

#ifdef NOTYET
	if (ieee80211_is_beacon(fc)) {
		txp->txwi[3] &= ~htole32(MT_TXD3_SW_POWER_MGMT);
		txp->txwi[3] |= htole32(MT_TXD3_REM_TX_COUNT);
	}

	if (info->flags & IEEE80211_TX_CTL_INJECTED) {
		u16 seqno = le16_to_cpu(hdr->seq_ctrl);

		if (ieee80211_is_back_req(hdr->frame_control)) {
			struct ieee80211_bar *bar;

			bar = (struct ieee80211_bar *)skb->data;
			seqno = le16_to_cpu(bar->start_seq_num);
		}

		val = MT_TXD3_SN_VALID |
			FIELD_PREP(MT_TXD3_SEQ, IEEE80211_SEQ_TO_SN(seqno));
		txp->txwi[3] |= htole32(val);
		txp->txwi[7] &= ~htole32(MT_TXD7_HW_AMSDU);
	}
#endif

	val = MT_TXD7_TYPE(type) | MT_TXD7_SUB_TYPE(subtype);
	txp->txwi[7] |= htole32(val);

#if NBPFILTER > 0
	if (__predict_false(sc->sc_drvbpf != NULL)) {
		struct mwx_tx_radiotap_header *tap = &sc->sc_txtap;
		uint16_t chan_flags;

		tap->wt_flags = 0;
		tap->wt_chan_freq = htole16(ni->ni_chan->ic_freq);
		chan_flags = ni->ni_chan->ic_flags;
		if (ic->ic_curmode != IEEE80211_MODE_11N &&
			ic->ic_curmode != IEEE80211_MODE_11AC) {
			chan_flags &= ~IEEE80211_CHAN_HT;
			chan_flags &= ~IEEE80211_CHAN_40MHZ;
		}
		if (ic->ic_curmode != IEEE80211_MODE_11AC)
			chan_flags &= ~IEEE80211_CHAN_VHT;
		tap->wt_chan_flags = htole16(chan_flags);
#ifdef NOTYET
		if ((ni->ni_flags & IEEE80211_NODE_HT) &&
		    !IEEE80211_IS_MULTICAST(wh->i_addr1) &&
		    type == IEEE80211_FC0_TYPE_DATA &&
		    rinfo->ht_plcp != MWX_RATE_HT_SISO_MCS_INV_PLCP) {
			tap->wt_rate = (0x80 | rinfo->ht_plcp);
		} else
			tap->wt_rate = rinfo->rate;
#endif
		tap->wt_rate = 2;
		if ((ic->ic_flags & IEEE80211_F_WEPON) &&
		    (wh->i_fc[1] & IEEE80211_FC1_PROTECTED))
			tap->wt_flags |= IEEE80211_RADIOTAP_F_WEP;

		bpf_mtap_hdr(sc->sc_drvbpf, tap, sc->sc_txtap_len,
		    m, BPF_DIRECTION_OUT);
	}
#endif

}

static inline uint8_t
mt7921_lmac_mapping(uint8_t ac)
{
	/* LMAC uses the reverse order of mac80211 AC indexes */
	return 3 - ac;
}

void
mt7921_mac_write_txwi(struct mwx_softc *sc, struct mbuf *m,
    struct ieee80211_node *ni, struct mt76_txwi *txp)
{
	struct mwx_node *mn = (struct mwx_node *)ni;
	struct ieee80211_frame *wh;
	uint32_t val, p_fmt, omac_idx;
	uint8_t q_idx, wmm_idx, band_idx;
	uint8_t phy_idx = 0;
	/*
	 * No per-frame TX status: TXWIs are released by the TX free event,
	 * and a TXS event for every frame only loaded the RX ring (Linux
	 * asks for status only when mac80211 needs it).
	 */
	int pid = MT_PACKET_ID_NO_SKB;
	enum mt76_txq_id qid = MT_TXQ_BE;
	/* mac80211 AC index (VO=0, VI=1, BE=2, BK=3) of the hardware queue */
	uint8_t ac = 0;

	wh = mtod(m, struct ieee80211_frame *);
	/*
	 * Data goes to the queue of its access category; management and
	 * control frames stay on VO, like mac80211. Everything used to go to
	 * VO, where the hardware does not aggregate best-effort traffic well.
	 */
	if ((wh->i_fc[0] & IEEE80211_FC0_TYPE_MASK) == IEEE80211_FC0_TYPE_DATA) {
		static const uint8_t tid_to_ac[8] = { 2, 3, 3, 2, 1, 1, 0, 0 };

		ac = ieee80211_has_qos(wh) ?
		    tid_to_ac[ieee80211_get_qos(wh) & IEEE80211_QOS_TID & 7] : 2;
	}
	omac_idx = sc->sc_vif.omac_idx << MT_TXD1_OWN_MAC_SHIFT;
	wmm_idx = sc->sc_vif.wmm_idx;
	band_idx = sc->sc_vif.band_idx;

	if (qid >= MT_TXQ_PSD) {
		p_fmt = MT_TX_TYPE_CT;
		q_idx = MT_LMAC_ALTX0;
	} else {
		p_fmt = MT_TX_TYPE_CT;
		q_idx = wmm_idx * MWX_MAX_WMM_SETS + mt7921_lmac_mapping(ac);

#ifdef NOTYET
		/* counting non-offloading skbs */
		wcid->stats.tx_bytes += skb->len;
		wcid->stats.tx_packets++;
#endif
	}

	val = ((mbuf_pkthdr_len(m) + MT_TXD_SIZE) & MT_TXD0_TX_BYTES_MASK) |
		p_fmt | MT_TXD0_Q_IDX(q_idx);
	txp->txwi[0] = htole32(val);

	val = MT_TXD1_LONG_FORMAT | (mn->wcid & MT_TXD1_WLAN_IDX_MASK) |
	    (omac_idx & MT_TXD1_OWN_MAC_MASK);
	if (phy_idx || band_idx)
		val |= MT_TXD1_TGID;
	txp->txwi[1] = htole32(val);
	txp->txwi[2] = 0;

	val = 15 << MT_TXD3_REM_TX_COUNT_SHIFT;
	if (wh->i_fc[1] & IEEE80211_FC1_PROTECTED)
		val |= MT_TXD3_PROTECT_FRAME;
#ifdef NOTYET
	if (info->flags & IEEE80211_TX_CTL_NO_ACK)
		val |= MT_TXD3_NO_ACK;
#endif
	txp->txwi[3] = htole32(val);
	txp->txwi[4] = 0;

	val = pid & MT_TXD5_PID;
	if (pid >= MT_PACKET_ID_FIRST)
		val |= MT_TXD5_TX_STATUS_HOST;
	txp->txwi[5] = htole32(val);
	txp->txwi[6] = 0;
	txp->txwi[7] = /* XXX wcid->amsdu ? htole32(MT_TXD7_HW_AMSDU) : */ 0;

#ifdef NOTYET
	if (is_8023)
		mt76_connac2_mac_write_txwi_8023(txp, m, wcid);
	else
#endif
		mt7921_mac_write_txwi_80211(sc, m, ni, txp);
}

void
mwx_mac_tx_free(struct mwx_softc *sc, struct mbuf *m, const struct mwx_diag21_irq &irq)
{
	struct mwx_txwi *mt;
	uint32_t *txfree;
	uint32_t txval;
	int count, i;

#ifdef AIRPORT_WCL
	const auto cutoff = mwx_diag25_notify_cutoff(sc, irq.auth_epoch);
#endif
	mwx_dma_tx_cleanup(sc, &sc->sc_txq);

	/* Both the event header and each PAIR/MSDU word must be present. */
	if (mbuf_pkthdr_len(m) < 2 * sizeof(txval))
		goto out;

	if ((m = m_pullup(m, mbuf_pkthdr_len(m))) == NULL)
		return;

	txfree = mtod(m, uint32_t *);
	txval = le32toh(txfree[0]);
	m_adj(m, 2 * sizeof(txval));

	count = MT_TX_FREE0_MSDU_CNT_GET(txval);

	if (count * sizeof(txval) > mbuf_len(m))
		goto out;

	txfree = mtod(m, uint32_t *);
	for (i = 0; i < count; i++) {
		uint16_t msdu;

		/* PAIR words extend count, but never the received payload. */
		if ((size_t)i >= mbuf_len(m) / sizeof(*txfree))
			break;
		txval = le32toh(txfree[i]);
		if (txval & MT_TX_FREE_PAIR) {
			count++;
			continue;
		}

		msdu = MT_TX_FREE_MSDU_ID_GET(txval);
		if (msdu >= sc->sc_txwi.mt_count)
			continue;
		mt = &sc->sc_txwi.mt_data[msdu];
		if (mt->mt_busy == 0)
			continue;
#ifdef AIRPORT_WCL
		mwx_diag25_tx_free(sc, mt, txval, irq.auth_epoch, cutoff);
#endif
		mwx_txwi_put(sc, mt);
	}

out:
	m_freem(m);
	mwx_tx_kick(sc);
}

int
mt7921_set_channel(struct mwx_softc *sc, mwx_diag24_channel *observed,
    uint64_t join_serial)
{
	int rv;

	/* stop queues, block other configs (MT76_RESET) */
	// XXX NOTYET mt76_set_channel(sc);

	rv = mt7921_mcu_set_chan_info(sc, MCU_EXT_CMD_CHANNEL_SWITCH, observed);
	if (rv)
		return rv;
	mt7921_mac_set_timing(sc);
#ifdef AIRPORT_WCL
	if (observed)
		mwx_diag26_post_timing(sc, join_serial, *observed);
#endif
	mt7921_mac_reset_counters(sc);

	/* restart queues */
	return 0;
}

uint8_t
mt7921_get_phy_mode_v2(struct mwx_softc *sc, struct ieee80211_node *ni)
{
	uint8_t mode = 0;

	if (ni == NULL)
		ni = sc->sc_ic.ic_bss;

	if (IEEE80211_IS_CHAN_2GHZ(ni->ni_chan)) {
		mode |= PHY_TYPE_BIT_HR_DSSS | PHY_TYPE_BIT_ERP;
		if (ieee80211_node_supports_ht(ni))
			mode |= PHY_TYPE_BIT_HT;
		if (ni->ni_flags & IEEE80211_NODE_HE)
			mode |= PHY_TYPE_BIT_HE;
	} else if (IEEE80211_IS_CHAN_5GHZ(ni->ni_chan) /* || CHAN_6GHZ */) {
		mode |= PHY_TYPE_BIT_OFDM;
		if (ieee80211_node_supports_ht(ni))
			mode |= PHY_TYPE_BIT_HT;
		/* only once VHT is actually negotiated (not just supported) */
		if (ni->ni_flags & IEEE80211_NODE_VHT)
			mode |= PHY_TYPE_BIT_VHT;
		if (ni->ni_flags & IEEE80211_NODE_HE)
			mode |= PHY_TYPE_BIT_HE;
	}
	return mode;
}

struct mbuf *
mwx_alloc_sta_req_tlv(int len)
{
	struct mbuf *m;

	/* Allocate mbuf cluster with enough space */
	m = MCLGETL(NULL, M_DONTWAIT, MCLBYTES);
	if (m == NULL)
		return NULL;

	/* align to have space for the mcu header */
	mbuf_setdata(m, (uint8_t *)mbuf_data(m) + sizeof(struct mwx_mcu_txd) + len, 0);
	mbuf_setlen(m, 0);
	mbuf_pkthdr_setlen(m, 0);

	return m;
}

void *
mwx_append_len(struct mbuf *m, int len)
{
	caddr_t p;
	size_t oldlen;

	KASSERT(m_trailingspace(m) >= len);

	oldlen = mbuf_len(m);
	p = mtod(m, caddr_t) + oldlen;
	mbuf_setlen(m, oldlen + len);
	mbuf_pkthdr_setlen(m, mbuf_len(m));
	memset(p, 0, len);

	return p;
}

/*
 * Reserve len bytes at the end of mbuf m, return to start of that area
 * after initializing the data. It also sets the tag and len hdr.
 */
void *
mwx_append_tlv(struct mbuf *m, uint16_t *tlvnum, int tag, int len)
{
	struct {
		uint16_t	tag;
		uint16_t	len;
	} tlv = {
		.tag = htole16(tag),
		.len = htole16(len),
	};
	caddr_t p;

	p = (caddr_t)mwx_append_len(m, len);
	memcpy(p, &tlv, sizeof(tlv));

	*tlvnum += 1;

	return p;
}

struct mbuf *
mwx_fill_sta_req_hdr(struct mbuf *m, struct mwx_vif *mvif,
    uint8_t muar_idx, uint16_t wcid, uint16_t tlvnum)
{
	struct sta_req_hdr *hdr;

	KASSERT(m_leadingspace(m) >= sizeof(struct sta_req_hdr));
	m = m_prepend(m, sizeof(struct sta_req_hdr), M_DONTWAIT);
	if (m == NULL)
		return NULL;
	hdr = mtod(m, struct sta_req_hdr *);
	memset(hdr, 0, sizeof(struct sta_req_hdr));

	hdr->bss_idx = mvif->idx;
	hdr->wlan_idx_lo = wcid & 0xff;
	hdr->wlan_idx_hi = wcid >> 8;
	hdr->muar_idx = muar_idx;
	hdr->is_tlv_append = 1;
	hdr->tlv_num = htole16(tlvnum);
	return m;
}

void
mt7921_mcu_add_basic_tlv(struct mbuf *m, uint16_t *tlvnum, struct mwx_softc *sc,
    struct ieee80211_node *ni, int add, int isnew)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct sta_rec_basic *basic;

	basic = (struct sta_rec_basic *)mwx_append_tlv(m, tlvnum,
	    STA_REC_BASIC, sizeof(*basic));

	basic->extra_info = htole16(EXTRA_INFO_VER);
	if (add) {
		if (isnew)
			basic->extra_info |= htole16(EXTRA_INFO_NEW);
		basic->conn_state = CONN_STATE_PORT_SECURE;
	} else {
		basic->conn_state = CONN_STATE_DISCONNECT;
	}

	if (ni == NULL) {
		basic->conn_type = htole32(STA_TYPE_BC | NETWORK_INFRA);
		memset(basic->peer_addr, 0xff, sizeof(basic->peer_addr));
		return;
	}

	switch (ic->ic_opmode) {
#ifndef IEEE80211_STA_ONLY
	case IEEE80211_M_HOSTAP:
		basic->conn_type = htole32(STA_TYPE_STA | NETWORK_INFRA);
		break;
#endif
	case IEEE80211_M_STA:
		basic->conn_type = htole32(STA_TYPE_AP | NETWORK_INFRA);
		break;
#ifndef IEEE80211_STA_ONLY
	case IEEE80211_M_IBSS:
	case IEEE80211_M_AHDEMO:
		basic->conn_type = htole32(STA_TYPE_ADHOC | NETWORK_IBSS);
		break;
#endif
	case IEEE80211_M_MONITOR:
		panic("mt7921_mcu_sta_basic_tlv unexpected operation mode");
	}

	basic->aid = htole16(IEEE80211_AID(ni->ni_associd));
	memcpy(basic->peer_addr, ni->ni_macaddr, IEEE80211_ADDR_LEN);
	basic->qos = (ni->ni_flags & IEEE80211_NODE_QOS) != 0;
}

void
mt7921_mcu_add_sta_tlv(struct mbuf *m, uint16_t *tlvnum, struct mwx_softc *sc,
    struct ieee80211_node *ni, int add, int isnew)
{
	//struct ieee80211com *ic = &sc->sc_ic;
	struct sta_rec_ra_info *ra_info;
	struct sta_rec_state *state;
	struct sta_rec_phy *phy;
	uint16_t supp_rates;

#ifdef NOTYET
	/* sta rec ht */
	if (sta->deflink.ht_cap.ht_supported) {
		struct sta_rec_ht *ht;

		ht = mwx_append_tlv(m, tlvnum, STA_REC_HT, sizeof(*ht));
		ht->ht_cap = htole16(sta->deflink.ht_cap.cap);
	}

	/* sta rec vht */
	if (sta->deflink.vht_cap.vht_supported) {
		struct sta_rec_vht *vht;

		vht = mwx_append_tlv(m, tlvnum, STA_REC_VHT,
		    sizeof(*vht));
		vht->vht_cap = htole32(sta->deflink.vht_cap.cap);
		vht->vht_rx_mcs_map = sta->deflink.vht_cap.vht_mcs.rx_mcs_map;
		vht->vht_tx_mcs_map = sta->deflink.vht_cap.vht_mcs.tx_mcs_map;
	}

	/* sta rec uapsd */
	/* from function:
		if (vif->type != NL80211_IFTYPE_AP || !sta->wme)
			return;
	*/
	mt7921_mcu_sta_uapsd(m, tlvnum, vif, ni);
#endif

#ifdef NOTYET
	if (sta->deflink.ht_cap.ht_supported || sta->deflink.he_cap.has_he)
		mt76_connac_mcu_sta_amsdu_tlv(skb, sta, vif);

	/* sta rec he */
	if (sta->deflink.he_cap.has_he) {
		mt76_connac_mcu_sta_he_tlv(skb, sta);
		if (band == NL80211_BAND_6GHZ &&
		    sta_state == MT76_STA_INFO_STATE_ASSOC) {
			struct sta_rec_he_6g_capa *he_6g_capa;

			he_6g_capa = mwx_append_tlv(m, tlvnum,
			    STA_REC_HE_6G, sizeof(*he_6g_capa));
			he_6g_capa->capa = sta->deflink.he_6ghz_capa.capa;
		}
	}
#endif

	/* 802.11ax Wi-Fi 6 HE station records */
	if (ni != NULL && (ni->ni_flags & IEEE80211_NODE_HE))
		mwx_yy_sta_he_tlv(m, tlvnum, &sc->sc_ic, ni);

	phy = (struct sta_rec_phy *)mwx_append_tlv(m, tlvnum, STA_REC_PHY,
	    sizeof(*phy));
	/* XXX basic_rates: bitmap of basic rates, each bit stands for an
	 *      index into the rate table configured by the driver in
	 *      the current band.
	 */
	phy->basic_rate = htole16(0x0150); /* XXX */
	phy->phy_type = mt7921_get_phy_mode_v2(sc, ni);
#ifdef NOTYET
	phy->ampdu = FIELD_PREP(IEEE80211_HT_AMPDU_PARM_FACTOR,
	    sta->deflink.ht_cap.ampdu_factor) |
	    FIELD_PREP(IEEE80211_HT_AMPDU_PARM_DENSITY,
	    sta->deflink.ht_cap.ampdu_density);
#endif
	/*
	 * Keep phy->rcpi at 0xdc (matching Linux mt76). The MT7921 MCU firmware
	 * autonomously tracks RCPI from received frames in its WTBL hardware table.
	 * Overriding RCPI with low dynamic values during peer setup causes firmware
	 * rate collapse, tx starvation, and link drops at weak signal levels.
	 */
	phy->rcpi = 0xdc;

#ifdef HACK
	supp_rates = sta->deflink.supp_rates[band];
	if (band == NL80211_BAND_2GHZ)
		supp_rates = FIELD_PREP(RA_LEGACY_OFDM, supp_rates >> 4) |
		FIELD_PREP(RA_LEGACY_CCK, supp_rates & 0xf);
	else
		supp_rates = FIELD_PREP(RA_LEGACY_OFDM, supp_rates);
#else
	supp_rates = RA_LEGACY_OFDM;
#endif

	ra_info = (struct sta_rec_ra_info *)mwx_append_tlv(m, tlvnum,
	    STA_REC_RA, sizeof(*ra_info));
	ra_info->legacy = htole16(supp_rates);
#ifdef NOTYET
	if (sta->deflink.ht_cap.ht_supported)
		memcpy(ra_info->rx_mcs_bitmask,
			sta->deflink.ht_cap.mcs.rx_mask,
			HT_MCS_MASK_NUM);
#endif

	state = (struct sta_rec_state *)mwx_append_tlv(m, tlvnum,
	    STA_REC_STATE, sizeof(*state));
	state->state = /* XXX sta_state */ 0;
#ifdef NOTYET
	if (sta->deflink.vht_cap.vht_supported) {
		state->vht_opmode = sta->deflink.bandwidth;
		state->vht_opmode |= (sta->deflink.rx_nss - 1) <<
			IEEE80211_OPMODE_NOTIF_RX_NSS_SHIFT;
	}
#endif
}

int
mt7921_mcu_wtbl_generic_tlv(struct mbuf *m, uint16_t *tlvnum,
    struct mwx_softc *sc, struct ieee80211_node *ni)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct wtbl_generic *generic;
	struct wtbl_rx *rx;

	generic = (struct wtbl_generic *)mwx_append_tlv(m, tlvnum,
	    WTBL_GENERIC, sizeof(*generic));

	if (ni) {
		generic->partial_aid = htole16(IEEE80211_AID(ni->ni_associd));
		memcpy(generic->peer_addr, ni->ni_macaddr, IEEE80211_ADDR_LEN);
		generic->muar_idx = sc->sc_vif.omac_idx;
		generic->qos = (ni->ni_flags & IEEE80211_NODE_QOS) != 0;
	} else {
		memset(generic->peer_addr, 0xff, IEEE80211_ADDR_LEN);
		generic->muar_idx = 0xe;
	}

	rx = (struct wtbl_rx *)mwx_append_tlv(m, tlvnum, WTBL_RX,
	    sizeof(*rx));
#ifndef IEEE80211_STA_ONLY
	rx->rca1 = ni ? ic->ic_opmode != IEEE80211_M_HOSTAP : 1;
#else
	rx->rca1 = 1;
#endif
	rx->rca2 = 1;
	rx->rv = 1;

	return sizeof(*generic) + sizeof(*rx);
}

int
mt7921_mcu_wtbl_hdr_trans_tlv(struct mbuf *m, uint16_t *tlvnum,
    struct mwx_softc *sc, struct ieee80211_node *ni)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct wtbl_hdr_trans *htr;

	htr = (struct wtbl_hdr_trans *)mwx_append_tlv(m, tlvnum,
	    WTBL_HDR_TRANS, sizeof(*htr));

	/* no hdr decapsulation offload */
	htr->no_rx_trans = 1;

	if (ic->ic_opmode == IEEE80211_M_STA)
		htr->to_ds = 1;
	else
		htr->from_ds = 1;

	return sizeof(*htr);
}

int
mt7921_mcu_wtbl_ht_tlv(struct mbuf *m, uint16_t *tlvnum,
    struct mwx_softc *sc, struct ieee80211_node *ni)
{
	struct wtbl_smps *smps;

	/* XXX lots missing here */

	smps = (struct wtbl_smps *)mwx_append_tlv(m, tlvnum, WTBL_SMPS,
	    sizeof(*smps));
	/* spatial multiplexing power save mode, off for now */
	//smps->smps = (sta->deflink.smps_mode == IEEE80211_SMPS_DYNAMIC);

	return sizeof(*smps);
}

int
mt7921_mac_sta_update(struct mwx_softc *sc, struct ieee80211_node *ni,
    int add, int isnew)
{
	struct mwx_node *mw = (struct mwx_node *)ni;
	struct mwx_vif *mvif = &sc->sc_vif;
	struct sta_rec_wtbl *wtbl;
	struct mbuf *m = NULL;
	uint16_t tlvnum = 0, wnum = 0;
	int wlen = 0;

	m = mwx_alloc_sta_req_tlv(sizeof(struct sta_req_hdr));
	if (m == NULL)
		return ENOBUFS;

	if (ni != NULL)
		mt7921_mcu_add_basic_tlv(m, &tlvnum, sc, ni, add, isnew);

	if (ni != NULL && add)
		mt7921_mcu_add_sta_tlv(m, &tlvnum, sc, ni, add, isnew);

	wtbl = (struct sta_rec_wtbl *)mwx_append_tlv(m, &tlvnum,
	    STA_REC_WTBL, sizeof(*wtbl));
	wtbl->wlan_idx_lo = mw ? mw->wcid & 0xff : 0;
	wtbl->wlan_idx_hi = mw ? mw->wcid >> 8 : 0;
	wtbl->operation = WTBL_RESET_AND_SET;

	if (add) {
		wlen += mt7921_mcu_wtbl_generic_tlv(m, &wnum, sc, ni);
		wlen += mt7921_mcu_wtbl_hdr_trans_tlv(m, &wnum, sc, ni);

		if (ni)
			wlen += mt7921_mcu_wtbl_ht_tlv(m, &wnum, sc, ni);
	}

	wtbl->tlv_num = htole16(wnum);
	wtbl->len = htole16(le16toh(wtbl->len) + wlen);

	m = mwx_fill_sta_req_hdr(m, mvif, ni ? mvif->omac_idx : 0,
	    mw ? mw->wcid : 0, tlvnum);
	if (m == NULL)
		return ENOBUFS;

	{
		int rv = mwx_mcu_send_mbuf_wait(sc, MCU_UNI_CMD_STA_REC_UPDATE, m);
		MWX_DEV_LOG(sc, "sta_update add=%d new=%d wcid=%u peer=%s rv=%d\n",
		    add, isnew, mw ? mw->wcid : 0,
		    ni ? ether_sprintf(ni->ni_macaddr) : "-", rv);
		return rv;
	}
}

static int
mt7921_key_to_cipher_id(struct ieee80211_key *k)
{
	switch (k->k_cipher) {
	case IEEE80211_CIPHER_CCMP:
		 return MCU_CIPHER_AES_CCMP;
	case IEEE80211_CIPHER_TKIP:
		return MCU_CIPHER_TKIP;
	case IEEE80211_CIPHER_WEP40:
		return MCU_CIPHER_WEP40;
	case IEEE80211_CIPHER_WEP104:
		 return MCU_CIPHER_WEP104;
	case IEEE80211_CIPHER_BIP:
		return MCU_CIPHER_BIP_CMAC_128;
	default:
		return MCU_CIPHER_NONE;
	}
}

void
mt7921_mcu_add_key_tlv(struct mbuf *m, uint16_t *tlvnum,
    struct ieee80211_key *k, int add)
{
	struct sta_rec_sec *sec;
	struct sta_rec_sec_key *key;

	sec = (struct sta_rec_sec *)mwx_append_tlv(m, tlvnum, STA_REC_KEY,
	    sizeof(*sec));

	if (add) {
		sec->n_cipher = 1;
		sec->add = 0;	/* connac2 has inverted logic */
		sec->len = htole16(sizeof(*sec) + sizeof(*key));

		key = (struct sta_rec_sec_key *)mwx_append_len(m, sizeof(*key));
		key->cipher_id = mt7921_key_to_cipher_id(k);
		key->cipher_len = sizeof(*key);
		key->key_id = k->k_id;
		key->key_len = k->k_len;

		KASSERT(k->k_len <= sizeof(key->key));
		memcpy(key->key, k->k_key, k->k_len);

		if (key->cipher_id == MCU_CIPHER_TKIP &&
		    k->k_len == sizeof(key->key)) {
			/* Rx/Tx MIC keys are swapped. */
			memcpy(key->key + 16, k->k_key + 24, 8);
			memcpy(key->key + 24, k->k_key + 16, 8);
		}
	} else {
		sec->add = 1;
		sec->n_cipher = 0;
	}
}

int
mt7921_mcu_sta_key_update(struct mwx_softc *sc, struct ieee80211_node *ni,
    struct ieee80211_key *k)
{
	struct mwx_vif *mvif = &sc->sc_vif;
	struct mwx_node *mn = (struct mwx_node *)ni;
	struct mbuf *m;
	int want_keymask = (MWX_NODE_FLAG_HAVE_PAIRWISE_KEY |
	    MWX_NODE_FLAG_HAVE_GROUP_KEY);
	int rv;
	uint16_t tlvnum = 0, wcid = 0;
	uint8_t muar_idx = 0;

	if (ni == NULL) {
		ni = sc->sc_ic.ic_bss;
		mn = (struct mwx_node *)ni;
	}
	if (ni == NULL)
		return ENXIO;

	if ((k->k_flags & IEEE80211_KEY_GROUP) != 0) {
		wcid = mvif->vif_mn.wcid;
		muar_idx = 0x0e;
	} else {
		wcid = mn->wcid;
	}

	m = mwx_alloc_sta_req_tlv(sizeof(struct sta_req_hdr));
	if (m == NULL)
		return ENOBUFS;

	DPRINTF("%s: %s: ni %p, k_id %d, k_flags %x k_cipher %d wcid %d\n",
	    DEVNAME(sc), "add key", ni, k->k_id, k->k_flags, k->k_cipher, wcid);
	MWX_DEV_LOG(sc,
	    "key add request id=%d flags=0x%x cipher=%d len=%d wcid=%u muar=%u ni=%p\n",
	    k->k_id, k->k_flags, k->k_cipher, k->k_len, wcid, muar_idx, ni);

	mt7921_mcu_add_key_tlv(m, &tlvnum, k, 1);
	m = mwx_fill_sta_req_hdr(m, mvif, muar_idx, wcid, tlvnum);
	if (m == NULL)
		return ENOBUFS;

	rv = mwx_mcu_send_mbuf_wait(sc, MCU_UNI_CMD_STA_REC_UPDATE, m);
	if (rv != 0)
		return rv;
	MWX_DEV_LOG(sc,
	    "key add done id=%d flags=0x%x cipher=%d wcid=%u node_flags_before=0x%x\n",
	    k->k_id, k->k_flags, k->k_cipher, wcid, mn->flags);

	/* Keep track of added keys to trigger link up when all are done. */
	if ((k->k_flags & IEEE80211_KEY_GROUP) != 0)
		mn->flags |= MWX_NODE_FLAG_HAVE_GROUP_KEY;
	else
		mn->flags |= MWX_NODE_FLAG_HAVE_PAIRWISE_KEY;

	if ((mn->flags & want_keymask) == want_keymask) {
		DPRINTF("marking port %s valid\n", ether_sprintf(ni->ni_macaddr));
		MWX_DEV_LOG(sc,
		    "key add complete port valid mac=%s node_flags=0x%x\n",
		    ether_sprintf(ni->ni_macaddr), mn->flags);
		if (ni->ni_flags & IEEE80211_NODE_MFP)
			ni->ni_flags |= IEEE80211_NODE_TXMGMTPROT;
		ni->ni_port_valid = 1;
		ieee80211_set_link_state(&sc->sc_ic, LINK_STATE_UP);
	}

	return 0;
}

void
mt7921_mcu_sta_key_delete(struct mwx_softc *sc, struct ieee80211_node *ni,
    struct ieee80211_key *k)
{
	struct mwx_vif *mvif = &sc->sc_vif;
	struct mwx_node *mn = (struct mwx_node *)ni;
	struct mbuf *m;
	uint16_t tlvnum = 0, wcid = 0;
	uint8_t muar_idx = 0;

	if (ni == NULL) {
		ni = sc->sc_ic.ic_bss;
		mn = (struct mwx_node *)ni;
	}
	if (ni == NULL)
		return;

	if ((k->k_flags & IEEE80211_KEY_GROUP) != 0) {
		wcid = mvif->vif_mn.wcid;
		muar_idx = 0x0e;
		mn->flags &= ~MWX_NODE_FLAG_HAVE_GROUP_KEY;
	} else {
		wcid = mn->wcid;
		mn->flags &= ~MWX_NODE_FLAG_HAVE_PAIRWISE_KEY;
	}

	m = mwx_alloc_sta_req_tlv(sizeof(struct sta_req_hdr));
	if (m == NULL)
		return;

	DPRINTF("%s: %s: ni %p, k_id %d, k_flags %x k_cipher %d wcid %d\n",
	    DEVNAME(sc), "delete key", ni, k->k_id, k->k_flags, k->k_cipher,
	    wcid);

	mt7921_mcu_add_key_tlv(m, &tlvnum, k, 0);
	m = mwx_fill_sta_req_hdr(m, mvif, muar_idx, wcid, tlvnum);
	if (m == NULL)
		return;

	mwx_mcu_send_mbuf(sc, MCU_UNI_CMD_STA_REC_UPDATE, m, NULL);
}

#undef free

bool
MtkMwx::mwx_match(IOPCIDevice *device)
{
	if (device == NULL) {
		MWX_LOG("probe skipped: null PCI device\n");
		return false;
	}
	uint16_t vendor = device->configRead16(kIOPCIConfigVendorID);
	uint16_t product = device->configRead16(kIOPCIConfigDeviceID);
	bool matched = pci_matchbyid(vendor, product, mwx_devices,
	    nitems(mwx_devices)) != 0;
	MWX_LOG("probe vendor=0x%04x product=0x%04x matched=%d\n",
	    vendor, product, matched);
	return matched;
}

bool
MtkMwx::attach(IOPCIDevice *device)
{
	MWX_LOG("HAL attach begin device=%p\n", (void *)device);
	if (com == NULL)
		com = (struct mwx_softc *)malloc(sizeof(*com), M_DEVBUF, M_WAITOK | M_ZERO);
	if (pci == NULL)
		pci = (struct pci_attach_args *)malloc(sizeof(*pci), M_DEVBUF, M_WAITOK | M_ZERO);
	if (com == NULL || pci == NULL) {
		MWX_LOG("HAL attach allocation failed com=%p pci=%p\n",
		    (void *)com, (void *)pci);
		releaseAll();
		return false;
	}
	MWX_LOG("HAL attach allocated com=%p pci=%p\n",
	    (void *)com, (void *)pci);

	if (!taskq_init()) {
		releaseAll();
		return false;
	}
	taskQueueOwned = true;
	gMwxHal = this;
	pci->pa_tag = device;
	pci->workloop = getMainWorkLoop();
	pci->pa_id = ((pcireg_t)device->configRead16(kIOPCIConfigDeviceID) << 16) |
	    device->configRead16(kIOPCIConfigVendorID);
	strlcpy(com->sc_dev.dv_xname, "mwx0", sizeof(com->sc_dev.dv_xname));
	MWX_LOG("HAL attach pci_id=0x%08x workloop=%p\n",
	    pci->pa_id, (void *)pci->workloop);
	if (!mwx_attach(NULL, (struct device *)com, pci)) {
		MWX_LOG("HAL attach failed inside mwx_attach\n");
		detach(device);
		return false;
	}
	MWX_LOG("HAL attach complete\n");
	return true;
}

void
MtkMwx::detach(IOPCIDevice *device)
{
    MWX_LOG("HAL detach begin device=%p com=%p\n", (void *)device, (void *)com);
    if (com == NULL) {
        if (taskQueueOwned) { taskq_destroy(systq); taskQueueOwned = false; }
        releaseAll();
        return;
    }
    struct ifnet *ifp = &com->sc_ic.ic_if;
    com->sc_detaching = true;
    mwx_diag17_invalidate(com, true);
    timeout_del(&com->sc_reset_to);
    /* Keep interrupts alive while in-flight MCU requests finish. */
    taskq_quiesce(com->sc_nswq);
    if (taskQueueOwned) taskq_quiesce(systq);
    if (ifp->if_flags & IFF_RUNNING) mwx_stop(ifp);
    timeout_free(&com->sc_reset_to);
    /* No interrupt callback may access buffers during their destruction. */
    if (com->sc_ih) {
        pci_intr_disestablish(pci->pa_pc, com->sc_ih);
        com->sc_ih = NULL;
    }
    mwx_diag17_fini(com);
    if (com->sc_memh) {
        mwx_write(com, MT_WFDMA0_HOST_INT_ENA, 0);
        mwx_dma_disable(com, 1);
    }
    if (com->sc_net_attached) {
        ieee80211_ifdetach(ifp);
        com->sc_net_attached = false;
    }
    taskq_destroy(com->sc_nswq);
    com->sc_nswq = NULL;
    if (taskQueueOwned) { taskq_destroy(systq); taskQueueOwned = false; }
    mwx_txwi_free(com);
    mwx_dma_free(com);
    if (com->sc_memh) {
        bus_space_unmap(com->sc_st, com->sc_memh, com->sc_mems);
        com->sc_memh = 0;
    }
    releaseAll();
    MWX_LOG("HAL detach complete\n");
}

IOReturn
MtkMwx::enable(IONetworkInterface *interface)
{
	if (com != NULL && com->sc_hwtype == MWX_HW_MT7902)
		IOLog("SimpleMtkWlan-mwx: 0010 HAL enable begin state=%d flags=0x%x\n",
		    com->sc_ic.ic_state, com->sc_ic.ic_if.if_flags);
	MWX_LOG("HAL enable begin interface=%p com=%p\n",
	    (void *)interface, (void *)com);
	if (com == NULL) {
		MWX_LOG("HAL enable failed: not attached\n");
		return kIOReturnNotAttached;
	}
	struct ifnet *ifp = &com->sc_ic.ic_if;
	if (ifp->if_flags & IFF_UP) {
		MWX_DEV_LOG(com, "HAL enable skipped: already up flags=0x%x\n",
		    ifp->if_flags);
		return kIOReturnSuccess;
	}
	ifp->if_flags |= IFF_UP;
	int rv = mwx_init(ifp);
	if (com->sc_hwtype == MWX_HW_MT7902)
		IOLog("SimpleMtkWlan-mwx: 0010 HAL enable done rv=%d\n", rv);
	MWX_DEV_LOG(com, "HAL enable done mwx_init=%d flags=0x%x\n",
	    rv, ifp->if_flags);
	return rv == 0 ? kIOReturnSuccess : kIOReturnError;
}

IOReturn
MtkMwx::disable(IONetworkInterface *interface)
{
	MWX_LOG("HAL disable begin interface=%p com=%p\n",
	    (void *)interface, (void *)com);
	if (com == NULL)
		return kIOReturnSuccess;
#ifdef AIRPORT_WCL
	if (com->sc_hwtype == MWX_HW_MT7902)
		MWX_DEV_LOG(com, "0011 disable context mac_reconfig=%d scanning=%d\n",
		    com->sc_ic.ic_wcl_mac_reconfig,
		    !!(com->sc_flags & MWX_FLAG_SCANNING));
#endif
	struct ifnet *ifp = &com->sc_ic.ic_if;
	if (!(ifp->if_flags & IFF_UP)) {
		MWX_DEV_LOG(com, "HAL disable skipped: already down flags=0x%x\n",
		    ifp->if_flags);
		return kIOReturnSuccess;
	}
	ifp->if_flags &= ~IFF_UP;
	if (ifp->if_flags & IFF_RUNNING)
		mwx_stop(ifp);
	else
		mwx_diag17_invalidate(com);
	MWX_DEV_LOG(com, "HAL disable complete flags=0x%x\n", ifp->if_flags);
	return kIOReturnSuccess;
}

struct ieee80211com *
MtkMwx::get80211Controller()
{
	if (com == NULL)
		com = (struct mwx_softc *)malloc(sizeof(*com), M_DEVBUF, M_WAITOK | M_ZERO);
	return com == NULL ? NULL : &com->sc_ic;
}

MtkDriverInfo *
MtkMwx::getDriverInfo()
{
	return this;
}

MtkDriverController *
MtkMwx::getDriverController()
{
	return this;
}

IOEthernetController *
MtkMwx::mwxController()
{
	return getController();
}

int
MtkMwx::mwxSleepNsec(void *ident, int priority, const char *wmesg,
    uint64_t timo)
{
	return MtkHalService::tsleep_nsec(ident, priority, wmesg, timo);
}

void
MtkMwx::mwxWakeup(void *ident)
{
	wakeupOn(ident);
}

const char *
MtkMwx::getFirmwareVersion()
{
	if (com == NULL)
		return "MT792x";
	return mwx_hw_name(com->sc_hwtype);
}

int16_t
MtkMwx::getBSSNoise()
{
	return 0;
}

bool
MtkMwx::is5GBandSupport()
{
	return com != NULL && com->sc_capa.has_5ghz;
}

bool
MtkMwx::isMT7922()
{
	return com != NULL && com->sc_hwtype == MWX_HW_MT7922;
}

int
MtkMwx::getTxNSS()
{
	return (com != NULL && com->sc_capa.num_streams > 0) ? com->sc_capa.num_streams : 1;
}

const char *
MtkMwx::getFirmwareName()
{
	if (com == NULL)
		return MT7922_FIRMWARE_WM;
	if (com->sc_hwtype == MWX_HW_MT7902)
		return MT7902_FIRMWARE_WM;
	if (com->sc_hwtype == MWX_HW_MT7922)
		return MT7922_FIRMWARE_WM;
	return MT7921_FIRMWARE_WM;
}

UInt32
MtkMwx::supportedFeatures()
{
	return kIONetworkFeatureMultiPages;
}

const char *
MtkMwx::getFirmwareCountryCode()
{
	static char alpha2[3] = "IN";
	if (com != NULL && com->sc_alpha2[0] && com->sc_alpha2[0] != '0') {
		alpha2[0] = com->sc_alpha2[0];
		alpha2[1] = com->sc_alpha2[1];
		alpha2[2] = '\0';
	}
	return alpha2;
}

uint32_t
MtkMwx::getTxQueueSize()
{
	return 256;
}

uint32_t
MtkMwx::getRxRateKbps()
{
	return mwx_rxr_last_kbps;
}

int
MtkMwx::getRxRateMcs()
{
	return mwx_rxr_last_mcs;
}

void
MtkMwx::clearScanningFlags()
{
	if (com) {
		mwx_diag17_cancel(com, mwx_diag17_cancel_id(com, com->sc_scan_seq_num));
		com->sc_flags &= ~(MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN);
	}
}

IOReturn
MtkMwx::setMulticastList(IOEthernetAddress *addr, int count)
{
	return kIOReturnSuccess;
}

void
MtkMwx::releaseAll()
{
	MWX_LOG("HAL releaseAll com=%p pci=%p\n", (void *)com, (void *)pci);
	if (com) {
		if (com->sc_diag17.lock) {
			mwx_diag17_invalidate(com, true);
			mwx_diag17_fini(com);
		}
		mwx_free_mem(com);
		com = NULL;
	}
	if (pci) {
		mwx_free_mem(pci);
		pci = NULL;
	}
	if (gMwxHal == this)
		gMwxHal = NULL;
}

void
MtkMwx::free()
	{
		MWX_LOG("HAL free\n");
		releaseAll();
		MtkHalService::free();
	}

static int mwx_send_assoc_status(struct mwx_softc *sc, uint32_t cmd, void *data, size_t len)
{
    int seq, rv;
    uint32_t status = 0;
    rv = mwx_mcu_send_msg(sc, cmd, data, len, &seq);
    if (rv) return rv;
    rv = mwx_mcu_wait_resp_int(sc, cmd, seq, &status);
    MWX_DEV_LOG(sc, "assoc_status cmd=%x transport=%d firmware=%u\n", cmd, rv, status);
    return rv ? rv : (status ? EIO : 0);
}

static inline uint8_t
yy_he_bits(uint8_t v, uint8_t mask)
{
	return mask ? (uint8_t)((v & mask) >> (__builtin_ffs(mask) - 1)) : 0;
}

static uint16_t
yy_he_mcs_and(uint16_t a, uint16_t b)
{
	uint16_t r = 0;
	int i;

	for (i = 0; i < 8; i++) {
		uint8_t x = (a >> (2 * i)) & 3, y = (b >> (2 * i)) & 3;
		r |= (uint16_t)((x == 3 || y == 3) ? 3 : (x < y ? x : y)) << (2 * i);
	}
	return r;
}

static void
mwx_yy_sta_he_tlv(struct mbuf *m, uint16_t *tlvnum, struct ieee80211com *ic,
    struct ieee80211_node *ni)
{
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;
	const struct ieee80211_he_cap_elem *e = &ni->ni_he_cap_elem;
	struct sta_rec_he *he;
	struct sta_rec_he_v2 *he2;
	uint16_t mcs80;
	uint32_t cap = 0;

	mcs80 = yy_he_mcs_and(le16toh(ni->ni_he_mcs_nss_supp.rx_mcs_80),
	    le16toh(ic->ic_he_mcs_nss_supp.tx_mcs_80));
	uint16_t mcs160 = ni->ni_chw == IEEE80211_CHAN_WIDTH_160 ?
	    yy_he_mcs_and(le16toh(ni->ni_he_mcs_nss_supp.rx_mcs_160),
	    le16toh(ic->ic_he_mcs_nss_supp.tx_mcs_160)) : 0;

	if (e->mac_cap_info[0] & IEEE80211_HE_MAC_CAP0_HTC_HE)
		cap |= STA_REC_HE_CAP_HTC;
	if (e->mac_cap_info[2] & IEEE80211_HE_MAC_CAP2_BSR)
		cap |= STA_REC_HE_CAP_BSR;
	if (e->mac_cap_info[3] & IEEE80211_HE_MAC_CAP3_OMI_CONTROL)
		cap |= STA_REC_HE_CAP_OM;
	if (e->mac_cap_info[4] & IEEE80211_HE_MAC_CAP4_AMDSU_IN_AMPDU)
		cap |= STA_REC_HE_CAP_AMSDU_IN_AMPDU;
	if (e->mac_cap_info[4] & IEEE80211_HE_MAC_CAP4_BQR)
		cap |= STA_REC_HE_CAP_BQR;
	if (e->phy_cap_info[0] &
	    (IEEE80211_HE_PHY_CAP0_CHANNEL_WIDTH_SET_RU_MAPPING_IN_2G |
	     IEEE80211_HE_PHY_CAP0_CHANNEL_WIDTH_SET_RU_MAPPING_IN_5G))
		cap |= STA_REC_HE_CAP_BW20_RU242_SUPPORT;
	if (e->phy_cap_info[1] & IEEE80211_HE_PHY_CAP1_LDPC_CODING_IN_PAYLOAD)
		cap |= STA_REC_HE_CAP_LDPC;
	if (e->phy_cap_info[1] & IEEE80211_HE_PHY_CAP1_HE_LTF_AND_GI_FOR_HE_PPDUS_0_8US)
		cap |= STA_REC_HE_CAP_SU_PPDU_1LTF_8US_GI;
	if (e->phy_cap_info[2] & IEEE80211_HE_PHY_CAP2_NDP_4x_LTF_AND_3_2US)
		cap |= STA_REC_HE_CAP_NDP_4LTF_3DOT2MS_GI;
	if (e->phy_cap_info[2] & IEEE80211_HE_PHY_CAP2_STBC_TX_UNDER_80MHZ)
		cap |= STA_REC_HE_CAP_LE_EQ_80M_TX_STBC;
	if (e->phy_cap_info[2] & IEEE80211_HE_PHY_CAP2_STBC_RX_UNDER_80MHZ)
		cap |= STA_REC_HE_CAP_LE_EQ_80M_RX_STBC;
	if (e->phy_cap_info[6] & IEEE80211_HE_PHY_CAP6_PARTIAL_BW_EXT_RANGE)
		cap |= STA_REC_HE_CAP_PARTIAL_BW_EXT_RANGE;
	if (e->phy_cap_info[7] & IEEE80211_HE_PHY_CAP7_HE_SU_MU_PPDU_4XLTF_AND_08_US_GI)
		cap |= STA_REC_HE_CAP_SU_MU_PPDU_4LTF_8US_GI;
	if (e->phy_cap_info[7] & IEEE80211_HE_PHY_CAP7_STBC_TX_ABOVE_80MHZ)
		cap |= STA_REC_HE_CAP_GT_80M_TX_STBC;
	if (e->phy_cap_info[7] & IEEE80211_HE_PHY_CAP7_STBC_RX_ABOVE_80MHZ)
		cap |= STA_REC_HE_CAP_GT_80M_RX_STBC;
	if (e->phy_cap_info[8] & IEEE80211_HE_PHY_CAP8_HE_ER_SU_PPDU_4XLTF_AND_08_US_GI)
		cap |= STA_REC_HE_CAP_ER_SU_PPDU_4LTF_8US_GI;
	if (e->phy_cap_info[8] & IEEE80211_HE_PHY_CAP8_HE_ER_SU_1XLTF_AND_08_US_GI)
		cap |= STA_REC_HE_CAP_ER_SU_PPDU_1LTF_8US_GI;
	if (e->phy_cap_info[9] & IEEE80211_HE_PHY_CAP9_NON_TRIGGERED_CQI_FEEDBACK)
		cap |= STA_REC_HE_CAP_TRIG_CQI_FK;
	if (e->phy_cap_info[9] & IEEE80211_HE_PHY_CAP9_TX_1024_QAM_LESS_THAN_242_TONE_RU)
		cap |= STA_REC_HE_CAP_TX_1024QAM_UNDER_RU242;
	if (e->phy_cap_info[9] & IEEE80211_HE_PHY_CAP9_RX_1024_QAM_LESS_THAN_242_TONE_RU)
		cap |= STA_REC_HE_CAP_RX_1024QAM_UNDER_RU242;

	he = (struct sta_rec_he *)mwx_append_tlv(m, tlvnum, STA_REC_HE, sizeof(*he));
	he->he_cap = htole32(cap);
	he->max_nss_mcs[CMD_HE_MCS_BW80] = htole16(mcs80);
	if (mcs160)
		he->max_nss_mcs[CMD_HE_MCS_BW160] = htole16(mcs160);
	he->t_frame_dur = yy_he_bits(e->mac_cap_info[1], IEEE80211_HE_MAC_CAP1_TF_MAC_PAD_DUR_MASK);
	he->max_ampdu_exp = yy_he_bits(e->mac_cap_info[3], IEEE80211_HE_MAC_CAP3_MAX_AMPDU_LEN_EXP_MASK);
	he->bw_set = yy_he_bits(e->phy_cap_info[0], IEEE80211_HE_PHY_CAP0_CHANNEL_WIDTH_SET_MASK);
	he->device_class = yy_he_bits(e->phy_cap_info[1], IEEE80211_HE_PHY_CAP1_DEVICE_CLASS_A);
	he->punc_pream_rx = yy_he_bits(e->phy_cap_info[1], IEEE80211_HE_PHY_CAP1_PREAMBLE_PUNC_RX_MASK);
	he->dcm_tx_mode = yy_he_bits(e->phy_cap_info[3], IEEE80211_HE_PHY_CAP3_DCM_MAX_CONST_TX_MASK);
	he->dcm_tx_max_nss = yy_he_bits(e->phy_cap_info[3], IEEE80211_HE_PHY_CAP3_DCM_MAX_TX_NSS_2);
	he->dcm_rx_mode = yy_he_bits(e->phy_cap_info[3], IEEE80211_HE_PHY_CAP3_DCM_MAX_CONST_RX_MASK);
	he->dcm_rx_max_nss = yy_he_bits(e->phy_cap_info[3], IEEE80211_HE_PHY_CAP3_DCM_MAX_RX_NSS_2);
	he->dcm_max_ru = yy_he_bits(e->phy_cap_info[8], IEEE80211_HE_PHY_CAP8_DCM_MAX_RU_MASK);
	he->pkt_ext = 2;

	he2 = (struct sta_rec_he_v2 *)mwx_append_tlv(m, tlvnum, STA_REC_HE_V2, sizeof(*he2));
	memcpy(he2->he_phy_cap, e->phy_cap_info, sizeof(he2->he_phy_cap));
	memcpy(he2->he_mac_cap, e->mac_cap_info, sizeof(he2->he_mac_cap));
	he2->max_nss_mcs[CMD_HE_MCS_BW80] = htole16(mcs80);
	if (mcs160)
		he2->max_nss_mcs[CMD_HE_MCS_BW160] = htole16(mcs160);
	he2->pkt_ext = IEEE80211_HE_PHY_CAP9_NOMIMAL_PKT_PADDING_16US;

	MWX_DEV_LOG(sc, "assoc_peer HE cap=0x%06x mcs80=0x%04x mcs160=0x%04x (ap 0x%04x) bw_set=0x%x\n",
	    cap, mcs80, mcs160, le16toh(ni->ni_he_mcs_nss_supp.rx_mcs_80), he->bw_set);
}

/* Publish the associated peer without resetting WTBL or key state. */
int mt7921_mcu_set_associated_peer(struct mwx_softc *sc)
{
    struct ieee80211_node *ni = sc->sc_ic.ic_bss;
    if (!ni || IEEE80211_AID(ni->ni_associd) == 0) return EINVAL;
    struct mbuf *m = mwx_alloc_sta_req_tlv(sizeof(struct sta_req_hdr));
    if (!m) return ENOBUFS;
    uint16_t tlvnum = 0;
    mt7921_mcu_add_basic_tlv(m, &tlvnum, sc, ni, 1, 0);
    if (ni->ni_flags & IEEE80211_NODE_HT) {
        /* 802.11n: peer HT caps, PHY type/A-MPDU params, RA MCS mask. */
        struct sta_rec_ht_v1 *ht = (struct sta_rec_ht_v1 *)mwx_append_tlv(m,
            &tlvnum, STA_REC_HT, sizeof(*ht));
        ht->ht_cap = htole16(ni->ni_htcaps);
        struct sta_rec_phy *phy = (struct sta_rec_phy *)mwx_append_tlv(m,
            &tlvnum, STA_REC_PHY, sizeof(*phy));
        phy->basic_rate = htole16(0x0150);
        phy->phy_type = mt7921_get_phy_mode_v2(sc, ni);
        phy->ampdu = ni->ni_ampdu_param & 0x1f;
        /*
         * Keep phy->rcpi at 0xdc (matching Linux mt76). The MT7921 MCU firmware
         * tracks RCPI autonomously in hardware. Clamping to 0xdc gives the firmware
         * full rate margin even when operating far from the AP.
         */
        phy->rcpi = 0xdc;
        struct sta_rec_ra_info *ra = (struct sta_rec_ra_info *)mwx_append_tlv(m,
            &tlvnum, STA_REC_RA, sizeof(*ra));
        ra->legacy = htole16(RA_LEGACY_OFDM);
        for (int i = 0; i < HT_MCS_MASK_NUM; i++)
            ra->rx_mcs_bitmask[i] = ni->ni_rxmcs[i] &
                (i < 2 ? sc->sc_ic.ic_sup_mcs[i] : 0);
        MWX_DEV_LOG(sc, "assoc_peer HT htcaps=0x%04x ampdu=0x%02x phy=0x%02x mcs=%02x%02x\n",
            ni->ni_htcaps, ni->ni_ampdu_param, phy->phy_type,
            ra->rx_mcs_bitmask[1], ra->rx_mcs_bitmask[0]);
    }
    if ((ni->ni_flags & IEEE80211_NODE_HT) && sc->sc_tx_amsdu) {
        /* Hardware TX A-MSDU (Linux mt76_connac_mcu_sta_amsdu_tlv). */
        struct sta_rec_amsdu *amsdu = (struct sta_rec_amsdu *)mwx_append_tlv(m,
            &tlvnum, STA_REC_HW_AMSDU, sizeof(*amsdu));
        amsdu->max_amsdu_num = 8;
        amsdu->amsdu_en = 1;
        amsdu->max_mpdu_size = 0;	/* A-MSDUs up to 3839 bytes */
    }
    if (ni->ni_flags & IEEE80211_NODE_VHT) {
        struct sta_rec_vht_v1 *vht = (struct sta_rec_vht_v1 *)mwx_append_tlv(m,
            &tlvnum, STA_REC_VHT, sizeof(*vht));
        /* peer VHT capabilities */
        uint32_t vhtcap = ni->ni_vhtcaps;
        if (ni->ni_chw != IEEE80211_CHAN_WIDTH_160 &&
            !(vhtcap & IEEE80211_VHTCAP_SUPP_CHAN_WIDTH_160MHZ))
            vhtcap &= ~IEEE80211_VHTCAP_SUPP_CHAN_WIDTH_MASK;
        vht->vht_cap = htole32(vhtcap);
        vht->vht_rx_mcs_map = htole16(ni->ni_vht_mcsinfo.rx_mcs_map);
        vht->vht_tx_mcs_map = htole16(ni->ni_vht_mcsinfo.tx_mcs_map);
    }
    if (ni->ni_flags & IEEE80211_NODE_HE) {
        mwx_yy_sta_he_tlv(m, &tlvnum, &sc->sc_ic, ni);
    }
    struct sta_rec_state *state = (struct sta_rec_state *)mwx_append_tlv(m, &tlvnum, STA_REC_STATE, sizeof(*state));
    state->state = 2; /* MT76_STA_INFO_STATE_ASSOC: NONE=0, AUTH=1, ASSOC=2. */
    if (ni->ni_flags & (IEEE80211_NODE_VHT | IEEE80211_NODE_HE)) {
        /* bandwidth (0=20, 1=40, 2=80, 3=160) | (rx nss - 1) << 4 */
        uint8_t bw, center;
        mwx_node_chan_width(ni, &bw, &center);
        state->vht_opmode = (bw == CMD_CBW_160MHZ ? 3 :
            bw == CMD_CBW_80MHZ ? 2 :
            bw == CMD_CBW_40MHZ ? 1 : 0) |
            ((sc->sc_capa.num_streams > 1 ? 1 : 0) << 4);
        MWX_DEV_LOG(sc, "assoc_peer %s caps=0x%08x rxmcs=0x%04x txmcs=0x%04x chw=%d center=%u opmode=0x%02x\n",
            (ni->ni_flags & IEEE80211_NODE_HE) ? "HE" : "VHT",
            ni->ni_vhtcaps, ni->ni_vht_mcsinfo.rx_mcs_map,
            ni->ni_vht_mcsinfo.tx_mcs_map, ni->ni_chw, center,
            state->vht_opmode);
    }
    m = mwx_fill_sta_req_hdr(m, &sc->sc_vif, sc->sc_vif.omac_idx, ((struct mwx_node *)ni)->wcid, tlvnum);
    if (!m) return ENOBUFS;
    int seq, rv = mwx_mcu_send_mbuf(sc, MCU_UNI_CMD_STA_REC_UPDATE, m, &seq);
    uint32_t status = 0;
    if (!rv) rv = mwx_mcu_wait_resp_int(sc, MCU_UNI_CMD_STA_REC_UPDATE, seq, &status);
    MWX_DEV_LOG(sc, "assoc_peer aid=%u state=2 transport=%d firmware=%u\n", IEEE80211_AID(ni->ni_associd), rv, status);
    return rv ? rv : (status ? EIO : 0);
}

/*
 * RX Block Ack session (we are the recipient). The firmware must know about
 * it to answer the AP's A-MPDUs with BlockAck; net80211 reorders in software.
 * Called from RX processing, so do not wait for the MCU response here.
 */
static int
mwx_mcu_sta_ba(struct mwx_softc *sc, struct ieee80211_node *ni, uint8_t tid,
    uint16_t ssn, uint16_t winsize, int enable, int tx, int amsdu)
{
	struct mwx_node *mn = (struct mwx_node *)ni;
	struct sta_rec_ba *ba;
	struct mbuf *m;
	uint16_t tlvnum = 0;

	m = mwx_alloc_sta_req_tlv(sizeof(struct sta_req_hdr));
	if (m == NULL)
		return ENOBUFS;
	ba = (struct sta_rec_ba *)mwx_append_tlv(m, &tlvnum, STA_REC_BA,
	    sizeof(*ba));
	ba->tid = tid;
	ba->ba_type = tx ? MT_BA_TYPE_ORIGINATOR : MT_BA_TYPE_RECIPIENT;
	ba->amsdu = amsdu ? 1 : 0;
	ba->ba_en = enable ? (1U << tid) : 0;
	ba->ssn = htole16(ssn);
	ba->winsize = htole16(winsize);
	m = mwx_fill_sta_req_hdr(m, &sc->sc_vif, sc->sc_vif.omac_idx,
	    mn->wcid, tlvnum);
	if (m == NULL)
		return ENOBUFS;
	return mwx_mcu_send_mbuf(sc, MCU_UNI_CMD_STA_REC_UPDATE, m, NULL);
}

int
mwx_ampdu_rx_start(struct ieee80211com *ic, struct ieee80211_node *ni,
    uint8_t tid)
{
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;
	struct ieee80211_rx_ba *ba = &ni->ni_rx_ba[tid];
	int rv;

	rv = mwx_mcu_sta_ba(sc, ni, tid, ba->ba_winstart, ba->ba_winsize, 1, 0, 0);
	MWX_DEV_LOG(sc, "rx BA start tid=%u ssn=%u win=%u rv=%d\n", tid,
	    ba->ba_winstart, ba->ba_winsize, rv);
	return rv;
}

void
mwx_ampdu_rx_stop(struct ieee80211com *ic, struct ieee80211_node *ni,
    uint8_t tid)
{
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;
	int rv;

	rv = mwx_mcu_sta_ba(sc, ni, tid, 0, 0, 0, 0, 0);
	MWX_DEV_LOG(sc, "rx BA stop tid=%u rv=%d\n", tid, rv);
}

/*
 * TX Block Ack session (we are the originator): the firmware aggregates the
 * TID into A-MPDUs and syncs its hardware sequence number to the SSN we sent
 * in the ADDBA request.
 */
int
mwx_ampdu_tx_start(struct ieee80211com *ic, struct ieee80211_node *ni,
    uint8_t tid)
{
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;
	struct ieee80211_tx_ba *ba = &ni->ni_tx_ba[tid];
	uint16_t win = ba->ba_winsize;
	int amsdu, rv;

	if (win == 0 || win > 64)
		win = 64;
	amsdu = sc->sc_tx_amsdu && (ba->ba_params & IEEE80211_ADDBA_AMSDU);
	rv = mwx_mcu_sta_ba(sc, ni, tid, ba->ba_winstart, win, 1, 1, amsdu);
	MWX_DEV_LOG(sc, "tx BA start tid=%u ssn=%u win=%u amsdu=%d rv=%d\n",
	    tid, ba->ba_winstart, win, amsdu, rv);
	return rv;
}

void
mwx_ampdu_tx_stop(struct ieee80211com *ic, struct ieee80211_node *ni,
    uint8_t tid)
{
	struct mwx_softc *sc = (struct mwx_softc *)ic->ic_softc;
	int rv;

	rv = mwx_mcu_sta_ba(sc, ni, tid, 0, 0, 0, 1, 0);
	MWX_DEV_LOG(sc, "tx BA stop tid=%u rv=%d\n", tid, rv);
}

int
mt7921_mcu_set_associated_bss(struct mwx_softc *sc, int associated)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct ieee80211_node *ni = ic->ic_bss;
	struct mwx_vif *mvif = &sc->sc_vif;
	struct {
		uint8_t bss_idx;
		uint8_t pad[3];
		struct mt76_connac_bss_basic_tlv basic;
	} __packed bss = {};
	struct {
		uint8_t bss_idx;
		uint8_t pad[3];
		struct {
			uint16_t tag, len;
			uint8_t control_channel, center_chan, center_chan2, bw;
			uint8_t tx_streams, rx_streams, short_st, ht_op_info;
			uint8_t sco, band, pad[2];
		} __packed rlm;
	} __packed channel = {};
	int rv, is_2g;

	if (ic->ic_opmode != IEEE80211_M_STA)
		return 0;
	if (ni == NULL || ni->ni_chan == NULL ||
	    ni->ni_chan == IEEE80211_CHAN_ANYC)
		return EINVAL;
	uint8_t op_bw, op_center;
	mwx_node_chan_width(ni, &op_bw, &op_center);
	is_2g = IEEE80211_IS_CHAN_2GHZ(ni->ni_chan);
	bss.bss_idx = mvif->idx;
	bss.basic.tag = htole16(UNI_BSS_INFO_BASIC);
	bss.basic.len = htole16(sizeof(bss.basic));
	bss.basic.active = 1;
	bss.basic.omac_idx = mvif->omac_idx;
	bss.basic.hw_bss_idx = mvif->omac_idx > EXT_BSSID_START ?
	    HW_BSSID_0 : mvif->omac_idx;
	bss.basic.band_idx = mvif->band_idx;
	bss.basic.conn_type = htole32(STA_TYPE_STA | NETWORK_INFRA);
	bss.basic.conn_state = associated ? 0 : 1;
	bss.basic.wmm_idx = mvif->wmm_idx;
	memcpy(bss.basic.bssid, ni->ni_bssid, ETHER_ADDR_LEN);
	bss.basic.bmc_tx_wlan_idx = htole16(mvif->vif_mn.wcid);
	bss.basic.sta_idx = htole16(mvif->vif_mn.wcid);
	bss.basic.bcn_interval = htole16(ni->ni_intval);
	bss.basic.dtim_period = ni->ni_dtimperiod;
	/* BSS phymode uses A/B/G bits; nonht_basic_phy uses PHY_TYPE bits. */
	bss.basic.phymode = is_2g ? ((1U << 1) | (1U << 2)) : (1U << 0);
	if (ni->ni_flags & IEEE80211_NODE_HT)
		bss.basic.phymode |= is_2g ? (1U << 3) /* GN */ :
		    (1U << 4) /* AN */;
	if (ni->ni_flags & IEEE80211_NODE_VHT)
		bss.basic.phymode |= (1U << 5); /* AC */
	if (ni->ni_flags & IEEE80211_NODE_HE)
		bss.basic.phymode |= is_2g ? (1U << 6) /* AX 2.4G */ : (1U << 7) /* AX 5G */;
	bss.basic.nonht_basic_phy = htole16(is_2g ?
	    PHY_TYPE_BIT_HR_DSSS | PHY_TYPE_BIT_ERP : PHY_TYPE_BIT_OFDM);
	rv = mwx_send_assoc_status(sc, MCU_UNI_CMD_BSS_INFO_UPDATE, &bss, sizeof(bss));
	MWX_DEV_LOG(sc, "associated BSS enable=%d channel=%u beacon=%u dtim=%u rv=%d\n",
	    associated, ieee80211_mhz2ieee(ni->ni_chan->ic_freq, 0), ni->ni_intval, ni->ni_dtimperiod, rv);
	if (rv != 0 || !associated)
		return rv;

	channel.bss_idx = mvif->idx;
	channel.rlm.tag = htole16(UNI_BSS_INFO_RLM);
	channel.rlm.len = htole16(sizeof(channel.rlm));
	channel.rlm.control_channel = ieee80211_mhz2ieee(ni->ni_chan->ic_freq, 0);
	channel.rlm.center_chan = op_center;
	channel.rlm.bw = op_bw;
	if (op_bw != CMD_CBW_20MHZ) {
		channel.rlm.ht_op_info = 4;	/* 40 MHz+ allowed */
		if (channel.rlm.control_channel < channel.rlm.center_chan)
			channel.rlm.sco = 1;	/* SCA */
		else if (channel.rlm.control_channel > channel.rlm.center_chan)
			channel.rlm.sco = 3;	/* SCB */
	}
	channel.rlm.tx_streams = sc->sc_capa.num_streams;
	channel.rlm.rx_streams = sc->sc_capa.antenna_mask;
	channel.rlm.short_st = 1;
	channel.rlm.band = is_2g ? 0 : 1;
	rv = mwx_send_assoc_status(sc, MCU_UNI_CMD_BSS_INFO_UPDATE,
	    &channel, sizeof(channel));
	MWX_DEV_LOG(sc, "associated BSS RLM channel=%u band=%u rv=%d\n",
	    channel.rlm.control_channel, channel.rlm.band, rv);
	if (rv != 0 || !(ni->ni_flags & IEEE80211_NODE_HE))
		return rv;

	{
		struct {
			uint8_t bss_idx;
			uint8_t pad[3];
			struct bss_info_uni_he he;
			struct bss_info_uni_bss_color color;
		} __packed hereq = {};
		uint32_t op = ni->ni_he_oper_params;

		hereq.bss_idx = mvif->idx;
		hereq.he.tag = htole16(UNI_BSS_INFO_HE_BASIC);
		hereq.he.len = htole16(sizeof(hereq.he));
		hereq.he.he_pe_duration = op & IEEE80211_HE_OPERATION_DFLT_PE_DURATION_MASK;
		if (hereq.he.he_pe_duration == 0)
			hereq.he.he_pe_duration = 4;
		hereq.he.he_rts_thres = htole16((op & IEEE80211_HE_OPERATION_RTS_THRESHOLD_MASK) >>
		    IEEE80211_HE_OPERATION_RTS_THRESHOLD_OFFSET);
		if (hereq.he.he_rts_thres == 0)
			hereq.he.he_rts_thres = htole16(1023);
		hereq.he.max_nss_mcs[CMD_HE_MCS_BW80] = ic->ic_he_mcs_nss_supp.tx_mcs_80;
		hereq.he.max_nss_mcs[CMD_HE_MCS_BW160] = ic->ic_he_mcs_nss_supp.tx_mcs_160;
		hereq.he.max_nss_mcs[CMD_HE_MCS_BW8080] = ic->ic_he_mcs_nss_supp.tx_mcs_80p80;
		hereq.color.tag = htole16(UNI_BSS_INFO_BSS_COLOR);
		hereq.color.len = htole16(sizeof(hereq.color));
		hereq.color.enable = (op & IEEE80211_HE_OPERATION_BSS_COLOR_DISABLED) == 0;
		hereq.color.bss_color = (op & IEEE80211_HE_OPERATION_BSS_COLOR_MASK) >>
		    IEEE80211_HE_OPERATION_BSS_COLOR_OFFSET;
		rv = mwx_send_assoc_status(sc, MCU_UNI_CMD_BSS_INFO_UPDATE, &hereq, sizeof(hereq));
		MWX_DEV_LOG(sc, "associated BSS HE oper=0x%08x pe=%u rts=%u color=%u/%u rv=%d\n",
		    op, hereq.he.he_pe_duration, le16toh(hereq.he.he_rts_thres),
		    hereq.color.enable, hereq.color.bss_color, rv);
	}
	return rv;
}

/*
 * System sleep. The M.2 card is powered off in S3, so the firmware, the
 * DMA ring registers and the MSI state are gone on wake. Leave the network
 * (deauth while the radio still works), mask interrupts and ignore the
 * hardware until resume().
 */
void
MtkMwx::suspend()
{
	struct mwx_softc *sc = com;
	struct ifnet *ifp;

	if (sc == NULL || sc->sc_suspended)
		return;
	mwx_diag17_invalidate(sc);
	mwx_mcu_diag_host_change(sc, "suspend");
	ifp = &sc->sc_ic.ic_if;
	MWX_DEV_LOG(sc, "suspend flags=0x%x fw_loaded=%d\n", ifp->if_flags,
	    sc->sc_fw_loaded);
	if (ifp->if_flags & IFF_RUNNING)
		mwx_stop(ifp);
	mwx_write(sc, MT_WFDMA0_HOST_INT_ENA, 0);
	sc->sc_suspended = 1;
}

/*
 * System wake: take the chip back from the firmware (with the same WFSYS
 * reset / PCIe FLR fallback as attach), then reload the firmware through
 * the hard reset task (the DMA stall recovery path). An interface that was
 * up is brought up again by that task; one the front end took down (the
 * native Wi-Fi interface) is initialized when it is enabled again.
 */
void
MtkMwx::resume()
{
	struct mwx_softc *sc = com;

	if (sc == NULL || !sc->sc_suspended)
		return;
	mwx_mcu_diag_host_change(sc, "resume");
	MWX_DEV_LOG(sc, "resume lpctl=0x%08x\n", mwx_read(sc, MT_CONN_ON_LPCTL));
	if (mwx_mcu_fw_pmctrl(sc) != 0 || mwx_mcu_drv_pmctrl(sc) != 0) {
		MWX_DEV_LOG(sc, "resume: driver own failed, trying WFSYS reset\n");
		mwx_wfsys_reset(sc);
		if ((mwx_mcu_fw_pmctrl(sc) != 0 || mwx_mcu_drv_pmctrl(sc) != 0) &&
		    pci != NULL && pci->pa_tag != NULL) {
			MWX_DEV_LOG(sc, "resume: trying PCIe FLR\n");
			if (mwx_pci_flr(sc, pci->pa_tag) == 0) {
				mwx_mcu_fw_pmctrl(sc);
				mwx_mcu_drv_pmctrl(sc);
			}
		}
	}
	mwx_set(sc, MT_MCU2HOST_SW_INT_ENA, MT_MCU_CMD_WAKE_RX_PCIE);
	mwx_write(sc, MT_WFDMA0_HOST_INT_ENA, 0);
	mwx_write(sc, MT_PCIE_MAC_INT_ENABLE, 0xff);
	sc->sc_fw_loaded = 0;
	sc->sc_suspended = 0;
	sc->sc_hard_reset = 1;
	mwx_reset(sc);
	MWX_DEV_LOG(sc, "resume: firmware reload scheduled\n");
}

void
MtkMwx::debugPoll()
{
	struct mwx_softc *sc = com;
	struct ieee80211com *ic;
	static uint32_t polls, last_intr_calls;
	static uint32_t last_txq_dma = 0xffffffff, last_mcu_dma = 0xffffffff;
	static uint32_t txq_stuck, mcu_stuck, last_reset_poll;
	static uint32_t scan_evt_stuck, last_evt_total;
	static int stall_dumped;
	uint32_t sta, ena, lp, mcu;
	uint32_t tq_cpu, tq_dma, mq_cpu, mq_dma;
	int verbose;

#ifdef AIRPORT_WCL
	if (sc) {
		mwx_diag24_publish(sc);
		mwx_diag25_publish(sc);
		mwx_diag27_publish(sc);
		mwx_diag28_publish(sc);
		mwx_diag29_publish(sc);
	}
#endif
	if (sc == NULL || !sc->sc_fw_loaded || sc->sc_resetting ||
	    sc->sc_suspended)
		return;
	ic = &sc->sc_ic;
	polls++;

	/*
	 * net80211 sends AUTH / ASSOC_REQ once and then waits the whole 5 s
	 * management timer before rescanning every channel. A single lost
	 * frame (seen on 2.4 GHz: AUTH answered, ASSOC response never came)
	 * thus cost ~20 s at boot. Retransmit like mac80211 does, once per
	 * poll, up to three times.
	 */
	{
		static int retry_state = -1, retries = 0;
		static uint8_t last_peer[IEEE80211_ADDR_LEN] = {0};

		if (ic->ic_opmode == IEEE80211_M_STA && ic->ic_mgt_timer != 0 &&
		    (ic->ic_state == IEEE80211_S_AUTH ||
		    ic->ic_state == IEEE80211_S_ASSOC)) {
			if (retry_state != ic->ic_state ||
			    (ic->ic_bss && memcmp(last_peer, ic->ic_bss->ni_macaddr, IEEE80211_ADDR_LEN) != 0)) {
				retry_state = ic->ic_state;
				if (ic->ic_bss)
					memcpy(last_peer, ic->ic_bss->ni_macaddr, IEEE80211_ADDR_LEN);
				retries = 0;
			} else if (retries < 3) {
				retries++;
				MWX_DEV_LOG(sc, "%s retry %d to %s\n",
				    ic->ic_state == IEEE80211_S_AUTH ?
				    "AUTH" : "ASSOC", retries,
				    ether_sprintf(ic->ic_bss->ni_macaddr));
#ifdef AIRPORT_WCL
				mwx_diag27_retry(sc, ic->ic_bss);
#endif
				if (ic->ic_state == IEEE80211_S_AUTH)
					IEEE80211_SEND_MGMT(ic, ic->ic_bss,
					    IEEE80211_FC0_SUBTYPE_AUTH, 1);
				else
					IEEE80211_SEND_MGMT(ic, ic->ic_bss,
					    IEEE80211_FC0_SUBTYPE_ASSOC_REQ, 0);
			} else {
				MWX_DEV_LOG(sc, "retries exhausted for %s in state %d, resetting to S_INIT\n",
				    ic->ic_bss ? ether_sprintf(ic->ic_bss->ni_macaddr) : "none", ic->ic_state);
				ieee80211_new_state(ic, IEEE80211_S_INIT, -1);
				retries = 0;
				retry_state = -1;
				memset(last_peer, 0, sizeof(last_peer));
			}
		} else {
			retries = 0;
			retry_state = -1;
			memset(last_peer, 0, sizeof(last_peer));
		}
	}

	if (sc->sc_amsdu_n > 0 && ++sc->sc_amsdu_idle >= 2) {
		struct mbuf_list ml = MBUF_LIST_INITIALIZER();
		mwx_amsdu_flush(sc, &ml);
		if (!ml_empty(&ml))
			if_input(&sc->sc_ic.ic_if, &ml);
	}

	sta = mwx_read(sc, MT_WFDMA0_HOST_INT_STA);
	ena = mwx_read(sc, MT_WFDMA0_HOST_INT_ENA);
	lp = mwx_read(sc, MT_CONN_ON_LPCTL);
	mcu = mwx_read(sc, MT_MCU_CMD);
	tq_cpu = mwx_read(sc, sc->sc_txq.mq_regbase + MT_DMA_CPU_IDX);
	tq_dma = mwx_read(sc, sc->sc_txq.mq_regbase + MT_DMA_DMA_IDX);
	mq_cpu = mwx_read(sc, sc->sc_txmcuq.mq_regbase + MT_DMA_CPU_IDX);
	mq_dma = mwx_read(sc, sc->sc_txmcuq.mq_regbase + MT_DMA_DMA_IDX);

	txq_stuck = (tq_cpu != tq_dma && tq_dma == last_txq_dma) ?
	    txq_stuck + 1 : 0;
	mcu_stuck = (mq_cpu != mq_dma && mq_dma == last_mcu_dma) ?
	    mcu_stuck + 1 : 0;
	last_txq_dma = tq_dma;
	last_mcu_dma = mq_dma;

	/*
	 * MT7902 silent-scan wedge: the WM fetches the START_HW_SCAN
	 * descriptor and then goes fully dark - no interrupts, no MCU
	 * events, no scan-done (Run E: frozen 75-120 s until the user
	 * toggled Wi-Fi). The DMA watchdog above cannot see it: the MCU TX
	 * ring is fully drained (cpu == dma), so nothing is "stuck" on
	 * the queues. Watch the MCU event counter instead: a healthy scan
	 * delivers MCU_EVENT_SCAN_DONE in ~2.6 s (Run E scan #4), so a
	 * scan with zero new events for ~12 polls (~12 s) is dead.
	 * Recover the only proven way - the same WFSYS reload the DMA
	 * stall path uses - so a wedged scan costs 12 s instead of a
	 * frozen interface.
	 */
	if (sc->sc_hwtype == MWX_HW_MT7902 &&
	    (sc->sc_flags & MWX_FLAG_SCANNING)) {
		if (sc->sc_rx_pkt_event == last_evt_total)
			scan_evt_stuck++;
		else
			scan_evt_stuck = 0;
	} else {
		scan_evt_stuck = 0;
	}
	last_evt_total = sc->sc_rx_pkt_event;

	verbose = (sta & sc->sc_intr_mask) != 0 || polls % 30 == 0 ||
	    txq_stuck == 2 || mcu_stuck == 2;
	if (verbose) {
		struct ifnet *ifp = &ic->ic_if;
		char drops[160];
		size_t off = 0;
		int i;

		MWX_DEV_LOG(sc,
		    "poll state=%d chan=%u intr_calls=%u sta=0x%08x ena=0x%08x lpctl=0x%08x mcu_cmd=0x%08x\n",
		    ic->ic_state,
		    ic->ic_bss ? ieee80211_chan2ieee(ic, ic->ic_bss->ni_chan) : 0,
		    mwx_intr_calls, sta, ena, lp, mcu);
		MWX_DEV_LOG(sc,
		    "poll txq cpu=%u dma=%u | txmcu cpu=%u dma=%u | rxq cpu=%u dma=%u cons=%u | rxmcu cpu=%u dma=%u cons=%u\n",
		    tq_cpu, tq_dma, mq_cpu, mq_dma,
		    mwx_read(sc, sc->sc_rxq.mq_regbase + MT_DMA_CPU_IDX),
		    mwx_read(sc, sc->sc_rxq.mq_regbase + MT_DMA_DMA_IDX),
		    sc->sc_rxq.mq_cons,
		    mwx_read(sc, sc->sc_rxmcuq.mq_regbase + MT_DMA_CPU_IDX),
		    mwx_read(sc, sc->sc_rxmcuq.mq_regbase + MT_DMA_DMA_IDX),
		    sc->sc_rxmcuq.mq_cons);
		drops[0] = 0;
		for (i = 0; i < MWX_RX_DROP_REASONS &&
		    mwx_rx_drop_name[i] != NULL && off < sizeof(drops) - 24; i++)
			off += snprintf(drops + off, sizeof(drops) - off,
			    "%s=%u ", mwx_rx_drop_name[i], mwx_rx_drop_cnt[i]);
		MWX_DEV_LOG(sc,
		    "stats rx_hwdec=%u rx_swdec=%u ipkts=%llu ierr=%llu opkts=%llu oerr=%llu hwdrop[%s] dup=%u wrongbss=%u wrongdir=%u notassoc=%u unenc=%u wepfail=%u decap=%u decryptcrc=%u ccmp_replay=%u ccmp_dec=%u tooshort=%u nombuf=%u ba_below=%u ba_above=%u\n",
		    mwx_rx_hwdec_cnt, mwx_rx_swdec_cnt,
		    (unsigned long long)(ifp->netStat ? ifp->netStat->inputPackets : 0),
		    (unsigned long long)(ifp->netStat ? ifp->netStat->inputErrors : 0),
		    (unsigned long long)(ifp->netStat ? ifp->netStat->outputPackets : 0),
		    (unsigned long long)(ifp->netStat ? ifp->netStat->outputErrors : 0), drops,
		    ic->ic_stats.is_rx_dup, ic->ic_stats.is_rx_wrongbss,
		    ic->ic_stats.is_rx_wrongdir, ic->ic_stats.is_rx_notassoc,
		    ic->ic_stats.is_rx_unencrypted, ic->ic_stats.is_rx_wepfail,
		    ic->ic_stats.is_rx_decap, ic->ic_stats.is_rx_decryptcrc,
		    ic->ic_stats.is_ccmp_replays, ic->ic_stats.is_ccmp_dec_errs,
		    ic->ic_stats.is_rx_tooshort, ic->ic_stats.is_rx_nombuf,
		    ic->ic_stats.is_ht_rx_frame_below_ba_winstart,
		    ic->ic_stats.is_ht_rx_frame_above_ba_winend);
	}
	if (verbose)
		MWX_DEV_LOG(sc,
		    "ba gap_timeout=%u frame_lost=%u slide=%u jump=%u below=%u bar_rx=%u rx_agreements=%u drv_ctl=%u drv_bar=%u\n",
		    ic->ic_stats.is_ht_rx_ba_window_gap_timeout,
		    ic->ic_stats.is_ht_rx_ba_frame_lost,
		    ic->ic_stats.is_ht_rx_ba_window_slide,
		    ic->ic_stats.is_ht_rx_ba_window_jump,
		    ic->ic_stats.is_ht_rx_frame_below_ba_winstart,
		    ieee80211_bar_rx_count,
		    ic->ic_stats.is_ht_rx_ba_agreements, mwx_rx_ctl_cnt,
		    mwx_rx_bar_cnt);
	if (verbose)
		MWX_DEV_LOG(sc,
		    "tx txwi_free=%u ring_free=%d full=%u oactive=%d tx_ba=%u amsdu=%d\n",
		    sc->sc_txwi.mt_nfree, mwx_dma_free_slots(&sc->sc_txq),
		    sc->sc_tx_full_cnt, ifq_is_oactive(&ic->ic_if.if_snd) ? 1 : 0,
		    ic->ic_stats.is_ht_tx_ba_agreements, sc->sc_tx_amsdu);
	if (verbose && mwx_rxr_total != 0) {
		MWX_DEV_LOG(sc,
		    "rxrate n=%u mode[cck=%u ofdm=%u ht=%u vht=%u he=%u] bw[20=%u 40=%u 80=%u 160=%u] nss[1=%u 2=%u] "
		    "mcs[0=%u 1=%u 2=%u 3=%u 4=%u 5=%u 6=%u 7=%u 8=%u 9=%u] sgi=%u stbc=%u ldpc=%u\n",
		    mwx_rxr_total, mwx_rxr_mode[0], mwx_rxr_mode[1],
		    mwx_rxr_mode[2] + mwx_rxr_mode[3], mwx_rxr_mode[4],
		    mwx_rxr_mode[8] + mwx_rxr_mode[9] + mwx_rxr_mode[10] +
		    mwx_rxr_mode[11],
		    mwx_rxr_bw[0], mwx_rxr_bw[1], mwx_rxr_bw[2], mwx_rxr_bw[3],
		    mwx_rxr_nss[0], mwx_rxr_nss[1],
		    mwx_rxr_mcs[0], mwx_rxr_mcs[1], mwx_rxr_mcs[2], mwx_rxr_mcs[3],
		    mwx_rxr_mcs[4], mwx_rxr_mcs[5], mwx_rxr_mcs[6], mwx_rxr_mcs[7],
		    mwx_rxr_mcs[8], mwx_rxr_mcs[9], mwx_rxr_sgi, mwx_rxr_stbc,
		    mwx_rxr_ldpc);
		/* per-interval histogram */
		memset(mwx_rxr_mode, 0, sizeof(mwx_rxr_mode));
		memset(mwx_rxr_bw, 0, sizeof(mwx_rxr_bw));
		memset(mwx_rxr_nss, 0, sizeof(mwx_rxr_nss));
		memset(mwx_rxr_mcs, 0, sizeof(mwx_rxr_mcs));
		mwx_rxr_sgi = mwx_rxr_stbc = mwx_rxr_ldpc = mwx_rxr_total = 0;
	}
	last_intr_calls = mwx_intr_calls;

	if (txq_stuck == 2 && !stall_dumped && tq_dma < sc->sc_txq.mq_count) {
		struct mwx_desc *d = &sc->sc_txq.mq_desc[tq_dma];
		struct mwx_txwi *mt = sc->sc_txq.mq_data[tq_dma].md_txwi;

		stall_dumped = 1;
		MWX_DEV_LOG(sc,
		    "TX STALL ring idx=%u desc buf0=0x%08x ctrl=0x%08x buf1=0x%08x info=0x%08x\n",
		    tq_dma, le32toh(d->buf0), le32toh(d->ctrl),
		    le32toh(d->buf1), le32toh(d->info));
		if (mt != NULL && mt->mt_desc != NULL) {
			struct mt76_txwi *t = mt->mt_desc;
			MWX_DEV_LOG(sc,
			    "TX STALL txwi idx=%u addr=0x%08x w=%08x %08x %08x %08x %08x %08x %08x %08x msdu=%04x ptr0=0x%08x/%04x/%04x/0x%08x ptr1=0x%08x/%04x/%04x/0x%08x\n",
			    mt->mt_idx, mt->mt_addr,
			    t->txwi[0], t->txwi[1], t->txwi[2], t->txwi[3],
			    t->txwi[4], t->txwi[5], t->txwi[6], t->txwi[7],
			    t->msdu_id[0],
			    t->ptr[0].buf0, t->ptr[0].len0, t->ptr[0].len1,
			    t->ptr[0].buf1,
			    t->ptr[1].buf0, t->ptr[1].len0, t->ptr[1].len1,
			    t->ptr[1].buf1);
		}
	}

	/*
	 * Auto recovery: if the TX data or MCU ring has not moved for 4
	 * seconds while work is pending, the WFDMA/firmware is wedged and
	 * only a WFSYS reset with firmware reload brings it back.
	 * Rate limited to once per 30 seconds.
	 */
	uint32_t stuck_limit = (sc->sc_flags &
	    (MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN)) ? 10 : 4;
	if ((txq_stuck >= stuck_limit || mcu_stuck >= stuck_limit) &&
	    polls - last_reset_poll >= 30) {
		MWX_DEV_LOG(sc,
		    "DMA stall detected (txq_stuck=%u mcu_stuck=%u), hard reset\n",
		    txq_stuck, mcu_stuck);
		last_reset_poll = polls;
		txq_stuck = mcu_stuck = 0;
		last_txq_dma = last_mcu_dma = 0xffffffff;
		stall_dumped = 0;
		sc->sc_hard_reset = 1;
		mwx_reset(sc);
		return;
	}

	/*
	 * Silent-scan wedge (0009): log every occurrence, but only reload the
	 * firmware when the watchdog is armed with mtk7902scanwd=1, and at most
	 * 3 times per firmware boot. An 0008 boot ground through wedge+reload
	 * cycles for ~20 minutes of WCL scans (63 scan requests, none answered)
	 * and a later boot hard-froze the whole machine seconds after Wi-Fi
	 * enable: repeated WFSYS reloads mid-scan are not survivable on MT7902.
	 * Disarmed, a wedged scan costs the interface (toggle Wi-Fi), never the
	 * machine. IOLog goes to the unified log, so these lines survive a
	 * freeze (log show) and a reboot - the RAM ring buffer does not.
	 */
	if (scan_evt_stuck >= 12 && polls - last_reset_poll >= 30) {
		scan_evt_stuck = 0;
		if (!sc->sc_scan_wd_ena) {
			IOLog("SimpleMtkWlan-mwx: scan wedge: no MCU event for ~12 polls "
			    "while scanning (watchdog disarmed; mtk7902scanwd=1 arms it)\n");
		} else if (sc->sc_scan_wd_resets >= 3) {
			IOLog("SimpleMtkWlan-mwx: scan wedge, watchdog cap (%u resets this "
			    "boot) reached - toggle Wi-Fi to recover\n",
			    sc->sc_scan_wd_resets);
		} else {
			IOLog("SimpleMtkWlan-mwx: scan wedge #%u, watchdog forcing firmware "
			    "reload\n", sc->sc_scan_wd_resets + 1);
			sc->sc_scan_wd_resets++;
			last_reset_poll = polls;
			last_txq_dma = last_mcu_dma = 0xffffffff;
			stall_dumped = 0;
			sc->sc_hard_reset = 1;
			mwx_reset(sc);
			return;
		}
	}

	/* Recover from a lost MSI: process anything left pending. */
	if ((sta & sc->sc_intr_mask) != 0) {
		MWX_DEV_LOG(sc, "poll found pending intr 0x%08x, servicing\n",
		    sta & sc->sc_intr_mask);
		mwx_intr(sc);
	}
}
