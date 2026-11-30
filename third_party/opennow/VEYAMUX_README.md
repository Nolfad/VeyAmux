# OpenNOW native streamer header

`opennow_streamer_ffi.h`: the C interface of OpenNOW's native GeForce NOW streamer (https://github.com/OpenCloudGaming/OpenNOW,
tag v1.0.6, commit f9f59c83fee5919725d3b57e1e556502853cce89, `native/opennow-streamer/crates/opennow-streamer-ffi/include`),
unchanged, MIT (`LICENSE`). `src/Gfn.cpp` loads the streamer of the GeForce NOW add-on (scripts/build-opennow-addon.sh) at run
time with dlopen and calls it through this header; nothing else of OpenNOW is part of VeyAmux.
