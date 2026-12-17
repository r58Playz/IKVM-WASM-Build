# ikvm-wasm-build

Builds Java 25 + WASM + performance fork of IKVM ([r58playz/ikvm branch wasm](https://github.com/r58playz/ikvm/tree/wasm)) as well as native libraries for Minecraft on .NET on WASM.

## native libraries
Most have MT and ST variants.

- [mesa-wink](https://github.com/MercuryWorkshop/mesa-wink): Mesa OpenGL 4.6 + Vulkan ~1.3 on WebGPU
- [SDL3](https://github.com/libsdl-org/SDL3): patched version that points Vulkan and OpenGL to mesa-wink
- [GLFW](https://github.com/glfw/glfw): patched version that has a backend pointing to SDL3
- [LWJGL 3](https://github.com/LWJGL/lwjgl3): patched for IKVM/wasm
    - `libshaderc`: shaderc + glslang + SPIRV-Tools for LWJGL `util.shaderc`
    - `libspirv-cross`: SPIRV-Cross for LWJGL `util.spvc`
- [libffi](https://github.com/libffi/libffi): patched with pregenerated MT closure support
