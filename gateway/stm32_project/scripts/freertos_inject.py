"""
freertos_inject.py — PlatformIO pre-script
将 framework-stm32cubef4 内的 FreeRTOS 核心源文件加入编译。
使用原生 FreeRTOS API（不依赖 CMSIS-RTOS V2 封装层）。
"""
import os
Import("env")

pkg_dir  = env.PioPlatform().get_package_dir("framework-stm32cubef4")
rtos_src = os.path.join(pkg_dir, "Middlewares", "Third_Party", "FreeRTOS", "Source")

if not os.path.isdir(rtos_src):
    print(f"[freertos_inject] ERROR: not found: {rtos_src}")
    exit(1)

build_dir = os.path.join("$BUILD_DIR", "FreeRTOS")

# ── FreeRTOS 核心 ────────────────────────────────────────────
for f in ["croutine.c", "event_groups.c", "list.c",
          "queue.c", "stream_buffer.c", "tasks.c", "timers.c"]:
    if os.path.isfile(os.path.join(rtos_src, f)):
        env.BuildSources(os.path.join(build_dir, "core"), rtos_src,
                         src_filter=f"+<{f}>")

# ── heap_4 ───────────────────────────────────────────────────
env.BuildSources(os.path.join(build_dir, "heap"),
                 os.path.join(rtos_src, "portable", "MemMang"),
                 src_filter="+<heap_4.c>")

# ── Cortex-M4F 移植层 ────────────────────────────────────────
env.BuildSources(os.path.join(build_dir, "port"),
                 os.path.join(rtos_src, "portable", "GCC", "ARM_CM4F"),
                 src_filter="+<port.c>")

# ── 头文件路径 ────────────────────────────────────────────────
env.Append(CPPPATH=[
    os.path.join(rtos_src, "include"),
    os.path.join(rtos_src, "portable", "GCC", "ARM_CM4F"),
])

print(f"[freertos_inject] FreeRTOS OK — {rtos_src}")
