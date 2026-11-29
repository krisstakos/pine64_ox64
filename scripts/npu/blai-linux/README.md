# blai-run: BLAI models on the BL808 NPU under Linux

`blai-run` is the BLAI runtime (`blai_nn` from the Sipeed M1s BL808 SDK,
Apache-2.0, fetched at a pinned commit, unmodified), running in user space
on the D0 core. It runs the CPU layers itself and the NPU layers on the
BLAI-100 through the `bflb-npu` bring-up driver's debugfs files.

- `compat/` stands in for the SDK and FreeRTOS headers. The interrupt
  semaphore becomes the driver's blocking `wait`. The binary-only NPU
  encoder (needed only by `npu_accel` models) is stubbed out.
- `npu_hal.c` implements the SDK's `bl_npu.h` (start/resume, buffer
  addresses, net parameters) over `control` and `poke`.
- All memory the NPU touches lives in the driver's `scratch` buffer,
  mapped with mmap. The model's data patches go at its start, and its NPU
  instructions, weights and biases at its end.

## Build and run

    sh fetch.sh ../../../out/blai-src
    ./ox64 run make -C /work/src/env-npu/scripts/npu/blai-linux \
        SRC=/work/out/blai-src O=/work/out/blai-src
    # models: SDK dsp2_cli_demo/include/models/*.h -> raw .blai
    python3 ../blai-dump.py meetkai_clf.h --raw meetkai_clf.blai
    # on the board
    insmod bflb-npu.ko scratch_kb=2048
    ./blai-run [-v] [-r seed | -i input.bin] meetkai_clf.blai

## State (2026-11-29, Ox64)

- **meetkai_clf:** runs end to end. 42 layers, 9 NPU segments, about 60 ms
  (49 ms CPU, 11 ms NPU). The output is deterministic, with no spurious
  interrupts.
- **The output does not depend on the input.** The SDK's `blai_nn`
  source decodes the CPU-layer records of the SDK's own models as
  nonsense: c = 0 inputs, widths of 8193, negative heights. The models
  were built for a newer runtime than the published one. The NPU layers
  decode sensibly.
- **yoloface, bl_dv4:** crash in the CPU YOLO layer, because the YOLO
  dimensions are mis-decoded and its output buffer is too small.
- **npu_api models:** their CPU records do not decode either.
- So the NPU results can't be checked against a reference yet. That
  needs a runtime matching the models, or models built for this runtime.
