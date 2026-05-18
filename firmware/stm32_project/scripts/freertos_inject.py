"""
freertos_inject.py — PlatformIO pre-script (firmware/stm32_project)

策略：
  核心文件、CMSIS-RTOS2 wrapper、heap_4 → 使用项目内置的 Middlewares/
  GCC ARM_CM4F port.c              → 从 PlatformIO 框架包取（项目只有 IAR 版）
"""
import os
Import("env")

proj_dir = env.subst("$PROJECT_DIR")
rtos_src = os.path.join(proj_dir, "Middlewares", "Third_Party",
                        "FreeRTOS", "Source")

if not os.path.isdir(rtos_src):
    print(f"[freertos_inject] ERROR: not found: {rtos_src}")
    exit(1)

bd = os.path.join("$BUILD_DIR", "FreeRTOS")

# ── FreeRTOS 核心 ────────────────────────────────────────────
for f in ["croutine.c", "event_groups.c", "list.c",
          "queue.c", "stream_buffer.c", "tasks.c", "timers.c"]:
    if os.path.isfile(os.path.join(rtos_src, f)):
        env.BuildSources(os.path.join(bd, "core"), rtos_src,
                         src_filter=f"+<{f}>")

# ── heap_4 ───────────────────────────────────────────────────
env.BuildSources(os.path.join(bd, "heap"),
                 os.path.join(rtos_src, "portable", "MemMang"),
                 src_filter="+<heap_4.c>")

# ── CMSIS-RTOS V2 wrapper (freertos.c 用 osThreadNew/osDelay 等) ─
cmsis_dir = os.path.join(rtos_src, "CMSIS_RTOS_V2")
if os.path.isdir(cmsis_dir):
    env.BuildSources(os.path.join(bd, "cmsis"), cmsis_dir,
                     src_filter="+<cmsis_os2.c>")
else:
    print("[freertos_inject] WARNING: CMSIS_RTOS_V2 not found, skipping")

# ── GCC ARM_CM4F port.c（从框架包获取） ──────────────────────
pkg_dir  = env.PioPlatform().get_package_dir("framework-stm32cubef4")
port_src = os.path.join(pkg_dir, "Middlewares", "Third_Party",
                        "FreeRTOS", "Source", "portable", "GCC", "ARM_CM4F")

if os.path.isdir(port_src):
    env.BuildSources(os.path.join(bd, "port"), port_src,
                     src_filter="+<port.c>")
    env.Append(CPPPATH=[port_src])
else:
    print(f"[freertos_inject] ERROR: GCC ARM_CM4F port not found: {port_src}")
    exit(1)

# ── 头文件路径 ────────────────────────────────────────────────
env.Append(CPPPATH=[
    os.path.join(rtos_src, "include"),
    os.path.join(rtos_src, "CMSIS_RTOS_V2"),
])

print(f"[freertos_inject] FreeRTOS + CMSIS-RTOS2 OK  ({rtos_src})")
