// license:BSD-3-Clause
// copyright-holders:R. Belmont, O. Galibert
// From MAME src/devices/sound/l7a1045_l6028_dsp_a.cpp (PROVENANCE.md); the register notes are
// in MAME's source. The stream's output, MAME's add_int(..., 32768), is kept as the integer sum.

#include "l7a1045.h"
#include <algorithm>
#include <cstring>

enum
{
	L6028_Start = 0,
	L6028_End,
	L6028_Loop_Start,
	L6028_Volume_Env,
	L6028_Volume_Env_Target,
	L6028_Filter_Env,
	L6028_Filter_Env_Target,
	L6028_Mixer_Params
};

static constexpr int CONTROL_DMA_START      = 6;
static constexpr int CONTROL_KEY_ON         = 8;

// channel mapping is weird
static constexpr int channel_remap[8] = { 3, 1, 7, 5, 2, 0, 6, 4 };

// 64 clocks of 33.8688 MHz: 80000 / 1323 ticks of 32 MHz, 60 and 620 / 1323
static constexpr s64 DMA_TICKS = 60, DMA_REM = 620, DMA_DEN = 1323;

l7a1045::l7a1045(sched &s, const u8 *rom, std::function<void(int)> drq)
	: m_sched(s)
	, m_rom(rom)
	, m_ram(0x10000, 0)
	, m_drq_handler(std::move(drq))
	, m_dma_timer(s, [this] { dma_timer_callback(); })
{
}

void l7a1045::update()
{
	const s64 now441 = m_sched.now() * 441;
	int n = 0;
	while (m_lim <= now441)
	{
		m_lim += 320000;
		n++;
	}
	if (n)
	{
		if (!m_fast) sound_stream_update(m_next, n);
		m_next += n;
	}
}

// ---- the fast mixer ----
// A register access moves the time, m_next, for all voices, but only the voice it is about is mixed up to it. The others follow when they are
// accessed, or in finish(). So a voice is mixed in runs of a millisecond instead of the few samples between any two accesses.

static int16_t decoded[256];                // sample type 1, 12-bit non-linear in 8 bits
static const bool decoded_made = [] {
	for (int d = 0; d < 256; d++) { int v = d >> 2; if (v & 0x20) v -= 0x40; decoded[d] = v << (4 + 2 * (~d & 3)); }
	return true;
}();

static inline void approach(uint16_t &v, uint32_t &pos, uint16_t target, uint16_t step)
{
	pos += step;
	const int n = pos >> 8;
	if (v < target) v += std::min(n, target - v); else if (v > target) v -= std::min(n, v - target);
	pos &= 0xff;
}

// MOVING: an envelope has not reached its target; SEND: to one of the single outputs too
template <bool MOVING, bool SEND> void l7a1045::mix(l7a1045_voice &v, s32 *out, int samples, int send_out)
{
	const uint32_t start = v.start, step = v.step, length = v.end > start ? v.end - start : 0x80000000u, again = v.end - start - v.loop_start;
	const bool rom = v.sample_type == 1, ram = v.sample_type == 0;
	const int32_t resonance = v.flt_resonance;
	uint32_t pos = v.pos, frac = v.frac, env_pos = v.env_pos, flt_pos = v.flt_pos;
	uint16_t env = v.env_volume, freq = v.flt_freq;
	int32_t b = v.b, l = v.l, left = v.l_volume * env, right = v.r_volume * env, send = v.send_level * env;
	for (int j = 0; j < samples; j++, out += OUTPUTS)
	{
		pos += frac >> 12; frac &= 0xfff;
		if (length != 0x80000000u ? start + pos >= v.end : false) pos = again;
		const int32_t sample = rom ? decoded[rom_read_byte(start + pos)] : ram ? (int16_t)ram_read_word((start + pos) << 1) : 0;
		frac += step;
		if (MOVING)
		{
			approach(env, env_pos, v.env_target, v.env_step); approach(freq, flt_pos, v.flt_target, v.flt_step);
			left = v.l_volume * env; right = v.r_volume * env; send = v.send_level * env;
		}
		const int32_t h = sample - l - b + ((resonance * b) >> 4);
		b += (freq * h) >> 15;
		l += (freq * b) >> 15;
		out[0] += s32((int64_t(l) * left) >> 24);
		out[1] += s32((int64_t(l) * right) >> 24);
		if (SEND) out[send_out] += s32((int64_t(l) * send) >> 24);
	}
	if (!MOVING) { env_pos = (env_pos + uint32_t(samples) * v.env_step) & 0xff; flt_pos = (flt_pos + uint32_t(samples) * v.flt_step) & 0xff; }
	v.pos = pos; v.frac = frac; v.env_volume = env; v.env_pos = env_pos; v.flt_freq = freq; v.flt_pos = flt_pos; v.b = b; v.l = l;
}

#ifdef __ARM_NEON
#include "l7a1045_neon.inc"
#endif

// The programs read a voice's envelopes and position and set new targets all the time. Neither needs the voice's samples: the envelopes and the
// position are worked out, and the change waits in m_later for the mixer
void l7a1045::apply(l7a1045_voice &v, const change &c)
{
	if (c.kind == change::ENV) { v.env_volume = c.to.v; v.env_target = c.to.target; v.env_step = c.to.step; v.env_pos = c.to.pos; }
	else if (c.kind == change::FLT) { v.flt_freq = c.to.v; v.flt_target = c.to.target; v.flt_step = c.to.step; v.flt_pos = c.to.pos; }
	else v.step = c.to.step;
}

l7a1045::ramp l7a1045::now(int i, int kind) const
{
	ramp r = kind == change::ENV ? env_of(m_voice[i]) : flt_of(m_voice[i]); s64 at = m_done[i];
	if (!behind(i)) return r;
	for (int k = m_later[i].n; k--; ) if (m_later[i].c[k].kind == kind) { r = m_later[i].c[k].to; at = m_later[i].c[k].at; break; }
	r.run(m_next - at); return r;
}

void l7a1045::move(const l7a1045_voice &v, uint32_t &pos, uint32_t &frac, uint32_t step, int n)
{
	while (n > 0)
	{
		const uint32_t last = frac + (n - 1) * step, at = v.start + pos; int j = n - 1;
		const bool loops = v.end > v.start && (at >= v.end || at + (last >> 12) >= v.end);
		if (loops)
		{
			const uint32_t need = at >= v.end ? 0 : (v.end - at) << 12;     // the first sample from there on is the loop's
			j = frac >= need ? 0 : (need - frac + step - 1) / step;
		}
		const uint32_t f = frac + j * step;
		pos = loops ? v.end - v.start - v.loop_start : pos + (f >> 12); frac = (f & 0xfff) + step; n -= j + 1;
	}
}

void l7a1045::position(int i, uint32_t &pos, uint32_t &frac) const
{
	const l7a1045_voice &v = m_voice[i]; pos = v.pos; frac = v.frac;
	if (!behind(i)) return;
	uint32_t step = v.step; s64 at = m_done[i];
	for (int k = 0; k < m_later[i].n; k++) if (m_later[i].c[k].kind == change::STEP) { move(v, pos, frac, step, m_later[i].c[k].at - at); at = m_later[i].c[k].at; step = m_later[i].c[k].to.step; }
	move(v, pos, frac, step, m_next - at);
}

void l7a1045::note(int i, int kind, const ramp &to)
{
	const change c = { m_next, decltype(change::kind)(kind), to }; later &l = m_later[i];
	if (behind(i) && l.n == int(std::size(l.c))) catch_up(i);
	if (!behind(i)) { apply(m_voice[i], c); return; }
	for (int k = l.n; k-- && l.c[k].at == m_next; ) if (l.c[k].kind == kind) { l.c[k] = c; return; }
	l.c[l.n++] = c;
}

void l7a1045::catch_up(int i, s64 to)
{
	const s64 from = m_done[i];
	if (from < to && m_later[i].n)
	{
		later l = m_later[i]; m_later[i].n = 0; int k = 0;
		for (; k < l.n && l.c[k].at < to; k++) { catch_up(i, l.c[k].at); apply(m_voice[i], l.c[k]); }
		if (to < m_next) for (; k < l.n; k++) { catch_up(i, to); m_later[i].c[m_later[i].n++] = l.c[k]; }
		else for (; k < l.n; k++) { catch_up(i, to); apply(m_voice[i], l.c[k]); }
		if (!m_later[i].n) { catch_up(i, to); return; }
		return;
	}
	m_done[i] = std::max(from, to);
	if (!m_fast || from >= to || !(m_key >> i & 1)) return;
	l7a1045_voice &v = m_voice[i];
	if (m_out.size() < size_t(m_next - m_first) * OUTPUTS) m_out.resize(size_t(m_next - m_first) * OUTPUTS);
	s32 *out = &m_out[size_t(from - m_first) * OUTPUTS];
	const int n = int(to - from), send = v.send_level > 0 && (v.send_dest & 0xf) < 8 ? 2 + channel_remap[v.send_dest & 0xf] : -1;
	const bool moving = v.env_volume != v.env_target || v.flt_freq != v.flt_target;
	if (moving) { if (send >= 0) mix<true, true>(v, out, n, send); else mix<true, false>(v, out, n, 0); }
	else if (send >= 0) mix<false, true>(v, out, n, send); else mix<false, false>(v, out, n, 0);
}

void l7a1045::finish()
{
	update();
	if (!m_fast) return;
#ifdef __ARM_NEON
	// Eight side by side, in the order of how far they are: most are equally far, those with no access since the last time. The others
	// of an eight are first brought to where its last one is, if enough is left from there
	int order[NUM_VOICES], count = 0;
	for (int i = 0; i < NUM_VOICES; i++) if (m_key >> i & 1 && m_done[i] < m_next) order[count++] = i;
	for (int i = 1; i < count; i++) { const int x = order[i]; int j = i; for (; j && m_done[order[j - 1]] > m_done[x]; j--) order[j] = order[j - 1]; order[j] = x; }
	m_out.resize(size_t(m_next - m_first) * OUTPUTS);
	for (int i = 0, k; i < count; i = k)
	{
		s64 from = m_done[order[i]];
		for (k = i; k < count && k < i + 8 && m_done[order[k]] == from; k++) ;
		for (; k < count && k < i + 8 && m_next - m_done[order[k]] >= 12; k++) from = m_done[order[k]];
		for (int j = i; j < k; j++) { catch_up(order[j], from); m_done[order[j]] = m_next; }
		for (s64 t = from; t < m_next; t += BLOCK) mix_many(order + i, k - i, t, int(std::min<s64>(m_next - t, BLOCK)));
	}
#endif
	for (int i = 0; i < NUM_VOICES; i++) catch_up(i);
	for (int i = 0; i < NUM_VOICES; i++) { later &l = m_later[i]; for (int k = 0; k < l.n; k++) apply(m_voice[i], l.c[k]); l.n = 0; }      // those from the next sample on
	m_out.resize(size_t(m_next - m_first) * OUTPUTS);
}

void l7a1045::sound_stream_update(s64 from, int samples)
{
	const size_t base = size_t(from - m_first) * OUTPUTS;
	m_out.resize(base + size_t(samples) * OUTPUTS, 0);
	s32 *out = &m_out[base];

	// MAME's loop with each voice's state in locals for the samples, stored back once: the stores
	// into out would otherwise make the compiler reload every field each sample. MAME's volume
	// products, (fout * (uint64_t(vol) * uint64_t(env))) >> 24 taken to s32, are bits 24-55 of the
	// product, which the signed 32x32 multiply below gives too: the output is the same.
	for (int i = 0; i < NUM_VOICES; i++)
	{
		if (m_key & (1 << i))
		{
			l7a1045_voice *vptr = &m_voice[i];

			const uint32_t start = vptr->start;
			const uint32_t end = vptr->end;
			const uint32_t step  = vptr->step;
			const uint32_t loop_start = vptr->loop_start;
			const uint8_t sample_type = vptr->sample_type;
			const uint32_t l_volume = vptr->l_volume, r_volume = vptr->r_volume;
			const uint32_t send_level = vptr->send_level;
			// MAME reads channel_remap[8] with any dest but 0xf; 8-14 read past it. Here they send
			// nothing.
			const int send_out = (send_level > 0 && (vptr->send_dest & 0xf) < 8)
				? 2 + channel_remap[vptr->send_dest & 0xf] : -1;
			const uint16_t env_target = vptr->env_target, env_step = vptr->env_step;
			const uint16_t flt_target = vptr->flt_target, flt_step = vptr->flt_step;
			const int32_t flt_resonance = vptr->flt_resonance;

			uint32_t pos = vptr->pos;
			uint32_t frac = vptr->frac;
			uint16_t env_volume = vptr->env_volume;
			uint32_t env_pos = vptr->env_pos;
			uint16_t flt_freq = vptr->flt_freq;
			uint32_t flt_pos = vptr->flt_pos;
			int32_t b = vptr->b, l = vptr->l;

			for (int j = 0; j < samples; j++)
			{
				uint32_t address;
				int32_t sample;
				uint8_t data;

				pos += (frac >> 12);
				frac &= 0xfff;

				if ((end > start) && ((start + pos) >= end))
				{
					pos = (end - start) - loop_start;
				}

				switch (sample_type)
				{
					case 0: // 16-bit linear, little-endian
						address = ((start << 1) + (pos << 1));
						sample = (int16_t)ram_read_word(address);
						break;

					case 1: // 12-bit non-linear, encoded into 8 bits
						address = (start + pos);
						data = rom_read_byte(address);
						sample = (data & 0xfc) >> 2;
						if (sample & 0x20)
							sample -= 0x40;
						sample <<= 4 + 2 * (~data & 3);
						break;

					default:
						logerror("l7a1045: unknown sample type %d\n", sample_type);
						sample = 0;
						break;
				}

				frac += step;

				// volume envelope processing
				env_pos += env_step;
				const int steps = (env_pos / 0x100);
				if (steps > 0)
				{
					if (env_volume < env_target)
					{
						env_volume += std::min(steps, (env_target - env_volume));
					}
					else if (env_volume > env_target)
					{
						env_volume -= std::min(steps, (env_volume - env_target));
					}
				}
				env_pos &= 0xff;

				// filter envelope processing
				flt_pos += flt_step;
				const int flt_steps = (flt_pos / 0x100);
				if (flt_steps > 0)
				{
					if (flt_freq < flt_target)
					{
						flt_freq += std::min(flt_steps, (flt_target - flt_freq));
					}
					else if (flt_freq > flt_target)
					{
						flt_freq -= std::min(flt_steps, (flt_freq - flt_target));
					}
				}
				flt_pos &= 0xff;

				// low pass filter processing using a chamberlin configuration
				const int32_t h = sample - l - b + ((flt_resonance * b) >> 4);
				b += (flt_freq * h) >> 15;
				l += (flt_freq * b) >> 15;

				const int32_t fout = l;
				out[j * OUTPUTS + 0] += s32((int64_t(fout) * int64_t(l_volume * env_volume)) >> 24);
				out[j * OUTPUTS + 1] += s32((int64_t(fout) * int64_t(r_volume * env_volume)) >> 24);
				if (send_out >= 0)
					out[j * OUTPUTS + send_out] += s32((int64_t(fout) * int64_t(send_level * env_volume)) >> 24);
			}

			vptr->pos = pos;
			vptr->frac = frac;
			vptr->env_volume = env_volume;
			vptr->env_pos = env_pos;
			vptr->flt_freq = flt_freq;
			vptr->flt_pos = flt_pos;
			vptr->b = b;
			vptr->l = l;
		}
	}
}

// the device map: 0-1 voice select, 2-7 the voice's registers, 8-9 control, c-d atomic
u16 l7a1045::read(offs_t offset, u16 mem_mask)
{
	if (offset >= 2 && offset <= 7)
		return voiceregs_r((offset - 2) >> 1);
	if (offset == 8 || offset == 9)
		return control_r();
	return 0;
}

void l7a1045::write(offs_t offset, u16 data, u16 mem_mask)
{
	if (offset <= 1)
		voice_select_w(0, data, mem_mask);
	else if (offset <= 7)
		voiceregs_w((offset - 2) >> 1, data);
	else if (offset <= 9)
		control_w(data);
	else if (offset == 0xc || offset == 0xd)
		atomic_w(data);
}

void l7a1045::voice_select_w(offs_t offset, uint16_t data, uint16_t mem_mask)
{
	// ---- rrrr 000c cccc
	// r = register
	// c = channel

	update();

	if (mem_mask & 0x00ff)
	{
		m_cur_channel = data;
		if (m_cur_channel & 0xe0)
		{
			logerror("l7a1045_sound_select_w unknown channel %01x\n", m_cur_channel & 0xff);
		}
		m_cur_channel &= 0x1f;
	}

	if (mem_mask & 0xff00)
	{
		m_cur_register = (data >> 8);
		if (m_cur_register > 0x0a)
		{
			logerror("l7a1045_sound_select_w unknown register %01x\n", m_cur_register & 0xff);
		}
		m_cur_register &= 0x0f;
	}
}

uint16_t l7a1045::voiceregs_r(offs_t offset)
{
	const l7a1045_voice *vptr = &m_voice[m_cur_channel];

	update();

	// refresh the register shadow from the current voice status if necessary
	switch (m_cur_register)
	{
	case L6028_Start:
	{
		uint32_t pos, frac; position(m_cur_channel, pos, frac);
		const uint32_t current_addr = vptr->start + pos;

		// Reads back the current playback position in the original register 0 format.
		// (roadedge at 0x9DA0)
		m_regs[0][m_cur_channel] &= 0xfff0'0000'0000;
		m_regs[0][m_cur_channel] |= (uint64_t(current_addr) << 12);
		m_regs[0][m_cur_channel] |= frac & 0x0fff;
	}
	break;

	case L6028_Volume_Env:
		m_regs[L6028_Volume_Env][m_cur_channel] &= 0xffff'0000'ffff;
		m_regs[L6028_Volume_Env][m_cur_channel] |= (uint64_t(now(m_cur_channel, change::ENV).v) << 16);
		break;

	case L6028_Filter_Env:
		m_regs[L6028_Filter_Env][m_cur_channel] &= 0xffff'0000'ffff;
		m_regs[L6028_Filter_Env][m_cur_channel] |= (uint64_t(now(m_cur_channel, change::FLT).v) << 16);
		break;
	}

	return (m_regs[m_cur_register][m_cur_channel] >> (offset * 16)) & 0xffff;
}

void l7a1045::voiceregs_w(offs_t offset, uint16_t data)
{
	l7a1045_voice* vptr = &m_voice[m_cur_channel];
	const uint64_t offset_mask[3] = { 0xffff'ffff'0000ULL, 0xffff'0000'ffffULL, 0x0000'ffff'ffffULL };

	update();
	// A write that restarts something mixes the voice up to here first. One of a parameter does so only if the parameter changes: the
	// programs write many again as they are
	const bool parameter = m_fast && m_cur_register != L6028_Start && m_cur_register != L6028_Volume_Env && m_cur_register != L6028_Filter_Env;
	l7a1045_voice changed, last;
	if (parameter)
	{
		// all that these set is in the register itself; with the loop's start it is not
		if (m_cur_register != L6028_Loop_Start && !(m_cur_register == L6028_End && offset == 2) && uint16_t(m_regs[m_cur_register][m_cur_channel] >> (offset * 16)) == data) return;
		last = *vptr; for (int k = 0; k < m_later[m_cur_channel].n; k++) apply(last, m_later[m_cur_channel].c[k]);
		changed = last; vptr = &changed;
	}
	else if (!m_fast || m_cur_register != L6028_Filter_Env) catch_up(m_cur_channel);

	m_regs[m_cur_register][m_cur_channel] &= offset_mask[offset];
	m_regs[m_cur_register][m_cur_channel] |= (uint64_t(data) << (offset * 16));

	switch (m_cur_register)
	{
		// sample start address
		case L6028_Start:
			vptr->start = (m_regs[L6028_Start][m_cur_channel] >> 12) & 0x00ff'ffff;
			vptr->sample_type = (m_regs[L6028_Start][m_cur_channel] >> 36) & 0xf;

			// clear the pos on start writes (required for DMA tests on MPC3000, and HNG64 likes to leave voices keyed on and just write new parameters)
			vptr->pos = 0;
			vptr->frac = 0;
			// clear the filter state too
			vptr->flt_pos = 0;
			vptr->l = vptr->b = 0;

			if (offset == 2)
			{
				m_regs[L6028_Loop_Start][m_cur_channel] = 0;
			}
			break;

		// loop end address and pitch step
		case L6028_End:
			vptr->end = (m_regs[L6028_End][m_cur_channel] >> 12) & 0x00ff'fff0;

			vptr->step = m_regs[1][m_cur_channel] & 0xffff;
			if (offset == 2)
			{
				recalc_loop_start(vptr);
			}
			break;

		// loop start
		case L6028_Loop_Start:
			recalc_loop_start(vptr);
			break;

		// starting envelope volume
		case L6028_Volume_Env:
			vptr->env_volume = (m_regs[L6028_Volume_Env][m_cur_channel] & 0xffff'0000) >> 16;
			vptr->env_pos = 0;

			// MPC3000 writes timed 0 to offset 0 to silence
			if (offset == 0 && data == 0)
			{
				m_key &= ~(1 << m_cur_channel);
			}
			break;

		// envelope target volumes plus step rate
		case L6028_Volume_Env_Target:
			vptr->env_target = (m_regs[L6028_Volume_Env_Target][m_cur_channel] & 0xffff'0000) >> 16;
			vptr->env_step = m_regs[L6028_Volume_Env_Target][m_cur_channel] & 0xffff;
			break;

		// reg 5 = starting lowpass cutoff frequency
		case L6028_Filter_Env:
			if (ramp f = now(m_cur_channel, change::FLT); f.pos == 0)
			{
				const uint16_t freq = (m_regs[L6028_Filter_Env][m_cur_channel] & 0xffff'0000) >> 16;
				if (f.v != freq) { f.v = freq; note(m_cur_channel, change::FLT, f); }
			}
			break;

		// reg 6 = lowpass cutoff target, resonance, and step rate
		case L6028_Filter_Env_Target:
			vptr->flt_target = (m_regs[L6028_Filter_Env_Target][m_cur_channel] & 0xfff0'0000) >> 16;
			vptr->flt_resonance = (m_regs[L6028_Filter_Env_Target][m_cur_channel] & 0x000f'0000) >> 16;
			vptr->flt_step = m_regs[6][m_cur_channel] & 0xffff;
			break;

		// voice main volume plus effects routing
		case L6028_Mixer_Params:
			vptr->r_volume = (m_regs[L6028_Mixer_Params][m_cur_channel] & 0xff);
			vptr->l_volume = (m_regs[L6028_Mixer_Params][m_cur_channel] >> 8) & 0xff;
			vptr->send_dest = (m_regs[L6028_Mixer_Params][m_cur_channel] >> 16) & 0xff;
			vptr->send_level = (m_regs[L6028_Mixer_Params][m_cur_channel] >> 24) & 0xff;
			break;
	}
	if (parameter)
	{
		l7a1045_voice &v = m_voice[m_cur_channel];
		if (!changed.differs(last)) return;
		if (m_cur_register == L6028_Volume_Env_Target)
		{
			ramp e = now(m_cur_channel, change::ENV); e.target = changed.env_target; e.step = changed.env_step;
			note(m_cur_channel, change::ENV, e); return;
		}
		if (changed.step != last.step && changed.end == last.end && changed.loop_start == last.loop_start) { note(m_cur_channel, change::STEP, { 0, 0, uint16_t(changed.step), 0 }); return; }
		catch_up(m_cur_channel);
		changed.pos = v.pos; changed.frac = v.frac; changed.env_volume = v.env_volume; changed.env_pos = v.env_pos;
		changed.flt_freq = v.flt_freq; changed.flt_pos = v.flt_pos; changed.b = v.b; changed.l = v.l;
		v = changed;
	}
}

void l7a1045::recalc_loop_start(l7a1045_voice *vptr)
{
	if (BIT(m_regs[L6028_End][m_cur_channel], 8 + 32))
	{
		const uint32_t length = vptr->end - vptr->start;

		vptr->loop_start = (m_regs[L6028_Loop_Start][m_cur_channel] & 0xffff'f000) >> 12;
		vptr->loop_start |= (m_regs[L6028_Loop_Start][m_cur_channel] & 0x000f) << 20;

		vptr->loop_start = vptr->end - vptr->loop_start;
		if (vptr->loop_start > length)
		{
			vptr->loop_start = length;
		}
	}
	else
	{
		const uint32_t multiplier = (((m_regs[L6028_Loop_Start][m_cur_channel] & 0xffff'0000) >> 16) ^ 0xffff) + 1;
		const uint32_t base = m_regs[L6028_Loop_Start][m_cur_channel] & 0xffff;
		vptr->loop_start = (base * multiplier) >> 12;
	}
}

uint16_t l7a1045::control_r()
{
	return m_control;
}

void l7a1045::control_w(uint16_t data)
{
	update();
	if (BIT(data, CONTROL_KEY_ON)) catch_up(m_cur_channel);

	m_control = data;

	if (BIT(data, CONTROL_KEY_ON))
	{
		l7a1045_voice* const vptr = &m_voice[m_cur_channel];

		vptr->frac = 0;
		vptr->pos = 0;
		m_key |= 1 << m_cur_channel;

		recalc_loop_start(vptr);
	}

	if (BIT(m_control, CONTROL_DMA_START))
	{
		// 8x the sample period
		m_dma_tick = m_sched.now() + DMA_TICKS;
		m_dma_rem = DMA_REM;
		m_dma_timer.adjust_at(m_dma_tick + (m_dma_rem != 0));
	}
	else
	{
		m_dma_timer.adjust_at(NEVER);
	}
}

void l7a1045::atomic_w(uint16_t data)
{
	m_regs[m_cur_register][m_cur_channel] = 0;
}

uint16_t l7a1045::dma_r16_cb()
{
	catch_up(0);
	const offs_t byteoffs = (m_voice[0].start << 1) + (m_voice[0].pos << 1);

	m_drq_handler(CLEAR_LINE);

	m_voice[0].pos++;
	if (m_voice[0].sample_type == 1)
		return rom_read_word(byteoffs);

	return ram_read_word(byteoffs);
}

void l7a1045::dma_w16_cb(uint16_t data)
{
	catch_up(0);
	const offs_t byteoffs = (m_voice[0].start << 1) + (m_voice[0].pos << 1);

	m_drq_handler(CLEAR_LINE);

	// a write to ROM goes nowhere
	if (m_voice[0].sample_type != 1 && ram_read_word(byteoffs) != data)
	{
		for (int i = 0; i < NUM_VOICES; i++) if (m_voice[i].sample_type == 0) catch_up(i);      // this is the only way into the RAM
		ram_write_word(byteoffs, data);
	}

	m_voice[0].pos++;
}

void l7a1045::dma_timer_callback()
{
	m_drq_handler(ASSERT_LINE);
	m_dma_tick += DMA_TICKS;
	m_dma_rem += DMA_REM;
	if (m_dma_rem >= DMA_DEN)
	{
		m_dma_rem -= DMA_DEN;
		m_dma_tick++;
	}
	m_dma_timer.adjust_at(m_dma_tick + (m_dma_rem != 0));
}
