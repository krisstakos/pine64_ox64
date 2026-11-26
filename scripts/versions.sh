# Pinned source versions. Bump deliberately.
# buildroot release the OpenBouffalo CI builds against
BUILDROOT_REF=2022.11.1
BUILDROOT_URL=https://github.com/buildroot/buildroot.git

BR_BOUFFALO_REF=main
BR_BOUFFALO_URL=https://github.com/openbouffalo/buildroot_bouffalo.git

OBLFR_REF=master
OBLFR_URL=https://github.com/openbouffalo/OBLFR.git

# bl_mcu_sdk (now bouffalo_sdk) commit that buildroot_bouffalo pins for OBLFR
BL_SDK_REF=ab70ccc953269bb4a35279000beea9013da5ac1c
BL_SDK_URL=https://github.com/bouffalolab/bouffalo_sdk.git

# Mainline kernel (blobless clone, full history for git am -3 / bisect)
LINUX_URL=https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git
# Base the OpenBouffalo patch stack was written for (buildroot uses 6.5.11)
LINUX_OB_BASE=v6.5

# OpenBouffalo U-Boot / OpenSBI are built by buildroot (see its defconfig)
