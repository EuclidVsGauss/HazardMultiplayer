// Force-included into every engine translation unit of the multiplayer builds.
// Win32 constants the decompiled file-handling code uses that the win2sdl shim does not define.
#pragma once
#ifndef FILE_ATTRIBUTE_READONLY
#define FILE_ATTRIBUTE_READONLY 0x1
#endif
#ifndef FILE_FLAG_DELETE_ON_CLOSE
#define FILE_FLAG_DELETE_ON_CLOSE 0x04000000
#endif
#ifndef DELETE
#define DELETE 0x00010000L
#endif
