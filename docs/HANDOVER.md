# Dynasty Warriors: Gundam 3 recomp: handover notes

Short name: **DWG3** (switches `DWG3_*`, `dwg3.ini`, `dwg3.log`, `DWG3Recomp.exe`,
`DWG3Launcher.exe`, `DWG3Setup.exe`, `GAME_DWG3` in `runtime/src/game.h`).

## Where it came from

Set up from the Fracture recomp (0.0.6), then on 21 Dec 2026 moved onto **Lost Planet 2 0.2.1**
(the newest recomp; always build off the latest one): runtime, launcher (menu_ui.h, drawn like the
F1 menu), Setup, tools, CMake, CI and both patches. LP2's names were renamed to DWG3. LP2's own hooks
(lp2_fov / lp2_fps / lp2_cheats / lp2_mouselook / prompts, the Cheats section, native mouse look)
stay behind `GAME_LP2`, which is 0 here; `GAME_DWG3` is 1. LP2's XenonRecomp patch already has every
vector instruction this game needs. DWG3's own additions: `runtime/src/dwg3_fov.cpp` (field of view,
59 = the game's own), `DWG3_PROJSCAN=<s>` (projection finder without a keyboard), fast memory
tracking always off, plain button names in keybinds.h until the game's actions are confirmed.

## Status

- [x] Phase 1: repo set up, CI.
- [x] Phase 2: disc read, `default.xex` unpacked (see "The disc" below).
- [x] Phase 3: helpers, jump tables, recompile: 0 warnings, 0 errors, 0 debug traps; all
  97 generated files pass a clang syntax check.
- [x] Phase 4-6: boots, graphics, audio, input, saves, launcher, F1 menu, FOV, 30 / 40 / 60 FPS at the
  right speed (dwg3_fps.cpp), button prompts, cheats, "Device" / "Online" text (dwg3_text.cpp).
  Cheats are per player: god mode, infinite SP, infinite boost; addresses in dwg3_cheats.cpp.
- [x] Phase 7: 0.1.0 is the first release.
- [ ] Not checked yet: big fights at 30 / 40 FPS, handheld performance, long split-screen missions, a full playthrough.

## The disc

- Dynasty Warriors - Gundam 3 (World) (En,Fr,De,Es,It), title ID **4E4D0834**, XEX version 3.
  XDVDFS partition at 0xFD90000: 34 files, 5.84 GB. Top level: `default.xex`, `Res/Movie/*.wmv`
  (26 FMVs), `Data/LINKDATA.ANS/BNS/CNS` (the game's packed data), `nxeart`, `AvatarAssetPack`,
  `$SystemUpdate`. No `resources` folder: prepare_game.py now checks for `Res` and `Data`.
- Image 0xAE0000 bytes at 0x82000000, entry 0x82419308. `.text` 0x82100000-0x825E3D0C,
  `.pdata` 0x820DDA00. Has a `.XBMOVIE` section: the WMV player is linked into the game, so the
  FMVs are decoded by recompiled game code on the CPU (the 16-bit SIMD below).
- Imports: 228 functions, 13 variables. Not yet in the runtime (25): XamShowKeyboardUI,
  XamContentSetThumbnail, XamContentGetCreator, XamUserGetDeviceContext, XMsgCancelIORequest,
  NetDll_WSASetLastError, NetDll_getpeername, XNetLogonGetTitleID, NetDll_XNetXnAddrToMachineId,
  NetDll_XNetInAddrToXnAddr, KeInitializeDpc, KeSetCurrentProcessType, NtDeviceIoControlFile,
  IoRemoveShareAccess, IoSetShareAccess, IoCheckShareAccess, NtWriteFileGather, IoCompleteRequest,
  IoDeleteDevice, IoCreateDevice, IoInvalidDeviceRequest, XexLoadImage, XexUnloadImage,
  StfsCreateDevice, StfsControlDevice.

## Recompile notes

- Helpers: savegprlr 0x82474920 / restgprlr 0x82474970, savefpr 0x82475250 / restfpr
  0x8247529C, savevmx_14 0x82476280 / restvmx_14 0x82476518, savevmx_64 0x82476314 /
  restvmx_64 0x824765AC. setjmp 0x8258D280 (no direct callers), longjmp 0x8258CF60 (3 callers).
- Switch tables: XenonAnalyse finds **none** (this compiler puts `lis/slwi/addi` in another
  order and `nop`s inside the sequence), so all 112 come from `tools/find_jump_tables.py`.
  find_inline_tables.py finds none. The other 451 `bctr`s were checked: virtual calls and
  dispatch through function-pointer tables (e.g. a script interpreter around 0x82177xxx).
- 97 functions widened by fix_switch_bounds.py (two passes). The fixer needs at least one
  line inside `functions = [ ]`, so the list keeps a comment line.
- XenonRecomp patch: added vslh, vsrh, vsrah, vrlh, vsrab, vspltish, vmaxsh, vminsh,
  vaddsbs, vavguh, vcmpgtsh(.), vcmpequh(.), the record form of vcmpgtuh, vpkshss(128),
  vpkswus(128), vpkuhus(128), ldux, cror, crorc (about 4,600 sites, mostly the WMV decoder
  at 0x8253xxxx-0x825Cxxxx).
- Fallthrough fix: 16 functions fall through into the next one (listed in the recompile log).

## Runtime notes

- Two updates in one drawn frame (30 / 40 FPS, dwg3_fps.cpp) must wait for the animation worker
  (sub_82121D90): sub_8216EE90 refuses a scene whose +116 isn't 0, and the game doesn't check.
  Test switches: `DWG3_SLOW_ANIM=<ms>`, `DWG3_NO_ANIM_WAIT=1`.
- Mission maps: LINKDATA.BNS entries 4052-4068 (G1TG, one 512x512 DXT5 each, untiled). Redrawn by
  dwg3_hdmap.h / .cpp; the icons are on the 512x256 8888 sheet with hash 55DBEF97FB686BA7.

- Voices: English and Japanese are both on the disc (LINKDATA.ANS entries 44-47) and in 23 of the 26 movies. The
  game's own option is the byte 0x8267785A (1 = Japanese), read for every line; dwg3_voices.cpp writes it.
- Menu colours by faction: runtime/src/factions.h maps every colour the launcher (theme.h Look / Brush, menu_ui.h C)
  and the F1 menu (the vertices, at the end of OnDraw) draw. New menu colours need nothing extra.
- Split screen (split_screen, off by default): input.cpp SplitPads gives the game a second controller. The game's
  own table 0x829D83F4 (a word per player, a bit per controller; 15 = title screen) says who has which; Start on
  the second one in the mission menu brings player 2 in (sub_82411178). Player 2 needs no profile.

## Pictures

- `launcher/game.ico` (game, launcher and Setup), `launcher/launcher_banner.png` (launcher background)
  and `launcher/splash.jpg` (shown as the game starts) are the user's own AI-generated pictures, not
  taken from the game. In git since 0.1.0, at the user's request. A local `launcher/launcher.ico` replaces the icon.
