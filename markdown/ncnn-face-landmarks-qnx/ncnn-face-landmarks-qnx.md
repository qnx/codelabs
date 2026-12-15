id: ncnn-face-landmarks-qnx
title: Run a MediaPipe Face Landmark Model on QNX 8.0 with ncnn
summary: Convert Google's MediaPipe face landmark model to ncnn, build ncnn for QNX with the SDP, and find 478 face landmarks from a small C++ program on QNX OS 8.0. Then prove the result matches the PC, and measure what makes it fast.
categories: AI & ML, Porting & Open Source
tags: intermediate
platforms: VMware, Windows
published: 2026-12-15
featured: false
status: published
authors: Nirvik Patel
feedback_link: https://github.com/qnx/codelabs/issues

# Run a MediaPipe Face Landmark Model on QNX 8.0 with ncnn

## Overview
Duration: 3:00

Google's MediaPipe Face Landmarker finds 478 points on a face: the outline, eyebrows, eyes, nose, lips and both irises. Driver-monitoring systems use points like these to tell whether the driver's eyes are on the road, or closed. Google ships the model as a TFLite file for phones and PCs.

In this codelab you run that model natively on QNX OS 8.0, from C++, with [ncnn](https://github.com/Tencent/ncnn). ncnn is Tencent's open-source inference library for small devices. It is plain C++ with no other dependencies, so it builds with the QNX SDP's compiler as it is.

![The three stages of this codelab: on the PC the TFLite model becomes ONNX and then ncnn, each step checked; with the QNX SDP, ncnn and the C++ program are cross-compiled; on QNX the program finds 478 landmarks, and the result is compared with the PC](overview.png)

You will:

1. Convert Google's TFLite model to ONNX, then to ncnn, and fix the three layers the converter skips.
2. Check every step against a reference runtime, so you always know the model is still right.
3. Build ncnn for QNX with CMake and the SDP's `qcc`.
4. Read a short C++ program (under 200 lines) that loads the model and finds the landmarks.
5. Run it on a QNX 8.0 VM, and confirm that QNX gives the same answer as the PC to about 0.0001 pixels.
6. Measure the speed, and find out which ncnn options make a difference on x86_64 and which do nothing.

### Why ncnn?

When we checked the QNX package repositories on 2 December 2026, there was no ready-made way to run this model from C++:

- the `onnxruntime` 1.24.4 package in the 8.0.5 extra repository needed libraries that were in none of the 8.0.5 or 8.0.6 repositories (Abseil, RE2, FlatBuffers, ICU and libiconv), and it was linked against `libc++.so.1`, while the QNX 8.0 image has `libc++.so.2`;
- the `ncnn-libs` package needed Vulkan and glslang, which were missing too.

Building ncnn from source avoids all of that. The result is one static library, `libncnn.a`, that you link into your program. Nothing extra goes onto the target.

### What you'll learn

- How to convert a MediaPipe TFLite model to ncnn, and how to check each conversion with numbers instead of by eye
- How to fix a layer that the converter leaves out, by editing the model's `.param` file
- How to cross-compile a CMake project for QNX, and the one pitfall that silently gives you a 32-bit build
- How ncnn expects image data in memory, and how to feed it from C++
- What makes ncnn faster or slower on QNX x86_64

### What you'll need

- **QNX SDP 8.0** on a Windows 11 or Linux PC. A free [QNX Everywhere](https://qnx.software/en/developers/get-started/qnx-everywhere) licence is enough.
- **A QNX OS 8.0 x86_64 target** that you can reach with `ssh` as `root` using a key, for example a VM made with `mkqnximage`. We used VMware Workstation Pro on Windows 11, with 2 vCPUs and 4 GB.
- **Python 3.11, 3.12 or 3.13** and **Git** on the PC.
- About **2.5 GB of disk space**. Most of it is TensorFlow, which the TFLite-to-ONNX converter needs.

> aside positive
>
> **How this codelab was tested:** a Windows 11 24H2 laptop (Dell Latitude 3480, Intel Core i5-7200U, 4 logical CPUs) with Python 3.12.10, Windows PowerShell 5.1 and QNX SDP 8.0 (`qcc` 12.2.0), and QNX OS 8.0.0 x86_64 in VMware Workstation Pro with 2 vCPUs and 4 GB. The PC-side Python steps were also run on Linux x86_64 with Python 3.11. Every output block below is copied from these runs.


## Set up your PC
Duration: 6:00

### Get the codelab files

The files are in the [Lifeline](https://github.com/nirvikpatel/lifeline-qnx) repository, on the `codelab-ncnn` branch, in `codelab/ncnn-face-landmarks`. These commands download only that folder. They are the same in PowerShell and bash:

```bash
git clone --depth 1 --filter=blob:none --sparse --branch codelab-ncnn https://github.com/nirvikpatel/lifeline-qnx.git qnx-ncnn
cd qnx-ncnn
git sparse-checkout set codelab/ncnn-face-landmarks
cd codelab/ncnn-face-landmarks
```

> aside negative
>
> On Windows, clone into a short path **without spaces**, such as `C:\qnx-ncnn`. `qcc` cannot compile files whose path contains a space, and some of TensorFlow's file names are long enough to hit the 260-character path limit in deep folders.

| File | What it does |
|---|---|
| `get_files.py` | Downloads the model, a test photo and the pnnx converter, and checks each SHA-256 |
| `make_input.py` | Cuts the 256 × 256 face crop the model needs |
| `convert.py` | Converts the model step by step, and checks each step |
| `ncnn-options.cmake`, `ncnn-layers.cmake` | How to build ncnn for QNX |
| `qnx-x86_64.cmake`, `qnx-post-project.cmake` | The CMake toolchain file for QNX x86_64 |
| `face_landmarks.cpp`, `CMakeLists.txt` | The C++ program that runs on QNX |
| `compare.py` | Checks the QNX result against the PC, and draws the landmarks |
| `sdp-env.ps1`, `run_all.ps1` | Windows only: load the SDP in PowerShell, and run every step of this codelab in one go |

### Install the Python tools

Create a virtual environment in the codelab folder and install the pinned tools into it.

**Windows (PowerShell):**

```powershell
py -3.12 -m venv .venv
.\.venv\Scripts\Activate.ps1
python -m pip install -r requirements.txt
```

**Linux (bash):**

```bash
python3 -m venv .venv
source .venv/bin/activate
python -m pip install -r requirements.txt
```

This installs fixed versions of tf2onnx and TensorFlow, Google's TFLite runtime (LiteRT), onnxruntime, ncnn's Python package, and CMake and Ninja. The virtual environment takes about 2 GB.

> aside positive
>
> If PowerShell refuses to run `Activate.ps1` ("running scripts is disabled on this system"), allow local scripts for your user once with `Set-ExecutionPolicy -Scope CurrentUser RemoteSigned`, then open a new window.

### Load the QNX SDP environment

The SDP's environment script sets `QNX_HOST` and `QNX_TARGET` and puts `qcc` on the `PATH`.

**Windows (PowerShell):** PowerShell cannot keep the variables that a `.bat` file sets, so `sdp-env.ps1` runs `qnxsdp-env.bat` for you and copies them. Add `-Sdp &lt;folder&gt;` if your SDP is not in `%USERPROFILE%\qnx800`.

```powershell
. .\sdp-env.ps1
```

**Linux (bash):**

```bash
source ~/qnx800/qnxsdp-env.sh
```

### Check that you can reach the target

```bash
ssh root@<qnx-ip> uname -a
```

```text
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

> aside negative
>
> On Windows, if `ssh` or `scp` stops with `Corrupted MAC on input`, add `-o Ciphers=aes128-ctr -o MACs=hmac-sha2-256` to every `ssh` and `scp` command in this codelab.


## Get the model and a test photo
Duration: 4:00

```bash
python get_files.py
```

```text
downloading https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task
  face_landmarker.task             3,758,596 bytes  SHA-256 OK
the bundle contains: face_detector.tflite, face_landmarks_detector.tflite, geometry_pipeline_metadata_landmarks.binarypb, face_blendshapes.tflite
  face_landmarks_detector.tflite   2,553,590 bytes  SHA-256 OK
downloading https://upload.wikimedia.org/wikipedia/commons/a/a7/Kimiya_Yui_NASA_official_portrait.jpg
  photo.jpg                        3,778,208 bytes  SHA-256 OK
downloading https://github.com/pnnx/pnnx/releases/download/20261020/pnnx-20261020-windows.zip
  pnnx-20261020-windows.zip        18,244,293 bytes  SHA-256 OK
  unpacked work\pnnx\pnnx.exe
done: next, python make_input.py
```

On Linux the last download is `pnnx-20261020-linux.zip` (29,228,181 bytes), unpacked to `work/pnnx/pnnx`.

The script downloads three things into `work/` and checks the SHA-256 of each, so you get exactly the files this codelab was tested with:

- **`face_landmarker.task`**, Google's official MediaPipe Face Landmarker bundle. A `.task` file is a zip archive. It contains four models; this codelab uses `face_landmarks_detector.tflite`.
- **`photo.jpg`**, the official NASA portrait of JAXA astronaut Kimiya Yui. NASA photos are in the public domain.
- **pnnx**, ncnn's model converter, as the standalone 20261020 executable. Its pip package would pull in PyTorch, which this codelab does not need.

### Make the face crop

The landmark model does not search the whole photo. It expects a square crop around one face, 256 × 256 pixels. In a full MediaPipe pipeline a face detector finds that square first; here, `make_input.py` cuts a fixed square that fits the test photo.

```bash
python make_input.py
```

```text
photo 5412 x 7216, crop box 1211,981 side 3049 -> 256 x 256
wrote work/crop.png and work/input.bin (786,432 bytes)
```

Open `work/crop.png` to see the crop: the face is in the middle of the square, from the hair down to the collar.

`input.bin` is the exact input the model expects, as raw bytes: 256 × 256 pixels, three `float32` values per pixel (R, G, B, scaled from 0–255 to 0–1), stored row by row. That layout is called **NHWC**: batch, height, width, channels. It is 256 × 256 × 3 × 4 = 786,432 bytes. The QNX program reads this same file, so the PC and QNX get exactly the same input.

> aside positive
>
> To try your own photo, pass the square around the face: `python make_input.py --photo me.jpg --box &lt;left&gt;,&lt;top&gt;,&lt;side&gt;`. Make the side about 1.5 times the face height, with the face in the middle.


## Convert the model to ONNX
Duration: 4:00

pnnx, the ncnn converter, reads PyTorch and ONNX models, not TFLite. So the first step is TFLite to ONNX, with [tf2onnx](https://github.com/onnx/tensorflow-onnx).

```bash
python convert.py onnx
```

```text
tf2onnx 1.17.0: face_landmarks_detector.tflite -> face_landmark.onnx
INFO: Created TensorFlow Lite XNNPACK delegate for CPU.
INFO: Created TensorFlow Lite XNNPACK delegate for CPU.
check against Google's TFLite runtime (LiteRT):
  random pixels  landmarks: max difference 0.000381 px   presence logit: -7.5873 vs -7.5873
  face crop      landmarks: max difference 0.000198 px   presence logit: +22.8488 vs +22.8488
OK: worst landmark difference 0.000381 px (limit 0.01 px)
```

The two `INFO` lines are TensorFlow Lite starting its CPU backend. They are normal.

The model has one input and three outputs:

| Name | Shape | Meaning |
|---|---|---|
| `input_12` | 1 × 256 × 256 × 3 | the face crop, NHWC, RGB, 0–1 |
| `Identity` | 1 × 1 × 1 × 1434 | 478 landmarks × (x, y, z), in crop pixels |
| `Identity_1` | 1 × 1 × 1 × 1 | the face presence score, before a sigmoid |
| `Identity_2` | 1 × 1 | a third output, not used here |

### How to read a check

Each check runs the same input through two runtimes, here Google's own TFLite runtime (LiteRT) and onnxruntime, and prints the largest difference between any of the 478 × 3 coordinates. It does this twice: on random pixels, and on the face crop.

The landmarks are in crop pixels, from 0 to 256. A difference of 0.0004 pixels is far below anything you could see; it comes from the two runtimes adding the same numbers in a different order. A broken conversion looks very different: differences of whole pixels or more. The presence score also tells you the runtimes agree: about +22.8 for the face (1.0 after the sigmoid: certainly a face) and about −7.6 for random pixels (no face).


## Convert to ncnn and fix what pnnx skips
Duration: 8:00

An ncnn model is two files. **`.param`** is plain text: one line per layer, with its type, its name, its inputs and outputs, and its settings. **`.bin`** holds the weights.

```bash
python convert.py ncnn
```

```text
pnnx 20261020: face_landmark.onnx -> face_landmark.ncnn.param + face_landmark.ncnn.bin
  pnnx says: ignore Pad Pad_28 param pads=(0,0,0,0,0,16,0,0)
  pnnx says: ignore Pad Pad_60 param pads=(0,0,0,0,0,32,0,0)
  pnnx says: ignore Pad Pad_92 param pads=(0,0,0,0,0,64,0,0)
  257 layers: 72 Convolution, 69 PReLU, 35 Split, 34 BinaryOp, 34 ConvolutionDepthWise, 6 Pooling, 3 Pad, 2 Reshape, 1 Input, 1 Permute
layer Pad not exists or registered
  ncnn load_param returned -1: ncnn cannot load this model yet
```

pnnx converted the model, but it printed three `ignore Pad` lines (its full output is in `work/pnnx.log`), and ncnn cannot load the result. Look at one of those layers in `work/face_landmark.ncnn.param`:

```text
Pad                      Pad_28                   1 1 38 39
```

### What the Pad layers are

The network is a stack of residual blocks: each block adds its input to its output. In three of them the block makes the tensor wider, for example from 16 channels to 32. To add the 16-channel input to the 32-channel output, MediaPipe first pads the input with 16 channels of zeros. In ONNX that is a `Pad` node on the channel axis, which pnnx printed as:

```text
pads=(0,0,0,0,0,16,0,0)
```

The first four numbers are the padding added at the start of the N, C, H and W axes, and the last four the padding at their end. The only non-zero value is "C, end": 16 zero channels after the existing ones.

pnnx 20261020 does not convert this channel padding. It keeps the node under its ONNX name, `Pad`, and ncnn has no layer called `Pad`. That is the `layer Pad not exists or registered` message.

### The fix

ncnn's own [Padding](https://github.com/Tencent/ncnn/wiki/operation-param-weight-table) layer can add channels: parameter `7` is the number of channels added in front, and `8` the number added behind. `convert.py fix` reads the channel counts from the ONNX file and rewrites each line:

```text
Padding                  Pad_28                   1 1 38 39 0=0 1=0 2=0 3=0 4=0 5=0.000000e+00 7=0 8=16
```

```bash
python convert.py fix
```

```text
  Pad_28 (ONNX model_5/model_4/model_3/channel_padding/PartitionedCall/PartitionedCall/Pad): Pad -> Padding, 16 zero channels behind
  Pad_60 (ONNX model_5/model_4/model_3/channel_padding_1/PartitionedCall/PartitionedCall/Pad): Pad -> Padding, 32 zero channels behind
  Pad_92 (ONNX model_5/model_4/model_3/channel_padding_2/PartitionedCall/PartitionedCall/Pad): Pad -> Padding, 64 zero channels behind
  ncnn load_param returned 0
```

The ONNX names say it in plain words: these are MediaPipe's `channel_padding` layers. `load_param` now returns 0, so ncnn can read every layer.

Now check the ncnn model against onnxruntime on the PC, with ncnn's Python package:

```bash
python convert.py check
```

```text
ncnn 1.0.20261020 on the PC vs onnxruntime:
  random pixels  landmarks: max difference 0.000381 px   presence logit: -7.5873 vs -7.5873
  face crop      landmarks: max difference 0.000107 px   presence logit: +22.8488 vs +22.8488
  wrote work/expected.bin: onnxruntime's answer for the face crop, to compare with QNX later
OK: worst landmark difference 0.000381 px (limit 0.01 px)
```

`expected.bin` is onnxruntime's answer for the face crop: 478 × 3 landmark values and the presence score. Later you compare the QNX result with it.

> aside positive
>
> This works for other models too. Read pnnx's `ignore` lines, look up the ncnn layer that does the same thing in ncnn's [operator table](https://github.com/Tencent/ncnn/wiki/operation-param-weight-table), edit the `.param` file, and check against the reference before you go any further. A mistake found here takes a minute to fix; found on the target, it can take an afternoon.


## Build ncnn for QNX
Duration: 10:00

Get ncnn's source, at the same release as pnnx:

```bash
git clone --depth 1 --branch 20261020 https://github.com/Tencent/ncnn.git work/ncnn
```

### The toolchain file

A CMake toolchain file tells CMake which compiler to use and what the target is. The important lines of `qnx-x86_64.cmake`:

```cmake
set(CMAKE_SYSTEM_NAME QNX)
set(CMAKE_C_COMPILER   "${QNX_HOST}/usr/bin/qcc${_exe}")
set(CMAKE_CXX_COMPILER "${QNX_HOST}/usr/bin/q++${_exe}")
set(CMAKE_C_COMPILER_TARGET   gcc_ntox86_64)
set(CMAKE_CXX_COMPILER_TARGET gcc_ntox86_64_cxx)
set(CMAKE_PROJECT_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/qnx-post-project.cmake")
```

- CMake has built-in QNX support. With `CMAKE_SYSTEM_NAME QNX`, it passes `-Vgcc_ntox86_64` to `qcc`, taken from `CMAKE_C_COMPILER_TARGET` (and the same for C++).
- `gcc_ntox86_64_cxx` selects LLVM's libc++, the C++ library that QNX 8.0 ships on the target.
- The last line is the fix for a silent pitfall, explained next.

### The 32-bit pitfall

Before it configures a project, CMake compiles a small test program to learn about the compiler, including the size of a pointer. On Windows, `qcc` cannot compile files whose path has a space in it. If CMake is installed in `C:\Program Files\CMake`, that test fails. CMake says `Detecting C compiler ABI info - failed` and carries on, without knowing the pointer size.

ncnn uses the pointer size to choose between 32-bit and 64-bit x86 code. With no size, it picks **32-bit**. The build still succeeds and nothing else warns you. `qnx-post-project.cmake` sets the size to 8 bytes after every `project()` call, if CMake did not find it.

The CMake from `requirements.txt` lives inside `.venv`, so if your folder path has no spaces you may not see this at all. Either way, check this line of the configure output:

```text
-- Target arch: x86 64bit
```

If it says `32bit`, CMake is not using the toolchain file: delete `work/build/ncnn` and configure again.

### The build options

`ncnn-options.cmake` holds all the settings, so the command stays short and is the same on Windows and Linux. The ones that matter:

| Option | Value | Why |
|---|---|---|
| `NCNN_SHARED_LIB` | `OFF` | One static library, linked into the program. Nothing extra to copy to the target. |
| `NCNN_VULKAN` | `OFF` | No GPU. The QNX VM has no Vulkan driver. |
| `NCNN_OPENMP` | `OFF` | No OpenMP. Every layer runs on the thread that calls ncnn. More on this in the speed step. |
| `NCNN_AVX512`, `NCNN_AVXVNNI*`, `NCNN_FMA4` | `OFF` | ncnn builds SSE, AVX and AVX2/FMA versions of its kernels and picks the best one at run time. These newer variants only add build time on laptop CPUs such as the i5-7200U, which do not have them, and the SDP's gcc 12 cannot build some of the AVX-VNNI ones. |
| `ncnn-layers.cmake` | 24 of 110 layers | Only the layers this model needs. See below. |

### Build only the layers you need

ncnn has 110 layer types. On x86, each one is compiled several times, once for each instruction set, and that is most of the build time. This model uses 10 of them. `ncnn-layers.cmake` switches off all the others, except 14 that ncnn uses internally: helpers for its matrix functions (such as `Packing`, `Cast` and `Crop`), the activations that ncnn can fuse into a convolution (such as `Sigmoid`), and `Gemm` and `InnerProduct`, which the convolution code calls.

With the same options on a Linux PC, this cut the build from 85 to 44 seconds, and `libncnn.a` from 14.3 MB to 7.9 MB.

> aside negative
>
> If you switch layers off, test the program, not just the build. One of our attempts built and linked, then crashed when it ran: one convolution in this model has a fused Sigmoid activation (`9=4` in the `.param` file), and ncnn creates a `Sigmoid` layer inside that convolution. To run other models, delete the `include` line at the end of `ncnn-options.cmake` and build all layers.

### Configure, build and install

```bash
cmake -C ncnn-options.cmake -S work/ncnn -B work/build/ncnn -G Ninja
cmake --build work/build/ncnn
cmake --install work/build/ncnn
```

`-C` loads `ncnn-options.cmake` before anything else. Ninja uses all your CPU cores by default.

The lines to look for in the configure output (`...` marks lines left out):

```text
loading initial cache file ncnn-options.cmake
-- CMAKE_TOOLCHAIN_FILE = C:/qnx-ncnn/codelab/ncnn-face-landmarks/qnx-x86_64.cmake
-- CMAKE_INSTALL_PREFIX = C:/qnx-ncnn/codelab/ncnn-face-landmarks/work/ncnn-qnx
-- NCNN_VERSION_STRING = 1.0.20261020
-- The C compiler identification is QCC 12.2.0
...
-- Detecting C compiler ABI info - done
...
CMake Warning at CMakeLists.txt:777 (message):
  The compiler does not support avx vnni int8 extension.  NCNN_AVXVNNIINT8
  will be OFF.
...
-- Target arch: x86 64bit
...
-- Configuring done (35.3s)
```

- `CMAKE_TOOLCHAIN_FILE` shows that `-C ncnn-options.cmake` worked, and `QCC 12.2.0` that CMake is using the SDP's `qcc`, not a compiler for your PC.
- `Detecting C compiler ABI info - done` means CMake's test program compiled, so it knows the pointer size. If it says `failed`, the toolchain file still sets it, as explained above.
- There are three warnings like the one above, for `avx vnni int8`, `avx vnni int16` and `avx ne convert`. These instructions are newer than gcc 12. `ncnn-options.cmake` turns them off anyway, so you can ignore the warnings.

The build ends with:

```text
[170/170] Linking CXX static library src\libncnn.a
```

On our laptop it took 6 minutes. `cmake --install` then copies the library, the headers and a CMake package into `work/ncnn-qnx`. The library, `work/ncnn-qnx/lib/libncnn.a`, is 7.8 MB.

> aside positive
>
> **The build prints many warnings, and that is fine.** ncnn compiles its own code with `-Wall -Wextra`. With OpenMP off, every `#pragma omp parallel` line gives a `[-Wunknown-pragmas]` warning, and the thread settings that are no longer used give `unused parameter` warnings. What matters is the last line, and that the command ends without an error.


## Read the C++ program
Duration: 8:00

Open `face_landmarks.cpp`. It does four things: load the model, read the input, run it many times and time it, and save the result. Here are the parts that matter.

### 1. Set the options, then load

```cpp
ncnn::Net net;
net.opt.num_threads = threads;
net.opt.use_vulkan_compute = false;   // no GPU
net.opt.use_fp16_storage = fp16;      // fp16 halves memory traffic but rounds every value
net.opt.use_fp16_packed = fp16;
net.opt.use_fp16_arithmetic = false;
net.opt.use_bf16_storage = false;
if (net.load_param(param.c_str()) != 0 || net.load_model(bin.c_str()) != 0) { /* ... */ }
```

Set `net.opt` **before** `load_param()`. ncnn picks each layer's implementation when it loads the model, and some options decide which one it picks.

### 2. Put the image into an ncnn::Mat

This is the part that is easy to get wrong. An `ncnn::Mat` has three sizes: `w` (width), `h` (height) and `c` (channels), and each channel is one 2-D plane in memory.

The ONNX input is NHWC, `[1, 256, 256, 3]`. pnnx keeps that input as it is: ncnn drops the batch and keeps the other three sizes in order, as `c = 256`, `h = 256`, `w = 3`. Then pnnx adds a `Permute` layer at the start of the model (you saw it in the `.param` file) that turns it into the usual 3 × 256 × 256. So each ncnn channel holds **one image row**: 256 pixels × RGB.

```cpp
ncnn::Mat in(3, kSize, kSize);   // w = 3, h = 256, c = 256
for (int y = 0; y < kSize; ++y)
    std::memcpy(in.channel(y), &pixels[static_cast<size_t>(y) * kSize * 3], kSize * 3 * sizeof(float));
```

> aside negative
>
> If you feed this model the usual planar image instead, for example from `ncnn::Mat::from_pixels()`, you get no error, just landmarks in the wrong places. The check against the PC in a later step catches this at once.

### 3. Run it with a new Extractor each time

```cpp
ncnn::Extractor ex = net.create_extractor();
ex.input("in0", in);
ex.extract("out0", landmarks);   // 478 x (x, y, z)
ex.extract("out1", presence);    // the presence score
```

`in0`, `out0` and `out1` are the names pnnx gave the input and the outputs. An `Extractor` holds the intermediate results of one inference, so make a new one for each image. The program runs the model 5 times to warm up, then times 100 more runs with `CLOCK_MONOTONIC`, and prints the minimum, the median (p50), the 99th percentile (p99) and the maximum.

### 4. Check the output sizes, then save

```cpp
if (landmarks.w * landmarks.h * landmarks.d * landmarks.c != kLandmarks * 3 || landmarks.c != 1 || presence.w < 1) { /* ... */ }
```

Check the sizes, not `total()`: ncnn pads each channel so that its start is aligned in memory, so `total()` can be larger than the number of values. The program then writes the 1434 landmark values and the presence score to `output.bin`, in the same layout as `expected.bin`.

### The program's CMakeLists.txt

```cmake
find_package(ncnn REQUIRED CONFIG)
add_executable(face_landmarks face_landmarks.cpp)
target_link_libraries(face_landmarks PRIVATE ncnn)
```

ncnn's CMake package brings its headers, the static library and its link flags with it. The file looks for that package in `work/ncnn-qnx` unless you pass `-Dncnn_DIR=...`.


## Build and run it on QNX
Duration: 6:00

Build the program with the same toolchain file:

```bash
cmake -S . -B work/build/app -G Ninja -DCMAKE_TOOLCHAIN_FILE=qnx-x86_64.cmake
cmake --build work/build/app
```

```text
-- The CXX compiler identification is QCC 12.2.0
...
-- Found ncnn: 20261020
-- ncnn 20261020 from C:/qnx-ncnn/codelab/ncnn-face-landmarks/work/ncnn-qnx/lib/cmake/ncnn
-- Configuring done (2.5s)
...
[1/2] Building CXX object CMakeFiles/face_landmarks.dir/face_landmarks.cpp.o
cc: warning - lang-c++ is deprecated
[2/2] Linking CXX executable face_landmarks
```

The `lang-c++` warning is harmless. CMake's QCC support passes `-lang-c++` to the compiler for C++ files, and the SDP 8.0 `qcc` reports that option as deprecated.

The program is 5.6 MB, because ncnn is linked into it. Check that it is a 64-bit x86 program for QNX with the SDP's `readelf`:

```bash
ntox86_64-readelf -h work/build/app/face_landmarks
```

```text
  Class:                             ELF64
  ...
  Type:                              DYN (Position-Independent Executable file)
  Machine:                           Advanced Micro Devices X86-64
```

Copy the program, the model and the input to the target, then run it. These commands are the same in PowerShell and bash; replace `&lt;qnx-ip&gt;` with your target's address.

```bash
ssh root@<qnx-ip> mkdir -p /tmp/face-landmarks
scp work/build/app/face_landmarks work/face_landmark.ncnn.param work/face_landmark.ncnn.bin work/input.bin root@<qnx-ip>:/tmp/face-landmarks/
ssh root@<qnx-ip> "cd /tmp/face-landmarks && chmod +x face_landmarks && ./face_landmarks"
```

> aside negative
>
> Don't skip the `chmod +x`. Files copied from Windows with `scp` arrive without the execute bit, and running the program fails with `Permission denied`.

Output on our QNX 8.0 VM:

```text
CPU: 2 online (sysconf), ncnn counts 1; AVX2 yes, FMA yes, F16C yes, AVX-512 no
model face_landmark loaded in 23.9 ms
first inference 11.49 ms (includes one-time set-up)
100 inferences, 1 thread, fp32: min 7.95  p50 8.80  p99 11.90  max 13.55  mean 9.01 ms
face presence 1.0000 (logit 22.849)
nose tip, landmark 1: x 114.11  y 144.58  z -32.49 (crop pixels)
wrote output.bin: 478 landmarks + presence logit
```

What the lines mean:

- **CPU**: QNX reports the VM's 2 virtual CPUs (`sysconf(_SC_NPROCESSORS_ONLN)`). ncnn counts only 1, because its CPU counter has code for Linux, Android, Windows and macOS but not for QNX, and without OpenMP it falls back to 1. ncnn's default `num_threads` comes from the same counter; the program sets it from its `-t` option instead. `AVX2 yes, FMA yes` means ncnn runs its AVX2/FMA kernels, the fastest in this build. The i5-7200U has no AVX-512.
- **first inference**: slower than the rest, because ncnn allocates its working memory and prepares some kernels on the first run. A real-time program should run one warm-up inference before it starts its loop.
- **p50 and p99**: half of the runs were faster than p50, and 99 % were faster than p99. For a camera at 30 frames per second, the whole budget per frame is 33 ms, so at 9 ms this model uses about a quarter of it.
- **face presence 1.0000**: the model is sure there is a face in the crop.


## Check QNX against the PC
Duration: 4:00

Copy the result back, and compare it with onnxruntime's answer from the PC:

```bash
scp root@<qnx-ip>:/tmp/face-landmarks/output.bin work/
python compare.py
```

```text
QNX (ncnn) vs PC (onnxruntime), 478 landmarks:
  max difference  0.000107 px (landmark 167)
  mean difference 0.000018 px
  presence logit  +22.8488 vs +22.8488
  wrote work/result.png
OK: QNX matches the PC within 0.01 px
```

The largest difference, 0.000107 px, is exactly what `convert.py check` found for ncnn on the Windows PC, which has the same CPU as the VM. That suggests the small difference comes from ncnn's arithmetic, not from anything QNX does.

![The 256 x 256 face crop at twice its size, with the 478 landmarks the QNX program found: green for the face mesh, yellow for the irises](result.png)

You now have a chain of evidence from Google's model to QNX:

1. Google's TFLite runtime and the ONNX model in onnxruntime agree, to 0.0004 pixels.
2. onnxruntime and ncnn on the PC agree, to 0.0004 pixels.
3. onnxruntime on the PC (through `expected.bin`) and ncnn on QNX agree, to 0.0001 pixels on the face crop.

If you change the model, the conversion or the program later, run the same three checks again. If something breaks, they tell you which step it was.


## Make it faster?
Duration: 6:00

`face_landmarks` takes two options for speed: `-t` sets ncnn's thread count, and `-f` turns on fp16 storage. `-n 300` times 300 inferences instead of 100, and `-o` names the file for the result, so that you can compare it with `output.bin` from the last step.

Log in to the target, so that you can type the commands without extra quoting:

```bash
ssh root@<qnx-ip>
```

Run each setting, and the first one twice, to see how much the timing varies between two identical runs:

```bash
cd /tmp/face-landmarks
./face_landmarks -n 300 -t 1    -o t1.bin  | grep inferences
./face_landmarks -n 300 -t 2    -o t2.bin  | grep inferences
./face_landmarks -n 300 -t 1 -f -o t1f.bin | grep inferences
./face_landmarks -n 300 -t 1    -o t1b.bin | grep inferences
./face_landmarks -n 300 -t 2 -f -o t2f.bin | grep inferences
```

Then compare every result with `output.bin`, byte for byte, and log out:

```bash
for f in t1 t2 t1f t1b t2f; do
  cmp output.bin $f.bin && echo $f.bin is the same as output.bin
done
exit
```

```text
t1.bin is the same as output.bin
t2.bin is the same as output.bin
t1f.bin is the same as output.bin
t1b.bin is the same as output.bin
t2f.bin is the same as output.bin
```

Our results, in milliseconds per inference:

| Options | Threads | Storage | min | p50 | p99 | max | mean |
|---|---|---|---|---|---|---|---|
| `-t 1` | 1 | fp32 | 7.96 | 8.89 | 13.06 | 15.14 | 9.20 |
| `-t 2` | 2 | fp32 | 8.01 | 9.18 | 14.63 | 17.30 | 9.62 |
| `-t 1 -f` | 1 | fp16 | 8.06 | 8.88 | 13.56 | 14.92 | 9.20 |
| `-t 1` again | 1 | fp32 | 8.07 | 8.89 | 13.40 | 14.62 | 9.16 |
| `-t 2 -f` | 2 | fp16 | 8.09 | 9.01 | 12.87 | 15.11 | 9.31 |

- The same setting, run twice (rows 1 and 4), gave the same p50: 8.89 ms.
- fp16 storage gave 8.88 ms: no change.
- 2 threads were slightly slower: 9.18 ms, and 9.01 ms together with fp16. An earlier run on the same laptop showed the same pattern, about 0.1 ms slower with 2 threads.
- All five results are the same as `output.bin`, byte for byte.

So neither option makes this build faster, and both have a reason.

> aside positive
>
> In that earlier run, every p50 was about 12 ms instead of 9 ms. On a VM, the speed also depends on what the host PC is doing at the time. Compare settings in one session, one after the other, as here, and run one setting twice to see the noise.

### Threads need OpenMP

ncnn splits a layer's work between threads with OpenMP. This build has `NCNN_OPENMP=OFF`, so `num_threads` does not start any threads: every layer runs on the thread that called `extract()`.

`num_threads` is not ignored completely, though. 62 of the 72 convolutions in this model are 1 × 1, and ncnn's x86 code for them (`convolution_im2col_gemm.h`) cuts the work into smaller tiles when it expects more than one thread. With OpenMP off, one thread then works through more, smaller tiles. That is the most likely reason for the slightly slower `-t 2` rows. In a build without OpenMP, leave `num_threads` at 1.

On QNX that is often exactly what you want. The inference stays in one thread that you created, at the priority you gave it, and it never spreads over the cores your real-time loops need. You can go further and run it in a process with a CPU budget (`SCHED_SPORADIC`), so that even a stuck model cannot take more than its share.

If you do want several threads, ncnn has a small OpenMP runtime of its own: build with `-DNCNN_OPENMP=ON -DNCNN_SIMPLEOMP=ON`. Measure before you keep it. On a Linux x86_64 machine with 8 cores, this model with SIMPLEOMP took 17.4 ms per inference (p50) with 2 threads, against 5.5 ms with 1 thread. The model is a chain of small layers, and waking a second thread for each layer probably costs more than the work it takes over.

### fp16 storage is for ARM

ncnn only uses fp16 storage on ARM CPUs (ARMv8.2 with fp16 arithmetic, such as a Raspberry Pi 5, or older ARMv7 chips with VFPv4) and on RISC-V chips with fp16 support. On x86 it ignores the option, which is why the result did not change by a single bit. On an ARM target, measure it, and run the PC check again, because fp16 does change the numbers.

### What does matter on x86_64

- **AVX2 and FMA.** The CPU line shows what ncnn found. If your VM hides AVX2 from the guest, ncnn falls back to slower SSE kernels. Check the VM's CPU settings.
- **The warm-up.** The first inference is the slowest. Run one before your loop starts.
- **Memory allocation.** By default ncnn allocates its working memory during each inference. For a hard real-time loop, give it pool allocators (`ncnn::PoolAllocator` in `net.opt.blob_allocator` and `net.opt.workspace_allocator`), so that later inferences reuse the same memory.


## Use it in your own project
Duration: 3:00

### A complete face pipeline

This model needs a face crop. MediaPipe finds it in two ways: a small face detector (BlazeFace, `face_detector.tflite` in the same bundle) on the first frame, and after that the previous frame's landmarks, which are cheaper. The same tools convert BlazeFace: tf2onnx, pnnx, and a check.

[Lifeline](https://github.com/nirvikpatel/lifeline-qnx), the QNX 8.0 driver-monitoring project this codelab comes from, runs that pipeline on QNX. Its camera AI (`dsm_ai/pipeline.cpp`) uses the same model and the same ncnn release, built for QNX the same way. It runs as an untrusted process under `SCHED_SPORADIC`, next to the processes that stop the car.

### Troubleshooting

| You see | Do this |
|---|---|
| `Target arch: x86 32bit` | CMake is not using the toolchain file. Delete `work/build/ncnn` and configure again with `-C ncnn-options.cmake`. |
| `layer Pad not exists or registered` | Run `python convert.py fix`. |
| `Permission denied` when you run the program on QNX | Run `chmod +x face_landmarks` on the target. |
| `Corrupted MAC on input` from `ssh` or `scp` on Windows | Add `-o Ciphers=aes128-ctr -o MACs=hmac-sha2-256`. |
| The landmarks are in the wrong places | Check the input layout: one ncnn channel per image row. |
| `qcc` fails with `Invalid argument` on Windows | Move the folder to a path without spaces. |
| `pip` fails to install TensorFlow on Windows | Use a shorter folder path, or enable long paths in Windows. |

### Run everything in one go (Windows)

`run_all.ps1` runs every command of this codelab, in order, against your target, and writes all the output to `work/run_all.log`. It is how the outputs in this codelab were recorded:

```powershell
.\run_all.ps1 -Target <qnx-ip>
```

On our laptop the first run took 13 minutes: 4 for `pip install`, 6 for the ncnn build, and the rest for everything else. A second run reuses the downloads and the builds, and took under a minute.

Run it from PowerShell, not from Command Prompt: Command Prompt opens a `.ps1` file in Notepad instead of running it. From Command Prompt, use `powershell -ExecutionPolicy Bypass -File .\run_all.ps1 -Target &lt;qnx-ip&gt;`.


## Summary
Duration: 1:00

You took Google's MediaPipe face landmark model from a TFLite file to a native C++ program on QNX OS 8.0:

- converted it to ONNX and then ncnn, and fixed the three channel-padding layers that pnnx skips;
- checked every step against a reference runtime, ending with QNX matching the PC to 0.0001 pixels;
- cross-compiled ncnn for QNX with a CMake toolchain file, avoided the silent 32-bit build, and built only the 24 layers the model needs;
- measured 9 ms per face (p50) on a QNX VM, and learned why threads and fp16 storage do not make this build faster.

The codelab's files: [codelab/ncnn-face-landmarks](https://github.com/nirvikpatel/lifeline-qnx/tree/codelab-ncnn/codelab/ncnn-face-landmarks) on the `codelab-ncnn` branch.

Questions or problems? Open an issue on the [QNX codelabs repository](https://github.com/qnx/codelabs/issues).
