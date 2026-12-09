PS5_PAYLOAD_SDK ?= /opt/ps5-payload-sdk
.DEFAULT_GOAL := all
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
CFLAGS := -O2 -std=gnu11 -Wall -Wextra -Werror -pthread
all: dist/save-bkp.elf
dashboard_html.h: dashboard.html embed.py
	python3 embed.py
dist/save-bkp.elf: main.c reload.h retention.h restore.h privileges.h dashboard.h title_names.h dashboard_html.h
	mkdir -p dist
	$(CC) $(CFLAGS) -o $@ $< -lSceFsInternalForVsh
test:
	cc $(CFLAGS) -DBKP_TEST -o /tmp/save-bkp-test main.c
	python3 tests.py /tmp/save-bkp-test
	cc $(CFLAGS) -o /tmp/save-bkp-web-test web_test.c
	python3 web_tests.py /tmp/save-bkp-web-test
	cc $(CFLAGS) -o /tmp/save-bkp-privileges-test privileges_test.c
	/tmp/save-bkp-privileges-test
.PHONY: all test
