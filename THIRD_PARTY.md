# Third-party components

| Component | Where | License | Source |
|---|---|---|---|
| dr_mp3, dr_wav (David Reid) | `third_party/dr_mp3.h`, `third_party/dr_wav.h` | Public domain (Unlicense) or MIT-0 | https://github.com/mackron/dr_libs |
| sinfl (Micha Mettke) | `third_party/sinfl.h` | Public domain or MIT | https://github.com/vurtun/lib |
| SDL2 headers (Sam Lantinga) | `third_party/SDL2/` | zlib | https://github.com/libsdl-org/SDL |
| alsa-lib `libasound.so.2` (armhf binary) | `packaging/nextui/libs/` | LGPL-2.1-or-later | https://github.com/alsa-project/alsa-lib |
| libudev `libudev.so.1` (armhf binary) | `packaging/nextui/libs/` | LGPL-2.1-or-later | https://github.com/systemd/systemd |

The two armhf libraries are unmodified copies of the ones shipped by spruceOS for
BaseOS (`spruce/h700/lib32/`, commit 722e9cc6bd14a6977253acf98162e42eed0ceef7,
https://github.com/spruceUI/spruceOS). They are only used when the system has no
32-bit copy of its own. Their source code is available from the upstream projects
linked above; you may replace them with your own builds.

SDL2 zlib license:

    Copyright (C) 1997-2024 Sam Lantinga <slouken@libsdl.org>
    This software is provided 'as-is', without any express or implied warranty.
    In no event will the authors be held liable for any damages arising from the
    use of this software. Permission is granted to anyone to use this software for
    any purpose, including commercial applications, and to alter it and
    redistribute it freely, subject to the following restrictions:
    1. The origin of this software must not be misrepresented; you must not claim
       that you wrote the original software. If you use this software in a product,
       an acknowledgment in the product documentation would be appreciated but is
       not required.
    2. Altered source versions must be plainly marked as such, and must not be
       misrepresented as being the original software.
    3. This notice may not be removed or altered from any source distribution.

The menu artwork `packaging/nextui/media/LEGO Ninjago.png` is original artwork made
for this project (MIT, like the code). It contains no material from the game.
