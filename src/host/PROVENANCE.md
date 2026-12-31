# Where this comes from

- `link.c`, `link.h`: Gradius IV's (`gradius4-pinedra/src/host/`), with this core's tag and memory map, and `LINE` and `VBLANK`.
- `send.c`, `send.h`: written here.
- `tv.c`, `tv.h`: Gradius IV's, unchanged. They are the Pinedra SDK's `driver/src/tv.c` without its FreeSync, HDR and screen modes, and ask
  nothing while the packet's slot is in use.
