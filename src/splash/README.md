# The start animation

Pinedra's logo in motion, as the Pinedra driver plays it before a game's first frame.

- `splash.c`, `splash_mesh.h`, `hud_font.h`: unchanged copies from the Pinedra SDK 0.5.89, `driver/src/`. Do not edit them here: copy newer ones.
  The logo's terms are in Pinedra Collection's `assets/branding/BRAND.md`: official builds, and one's own for testing and contributing.
- `GL/gl.h`, `gl.c`: the part of OpenGL that `splash.c` calls, drawn by the CPU. This core has no OpenGL.
- `play.c`: the versions in the corner (the core's, its clock, and this program's from `src/port/version.h`), when it plays, and the way to the screen: two tilemaps of the core, shown in turn, with their tiles in the link's data area. The picture is 512 x 448 at 4:3,
  so the scene is laid out 597 wide.
