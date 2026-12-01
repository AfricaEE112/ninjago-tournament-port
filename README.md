# LEGO Ninjago: Tournament — Linux handheld port

A loader that runs the original **Android** version of *LEGO Ninjago: Tournament*
(TT Games, 2015) natively on ARM Linux handhelds, without Android and without emulation.
It loads the game's own `libLEGO_M1.so` from your APK and plays the part of the
Java/Android side: OpenGL ES, OpenSL ES audio, touch input, files and the OBB.

> **No game files are included.** You need your own legally obtained copy of the
> game (APK + OBB). This project is not affiliated with, endorsed by or connected to
> the LEGO Group, Warner Bros. Games or TT Games. LEGO and NINJAGO are trademarks of
> the LEGO Group.

**Українською — нижче.**

## Status

| | |
|---|---|
| Tested on | Anbernic **RG SP** (H700, Mali-G31), **NextUI** (H700 fork) on **BaseOS 1.4.0** |
| Game version | APK v1.05.2.970, OBB `main.1057.com.lego.ninjago.toe.obb` (ATC texture build) |
| Performance | ~60 fps, ~260 MB RAM in levels |
| Works | menus, story screens, the Dojo tutorial and combat, music & sound, saves, lid/power-button sleep |
| Not yet | in-game videos are skipped; menus are driven with an on-screen cursor |

Other H700 devices running NextUI on BaseOS should work too but have not been tested.
A PortMaster launcher is included but is **experimental and untested**.

## Installation (NextUI on H700)

1. Download `LEGO-Ninjago-Tournament-NextUI-h700.zip` from
   [Releases](../../releases) and extract it to the **root** of your NextUI SD card.
   You get `Tools/h700/LEGO Ninjago.pak/`.
2. Copy into that folder, from your own copy of the game:
   - the **APK** (any name ending in `.apk`) — the loader extracts
     `lib/armeabi-v7a/libLEGO_M1.so` from it on first start;
   - the **OBB** `main.1057.com.lego.ninjago.toe.obb` (~930 MB, found on Android in
     `Android/obb/com.lego.ninjago.toe/`). Copy it as one file, unmodified.
3. On the device open **Tools → LEGO Ninjago**. The first start takes up to a minute.

If anything goes wrong, look at `Tools/h700/LEGO Ninjago.pak/log.txt`.

## Controls

The game was designed for a touch screen. In-game movement uses the engine's own
(left-over console) gamepad support; actions press the on-screen buttons; menus are
touch-only, so they are operated with a cursor.

**Cursor mode** (menus, active at start)

| Button | Action |
|---|---|
| D-pad | move the cursor (hold to accelerate) |
| A | touch at the cursor |
| B or Select | switch to game mode |

**Game mode**

| Button | Action |
|---|---|
| D-pad | move |
| A | sword attack |
| B | jump |
| X | block |
| Y | punch / special |
| R or R2 | dodge (towards the D-pad direction) |
| L | the button next to the on-screen stick |
| L2 | character portrait |
| Start | pause (then Select for the cursor) |
| Select | switch to cursor mode |

**Always:** Menu (or Select+Start) quits · Select+B is Android "back" ·
closing the lid or pressing power puts the device to sleep.

## Settings — `ninjago.cfg`

| Key | Meaning |
|---|---|
| `movement = native \| touch` | D-pad drives the engine's gamepad (default) or the on-screen stick |
| `bind_<button> = hold X Y` | press-and-hold a screen point (fractions 0..1) |
| `bind_<button> = swipe X1 Y1 X2 Y2 MS` | quick swipe |
| `bind_<button> = dodge [MS]` | swipe towards the held direction |
| `bind_<button> = none` | unbind |
| `texture_mode = 0 \| 1 \| 2` | ATC conversion: RGB565+RGBA8 / RGB565+RGBA4444 / all RGBA8 |
| `start_in_cursor_mode = 0 \| 1` | start in cursor or game mode |
| `fps_cap = N` | frame limiter (0 = vsync only) |
| `log_jni`, `log_files` | extra logging |

Buttons: `a b x y leftshoulder rightshoulder start leftstick(=L2) rightstick(=R2)`.

## How it works

- `src/so_loader.c` — minimal ELF32 loader (ARM and x86) with relocation and import
  resolution; can patch game functions.
- `src/bionic.c` — Android libc (bionic) compatibility on top of glibc: 4-byte
  `pthread_mutex_t`/`pthread_cond_t`/`sem_t`, bionic `FILE` layout (`fp->_file`),
  ctype tables, `stat64` layout, soft-float wrappers for math functions.
- `src/jni.c` — a tiny fake JVM/JNIEnv answering the calls the game makes.
- `src/gl.c`, `src/atc.c` — passes GLES2/EGL to the system driver; decodes the
  Adreno-only **ATC** textures of this build, which Mali GPUs cannot sample.
- `src/sles.c` — OpenSL ES (buffer queues + MP3/WAV streams from file descriptors)
  implemented on SDL2 audio.
- `src/main.c` — does what the Java activity did (paths, OBB index, init order,
  render loop), input (evdev, touch emulation, the engine's pad device), sleep.

The game library is `armeabi-v7a` (soft-float calls); the loader is an armhf binary,
so every float-passing boundary is marked `pcs("aapcs")`.

## Building

Requirements: `make`, Python 3 and `pip install ziglang` (zig is used as the armhf
cross compiler targeting glibc 2.28).

```sh
make arm        # build/arm/ninjago
make package    # dist/LEGO-Ninjago-Tournament-NextUI-h700.zip
```

For development on a PC: `make x86` builds an i386 loader that runs the x86 library
from the same APK (`lib/x86/libLEGO_M1.so`, needs i386 SDL2/Mesa), and `make armtest`
builds an ARM binary with a fake SDL/GL for `qemu-arm`. Useful environment variables:
`NINJAGO_WINDOWED`, `NINJAGO_FRAMES`, `NINJAGO_SHOT_EVERY`, `NINJAGO_SCRIPT`
(scripted input, e.g. `"4300 tap 360 430; 7600 pad 14 1"`), `NINJAGO_AUDIO_DUMP`.

GitHub Actions builds the package on every push. To publish a release, bump `VERSION`
(optionally add `release-notes/v<version>.md`) and push to `main`: the workflow creates the
`v<version>` tag and release with the zip attached.

## Credits

Loader by AfricaEE112. Third-party components and their licenses: see
[THIRD_PARTY.md](THIRD_PARTY.md). Thanks to the NextUI, BaseOS, spruceOS and
PortMaster communities, whose work documented how these devices behave.

---

## Українською

Завантажувач, який запускає оригінальну **Android-версію** *LEGO Ninjago: Tournament*
на портативних консолях з Linux, без Android і без емуляції.

> **Файлів гри тут немає.** Потрібна власна ліцензійна копія (APK + OBB). Проєкт не
> пов'язаний з LEGO Group, Warner Bros. Games чи TT Games.

**Встановлення (NextUI на H700):**
1. Завантажте `LEGO-Ninjago-Tournament-NextUI-h700.zip` з [Releases](../../releases)
   і розпакуйте в **корінь** карти з NextUI — з'явиться `Tools/h700/LEGO Ninjago.pak/`.
2. Покладіть у цю папку свій **APK** гри та **OBB**
   `main.1057.com.lego.ninjago.toe.obb` (~930 МБ) — цілим файлом.
3. На консолі відкрийте **Tools → LEGO Ninjago**. Перший запуск — до хвилини.

**Керування:** при запуску ввімкнено курсор для меню (хрестовина — курсор, A —
натиснути, B або Select — режим гри). У грі: хрестовина — рух, A — меч, B — стрибок,
X — блок, Y — удар, R/R2 — ухилення, Start — пауза, Select — курсор, Menu — вихід.
Закрита кришка або кнопка живлення — сон.

Перевірено на Anbernic RG SP з NextUI (H700) на BaseOS 1.4.0, версія гри
1.05.2.970. Якщо щось не працює — додайте `log.txt` до issue.
