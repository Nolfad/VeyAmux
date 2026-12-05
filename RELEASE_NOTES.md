## NVIDIA fork

- Synced upstream VeyAmux 2.5.1 and subsequent upstream changes, including VeyAmux/MihawkGen frame generation.
- Retains NVIDIA DLSS Super Resolution and NVIDIA VFG, including existing preferences and update channel.
- Separates the new AFMF mode from the existing NVIDIA VFG mode so saved selections are not silently changed.
- Scheduled synchronization follows stable upstream releases; genuine overlapping edits remain review gates,
  with duplicate alerts suppressed only for the same unresolved commit pair.

## VeyAmux-V.2.5.1

### Cleaner frame generation

- **VeyAmux + MihawkGen is now the default.** Under *Frame generation* → *VeyAmux* → *In-between frames* you can now
  choose between *VeyAmux* (its own motion search, the lightest), *VeyAmux + MihawkGen* (MihawkGen's small neural
  network runs beside it, and its picture is mixed in where its motion fits better) and *MihawkGen* alone. VeyAmux +
  MihawkGen gives the least noise on fine detail and costs about 1.5 ms more per generated frame at 4K (about 4.3 ms
  in all on a Radeon RX 9070 XT). Both run on any Vulkan graphics card. If your graphics card is short of time,
  choose *VeyAmux*.
- **No more specks with *Lock the HUD*.** The HUD lock kept every single pixel that had not changed between two real
  frames. When the camera moves fast over fine patterns (wallpaper, leaves, fences), many pixels match by chance, and
  keeping them showed as dark or bright specks. Now a pixel must stand still for several frames in a row before it
  counts as HUD. On the clip where the specks showed, they dropped by 60 to 90 %. Text and gauges still lock (it takes
  a fraction of a second), and the in-between frames are as sharp or sharper than in 2.5.

Everything new in 2.5 (VeyAmux's own frame generation replacing FSR 3.1.6 frame generation, 2× to 4×) is in the
[2.5 release notes](https://github.com/8BiTw0LF/VeyAmux/releases/tag/VeyAmux-V.2.5).

### Download
Already on 1.6 or newer? VeyAmux offers the update by itself (on the start screen and under *System*). Otherwise,
download `VeyAmux-x86_64.AppImage` below, make it executable (`chmod +x`) and run it. The AppImage in this fork keeps its own NVIDIA settings and update channel.

VeyAmux includes no emulators, BIOS files or games: the emulators are your RetroArch's or libretro's own builds, under
their own licences. Lossless Scaling frame generation still needs your own copy of Lossless Scaling (Steam) and
lsfg-vk. FSR 4 is AMD's (MIT); the add-on is an unofficial build and not from AMD. MihawkGen is by Mihawk (GPL-3.0-or-later). VeyAmux's frame generation uses
AMD FidelityFX optical flow (MIT); it is not made or endorsed by AMD. The GeForce NOW add-on is built from OpenNOW's
sources, and ungoogled-chromium is its own project's official build: neither is part of the AppImage. Widevine is
never included. GeForce NOW is NVIDIA's, Xbox Cloud Gaming is Microsoft's, Remote Play is Sony's, and Netflix, Prime
Video, Disney+ and HBO Max belong to their companies; VeyAmux is not made or endorsed by any of them.
