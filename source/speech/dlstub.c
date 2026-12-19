// SPDX-License-Identifier: MIT
//
// ggml's backend registry frees dynamically loaded backends with dlclose.
// OunceCord links every backend statically, so nothing is ever loaded and
// the handle is always null; static libounce has no dlclose, so this stands
// in (weak: a real one wins if it is ever linked).
__attribute__((weak)) int dlclose(void *handle)
{
    (void)handle;
    return 0;
}
