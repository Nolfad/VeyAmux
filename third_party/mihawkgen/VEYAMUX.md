# MihawkGen in VeyAmux

The neural frame generation of PS5 MihawkGen by Mihawk (https://github.com/mihawk-99/PS5_MihawkGen, commit
c57232a9f16bcb6df5fe07c9bb631518f2b1cc0e), GPL-3.0-or-later (`LICENSE.md`): `include/`, `src/`, the compute shaders'
sources in `shaders/` and the trained network `models/network.fgw` (432,308 parameters, train/export.py's format).
The SPIR-V headers in `src/shaders/` were compiled from `shaders/` with `compile-shaders.sh` (glslangValidator,
Vulkan 1.3).

Changes for VeyAmux (marked "VeyAmux" in the files):
- `FG_INPUT_LAYOUT`: the layout the sampled input frames are in (VeyAmux keeps its images in GENERAL).
- `fg_frame_pair::field_only` and `fg_context_neural_field()` / `fg_neural_field()`: run the network without its last
  pass and read its flow and mask, which VeyAmux's own interpolation uses as candidates.
