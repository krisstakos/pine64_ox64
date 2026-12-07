# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.28.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(ox64_coex_net)

# Packet types for BR/EDR links: no 3 Mbps EDR, see ../bt-shm/src/main.c
zephyr_compile_definitions(OX64_BREDR_PTYPE=0xEE1C)

target_sources(app PRIVATE ../bt-shm/src/main.c src/bridge.c src/entropy.c src/ap.c)
target_include_directories(app PRIVATE ${ZEPHYR_BASE}/drivers/wifi/bflb/wifi4)

zephyr_code_relocate(FILES
  ${ZEPHYR_BASE}/kernel/mempool.c
  ${ZEPHYR_BASE}/lib/libc/common/source/stdlib/malloc.c
  ${ZEPHYR_BASE}/subsys/bluetooth/host/hci_raw.c
  ${ZEPHYR_BASE}/subsys/shell/backends/shell_uart.c
  ${ZEPHYR_BASE}/modules/hostap/src/supp_main.c
  ${ZEPHYR_BASE}/subsys/net/ip/net_mgmt.c
  src/bridge.c
  LOCATION COEXHEAP_NOINIT)

zephyr_ld_options(-Wl,--wrap=bflb_wifi_handle_e2a_msg)

# Diagnostic event ring (cmake -DOX64_TRACE=1), see src/trace.c.
if(OX64_TRACE)
  zephyr_compile_definitions(OX64_TRACE)
  target_sources(app PRIVATE src/trace.c)
  foreach(fn bflb_wifi_post_event bflb_wifi_connect_req bflb_wifi_disconnect_req
          bflb_wifi_ipc_send_cmd bl_wifi_set_sta_key_internal
          bflb_wifi_wait_eapol_tx_done bflb_wifi_eapol_input wpa_supplicant_set_state
          bflb_wifi_tx_eth)
    zephyr_ld_options(-Wl,--wrap=${fn})
  endforeach()
endif()
