// SPDX-License-Identifier: GPL-3.0-or-later
#include "iomcu.h"
#include "tlcs870/tlcs870.h"
#include <cstdarg>
#include <new>

namespace {
class io_board : public tlcs870_device
{
public:
	io_board(const uint8_t *rom, iomcu_io *io) : tlcs870_device(rom), m_io(io) { }
private:
	iomcu_io *m_io; uint8_t m_port1 = 0, m_port7 = 0; uint32_t m_count = 0;

	uint8_t &shared() { return m_io->dpram[((m_port7 >> 2 & 3) << 9 | m_count) ^ m_io->dpram_xor]; }
	uint8_t port_in(int port) override { return port == 0 ? shared() : port == 3 ? m_io->in[m_port1 >> 5] : 0xff; }
	uint8_t analog_in(int channel) override { return m_io->analog[channel]; }
	void port_out(int port, uint8_t v) override
	{
		if (port == 0) shared() = v;
		else if (port == 1) m_port1 = v;
		else if (port == 3) { if (m_port1 & 8) m_io->out[m_port1 >> 5] = v; }
		else if (port == 7)
		{
			const uint8_t fell = m_port7 & ~v; m_port7 = v;
			if (fell & 1) m_count = 0;
			if (fell & 2) m_count = (m_count + 1) & 0x1ff;
			if ((fell & 0x80) && m_io->irq) m_io->irq(m_io->host);
		}
	}
};
alignas(io_board) unsigned char place[sizeof(io_board)]; io_board *b;
}

void logerror(const char *fmt, ...) { va_list a; va_start(a, fmt); fputs("I/O MCU: ", stderr); vfprintf(stderr, fmt, a); va_end(a); }

void    iomcu_init(const uint8_t *rom, iomcu_io *io) { b = new (place) io_board(rom, io); }
void    iomcu_reset(void) { b->reset(); }
void    iomcu_run(int64_t t) { b->run_until(t); }
void    iomcu_command(bool on) { b->set_irq0(on); }
int64_t iomcu_time(void) { return b->time(); }
void    iomcu_state(uint16_t s[8]) { const auto x = b->get(); const uint16_t v[8] = { x.pc, x.sp, x.wa, x.bc, x.de, x.hl, x.rb, x.f }; memcpy(s, v, sizeof v); }
