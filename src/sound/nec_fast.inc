// SPDX-License-Identifier: GPL-3.0-or-later
// execute_run for speed: MAME's instruction bodies (gen_fast.py takes them from nec/necinstr.hxx) in one function, with ip, the clocks and the
// prefetch count in locals and memory through pointers. Included at the end of nec_core.cpp. Every register, flag and clock is as after
// execute_ref, MAME's own loop. What is rare, REP and the extended opcodes among it, is left to MAME's functions.
//
// The 64 KB banks are looked up at every access. Code is read through a pointer that holds for the part of the code segment in one bank; it is
// found again when PS changes, after any I/O (the bank registers are there) and after any of MAME's functions.

static const struct { uint8_t a, b, ss, disp; } ea_kind[192] = {
#define EA_ROW(d) { BW, IX, 0, d }, { BW, IY, 0, d }, { BP, IX, 1, d }, { BP, IY, 1, d }, { IX, 8, 0, d }, { IY, 8, 0, d }, { BP, 8, 1, d }, { BW, 8, 0, d }
#define EA_ROW0 { BW, IX, 0, 0 }, { BW, IY, 0, 0 }, { BP, IX, 1, 0 }, { BP, IY, 1, 0 }, { IX, 8, 0, 0 }, { IY, 8, 0, 0 }, { 8, 8, 0, 2 }, { BW, 8, 0, 0 }
	EA_ROW0, EA_ROW0, EA_ROW0, EA_ROW0, EA_ROW0, EA_ROW0, EA_ROW0, EA_ROW0,
	EA_ROW(1), EA_ROW(1), EA_ROW(1), EA_ROW(1), EA_ROW(1), EA_ROW(1), EA_ROW(1), EA_ROW(1),
	EA_ROW(2), EA_ROW(2), EA_ROW(2), EA_ROW(2), EA_ROW(2), EA_ROW(2), EA_ROW(2), EA_ROW(2)
};

#undef read_mem_byte
#undef read_mem_word
#undef write_mem_byte
#undef write_mem_word
#undef read_port_byte
#undef read_port_word
#undef write_port_byte
#undef write_port_word
#undef DefaultBase
#undef CLK
#undef CLKS
#undef CLKW
#undef CLKM
#undef CLKR
#undef EMPTY_PREfetch
#undef JMP
#undef GetRMWord
#undef GetRMByte
#undef PutRMWord
#undef PutRMByte
#undef PutImmRMWord
#undef PutImmRMByte
#undef RegWord
#undef RegByte

#define MEM(a) (bank_[(a) >> 16 & 15] + ((a) & 0xffff))
static inline __attribute__((always_inline)) uint32_t mem_word(u8 *const *bank_, uint32_t a)
{
	if (__builtin_expect((a & 0xffff) == 0xffff, 0)) return *MEM(a) | ((a & 0xfffff) == 0xfffff ? 0 : *MEM(a + 1) << 8);    // nothing at 1 MB
	uint16_t v; memcpy(&v, MEM(a), 2); return v;
}
static inline __attribute__((always_inline)) void set_mem_word(u8 *const *bank_, uint32_t a, uint32_t d)
{
	if (__builtin_expect((a & 0xffff) == 0xffff, 0)) { *MEM(a) = d; if ((a & 0xfffff) != 0xfffff) *MEM(a + 1) = d >> 8; return; }
	uint16_t v = d; memcpy(MEM(a), &v, 2);
}
#define read_mem_byte(a)        ({ const uint32_t at_ = (a); *MEM(at_); })
#define read_mem_word(a)        mem_word(bank_, (a))
#define write_mem_byte(a,d)     do { const uint32_t at_ = (a); *MEM(at_) = (d); } while (0)
#define write_mem_word(a,d)     set_mem_word(bank_, (a), (d))
#define DefaultBase(Seg)        ((Seg) == DS0 ? base_ds0 : (Seg) == SS ? base_ss : (uint32_t)Sreg(Seg) << 4)

#define fetch()                 (count_--, code_[ip_++])
#define fetchword()             (count_ -= 2, ip_ += 2, (uint32_t)(code_[ip_ - 2] | code_[ip_ - 1] << 8))
#define CLK(n)                  (cur_ += (n))
#define CLKS(a,b,v33)           CLK(v33)
#define CLKW(a,b,odd,c,d,even,addr) CLK((addr) & 1 ? (odd) : (even))
#define CLKM(a,b,reg,c,d,mem)   CLK(ModRM >= 0xc0 ? (reg) : (mem))
#define CLKR(a,b,odd,c,d,even,reg,addr) CLK(ModRM >= 0xc0 ? (reg) : (addr) & 1 ? (odd) : (even))
#define EMPTY_PREfetch()        (emptied_ = 1)
#define JMP(flag)               emptied_ = 1; { const int to = (int8_t)fetch(); if (flag) ip_ = (WORD)(ip_ + to); }      // 3 clocks either way

// the state in and out of MAME's members, round a call of anything outside
#define OUT  (m_ip = ip_, m_icount = left_ - cur_, m_cur_cycles = cur_, m_prefetch_count = count_, m_prefetch_reset = emptied_)
#define BACK (ip_ = m_ip, left_ = m_icount + m_cur_cycles, cur_ = m_cur_cycles, count_ = m_prefetch_count, emptied_ = m_prefetch_reset, room_ = 0, \
	attn_ = m_pending_irq || m_no_interrupt || m_rep_params || m_seg_prefix || m_xa)
#define SEGS_CHANGED (base_ds0 = Sreg(DS0) << 4, base_ss = Sreg(SS) << 4)
#define CODE_CHANGED (room_ = 0)
#define ATTENTION    (attn_ = 1)
#define read_port_byte(a)       ({ OUT; const uint32_t v_ = io_read_byte(a); BACK; v_; })
#define read_port_word(a)       ({ OUT; const uint32_t v_ = io_read_word(a); BACK; v_; })
#define write_port_byte(a,d)    do { OUT; io_write_byte((a), (d)); BACK; } while (0)
#define write_port_word(a,d)    do { OUT; io_write_word((a), (d)); BACK; } while (0)
#define nec_interrupt(n, src)   do { const unsigned n_ = (n); OUT; this->nec_interrupt(n_, src); BACK; } while (0)
#define nec_trap()              do { OUT; this->nec_trap(); BACK; SEGS_CHANGED; } while (0)
#define i_popf()                do { uint32_t f_; POP(f_); ExpandFlags(f_); CLK(5); if (m_TF) nec_trap(); } while (0)

#define RegWord(ModRM)          Wreg((ModRM) >> 3 & 7)
#define BYTE_REG(n)             Breg(((n) & 3) << 1 | ((n) >> 2 & 1))
#define RegByte(ModRM)          BYTE_REG((ModRM) >> 3)
#define EA(ModRM)               ({ const auto &k_ = ea_kind[ModRM]; uint32_t o_ = Wreg(k_.a) + Wreg(k_.b); \
	if (k_.disp == 1) o_ += (int8_t)fetch(); else if (k_.disp) o_ += fetchword(); \
	m_EO = o_; m_EA = (k_.ss ? base_ss : base_ds0) + (o_ & 0xffff); })
#define GetRMWord(ModRM)        ((ModRM) >= 0xc0 ? Wreg((ModRM) & 7) : read_mem_word(EA(ModRM)))
#define GetRMByte(ModRM)        ((ModRM) >= 0xc0 ? BYTE_REG(ModRM) : read_mem_byte(EA(ModRM)))
#define PutRMWord(ModRM,val)    { if ((ModRM) >= 0xc0) Wreg((ModRM) & 7) = val; else { const uint32_t e_ = EA(ModRM); write_mem_word(e_, val); } }
#define PutRMByte(ModRM,val)    { if ((ModRM) >= 0xc0) BYTE_REG(ModRM) = val; else { const uint32_t e_ = EA(ModRM); write_mem_byte(e_, val); } }
#define PutImmRMWord(ModRM)     { if ((ModRM) >= 0xc0) Wreg((ModRM) & 7) = fetchword(); else { const uint32_t e_ = EA(ModRM); const uint32_t v_ = fetchword(); write_mem_word(e_, v_); } }
#define PutImmRMByte(ModRM)     { if ((ModRM) >= 0xc0) BYTE_REG(ModRM) = fetch(); else { const uint32_t e_ = EA(ModRM); const uint32_t v_ = fetch(); write_mem_byte(e_, v_); } }

int nec_common_device::execute_fast(int cycles)
{
	static const void *const table[256] = {
#define FAST_TABLE
#include "nec_fast_ops.inc"
#undef FAST_TABLE
	};
	if (m_halted || m_xa || !m_MF) return execute_ref(cycles);
	m_slice = m_icount = cycles;
	u8 *const *bank_ = m_program->bank;
	const u8 *code_ = nullptr;               // code_[ip_] is the byte at PS:ip_, for ip_ in low_ .. low_ + room_ - 1
	uint32_t ip_, low_ = 0, room_; int32_t left_, cur_, count_; uint32_t emptied_, attn_, base_ds0, base_ss, op;
	m_cur_cycles = 0; BACK; SEGS_CHANGED;

next:                                       // do_prefetch
	left_ -= cur_;
	if (count_ < 0)
	{
		const int32_t n = -count_, k = std::min(n, std::max(cur_ - 1, 0));
		cur_ -= k; left_ -= n - k; count_ = 0;
	}
	if (emptied_) { count_ = 0; emptied_ = 0; }
	else if (cur_ > 0 && count_ < 6) count_ += std::min(cur_, 6 - count_);
	if (left_ <= 0) goto out;
	cur_ = 0;
	if (__builtin_expect(attn_, 0)) goto attention;
begin:
	m_prev_ip = ip_;
	if (__builtin_expect(ip_ - low_ >= room_, 0)) goto window;
decode:
	op = code_[ip_++]; count_--;
	goto *table[op];

prefix_ds1: base_ds0 = base_ss = Sreg(DS1) << 4; goto prefixed;
prefix_ps:  base_ds0 = base_ss = Sreg(PS) << 4;  goto prefixed;
prefix_ss:  base_ds0 = base_ss = Sreg(SS) << 4;  goto prefixed;
prefix_ds0: base_ds0 = base_ss = Sreg(DS0) << 4;
prefixed:                                   // attention puts the bases back
	m_seg_prefix = true; m_prefix_base = base_ds0; CLK(2); attn_ = 1;
	if (ip_ - low_ >= room_) goto window;
	goto decode;

window:
	{
		const uint32_t a = ((Sreg(PS) << 4) + ip_) & 0xfffff, in = a & 0xffff;
		code_ = bank_[a >> 16] + in - ip_;
		low_ = in > ip_ ? 0 : ip_ - in;
		const uint32_t end = std::min<uint32_t>(ip_ + 0x10000 - in, 0x10000);    // of the bank_ or the segment
		room_ = end - low_ > 24 ? end - low_ - 24 : 0;                             // an instruction with prefixes stays inside
		if (ip_ - low_ < room_) goto decode;
		room_ = 0; op = m_program->read_byte(v33_translate((Sreg(PS) << 4) + ip_)); ip_++; count_--;
	}
slow:
	OUT; (this->*s_nec_instruction[op])(); BACK; SEGS_CHANGED;
	m_seg_prefix = false;
	goto next;

attention:
	if (m_seg_prefix) { m_seg_prefix = false; SEGS_CHANGED; }
	if (m_xa) { OUT; return run_ref(); }                        // after BRKXA, which the games do not use
	attn_ = m_pending_irq || m_no_interrupt || m_rep_params;
	if (!m_no_interrupt && !m_rep_params && (!m_pending_irq || (!m_IF && !(m_pending_irq & NMI_IRQ)))) goto begin;
	OUT;
	m_prev_ip = m_ip;
	if (m_pending_irq && m_no_interrupt == 0 && ((m_pending_irq & NMI_IRQ) || m_IF)) external_int();
	if (m_no_interrupt) m_no_interrupt--;
	m_cur_cycles = 0;
	if (m_rep_params) { cont_rep(); BACK; SEGS_CHANGED; goto next; }
	BACK;
	goto begin;

#include "nec_fast_ops.inc"

out:
	if (m_seg_prefix) m_seg_prefix = false;
	m_ip = ip_; m_icount = left_; m_prefetch_count = count_; m_prefetch_reset = 0;
	return m_slice - m_icount;
}
