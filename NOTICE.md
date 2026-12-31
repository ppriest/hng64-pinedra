# Licences

The port is under the GNU General Public License, version 3 or later (`COPYING`). It contains parts under other terms,
which stay under them:

| Files | From | Terms |
|---|---|---|
| `src/sound/nec/`, `nec_core.*`, `v53.*`, `l7a1045.*` | MAME (mamedev.org), by Bryan McPhail, Patrick Mackinlay, Wilbert Pol, Nathan Woods, Curt Coder, R. Belmont and O. Galibert | BSD 3-Clause, below |
| `src/io/tlcs870/` but for `tlcs870_fast.cpp` | MAME, by David Haywood | BSD 3-Clause, below |
| `src/sound/board.*` | MAME, by David Haywood, Angelo Salese, ElSemi and Andrew Gardner | GNU Lesser General Public License, version 2.1 or later |
| `src/splash/splash.c`, `src/host/tv.*`, `standalone/pinedra_osd.py` | The Pinedra SDK (github.com/catallo/pinedra-gpu) | GNU Lesser General Public License, version 3 |
| `src/splash/splash_mesh.h` | The Pinedra SDK: the Pinedra logo | Not under a free licence: Pinedra Collection's `assets/branding/BRAND.md` |
| `src/splash/hud_font.h`, `src/port/font.h` | DejaVu Sans Bold, as pictures | `src/port/LICENSE-DejaVu.txt` |

The `PROVENANCE.md` files beside the sources say what was changed.

No game data is included. The games are SNK's, and so are the title screens in `docs/titles/`, which are screenshots.

## BSD 3-Clause

Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
   disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following
   disclaimer in the documentation and/or other materials provided with the distribution.
3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote products
   derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
