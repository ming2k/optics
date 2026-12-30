# Getting Started

Build the graphics SDK and render an image without a window.

## Step 1 — Prepare the Environment

You need a C23 compiler with `#embed` support, Meson 1.8 or newer, Ninja, `slangc` (from a
recent Vulkan SDK or the pinned Slang release), and the development libraries
used by the default feature set. Tests also need Python 3.11 or newer
and SPIRV-Tools. On Debian or Ubuntu, install the system
packages with:

```bash
sudo apt-get install -y --no-install-recommends \
  build-essential meson ninja-build pkg-config vulkan-tools python3 spirv-tools \
  libvulkan-dev vulkan-validationlayers mesa-vulkan-drivers \
  libfreetype-dev libharfbuzz-dev libfontconfig1-dev libfribidi-dev
```

Ubuntu's archive does not ship `slangc`; install the official release from the
Slang project (or a recent Vulkan SDK) and ensure it is on `PATH`.

If the distribution compiler is older than GCC 15 or Clang 19, install a
newer compiler and select it with `CC` when configuring Meson.

Confirm that a Vulkan 1.3 implementation is visible:

```bash
vulkaninfo --summary
```

At least one device should report `apiVersion` 1.3 or newer. To use Lavapipe
for headless development, run `export OPTICS_GFX_ALLOW_SOFTWARE_DEVICE=1`
in the shell where you run examples and tests.

## Step 2 — Get and Build Optics

```bash
git clone https://github.com/formastack/optics.git optics
cd optics
meson setup build -Dexamples=true -Dtests=true
meson compile -C build
```

## Step 3 — Run the Tests

```sh
meson test -C build --print-errorlogs
```

## Step 4 — Render a frame on Linux

```sh
./build/examples/getting_started/custom_effect /tmp/optics.ppm
```

Inspect the resulting image and [write a compute effect](../how-to/write-a-custom-effect.md).
For a machine without a suitable GPU, try [CPU Canvas](../how-to/render-on-cpu.md).
