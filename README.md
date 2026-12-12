# mvcqwerty.exe

C++ Win32 GDI graphics and 8kHz Bytebeat synthesizer experiment with 19 visual/audio segments.

## Overview

`mvcqwerty.exe` is an experimental Windows C++ project combining Win32 GDI screen effects with real-time 8kHz Bytebeat audio synthesis across 19 sequential segments, with a hold-`ESC` (1s) exit mechanism.

## Features

- **19 Visual Segments:** Sequential Win32 GDI visual effects, wave bands, and cursor effects.
- **8kHz Bytebeat Audio:** Real-time `waveOut` audio thread switching Bytebeat formulas per segment.
- **Quick Exit:** Hold `ESC` for 1 second to stop playback and refresh the screen.

## Build (Windows)

### Using MSVC (`cl.exe`)
```cmd
cl /O2 /EHsc main.cpp /Fe:mvcqwerty.exe /link winmm.lib gdi32.lib user32.lib
