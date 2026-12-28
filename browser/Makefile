.PHONY: all clean clean-all help

SCRIPT_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))

all:
	@bash $(SCRIPT_DIR)build.sh

clean:
	rm -rf $(SCRIPT_DIR)dist $(SCRIPT_DIR)build $(SCRIPT_DIR)build

help:
	@echo "Targets:"
	@echo "  make          - Build wmbusmeters.wasm + wmbusmeters.js"
	@echo "  make clean    - Delete dist/"
