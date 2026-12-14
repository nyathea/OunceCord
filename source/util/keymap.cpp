// SPDX-License-Identifier: MIT
#include "util/keymap.h"

namespace keymap {

char usChar(int key, bool shift, bool caps_lock)
{
    // Letters: usage 4 (A) to 29 (Z).
    if (key >= 4 && key <= 29) {
        bool upper = shift != caps_lock;
        return (char)((upper ? 'A' : 'a') + (key - 4));
    }
    // The number row: 30 (1) to 39 (0).
    if (key >= 30 && key <= 39) {
        static const char plain[] = "1234567890";
        static const char shifted[] = "!@#$%^&*()";
        return (shift ? shifted : plain)[key - 30];
    }
    // The keypad's digits: 89 (1) to 98 (0).
    if (key >= 89 && key <= 98)
        return "1234567890"[key - 89];
    switch (key) {
    case 44: return ' ';                     // Space
    case 45: return shift ? '_' : '-';
    case 46: return shift ? '+' : '=';
    case 47: return shift ? '{' : '[';
    case 48: return shift ? '}' : ']';
    case 49: return shift ? '|' : '\\';      // US backslash
    case 51: return shift ? ':' : ';';
    case 52: return shift ? '"' : '\'';
    case 53: return shift ? '~' : '`';
    case 54: return shift ? '<' : ',';
    case 55: return shift ? '>' : '.';
    case 56: return shift ? '?' : '/';
    case 84: return '/';                     // keypad
    case 85: return '*';
    case 86: return '-';
    case 87: return '+';
    case 99: return '.';
    case 103: return '=';
    default: return 0;
    }
}

}  // namespace keymap
