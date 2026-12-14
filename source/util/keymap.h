// SPDX-License-Identifier: MIT
//
// USB keyboard keys (HID usage codes) to text, for typing straight into the
// message box. The console reports which keys are down, not characters, so
// the layout lives here: US English. Platform-free.
#pragma once

namespace keymap {

// The character a key types on a US keyboard, or 0 for keys that don't type
// (arrows, Enter, F-keys...). Caps Lock only affects letters.
char usChar(int key, bool shift, bool caps_lock);

}  // namespace keymap
