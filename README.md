# Bad Apple Video Player for TI-83 CE Calculators

Custom video compression and playback experiment for running Bad Apple on a TI-83 Premium CE.

## Quick Start

### 1. Compress Your Video

```bash
# Install Python dependencies
pip install opencv-python numpy numba tqdm

python compressor.py bad_apple.mp4
```
Make sure you have the [Convibn](https://github.com/mateoconlechuga/convbin) installed in the current folder.


This creates:
- `compressed_video.bin` - The compressed video data
- `BA0.8xv`, `BA1.8xv`, `BA2.8xv`... - Calculator-ready files

### 2. Build the Calculator Program

Make sure you have the [CE C/C++ Toolchain](https://ce-programming.github.io/toolchain/) installed, then:

```bash
make
```

This creates `bin/BADAPPLE.8xp` - the calculator program.

### 3. Transfer to Calculator

Transfer these files to your calculator:
- `BADAPPLE.8xp` (the player program)
- All `BA*.8xv` files (the video data)
- CE libraries if not already installed (get from [tiny.cc/clibs](https://tiny.cc/clibs))

### 4. Play!

1. Run the `BADAPPLE` program on your calculator
