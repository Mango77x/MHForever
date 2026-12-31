# PS2Recomp (vendored)

- Upstream: https://github.com/ran-j/PS2Recomp
- Commit: `a25c97a4284aab547cbf6f50758238c8cf4ac827` (2026-12-11)
- License: GPL-3.0 (see `LICENSE`)

Vendored parts: `ps2xRuntime` as `runtime/` and `ps2xIOP` as `iop/`.
Not vendored: the analyzer, the recompiler, the studio, the tests, and the Android and Vita ports. Dos' code is made with the
recompiler of this same commit, unchanged (docs/22-mhdos.md, section 5).

Local changes:
- `CMakeLists.txt` rewritten to build as a subproject of MHForever, without raylib, ImGui or FFmpeg.
- The window, the controller and the sound are the host's (`platforms/ps2`): the runtime is given a renderer and a
  controller state, and gives pictures and samples. Upstream's raylib code is gone.
- A new GS renderer on OpenGL 3.3 and OpenGL ES 3.0 (`runtime/src/gs/gs_gl_renderer.cpp`), at multiples of the console's resolution, which can
  keep 2D in shape on a wider picture and make pictures between two of the game's (`gs_frame_blend.*`, `gs_gl_between.inl`).
- VU1 programs may be translated ahead of time; the interpreter runs the others.
- The disc is read from the player's image (`runtime/src/ps2_disc_image.cpp`), without extracting it.
- Functions whose code a mod changed go to an interpreter of ours (`runtime/include/runtime/ps2_changed_code.h`).
- Pausing, a hook on every frame, and fixes to the scheduler, the IOP, the IPU, VIF1 and the memory card found while
  bringing up Dos.
- `PS2X_*` environment variables are for development only.
