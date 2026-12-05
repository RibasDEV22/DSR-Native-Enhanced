# Dark Souls: Reforged Mobile (DSRM)

**Beyond the Remaster.**

Formerly DSR Native Enhanced, Reforged Mobile is an unofficial community project for Android, building on the native loader with optimized rendering, cinematic post-processing and custom multiplayer. Not affiliated with FromSoftware, Bandai Namco or Nintendo. No game files are distributed.

## Enhanced compatibility

> **Multiplayer and Runtime Diagnostics are supported only on Dark Souls Remastered for Nintendo Switch 1.0.0 (base ARM64 build). Other versions may not work or may exhibit failures.** This restriction is separate from general loader compatibility.

[Phase 3 technical documentation and exact Build ID](docs/phase3/README.md)

## Multiplayer Foundation

Open the Enhanced menu with Android Back and select **Multiplayer**. Choose a character from the local read-only save, then create a room or join a room from the live directory. Allies enter with the room password. A room can allow one invader to enter without it, subject to capacity. The roster reports when the WebRTC data channel with the host is connected. Active rooms stay open when you close the menu. Use **Leave room** or **Close room** to end the session.

Only the selected character name and level are shared with room members. Room difficulty is shown in the directory and roster as a session preference. The APK uses `wss://virginia-server.onrender.com/v1/lobby`. To build against another compatible WSS endpoint, pass `-PdsrLobbyUrl=wss://your-host/v1/lobby` to Gradle. Android uses a background WebRTC worker on demand and the native in-game menu for UI.

[Signaling protocol](https://github.com/RibasDEV22/DSRM-Server/blob/main/docs/protocol.md) · [Render and TURN configuration](https://github.com/RibasDEV22/DSRM-Server#render)

## Phase 3B — Native PlayerMimic (offline development milestone)

On 30 November 2026, the developer demonstrated a full-body native PlayerMimic on the Galaxy A56, with character equipment rendered and enemy targeting observed. This is an offline proof of concept on Switch 1.0.0, not a live multiplayer session. Remote movement, damage handling and P2P gameplay synchronization remain experimental or unimplemented.

[Watch the development footage on the project website](https://ribasdev22.github.io/Dark-Souls-Reforged-Mobile/#playermimic) · [Technical documentation](docs/phase3/README.md)

## Phase 2 — Communication

While in a multiplayer room, use **Chat** and **Voice** in the upper-left corner. Chat is also available in the Multiplayer tab. Voice is opt-in, uses noise suppression and switches off when the app leaves the foreground. Text and voice use the same channel and travel between the players' devices.

Under **Multiplayer → Chat settings**, the host and allies can switch automatically to co-op during invasions. Invaders can opt into the invader channel. Both options default to off, which keeps the player in world chat. Co-op players return to world chat after the invader leaves or their session expires.

## Enhanced performance controls

Open the in-game menu with Android Back and select Graphics. Presets save render scale, FXAA, shadows, anisotropy, pipeline compilation and presentation together. Restart the game to apply them. Xclipse A56 uses full internal scale, medium shadows, quality FXAA and mailbox presentation where supported. On Samsung Xclipse it also caps the FXAA/HUD composite at 720 lines. Individual adjustments appear as Custom.

The compact overlay shows FPS. Detailed adds a rolling frame-time graph, the average FPS of the slowest 1% of up to 240 frame intervals (after 100 samples), render-thread CPU time, measured Vulkan GPU time when available, process RSS, presentation resolution and battery level/temperature. Benchmark measures 30 seconds of gameplay, excluding pauses. Reopen Graphics in the same session for average FPS, 1% low and worst frame.

On Vulkan devices advertising a compatible 2×2 hardware shading rate, Adaptive output also lowers shading resolution for eligible opaque world geometry. HUD, depth-only, transparent and alpha-tested draws keep their full shading rate. Adaptive output reduces presentation resolution and bypasses FXAA/FSR and the high-resolution HUD after sustained GPU pressure. It restores them after a longer period of headroom. The game's internal 3D buffers use the render scale selected at launch. Thermal control caps gameplay at 45 FPS for moderate Android thermal status and 30 FPS for severe or higher, bounded by the user's cap. Low latency requests two swapchain images where supported and adjusts the audio buffer to observed underruns.

Performance V2 / Graphics: refresh-grid pacing only locks at compatible display/FPS ratios (45 FPS on a 120 Hz panel uses the ordinary deadline limiter); pipeline cache snapshots use the full device/driver UUID, validate headers, and retry failed writes. Adaptive output uses elapsed-time hysteresis (1.5 s under load, 6 s to recover); its minimum presentation scale is configurable. It does not resize the guest's 3D buffers at runtime. FSR exposes RCAS strength and FP16/FP32 shader choice. Optional thermal control uses Android 11+ thermal headroom forecasting at 15 s intervals while foregrounded; unsupported devices retain status-based control. Existing graphics presets and default FSR strength are unchanged. No multiplayer code is changed.

Performance V2 follow-up: the BC decoder packs full RGBA8 rows with ARM64 NEON, retaining scalar edge handling. Converted texture RAM cache evicts individual oldest levels rather than clearing all entries; background conversion is bounded per job and by queue depth; large scratch allocations are released. FSR skips the EASU pass at native size and skips RCAS at 0% strength when no color grading is selected. Standalone RCAS, optional color presets and independent bloom disable are available in Graphics (restart required). Shader precision remains a RelaxedPrecision hint for FP16; the driver can use FP32 internally. These effects depend on the existing FSR shader build and sharp-HUD path and are bypassed in adaptive low mode. Default color and bloom behavior remain unchanged. Host regression tests cover refresh-grid compatibility and BC1 edge copies.

For a recovery launch, create an empty `safe_boot.txt` beside `settings.txt` in the Reforged folder. This selects the system GPU driver, FIFO, synchronous pipelines and a 30 FPS cap for that launch. Remove the marker to resume your saved settings.


Runs the game's original ARM64 code (`exefs/main`) directly on an ARM64 Android device.


> [!IMPORTANT]
> **No game files are included for obvious reasons. You must obtain a legal copy of the Nintendo Switch version of Dark Souls: Remastered on your own, I cannot help you with this step.**

**NOTE: THE ASSISTANCE OF AI WAS HEAVILY USED DURING THIS PROJECT.**

## Status

> [!IMPORTANT]
> Mail GPU's not fully supported yet.

Early development. Expect visual bugs and minor performance issues. Base v1.0.0 and Update v1.0.3 are supported.

Tested with an AYN Thor, a OnePlus 6T, and MuMuPlayer using a 4:3 aspect ratio. Snapdragon chips should be fully supported along with Adreno 6xx, 7xx, and 8xx gpus.




## How does it run?

Tested areas have been the Undead Burg, Firelink Shrine, and the Undead Asylum. **>6GB of RAM Recommended** 

> [!IMPORTANT]
> Expect texture flickering and stuttering upon rendering in new areas. This will most likely happen the first time you load the game. Once loaded there should be no more glitching.

Runs at the Switch's default resolution of 720p. 

The game is very playable with a stable **60FPS** on a Snapdragon 8 Gen 2 or equivalent. Your mileage may vary with much older chips. Temps average around the **60c~** mark, and RAM usage is low.

I have yet to test later areas in the game so don't expect performance to be entirely perfect.

## Working features

- [x] Working cutscenes and in-game rendering
- [x] Full controller support
- [x] Working lighting
- [x] Fully working audio, including NPC voice lines and sound effects
- [x] Stable 60FPS (on my test device at least)
- [x] Mailbox frame presentation for lower input latency
- [x] On-screen touch controls
- [x] Experimental different aspect ratio support without stretching game image
- [x] User-selected game directory
- [x] Floating GUI (Hold - and + buttons for one full second) with various settings such as FPS cap, aspect ratio, frame presentation, etc..
- [x] Custom driver support
- [x] Render scale / Graphics options
- [x] Several language options
- [x] Optional FSR 1 Support

## Roadmap

- [ ] Higher quality audio patch
- [ ] Further performance optimizations
- [ ] Support for more phone gpus and chipsets, specifically Mali GPUs




## Logs

Every launch writes a log file to the phone's shared storage:

```
Download/Reforged/logs/dsr_YYYYMMDD_HHMMSS.txt
```

It contains device info, every runtime message, and (if the app crashes) a crash report with the
faulting address translated to `main+0x...` offsets (look these up in Ghidra with the ELF from
`tools/mkelf.py`), registers and a frame-pointer backtrace. Lines are written immediately, so the
file is complete even after a crash. The same output also goes to logcat (`adb logcat -s "DSR/*"`).






## Installing game files on the device
**Method 1**
> [!IMPORTANT]
> Requires your own prod.keys file.


Install the apk, launch it and give it permission to access files. Afterwards, select the game nsp/xci file along with its v1.0.3 update file (optional). The game will begin extracting the necessary files and place them inside "/Download/Reforged/game/", and then boot the game from inside this folder.





**Method 2**

> [!IMPORTANT]
> You must extract the games **romfs** and **exefs** files to play the game. Method 1 already does this for you but if you prefer to do it yourself you can use a program like Ryubing to extract the files.

Install the APK, launch it and give it permission to access files to create the necessary folders, then choose a directory to search for the game files. 

Inside your game folder must be the extracted **romfs** files, along with the folders **movww**, **movjp**, and **exefs**. You must create the **exefs** folder and place your extracted **exefs** files inside.

<img width="270" height="480" alt="Screenshot_20261110_204928_Top" src="https://github.com/user-attachments/assets/1f08d681-820d-40d6-a912-261bbbfcf294" />

Folder structure should look like this.



## Known issues


- [ ] Cutscenes can sometimes still appear glitched
- [ ] Cutscenes may appear stretched or odd while playing on a different aspect ratio.


## Issues

If you encounter any issues, please submit an issue on the repo and attach log files.



## Building

**GitHub Actions (no local tools needed)** — `.github/workflows/build.yml` builds the debug APK on pushes and pull requests. You can also start a build
from *Actions* → *Build* → *Run workflow*. Under *Artifacts*, download `Dark-Souls-Reforged-Mobile.apk` directly (no ZIP).

**Request an APK from Issues** — while signed in as the repository owner, open *Issues* → *New issue* →
*Gerar APK* and keep the `[APK] ` title prefix. This builds the APK from the default branch and replies
in the issue with the download link or a link to the failure logs.
Do not commit game files: the repo only contains source code, and `.gitignore` blocks game data.

**Android Studio** — open `android/` in Android Studio (with NDK + CMake installed) and run. Or from a shell
with the Android SDK configured: `cd android && gradle assembleDebug`.
Requirements: arm64-v8a device, Android 10 (API 29) or newer.

**Host tool** (Linux): builds the same loader and HLE layer for a dry run against the real game files:

```
cmake -S . -B build-host && cmake --build build-host -j
./build-host/dsr_dryrun /path/to/DarkSoulsR --list --verbose
```

On x86 it maps/relocates/binds and prints the import coverage report. On an arm64 Linux machine `--run` executes the game the same way the APK does (useful for debugging HLE without a phone).

### Guest save isolation (experimental)
The shared folder is now `Download/Reforged`. Existing `Download/DSRNative` installations are renamed on the same volume when possible. If both folders contain files, the old folder stays active to avoid overwriting saves. The `save/temporary/session-*` directories hold isolated client snapshots, never the host's save. The host uses the personal save normally. Clients must prepare a snapshot before joining; failed preparation blocks admission. After a guest visit, restart the game to load the original save. The guest filesystem stays isolated even if a return warp times out or the app closes. Selective import of character gains, losses, rewards and world flags is not yet implemented; session progress remains in the temporary copy. Test with disposable characters and retain backups. Do not delete an active session directory.
