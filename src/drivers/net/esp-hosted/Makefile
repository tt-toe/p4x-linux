# SPDX-License-Identifier: GPL-2.0-only
ccflags-y += -DCONFIG_INFO_LOGS -DCONFIG_ESP_HOSTED_USE_THREAD=1
obj-$(CONFIG_ESP_HOSTED_SDIO) += esp32_sdio.o
esp32_sdio-y := main.o esp_stats.o esp_serial.o esp_rb.o esp_fw_verify.o \
		esp_sdio.o esp_sdio_api.o
ifneq ($(CONFIG_BT),)
esp32_sdio-y += esp_bt.o
endif
