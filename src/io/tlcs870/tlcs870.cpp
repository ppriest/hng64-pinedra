// license:BSD-3-Clause
// copyright-holders:David Haywood
// From MAME 0.289 src/devices/cpu/tlcs870/tlcs870.cpp: registers, timers, serial ports and interrupts, without the device and debugger
// interfaces and the logging (PROVENANCE.md). MAME's behaviour is kept where it is doubtful; the core repository's docs/MAME_KLUDGES.md lists that.
#include "tlcs870.h"
#include <algorithm>

uint8_t tlcs870_device::sfr_r(uint32_t a)
{
	static const uint8_t ones[8] = { 0, 0, 0xf8, 0, 0, 0xe0, 0, 0 };        // pins that a port does not have
	if (a < 8) return m_read_input_port ? port_in(a) | ones[a] : m_port_out_latch[a];
	switch (a)
	{
	case 0x0e: return m_ADCCR | 0x80;           // finished
	case 0x0f: return m_ADCDR;
	case 0x12: return m_TREG1B;
	case 0x13: return m_TREG1B >> 8;
	case 0x18: return m_TREG3A;
	case 0x19: return m_TREG3B;
	case 0x36: return m_TBTCR;
	case 0x38: return m_SYSCR1;
	case 0x39: return m_SYSCR2 | 0x0f;
	case 0x3a: return m_EIR;
	case 0x3b: return m_EIR >> 8;
	case 0x3c: return m_IL;
	case 0x3d: return m_IL >> 8;
	case 0x3f: return get_PSW();
	}
	return 0;
}

void tlcs870_device::sfr_w(uint32_t a, uint8_t data)
{
	if (a < 8) { m_port_out_latch[a] = data; port_out(a, data); return; }
	switch (a)
	{
	case 0x0a: m_port0_cr = data; break;
	case 0x0b: m_port1_cr = data; break;
	case 0x0c: m_port6_cr = data; break;
	case 0x0d: m_port7_cr = data; break;
	case 0x0e: m_ADCCR = data; if (data & 0x40) m_ADCDR = analog_in(data & 7); break;
	case 0x10: m_TREG1A = (m_TREG1A & 0xff00) | data; break;
	case 0x11: m_TREG1A = (m_TREG1A & 0x00ff) | (data << 8); break;
	case 0x12: m_TREG1B = (m_TREG1B & 0xff00) | data; break;
	case 0x13: m_TREG1B = (m_TREG1B & 0x00ff) | (data << 8); break;
	case 0x14: m_TC1CR = data; break;
	case 0x15:
		if (!(data & 0x20)) m_tc2_at = NEVER; else if (!(m_TC2CR & 0x20)) m_tc2_at = m_time + TC2_PERIOD;
		m_TC2CR = data; break;
	case 0x16: m_TREG2 = (m_TREG2 & 0xff00) | data; break;
	case 0x17: m_TREG2 = (m_TREG2 & 0x00ff) | (data << 8); break;
	case 0x18: m_TREG3A = data; break;
	case 0x1a: m_TC3CR = data; break;
	case 0x1b: m_TREG4 = data; break;
	case 0x1c: m_TC4CR = data; break;
	case 0x20:
	{
		static const uint8_t bits[8][2] = { { 8, 0 }, { 0, 0 }, { 4, 0 }, { 0, 0 }, { 8, 8 }, { 0, 8 }, { 0, 4 }, { 0, 0 } };
		m_SIOCR1[0] = data; m_transfer_mode[0] = data >> 3 & 7;
		m_transmit_bits[0] = bits[m_transfer_mode[0]][0]; m_receive_bits[0] = bits[m_transfer_mode[0]][1];
		if ((data & 0xc0) == 0x80) { m_transfer_shiftpos[0] = m_transfer_shiftreg[0] = m_transfer_pos[0] = 0; m_sio_at = m_time; }
		break;
	}
	case 0x21: m_SIOCR2[0] = data; m_transfer_numbytes[0] = data & 7; break;
	case 0x22: m_SIOCR1[1] = data; break;
	case 0x23: m_SIOCR2[1] = data; break;
	case 0x34: m_WDTCR1 = data; break;
	case 0x36: m_TBTCR = data; break;
	case 0x37: m_EINTCR = data; break;
	case 0x38: m_SYSCR1 = data; break;
	case 0x39: m_SYSCR2 = data; break;
	case 0x3a: m_EIR = (m_EIR & 0xff00) | data; break;
	case 0x3b: m_EIR = (m_EIR & 0x00ff) | (data << 8); break;
	case 0x3c: m_IL = (m_IL & 0xff00) | data; break;
	case 0x3d: m_IL = (m_EIR & 0x00ff) | (data << 8); break;
	case 0x3f: m_RBS = data & 0x0f; break;
	}
}

// a bit of serial port 1, of which nothing on the board is known to listen
void tlcs870_device::sio0_transmit()
{
	const int64_t at = m_sio_at; m_sio_at = NEVER;
	if (!m_transmit_bits[0]) return;
	if (m_transfer_shiftpos[0] == 0) m_transfer_shiftreg[0] = m_dbr[m_transfer_pos[0]];
	m_transfer_shiftreg[0] >>= 1;
	if (++m_transfer_shiftpos[0] == 8)
	{
		m_transfer_shiftpos[0] = 0;
		if (++m_transfer_pos[0] > m_transfer_numbytes[0]) { m_SIOCR1[0] &= ~0x80; m_IL |= 1 << (15 - TLCS870_IRQ_INTSIO1); return; }
	}
	m_sio_at = at + SIO_PERIOD;
}

void tlcs870_device::set_irq_line(int irqline, int state)
{
	const uint16_t bit = 1 << irqline;
	if (state && !(m_irqstate & bit)) m_IL |= bit;
	m_irqstate = state ? m_irqstate | bit : m_irqstate & ~bit;
}

void tlcs870_device::check_interrupts()
{
	const unsigned due = m_IL & 0xfff8;                                     // 0 to 2 cannot be masked, and MAME has none of them
	if ((m_EIR & 1) && due) take_interrupt(__builtin_ctz(due));             // only the master enable is looked at, not the one of each
}

void tlcs870_device::take_interrupt(int priority)
{
	m_IL &= ~(1 << priority); m_done = true;
	m_EIR &= ~1;
	const uint16_t vector = RM16(0xffe0 + (15 - priority) * 2);
	WM8(m_sp.d, get_PSW());
	WM16(m_sp.d - 2, m_addr);
	m_sp.d -= 3;
	m_pc.d = vector;
}

// After a jump back. The same state twice with nothing done between: all rounds up to `end` are the same, and are left out
void tlcs870_device::backwards(int64_t end)
{
	uint64_t r; memcpy(&r, m_intram + m_RBS * 8, 8);
	if (!m_done && m_wait == m_pc.w.l && m_wait_regs == r && m_wait_sp == m_sp.w.l && m_wait_f == m_F)
	{
		const int64_t round = m_time - m_wait_at;
		if (end > m_time) m_time += (end - m_time) / round * round;
	}
	m_done = false; m_wait = m_pc.w.l; m_wait_regs = r; m_wait_sp = m_sp.w.l; m_wait_f = m_F; m_wait_at = m_time;
}

void tlcs870_device::run_until(int64_t t)
{
	for (;;)
	{
		// a timer that an instruction starts may be the next one due
		if (!m_plain) run_fast(t);
		else while (m_time < t && m_time < m_tc2_at && m_time < m_sio_at)
		{
			check_interrupts();
			m_prvpc.d = m_addr = m_pc.d;
			m_tmppc = m_addr;
			m_cycles = 0;
			m_read_input_port = 1;
			decode();
			m_pc.d = m_addr;
			m_time += m_cycles ? m_cycles : 1;
			if (m_pc.w.l < m_prvpc.w.l) backwards(std::min(t, std::min(m_tc2_at, m_sio_at)));
		}
		if (m_time >= m_tc2_at && m_tc2_at <= m_sio_at) { m_IL |= 1 << (15 - TLCS870_IRQ_INTTC2); m_tc2_at += TC2_PERIOD; }
		else if (m_time >= m_sio_at) sio0_transmit();
		else return;
	}
}

void tlcs870_device::reset()
{
	m_pc.d = RM16(0xfffe);
	m_RBS = 0; m_EIR = m_IL = 0; m_EINTCR = 0; m_ADCCR = m_ADCDR = 0;
	m_SYSCR1 = 0; m_SYSCR2 = 0x80; m_TBTCR = 0;
	m_TREG1A = 0x1234; m_TREG1B = 0x4321; m_TC1CR = 0; m_TREG2 = 0x2301; m_TC2CR = 0; m_TREG3A = 0x10; m_TREG3B = 0x32; m_TC3CR = 0; m_TREG4 = 0x30; m_TC4CR = 0;
	m_WDTCR1 = 0x09;
	for (int i = 0; i < 2; i++) m_SIOCR1[i] = m_SIOCR2[i] = m_transfer_numbytes[i] = m_transfer_mode[i] = m_transfer_pos[i] = m_transfer_shiftreg[i] = m_transfer_shiftpos[i] = 0;
	m_irqstate = 0; m_done = true;
	static const uint8_t latch[8] = { 0, 0, 0xff, 0xff, 0xff, 0xff, 0, 0 };
	memcpy(m_port_out_latch, latch, 8);
	m_port0_cr = m_port1_cr = m_port6_cr = m_port7_cr = 0xff;
}
