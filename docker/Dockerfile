# Pine64 Ox64 (Bouffalo Lab BL808) Linux development environment.
#
# Ubuntu 22.04 matches the OpenBouffalo buildroot CI (buildroot 2022.11.1
# does not build cleanly on much newer hosts).
#
# Contains:
#   - buildroot host dependencies
#   - Linux kernel build deps + riscv64-linux-gnu cross compiler (mainline work)
#   - T-Head bare-metal riscv64-unknown-elf toolchain (OBLFR lowload firmware for M0/D0)
#   - blisp (flasher, built from source) and bflb-iot-tool
#   - serial terminals, dtc, u-boot tools, lz4, etc.
FROM ubuntu:22.04

ARG DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential gcc g++ make cmake ninja-build pkg-config \
        git ca-certificates curl wget rsync cpio unzip file bc \
        bzip2 xz-utils lz4 zstd patch perl python3 python3-pip python3-venv \
        python3-setuptools python3-dev \
        libncurses-dev flex bison libssl-dev libelf-dev kmod dwarves \
        device-tree-compiler mtd-utils u-boot-tools dosfstools mtools e2fsprogs \
        gcc-riscv64-linux-gnu g++-riscv64-linux-gnu binutils-riscv64-linux-gnu \
        ccache sparse cscope universal-ctags \
        picocom tio minicom \
        libusb-1.0-0-dev libudev-dev \
        sudo locales vim-tiny less \
    && rm -rf /var/lib/apt/lists/* \
    && locale-gen en_US.UTF-8

ENV LANG=en_US.UTF-8 LC_ALL=en_US.UTF-8

# T-Head bare-metal toolchain used by bl_mcu_sdk / OBLFR (riscv64-unknown-elf-gcc 10.2).
# The repo's master is now emptied (moved to bouffalolab/toolchain, GCC 14),
# so pin the commit buildroot_bouffalo uses; it still understands T-Head -march flags.
ARG THEAD_TC_REF=c4afe91cbd01bf7dce525e0d23b4219c8691e8f0
RUN mkdir -p /opt/toolchain_gcc_t-head_linux && cd /opt/toolchain_gcc_t-head_linux \
    && git init -q && git remote add origin https://github.com/bouffalolab/toolchain_gcc_t-head_linux.git \
    && git fetch -q --depth 1 origin ${THEAD_TC_REF} && git checkout -q FETCH_HEAD \
    && rm -rf .git && riscv64-unknown-elf-gcc --version 2>/dev/null | head -1 || bin/riscv64-unknown-elf-gcc --version | head -1

# blisp - open source Bouffalo flasher (supports BL808/Ox64)
ARG BLISP_REF=master
RUN git clone --recursive https://github.com/pine64/blisp.git /tmp/blisp \
    && cd /tmp/blisp && git checkout ${BLISP_REF} && git submodule update --init --recursive \
    && cmake -B build -DBLISP_BUILD_CLI=ON -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build -j"$(nproc)" \
    && install -m755 build/tools/blisp/blisp /usr/local/bin/blisp \
    && rm -rf /tmp/blisp

# Bouffalo Python flashing tool (alternative to blisp)
RUN pip3 install --no-cache-dir bflb-iot-tool kconfiglib

# Devicetree schema tools for 'make dt_binding_check / dtbs_check' (upstreaming)
# (pylibfdt is built from source and needs swig)
RUN apt-get update && apt-get install -y --no-install-recommends swig \
    && rm -rf /var/lib/apt/lists/* \
    && pip3 install --no-cache-dir dtschema yamllint

# No global ARCH/CROSS_COMPILE: kernel uses riscv64-linux-gnu-, the MCU SDK
# riscv64-unknown-elf-, buildroot its own; each script sets what it needs.
ENV PATH=/opt/toolchain_gcc_t-head_linux/bin:${PATH} \
    FORCE_UNSAFE_CONFIGURE=1

WORKDIR /work
CMD ["bash"]
