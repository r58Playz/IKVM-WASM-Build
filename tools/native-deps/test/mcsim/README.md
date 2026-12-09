# mcsim

A stand-in for Minecraft's client thread, for testing the browser graphics stack without IKVM or ikvmcraft: a
pthread that loops forever and never returns to the JavaScript event loop, on the patched SDL3 (`../../sdl.patch`),
GLFW on SDL3 (`../../glfw.patch`) and mesa-wink, linked with ikvmcraft's flags.

| page | what it does, like |
| --- | --- |
| `?sdl` | SDL3 directly, OpenGL 3.3 core (Minecraft 26.3+, `org.lwjgl.sdl`) |
| `?glfw` | GLFW on SDL3: Minecraft's `Window` init (3.2 core, `GLFW_SOFT_FULLSCREEN`, IME calls), cursor disable/center, `glfwWaitEventsTimeout` frame limiting (Minecraft 1.13-26.2) |
| `?vulkan` | SDL3 + Vulkan on wink's wvk: swapchain, acquire/submit/present, fences, a readback probe (Minecraft 26.3+ `--graphicsBackend vulkan`) |

Query options: `cmds=N` records N extra commands a Vulkan frame, `work=MS` spends MS of CPU a frame,
`env.NAME=VALUE` sets a C environment variable (`env.WINK_VK_CENSUS=1` logs which Vulkan calls still wait for the
main thread, `env.WINK_VK_ASYNC=0` makes submits and presents wait again, `env.SDL_WINK_CONTEXT=requested` gives GL
the version asked for instead of the highest compatibility one).

```sh
source ../../../../../ikvmcraft/statics/emsdk/emsdk_env.sh   # the frozen emsdk 6.0.3 ikvmcraft links with
(cd ../.. && ./build-sdl.sh && ./build-glfw.sh)               # out/mt/{libSDL3.a,libglfw3.a,wink...}
./build.sh                                                    # out/mt/mcsim.{js,wasm}
./serve.py out/mt 8642                                        # COOP/COEP, for SharedArrayBuffer
```

In the page, `await mcsimHarness()` (harness.js) runs the deterministic checks: typing, Ctrl+V after the paste
event, Ctrl+C, wheel, a container resize the framebuffer follows, key balance, frames. Pointer lock (click to grab,
Escape, click to take it back) and fullscreen (F11) need real input; F7 opens a message box the game thread blocks on.
