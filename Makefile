# desk-pet: every task for the Waveshare ESP32-S3 knob in one place (copied from desk-arcade).
#   make                      list targets
#   make dev                  build + flash + watch the console (APP=pet)
# Builds run in Docker (espressif/idf:v5.5.4); flashing and the console run on the Mac.
# The knob's single USB-C reaches the S3 in one plug orientation and the ESP32 (CH340) in the other.

SHELL := /bin/bash
.DEFAULT_GOAL := help

ROOT    := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
APPS    := pet
APP     ?= pet
SECS    ?= 60
PORT    ?=
ARGS    ?=
CONFIRM ?=
IDF     := $(ROOT)/scripts/idf.sh
IMAGE   := $(shell sed -n 's/^IMAGE="\(.*\)"/\1/p' $(ROOT)/scripts/idf.sh)
S3_BAK  := $(ROOT)/backups/esp32-s3r8_factory_16MB.bin
E32_BAK := $(ROOT)/backups/esp32-u4wdh_TAIJI_KNOB_32_factory_4MB.bin
# storage partition, must match pet/partitions.csv
STORAGE_OFF  := 0x420000
STORAGE_SIZE := 0xA00000
# Shell snippets: the S3 / ESP32 port (PORT=... overrides), and an app-name check.
S3      = p=$${PORT:-$$($(ROOT)/scripts/port.sh)} || exit 1
E32     = p=$${PORT:-$$($(ROOT)/scripts/port.sh esp32)} || exit 1
CHECK_APP = case " $(APPS) " in *" $(APP) "*) ;; *) echo "unknown APP=$(APP): one of $(APPS)"; exit 2;; esac

export PORT SSID HOST

.PHONY: help doctor image build build-all rebuild flash dev monitor port off on reset size idf menuconfig \
        clean clean-all backup backup-esp32 restore restore-esp32 erase-nvs erase-storage wifi host net \
        server client venv

help: ## list targets
	@awk 'BEGIN {FS = ":.*## "} /^[a-z0-9-]+:.*## / {printf "  \033[36m%-14s\033[0m %s\n", $$1, $$2}' $(MAKEFILE_LIST)
	@echo "  vars: APP=$(APP) ($(APPS))  PORT=<serial port, default: found by USB ID>  SECS=$(SECS)  ARGS=<idf.py args>"

doctor: ## check Docker, the IDF image, esptool, pyserial, the knob and the backups
	@ok=1; \
	chk() { if eval "$$2" >/dev/null 2>&1; then printf '  \033[32mok\033[0m   %s\n' "$$1"; \
	        else printf '  \033[31mmiss\033[0m %s  (%s)\n' "$$1" "$$3"; ok=0; fi; }; \
	chk docker      'docker info'                         'install Docker Desktop and start it'; \
	chk idf-image   'docker image inspect $(IMAGE)'       'make image'; \
	chk esptool     'esptool version'                     'brew install esptool  (or pip install --user esptool)'; \
	chk pyserial    'python3 -c "import serial"'          'python3 -m pip install --user pyserial'; \
	chk knob-s3     '$(ROOT)/scripts/port.sh'             'plug in / flip the USB-C plug to reach the S3'; \
	chk s3-backup   'test -f $(S3_BAK)'                   'make backup, or ln -s ../desk-arcade/backups backups'; \
	chk esp32-backup 'test -f $(E32_BAK)'                 'flip the plug, then make backup-esp32'; \
	[ $$ok = 1 ] || { echo "see the misses above"; exit 1; }

image: ## pull the pinned ESP-IDF Docker image
	docker pull $(IMAGE)

# ---- build ----

build: ## build APP in Docker (first build of an app sets the target, takes ~10 min)
	@$(CHECK_APP)
	@if [ -f $(ROOT)/$(APP)/sdkconfig ]; then APP=$(APP) $(IDF) idf.py build; \
	 else APP=$(APP) $(IDF) idf.py set-target esp32s3 build; fi

build-all: ## build every app (no hardware needed; a full compile check)
	@for a in $(APPS); do echo "== $$a"; $(MAKE) --no-print-directory build APP=$$a || exit 1; done

rebuild: clean build ## clean APP, then build it

size: ## firmware size breakdown of APP
	@$(CHECK_APP)
	APP=$(APP) $(IDF) idf.py size

idf: ## any idf.py command for APP in Docker, e.g. make idf ARGS="size-components"
	@$(CHECK_APP)
	APP=$(APP) $(IDF) idf.py $(ARGS)

menuconfig: ## interactive sdkconfig editor for APP (needs a real terminal)
	@$(CHECK_APP)
	APP=$(APP) $(IDF) idf.py menuconfig

clean: ## delete APP's build output
	@$(CHECK_APP)
	rm -rf $(ROOT)/$(APP)/build

clean-all: ## delete the build output of every app
	@for a in $(APPS); do rm -rf $(ROOT)/$$a/build; done

# ---- device ----

port: ## print the S3 serial port (and the ESP32 one if that side is plugged in)
	@echo "s3:    $$($(ROOT)/scripts/port.sh 2>&1)"
	@echo "esp32: $$($(ROOT)/scripts/port.sh esp32 2>&1)"

flash: build ## build and flash APP to the S3 (needs the S3 backup first)
	@$(S3); $(ROOT)/scripts/flash.sh $$p $(APP)

monitor: ## show the S3 console for SECS seconds, without resetting it
	@$(S3); python3 $(ROOT)/scripts/monitor.py $$p $(SECS)

dev: flash ## build, flash, then watch the console (SECS)
	@sleep 1; $(MAKE) --no-print-directory monitor

# ---- network provisioning (over USB, stored in the S3's NVS; nothing goes into the repo) ----

# PASS reaches the recipe through the environment, so quotes in it survive; only this target exports it.
wifi: export PASS := $(PASS)
wifi: ## save WiFi credentials on the S3: make wifi SSID=<name> PASS=<password> (PASS empty = open)
	@[ -n "$$SSID" ] || { echo "usage: make wifi SSID=<name> PASS=<password>"; exit 2; }
	@$(S3); python3 $(ROOT)/scripts/console.py $$p wifi "$$SSID" "$$PASS"

host: ## fixed agentpet host, tried before mDNS: make host HOST=<ip>[:port] (HOST=clear removes it)
	@[ -n "$$HOST" ] || { echo "usage: make host HOST=<ip>[:port] | HOST=clear"; exit 2; }
	@$(S3); python3 $(ROOT)/scripts/console.py $$p host "$$HOST"

net: ## print the S3's network status (WiFi, IP, host, connection)
	@$(S3); python3 $(ROOT)/scripts/console.py $$p net

# ---- fake agentpet host (tools/) ----

VENV := $(ROOT)/tools/.venv

venv: ## create tools/.venv with the fake server's dependencies
	python3 -m venv $(VENV) && $(VENV)/bin/pip install -q -r $(ROOT)/tools/requirements.txt

server: ## run the fake agentpet host (WebSocket + mDNS) for the device; ARGS=--port N etc.
	@test -x $(VENV)/bin/python || $(MAKE) --no-print-directory venv
	$(VENV)/bin/python -u $(ROOT)/tools/fake_server.py $(ARGS)

client: ## test the fake server with a scripted client (run make server first)
	@test -x $(VENV)/bin/python || $(MAKE) --no-print-directory venv
	$(VENV)/bin/python $(ROOT)/tools/fake_client.py $(ARGS)

off: ## park the S3 in its ROM bootloader: app stopped, screen dark (make on to wake)
	@$(S3); esptool --chip esp32s3 -p $$p --before default-reset --after no-reset chip-id | tail -1

on: ## leave the bootloader / restart the app on the S3
	@$(S3); esptool --chip esp32s3 -p $$p run | tail -1

reset: on ## alias of on

# ---- backups and restore ----

backup: ## read the S3's whole 16 MB flash into backups/ (read-only, never overwrites)
	@$(S3); $(ROOT)/scripts/backup-s3.sh $$p

backup-esp32: ## read the ESP32's 4 MB flash into backups/ (flip the plug first; CH340 needs 230400 baud)
	@test ! -e $(E32_BAK) || { echo "refusing: $(E32_BAK) exists"; exit 1; }
	@mkdir -p $(ROOT)/backups; $(E32); esptool -p $$p -b 230400 read-flash 0 ALL $(E32_BAK).part && mv $(E32_BAK).part $(E32_BAK)

restore: ## put Waveshare's factory firmware back on the S3 (CONFIRM=yes)
	@[ "$(CONFIRM)" = yes ] || { echo "overwrites the S3 with $(S3_BAK): run make restore CONFIRM=yes"; exit 1; }
	@$(S3); esptool --chip esp32s3 -p $$p -b 921600 write-flash 0 $(S3_BAK)

restore-esp32: ## put the factory Bluetooth-audio firmware back on the ESP32 (CONFIRM=yes)
	@[ "$(CONFIRM)" = yes ] || { echo "overwrites the ESP32 with $(E32_BAK): run make restore-esp32 CONFIRM=yes"; exit 1; }
	@$(E32); esptool -p $$p -b 230400 write-flash 0 $(E32_BAK)

erase-nvs: ## wipe NVS (0x9000, 24 KB) on the S3 (CONFIRM=yes)
	@[ "$(CONFIRM)" = yes ] || { echo "erases all NVS settings: run make erase-nvs CONFIRM=yes"; exit 1; }
	@$(S3); esptool --chip esp32s3 -p $$p erase-region 0x9000 0x6000

erase-storage: ## wipe the LittleFS storage partition (sprite cache) on the S3 (CONFIRM=yes)
	@[ "$(CONFIRM)" = yes ] || { echo "erases the storage partition: run make erase-storage CONFIRM=yes"; exit 1; }
	@$(S3); esptool --chip esp32s3 -p $$p erase-region $(STORAGE_OFF) $(STORAGE_SIZE)
